#include "base/HandlePool.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "engine/ScriptRegistry.h"
#include "graphics/TextImage.h"
#include "media/AudioStream.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

namespace
{
enum
{
    CachedBlockDirty = 1,
    FileHeaderCacheIndex = 1,
    FreeListCacheIndex = 0,
    MaximumBlockTreeDepth = 6
};

const unsigned int EntireBlock = ~0u;

void CopyBlockBytes(void* destination, const void* source, unsigned int size)
{
    unsigned char* output = static_cast<unsigned char*>(destination);
    const unsigned char* input = static_cast<const unsigned char*>(source);
    for (unsigned int word = 0; word < size / sizeof(unsigned int); ++word)
    {
        unsigned int value;
        memcpy(&value, input, sizeof(value));
        memcpy(output, &value, sizeof(value));
        input += sizeof(value);
        output += sizeof(value);
    }
    for (unsigned int byte = 0; byte < size % sizeof(unsigned int); ++byte)
    {
        *output++ = *input++;
    }
}

const unsigned int kMemoryEntryBlockSize = 4096;
const int kNoFreeMemoryEntry = -1;
const int kModifiedMemory = 1;

enum MemoryEntryOperation
{
    LoadMemoryEntry = 0,
    ReleaseMemoryEntry = 1,
    ResizeMemoryEntry = 3
};

#pragma pack(push, 1)
struct MemoryHandleEntry
{
    unsigned int handle;
    union
    {
        void* data;
        int nextFree;
    };
    unsigned char references;
    unsigned char reserved;
    int (__cdecl *callback)(int operation, MemoryHandleEntry* entry, unsigned int argument);
};
#pragma pack(pop)

class MemoryHandleGuard
{
public:
    MemoryHandleGuard()
    {
        g_audioDecoderLock.Enter();
    }

    ~MemoryHandleGuard()
    {
        g_audioDecoderLock.Leave();
    }
};

CHandlePool* EnsureMemoryHandlePool()
{
    if (!g_memoryHandlePool)
    {
        g_memoryHandlePool = new (&g_memoryEntryAllocator) MemoryEntryAllocator();
    }
    return g_memoryHandlePool;
}

unsigned int MemoryEntryStorageSize(unsigned int count)
{
    return (count / kMemoryEntryBlockSize + 1) * kMemoryEntryBlockSize * sizeof(MemoryHandleEntry);
}

enum
{
    kReleaseMemoryEntry = 2
};

const int kUnlockModifiedEntries = 1;

#pragma pack(push, 2)
struct MemoryHandleRecord
{
    unsigned int allocationHandle;
    unsigned char bookkeeping[6];
    void (__cdecl *callback)(int operation, MemoryHandleRecord* record, int argument);
};
#pragma pack(pop)

class MemoryHandleTableLock
{
public:
    MemoryHandleTableLock()
    {
        g_audioDecoderLock.Enter();
    }

    ~MemoryHandleTableLock()
    {
        g_audioDecoderLock.Leave();
    }
};

#pragma pack(push, 1)
struct ReleasedMemoryEntry
{
    unsigned int handle;
    void* cachedData;
    unsigned char references;
    unsigned char reserved;
    int (__cdecl *callback)(int operation, ReleasedMemoryEntry* entry, unsigned int argument);
};
#pragma pack(pop)

constexpr unsigned int kBlockCacheEntryCount = 7;
constexpr unsigned int kHandlePoolFileSignature = 0x53465048;
constexpr unsigned short kCachedBlockDirty = 1;
constexpr unsigned int kDefaultHandleSize = ~0u;
constexpr int kCreateFileMode = 0xcf;
constexpr int kOpenFileMode = 0xc3;

void InitializeBlockCache(HandlePoolCacheEntry* entries, unsigned char* buffer, unsigned int blockSize)
{
    for (unsigned int index = 0; index < kBlockCacheEntryCount; ++index)
    {
        entries[index].data = reinterpret_cast<unsigned int*>(buffer + index * blockSize);
        entries[index].flags = 0;
        entries[index].block = 0;
    }
}

const unsigned int UseDefaultAllocationSize = static_cast<unsigned int>(-1);

struct SizedMemoryBlock
{
    unsigned int size;
    unsigned char data[1];
};

enum
{
    kUnspecifiedSize = 0xffffffff,
    kEntireAllocation = 0xffffffff
};

// The tree node of level N is cached in entry kRootCacheIndex + N.
enum
{
    kRootCacheIndex = 1,
    kMaxTreeLevels = 6
};

enum
{
    kLockedBlockHeaderSize = sizeof(LockedHandleBlock) - sizeof(LockedHandleBlock::data)
};

struct SizedBlockHeader
{
    unsigned int size;
};

SizedBlockHeader* GetSizedBlockHeader(void* allocation)
{
    return static_cast<SizedBlockHeader*>(allocation) - 1;
}

LockedHandleBlock* GetLockedBlock(void* data)
{
    return reinterpret_cast<LockedHandleBlock*>(static_cast<unsigned char*>(data) - kLockedBlockHeaderSize);
}

unsigned int CountBlocks(unsigned int size, unsigned int blockSize)
{
    return size ? (size - 1) / blockSize + 1 : 0;
}

void SetChildBlock(HandlePoolCacheEntry& node, unsigned int childIndex, unsigned int block)
{
    node.data[childIndex] = block;
    node.flags |= kCachedBlockDirty;
}

// Fills path with the pointer index of every tree level that leads to the last block of the data.
void FindLastBlock(CBFHP& pool, unsigned int handle, unsigned int byteCount, unsigned int* path)
{
    unsigned int lastOffset = byteCount ? byteCount - 1 : 0;
    pool.ResolveDataBlock(handle, &lastOffset, path);
}

// Moves the pointers of the root into a new block below it, which makes room in the root.
void InsertTreeLevel(CBFHP& pool, HandlePoolRootHeader& root, unsigned int* path)
{
    HandlePoolCacheEntry& rootEntry = pool.blockCache[kRootCacheIndex];
    HandlePoolCacheEntry& childEntry = pool.blockCache[kRootCacheIndex + 1];

    const HandlePoolCacheEntry unusedEntry = pool.blockCache[kRootCacheIndex + root.depth + 1];
    for (int level = root.depth; level > 0; --level)
    {
        pool.blockCache[kRootCacheIndex + level + 1] = pool.blockCache[kRootCacheIndex + level];
        path[level + 1] = path[level];
    }
    childEntry = unusedEntry;

    pool.SelectCachedBlock(kRootCacheIndex + 1, pool.AcquireBlockIndex(), false);
    childEntry.flags |= kCachedBlockDirty;

    const unsigned int headerSize = pool.fileHeader.rootHeaderSize;
    const unsigned char* rootBytes = reinterpret_cast<const unsigned char*>(rootEntry.data);
    MoveMemory(childEntry.data, rootBytes + headerSize, pool.fileHeader.blockSize - headerSize);

    const unsigned int firstRootPointer = headerSize / sizeof(unsigned int);
    SetChildBlock(rootEntry, firstRootPointer, childEntry.block);

    path[1] = pool.pointersPerRootBlock - 1;
    path[0] = firstRootPointer;
    ++root.depth;
}

void AppendBlock(CBFHP& pool, HandlePoolRootHeader& root, unsigned int* path)
{
    unsigned int block = pool.AcquireBlockIndex();
    short level = root.depth;
    while (level >= 0 && path[level] == pool.pointersPerBlock - 1)
    {
        if (level == 0)
        {
            InsertTreeLevel(pool, root, path);
            level = 1;
            continue;
        }

        // The pointer block is full: start a new one and link that into the level above.
        const int cacheIndex = kRootCacheIndex + level;
        pool.SelectCachedBlock(cacheIndex, pool.AcquireBlockIndex(), false);
        SetChildBlock(pool.blockCache[cacheIndex], 0, block);
        block = pool.blockCache[cacheIndex].block;
        path[level] = 0;
        --level;
    }

    ++path[level];
    SetChildBlock(pool.blockCache[kRootCacheIndex + level], path[level], block);
}

// Releases the last data block with the pointer blocks it leaves empty, and returns the level where that ended.
short ReleaseLastBlock(CBFHP& pool, const HandlePoolRootHeader& root, unsigned int* path)
{
    short level = root.depth;
    pool.ReleaseBlockIndex(pool.blockCache[kRootCacheIndex + level].data[path[level]]);
    while (level > 0 && path[level] == 0)
    {
        HandlePoolCacheEntry& emptyEntry = pool.blockCache[kRootCacheIndex + level];
        pool.ReleaseBlockIndex(emptyEntry.block);
        emptyEntry.flags &= ~kCachedBlockDirty;
        path[level] = pool.pointersPerBlock - 1;
        --level;
    }
    --path[level];
    return level;
}

void GrowTree(CBFHP& pool, HandlePoolRootHeader& root, unsigned int* path, unsigned int blockCount,
    unsigned int wantedBlocks)
{
    if (blockCount == 0)
    {
        SetChildBlock(pool.blockCache[kRootCacheIndex], path[0], pool.AcquireBlockIndex());
        ++blockCount;
    }
    for (; blockCount < wantedBlocks; ++blockCount)
        AppendBlock(pool, root, path);
}

void ShrinkTree(CBFHP& pool, HandlePoolRootHeader& root, unsigned int* path, unsigned int blockCount,
    unsigned int wantedBlocks)
{
    for (; blockCount > wantedBlocks; --blockCount)
    {
        short level = ReleaseLastBlock(pool, root, path);
        if (blockCount == 1)
        {
            root.depth = 0;
            pool.blockCache[kRootCacheIndex].flags |= kCachedBlockDirty;
            return;
        }

        // Load the pointer blocks on the way down to the block that is now the last one.
        for (; level < root.depth; ++level)
        {
            const int cacheIndex = kRootCacheIndex + level;
            pool.SelectCachedBlock(cacheIndex + 1, pool.blockCache[cacheIndex].data[path[level]], true);
        }
    }
}

constexpr int kFreeBlockCache = 0;
constexpr int kRootBlockCache = 1;
constexpr int kMaximumBlockTreeDepth = 6;
constexpr short kSeekFromBeginning = 0;

HandlePoolRootHeader ReadRootHeader(const unsigned int* data)
{
    HandlePoolRootHeader header;
    memcpy(&header, data, sizeof(header));
    return header;
}

unsigned int AdvanceDataBlock(CBFHP& pool, short depth, unsigned int* indices)
{
    short level = depth;
    while (level > 0 && indices[level] == pool.pointersPerBlock - 1)
    {
        indices[level] = 0;
        --level;
    }

    ++indices[level];
    for (int child = level + 1; child <= depth; ++child)
    {
        pool.SelectCachedBlock(child + 1, pool.blockCache[child].data[indices[child - 1]], true);
    }
    return pool.blockCache[depth + 1].data[indices[depth]];
}

template <class Byte, class Transfer>
static const char* TransferHandleData(
    CBFHP& pool, unsigned int handle, Byte* buffer, unsigned int offset, unsigned int size, Transfer transfer)
{
    pool.SelectCachedBlock(kRootBlockCache, handle, true);
    const HandlePoolRootHeader root = ReadRootHeader(pool.blockCache[kRootBlockCache].data);
    if (root.depth >= kMaximumBlockTreeDepth || offset >= root.size)
    {
        return g_invalidCompressionArgumentError;
    }
    if (offset + size > root.size)
    {
        size = root.size - offset;
    }

    unsigned int indices[kMaximumBlockTreeDepth];
    unsigned int firstBlock = pool.ResolveDataBlock(handle, &offset, indices);
    unsigned int previousBlock = firstBlock;
    unsigned int runSize = pool.fileHeader.blockSize - offset;
    while (size > runSize)
    {
        const unsigned int nextBlock = AdvanceDataBlock(pool, root.depth, indices);
        if (nextBlock == previousBlock + 1)
        {
            runSize += pool.fileHeader.blockSize;
        }
        else
        {
            pool.lastError = transfer(buffer, firstBlock * pool.fileHeader.blockSize + offset, runSize);
            if (pool.lastError != nullptr)
            {
                return pool.lastError;
            }
            buffer += runSize;
            size -= runSize;
            runSize = pool.fileHeader.blockSize;
            offset = 0;
            firstBlock = nextBlock;
        }
        previousBlock = nextBlock;
    }

    pool.lastError = transfer(buffer, firstBlock * pool.fileHeader.blockSize + offset, size);
    return pool.lastError;
}
}

void* CHandlePool::ResolveHandle(unsigned int handle)
{
    return nullptr;
}

const char* CHandlePool::GetClassName()
{
    return g_handlePoolClassName;
}

void* CHandlePool::CastTo(const char* className)
{
    if (className == g_handlePoolClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

const char* CHandlePool::Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    return nullptr;
}

int InsertMemoryHandleEntry(unsigned int* entriesHandle, unsigned int* entryCount, const void* entry)
{
    if (*entryCount != 0 && g_freeMemoryHandleEntryHead != kNoFreeMemoryEntry)
    {
        MemoryHandleEntry* entries =
            static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(*entriesHandle));
        if (!entries)
        {
            return -1;
        }
        int index = g_freeMemoryHandleEntryHead;
        g_freeMemoryHandleEntryHead = entries[index].nextFree;
        CopyMemory(&entries[index], entry, sizeof(MemoryHandleEntry));
        EnsureMemoryHandlePool()->Unlock(*entriesHandle, kModifiedMemory);
        return index;
    }

    unsigned int newCount = *entryCount + 1;
    if (newCount == 0)
    {
        EnsureMemoryHandlePool()->Free(*entriesHandle);
        *entriesHandle = 0;
    }
    else if (*entriesHandle == 0 ||
             g_memoryHandleEntryCount / kMemoryEntryBlockSize != newCount / kMemoryEntryBlockSize)
    {
        unsigned int bytes = MemoryEntryStorageSize(newCount);
        unsigned int replacement = *entriesHandle == 0
            ? GetMemoryHandlePool()->Allocate(bytes)
            : EnsureMemoryHandlePool()->Reallocate(*entriesHandle, bytes);
        if (!replacement)
        {
            return -1;
        }
        *entriesHandle = replacement;
    }

    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(*entriesHandle));
    if (!entries)
    {
        return -1;
    }
    CopyMemory(&entries[*entryCount], entry, sizeof(MemoryHandleEntry));
    EnsureMemoryHandlePool()->Unlock(*entriesHandle, kModifiedMemory);
    unsigned int index = *entryCount;
    *entryCount = index + 1;
    return static_cast<int>(index);
}

int RemoveMemoryHandleEntry(unsigned int* entriesHandle, unsigned int* entryCount, unsigned int index)
{
    if (index >= *entryCount)
    {
        return 0;
    }

    if (index + 1 == *entryCount)
    {
        if (static_cast<unsigned int>(g_freeMemoryHandleEntryHead) == index)
        {
            MemoryHandleEntry* entries =
                static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(*entriesHandle));
            g_freeMemoryHandleEntryHead = entries[g_freeMemoryHandleEntryHead].nextFree;
            EnsureMemoryHandlePool()->Unlock(*entriesHandle, kModifiedMemory);
        }

        unsigned int remaining = *entryCount - 1;
        if (remaining == 0)
        {
            EnsureMemoryHandlePool()->Free(*entriesHandle);
            *entriesHandle = 0;
            --*entryCount;
            return 1;
        }

        if (*entriesHandle == 0 ||
            g_memoryHandleEntryCount / kMemoryEntryBlockSize != remaining / kMemoryEntryBlockSize)
        {
            unsigned int bytes = MemoryEntryStorageSize(remaining);
            unsigned int replacement = *entriesHandle == 0
                ? GetMemoryHandlePool()->Allocate(bytes)
                : EnsureMemoryHandlePool()->Reallocate(*entriesHandle, bytes);
            if (!replacement)
            {
                return 0;
            }
            *entriesHandle = replacement;
        }
        --*entryCount;
        return 1;
    }

    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(*entriesHandle));
    if (!entries)
    {
        return 0;
    }
    MemoryHandleEntry& entry = entries[index];
    bool occupied = entry.handle != 0;
    entry.handle = 0;
    entry.nextFree = g_freeMemoryHandleEntryHead;
    EnsureMemoryHandlePool()->Unlock(*entriesHandle, kModifiedMemory);
    g_freeMemoryHandleEntryHead = static_cast<int>(index);
    return occupied;
}

unsigned int AllocateMemoryHandle(unsigned int size)
{
    MemoryHandleGuard guard;
    if (!size)
    {
        return 0;
    }

    MemoryHandleEntry entry;
    entry.handle = EnsureMemoryHandlePool()->Allocate(size);
    if (!entry.handle)
    {
        return 0;
    }
    entry.data = nullptr;
    entry.references = 0;
    entry.callback = nullptr;
    int index = InsertMemoryHandleEntry(&g_memoryHandleEntriesHandle, &g_memoryHandleEntryCount, &entry);
    if (index != -1)
    {
        return static_cast<unsigned int>(index) + 1;
    }
    EnsureMemoryHandlePool()->Free(entry.handle);
    return 0;
}

int ReallocateMemoryHandle(unsigned int handle, unsigned int size)
{
    MemoryHandleGuard guard;
    if (!size || !handle || handle > g_memoryHandleEntryCount)
    {
        return 0;
    }

    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
    if (!entries)
    {
        return 0;
    }

    MemoryHandleEntry& entry = entries[handle - 1];
    int resized = 0;
    if (entry.handle)
    {
        if (entry.callback)
        {
            resized = entry.callback(ResizeMemoryEntry, &entry, size);
        }
        else
        {
            unsigned int replacement = EnsureMemoryHandlePool()->Reallocate(entry.handle, size);
            if (replacement)
            {
                entry.handle = replacement;
                resized = 1;
            }
        }
    }

    EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kModifiedMemory);
    return resized;
}

void FreeMemoryHandle(unsigned int handle)
{
    MemoryHandleTableLock lock;
    if (handle == 0 || handle > g_memoryHandleEntryCount)
    {
        return;
    }

    MemoryHandleRecord* records =
        static_cast<MemoryHandleRecord*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
    if (!records)
    {
        return;
    }

    MemoryHandleRecord& record = records[handle - 1];
    if (record.allocationHandle == 0)
    {
        EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kUnlockModifiedEntries);
        return;
    }

    if (record.callback)
    {
        record.callback(kReleaseMemoryEntry, &record, 0);
    }
    else
    {
        EnsureMemoryHandlePool()->Free(record.allocationHandle);
    }

    EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kUnlockModifiedEntries);
    RemoveMemoryHandleEntry(&g_memoryHandleEntriesHandle, &g_memoryHandleEntryCount, handle - 1);
}

void* LockMemory(unsigned int handle)
{
    MemoryHandleGuard guard;
    if (!handle || handle > g_memoryHandleEntryCount)
    {
        return nullptr;
    }
    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
    if (!entries)
    {
        return nullptr;
    }

    MemoryHandleEntry& entry = entries[handle - 1];
    void* data = nullptr;
    if (entry.handle)
    {
        if (!entry.references)
        {
            if (entry.callback)
            {
                if (!entry.callback(LoadMemoryEntry, &entry, 0))
                {
                    entry.data = nullptr;
                }
            }
            else
            {
                entry.data = EnsureMemoryHandlePool()->Lock(entry.handle);
            }
            if (entry.data)
            {
                ++entry.references;
                data = entry.data;
            }
        }
        else
        {
            ++entry.references;
            data = entry.data;
        }
    }

    EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kModifiedMemory);
    return data;
}

void UnlockMemory(unsigned int handle)
{
    MemoryHandleGuard guard;
    if (!handle || handle > g_memoryHandleEntryCount)
    {
        return;
    }
    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
    if (!entries)
    {
        return;
    }

    MemoryHandleEntry& entry = entries[handle - 1];
    if (entry.handle && --entry.references == 0)
    {
        if (entry.callback)
        {
            entry.callback(ReleaseMemoryEntry, &entry, 0);
        }
        else
        {
            EnsureMemoryHandlePool()->Unlock(entry.handle, kModifiedMemory);
        }
        entry.data = nullptr;
    }

    EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kModifiedMemory);
}

unsigned int ReleaseSharedScratchBuffer(unsigned int handle)
{
    g_audioDecoderLock.Enter();
    if (handle != 0 && handle <= g_memoryHandleEntryCount)
    {
        const ReleasedMemoryEntry* entries =
            static_cast<ReleasedMemoryEntry*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
        if (entries)
        {
            const unsigned char lockCount = entries[handle - 1].references;
            EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kUnlockModifiedEntries);
            g_audioDecoderLock.Leave();
            return lockCount;
        }
    }
    g_audioDecoderLock.Leave();
    return 0;
}

void* GetLockedMemory(unsigned int handle)
{
    MemoryHandleGuard guard;
    if (!handle || handle > g_memoryHandleEntryCount)
    {
        return nullptr;
    }
    MemoryHandleEntry* entries =
        static_cast<MemoryHandleEntry*>(EnsureMemoryHandlePool()->Lock(g_memoryHandleEntriesHandle));
    if (!entries)
    {
        return nullptr;
    }

    MemoryHandleEntry& entry = entries[handle - 1];
    void* data = entry.references ? entry.data : nullptr;
    EnsureMemoryHandlePool()->Unlock(g_memoryHandleEntriesHandle, kModifiedMemory);
    return data;
}

void InitializeGlobalHandlePool()
{
    new (&g_initializedHandlePool) MemoryEntryAllocator();
    atexit(DestroyGlobalHandlePool);
}

void DestroyGlobalHandlePool()
{
    g_initializedHandlePool.~MemoryEntryAllocator();
}

CHandlePool* GetMemoryHandlePool()
{
    if (!g_memoryHandlePool)
    {
        new (&g_memoryEntryAllocator) MemoryEntryAllocator();
        g_memoryHandlePool = &g_memoryEntryAllocator;
    }
    return g_memoryHandlePool;
}

unsigned int MemoryEntryAllocator::Allocate(unsigned int size)
{
    return reinterpret_cast<unsigned int>(malloc(size));
}

unsigned int MemoryEntryAllocator::Reallocate(unsigned int handle, unsigned int size)
{
    if (handle)
    {
        GetSize(handle);
    }
    return reinterpret_cast<unsigned int>(realloc(reinterpret_cast<void*>(handle), size));
}

void MemoryEntryAllocator::Free(unsigned int handle)
{
    void* memory = reinterpret_cast<void*>(handle);
    if (memory)
    {
        GetSize(handle);
    }
    free(memory);
}

void* MemoryEntryAllocator::Lock(unsigned int handle)
{
    return reinterpret_cast<void*>(handle);
}

unsigned int MemoryEntryAllocator::GetSize(unsigned int handle)
{
    return _msize(reinterpret_cast<void*>(handle));
}

void* SizedBlockAllocator::Allocate(unsigned int size)
{
    if (!size)
    {
        lastError = g_zeroAllocationSizeError;
        return nullptr;
    }

    auto* block = static_cast<SizedMemoryBlock*>(
        GetMemoryPool()->Allocate(size + sizeof(unsigned int)));
    if (!block)
    {
        lastError = g_sizedBlockAllocationFailureError;
        return nullptr;
    }
    block->size = size;
    lastError = nullptr;
    return block->data;
}

void* SizedBlockAllocator::Reallocate(void* allocation, unsigned int size)
{
    if (size == 0)
    {
        lastError = g_zeroAllocationSizeError;
        return nullptr;
    }
    if (!allocation)
    {
        lastError = g_nullSizedBlockPointerError;
        return nullptr;
    }

    SizedBlockHeader* header = static_cast<SizedBlockHeader*>(
        GetMemoryPool()->Reallocate(GetSizedBlockHeader(allocation), size + sizeof(SizedBlockHeader)));
    if (!header)
    {
        lastError = g_sizedBlockAllocationFailureError;
        return nullptr;
    }

    header->size = size;
    lastError = nullptr;
    return header + 1;
}

void* SizedBlockAllocator::Free(void* allocation)
{
    lastError = nullptr;
    GetMemoryPool()->Free(GetSizedBlockHeader(allocation));
    return nullptr;
}

unsigned int SizedBlockAllocator::GetAllocationSize(const void* allocation)
{
    if (!allocation)
    {
        lastError = g_nullSizedBlockPointerError;
        return 0;
    }
    return (static_cast<const SizedBlockHeader*>(allocation) - 1)->size;
}

MemoryHandlePool::MemoryHandlePool() : CHandlePool()
{
    lastError = nullptr;
    defaultAllocationSize = 0;
    handleTransformContext = nullptr;
}

unsigned int MemoryHandlePool::Allocate(unsigned int size)
{
    if (size == UseDefaultAllocationSize)
    {
        size = defaultAllocationSize;
    }

    unsigned int handle = AllocateMemoryHandle(size + sizeof(unsigned int));
    if (!handle)
    {
        return 0;
    }

    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    if (!block)
    {
        FreeMemoryHandle(handle);
        return 0;
    }

    block->size = size;
    UnlockMemory(handle);
    return handle;
}

unsigned int MemoryHandlePool::Reallocate(unsigned int handle, unsigned int size)
{
    if (size == UseDefaultAllocationSize)
    {
        size = defaultAllocationSize;
    }
    if (!ReallocateMemoryHandle(handle, size + sizeof(unsigned int)))
    {
        lastError = g_errorHandleReallocationFailed;
        return 0;
    }

    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    if (!block)
    {
        lastError = g_errorHandleLockFailed;
        return 0;
    }
    block->size = size;
    UnlockMemory(handle);
    return handle;
}

void MemoryHandlePool::Free(unsigned int handle)
{
    FreeMemoryHandle(handle);
}

void* MemoryHandlePool::Lock(unsigned int handle)
{
    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    return block ? block->data : nullptr;
}

void MemoryHandlePool::Unlock(unsigned int handle, int flags)
{
    UnlockMemory(handle);
}

unsigned int MemoryHandlePool::GetSize(unsigned int handle)
{
    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    if (!block)
    {
        lastError = g_errorHandleLockFailed;
        return 0;
    }
    unsigned int size = block->size;
    UnlockMemory(handle);
    return size;
}

unsigned int MemoryHandlePool::ForwardUnsignedByteResult(unsigned int argument)
{
    return static_cast<unsigned char>(ReleaseSharedScratchBuffer(argument));
}

const char* MemoryHandlePool::Read(
    unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    if (size == UseDefaultAllocationSize)
    {
        size = defaultAllocationSize;
    }
    if (!size)
    {
        return nullptr;
    }

    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    if (!block)
    {
        return g_errorHandleLockFailed;
    }
    if (offset >= block->size)
    {
        offset = block->size;
    }
    unsigned int available = block->size - offset;
    if (size > available)
    {
        size = available;
    }
    CopyMemory(destination, block->data + offset, size);
    UnlockMemory(handle);
    return nullptr;
}

const char* MemoryHandlePool::Write(
    unsigned int handle, const void* source, unsigned int offset, unsigned int size)
{
    if (size == UseDefaultAllocationSize)
    {
        size = defaultAllocationSize;
    }
    if (!size)
    {
        return nullptr;
    }

    auto* block = static_cast<SizedMemoryBlock*>(LockMemory(handle));
    if (!block)
    {
        return g_errorHandleLockFailed;
    }
    if (offset >= block->size)
    {
        offset = block->size;
    }
    unsigned int available = block->size - offset;
    if (size > available)
    {
        size = available;
    }
    CopyMemory(block->data + offset, source, size);
    UnlockMemory(handle);
    return nullptr;
}

LockableHandlePool::LockableHandlePool(CPtrPool* allocator, int ownsAllocator)
    : CHandlePool(), ownsBlockAllocator(ownsAllocator), blockAllocator(allocator), lockedBlocks(nullptr)
{
    if (!allocator)
    {
        blockAllocator = new SizedBlockAllocator();
        ownsBlockAllocator = 1;
    }
}

LockableHandlePool::~LockableHandlePool()
{
    while (lockedBlocks)
    {
        LockedHandleBlock* block = lockedBlocks;
        lockedBlocks = block->next;
        blockAllocator->Free(block);
    }
    if (ownsBlockAllocator && blockAllocator)
    {
        delete blockAllocator;
        blockAllocator = nullptr;
    }
}

void* LockableHandlePool::Lock(unsigned int handle)
{
    void* lockedData = ResolveHandle(handle);
    if (lockedData)
    {
        ++GetLockedBlock(lockedData)->referenceCount;
        return lockedData;
    }

    const unsigned int dataSize = GetSize(handle);
    LockedHandleBlock* block =
        static_cast<LockedHandleBlock*>(blockAllocator->Allocate(kLockedBlockHeaderSize + dataSize));
    if (!block)
    {
        lastError = g_errorHandleLockFailed;
        return nullptr;
    }

    if (GetSize(handle) != 0)
    {
        lastError = Read(handle, block->data, 0, kEntireAllocation);
        if (lastError)
        {
            blockAllocator->Free(block);
            return nullptr;
        }
    }

    block->handle = handle;
    block->referenceCount = 1;
    block->flags = 0;
    block->next = lockedBlocks;
    lockedBlocks = block;
    return block->data;
}

void LockableHandlePool::Unlock(unsigned int handle, int flags)
{
    LockedHandleBlock* previous = nullptr;
    LockedHandleBlock* block = lockedBlocks;
    while (block && block->handle != handle)
    {
        previous = block;
        block = block->next;
    }
    if (!block)
    {
        return;
    }
    block->flags |= flags;
    if (--block->referenceCount)
    {
        return;
    }
    if (block->flags)
    {
        Write(handle, block->data, 0, EntireBlock);
    }
    if (previous)
    {
        previous->next = block->next;
    }
    else
    {
        lockedBlocks = block->next;
    }
    blockAllocator->Free(block);
}

void* LockableHandlePool::ResolveHandle(unsigned int handle)
{
    for (LockedHandleBlock* block = lockedBlocks; block; block = block->next)
    {
        if (block->handle == handle)
        {
            return block->data;
        }
    }
    return nullptr;
}

unsigned int LockableHandlePool::FindHandle(const void* buffer)
{
    for (LockedHandleBlock* block = lockedBlocks; block; block = block->next)
    {
        if (block->data == buffer)
        {
            return block->handle;
        }
    }
    return 0;
}

const char* LockableHandlePool::Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    LockedHandleBlock* block = static_cast<LockedHandleBlock*>(ResolveHandle(handle));
    if (!block)
    {
        lastError = g_blockLockFailureError;
        return lastError;
    }
    const unsigned int allocationSize = GetSize(handle);
    if (size == EntireBlock)
    {
        size = allocationSize;
    }
    if (offset >= allocationSize)
    {
        lastError = g_fixedPoolSizeError;
        return lastError;
    }
    if (offset + size > allocationSize)
    {
        size = allocationSize - offset;
    }
    CopyBlockBytes(destination, block->data + offset, size);
    return nullptr;
}

const char* LockableHandlePool::Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size)
{
    LockedHandleBlock* block = static_cast<LockedHandleBlock*>(ResolveHandle(handle));
    if (!block)
    {
        lastError = g_blockLockFailureError;
        return lastError;
    }
    const unsigned int allocationSize = GetSize(handle);
    if (size == EntireBlock)
    {
        size = allocationSize;
    }
    if (offset >= allocationSize)
    {
        lastError = g_fixedPoolSizeError;
        return lastError;
    }
    if (offset + size > allocationSize)
    {
        size = allocationSize - offset;
    }
    memcpy(block->data + offset, source, size);
    return nullptr;
}

const char* CBFHP::GetClassName()
{
    return g_cbfhpClassName;
}

void* CBFHP::CastTo(const char* className)
{
    if (className == g_cbfhpClassName)
        return this;
    return CHandlePool::CastTo(className);
}

CBFHP::CBFHP(CPtrPool* allocator, int ownsAllocator)
    : LockableHandlePool(allocator, ownsAllocator)
{
    blockCache = static_cast<HandlePoolCacheEntry*>(GetMemoryPool()->Allocate(
        kBlockCacheEntryCount * sizeof(HandlePoolCacheEntry)));
    blockCacheBuffer = nullptr;
    backingStream = nullptr;
}

CBFHP::~CBFHP()
{
    CBFHP::Flush();
    if (blockCache)
    {
        GetMemoryPool()->Free(blockCache);
        blockCache = nullptr;
    }
    if (blockCacheBuffer)
    {
        GetMemoryPool()->Free(blockCacheBuffer);
        blockCacheBuffer = nullptr;
    }
    if (backingStream)
    {
        delete backingStream;
        backingStream = nullptr;
    }
}

const char* CBFHP::CreateFromFileReference(
    const char* filename, unsigned int blockSize, unsigned int blockLimit)
{
    const char* error = reinterpret_cast<const char*>(filename);
    CFile* stream = g_openFile(filename, kCreateFileMode, &error);
    if (!stream)
        return error;
    return Create(stream, blockSize, blockLimit);
}

const char* CBFHP::Create(CFile* stream, unsigned int blockSize, unsigned int blockLimit)
{
    if (!stream)
    {
        lastError = g_invalidCompressionArgumentError;
        return lastError;
    }
    if (blockCacheBuffer)
    {
        GetMemoryPool()->Free(blockCacheBuffer);
        blockCacheBuffer = nullptr;
    }
    if (backingStream)
    {
        delete backingStream;
        backingStream = nullptr;
    }
    backingStream = stream;
    stream->Seek(0, 0);
    backingStream->TruncateAtPosition();
    FillMemory(&fileHeader, 0, sizeof(fileHeader));
    fileHeader.signature = kHandlePoolFileSignature;
    fileHeader.blockSize = blockSize;
    fileHeader.rootHeaderSize = 8;
    headerDirty = 1;
    fileHeader.fileHeaderBlockCount = 31u / blockSize + 1;
    fileHeader.blockLimit = blockLimit;
    blockCacheBuffer = static_cast<unsigned char*>(
        GetMemoryPool()->Allocate(fileHeader.blockSize * kBlockCacheEntryCount));
    InitializeBlockCache(blockCache, blockCacheBuffer, fileHeader.blockSize);
    pointersPerRootBlock = (fileHeader.blockSize - fileHeader.rootHeaderSize) >> 2;
    pointersPerBlock = fileHeader.blockSize >> 2;
    return nullptr;
}

const char* CBFHP::OpenFile(const char* filename)
{
    CFile* stream = g_openFile(filename, kOpenFileMode, &lastError);
    if (!stream)
        return lastError;
    const char* error = Open(stream);
    if (error)
        delete stream;
    return error;
}

const char* CBFHP::Open(CFile* stream)
{
    if (!stream)
    {
        lastError = g_invalidCompressionArgumentError;
        return lastError;
    }
    if (backingStream)
        Flush();
    if (blockCacheBuffer)
    {
        GetMemoryPool()->Free(blockCacheBuffer);
        blockCacheBuffer = nullptr;
    }
    if (backingStream)
    {
        delete backingStream;
        backingStream = nullptr;
    }
    backingStream = stream;
    lastError = stream->ReadAt(&fileHeader, 0, sizeof(fileHeader), nullptr);
    if (lastError)
    {
        backingStream = nullptr;
        return lastError;
    }
    if (fileHeader.signature != kHandlePoolFileSignature)
    {
        backingStream = nullptr;
        lastError = g_iniInvalidIntegerError;
        return lastError;
    }
    headerDirty = 0;
    blockCacheBuffer = static_cast<unsigned char*>(
        GetMemoryPool()->Allocate(fileHeader.blockSize * kBlockCacheEntryCount));
    if (!blockCacheBuffer)
    {
        backingStream = nullptr;
        lastError = g_outOfMemoryError;
        return lastError;
    }
    InitializeBlockCache(blockCache, blockCacheBuffer, fileHeader.blockSize);
    pointersPerRootBlock = (fileHeader.blockSize - fileHeader.rootHeaderSize) >> 2;
    pointersPerBlock = fileHeader.blockSize >> 2;
    return nullptr;
}

const char* CBFHP::Flush()
{
    if (!backingStream)
    {
        lastError = g_variantSelectionError;
        return lastError;
    }
    if (headerDirty)
    {
        lastError = backingStream->WriteAt(&fileHeader, 0, sizeof(fileHeader), nullptr);
        if (lastError)
            return lastError;
        headerDirty = 0;
    }
    for (int index = 0; index < kBlockCacheEntryCount; ++index)
    {
        lastError = SelectCachedBlock(index, blockCache[index].block, 0);
        if (lastError)
            return lastError;
    }
    lastError = backingStream->Flush();
    return lastError;
}

unsigned int CBFHP::Allocate(unsigned int size)
{
    if (size == kDefaultHandleSize)
        size = 0;
    const unsigned int handle = AcquireBlockIndex();
    SelectCachedBlock(1, handle, 0);
    FillMemory(blockCache[1].data, 0, fileHeader.blockSize);
    blockCache[1].flags |= kCachedBlockDirty;
    return Reallocate(handle, size);
}

unsigned int CBFHP::Reallocate(unsigned int handle, unsigned int size)
{
    if (size == kUnspecifiedSize)
        size = 0;

    SelectCachedBlock(kRootCacheIndex, handle, true);
    HandlePoolCacheEntry& rootEntry = blockCache[kRootCacheIndex];
    HandlePoolRootHeader& root = *reinterpret_cast<HandlePoolRootHeader*>(rootEntry.data);
    const unsigned int previousSize = root.size;
    if (size == previousSize)
        return handle;

    const unsigned int wantedBlocks = CountBlocks(size, fileHeader.blockSize);
    const unsigned int blockCount = CountBlocks(previousSize, fileHeader.blockSize);
    const unsigned int availableBlocks =
        fileHeader.freeBlockCount - fileHeader.fileHeaderBlockCount + fileHeader.blockLimit;
    if (wantedBlocks > availableBlocks + blockCount)
        return 0;

    rootEntry.flags |= kCachedBlockDirty;
    root.size = size;
    if (wantedBlocks == blockCount)
        return handle;

    unsigned int path[kMaxTreeLevels];
    FindLastBlock(*this, handle, previousSize, path);
    if (wantedBlocks > blockCount)
        GrowTree(*this, root, path, blockCount, wantedBlocks);
    else
        ShrinkTree(*this, root, path, blockCount, wantedBlocks);
    return handle;
}

void CBFHP::Free(unsigned int handle)
{
    Reallocate(handle, 0);
    if (blockCache[FileHeaderCacheIndex].block == handle)
    {
        blockCache[FileHeaderCacheIndex].flags &= ~CachedBlockDirty;
    }
    ReleaseBlockIndex(handle);
}

unsigned int CBFHP::GetSize(unsigned int handle)
{
    SelectCachedBlock(FileHeaderCacheIndex, handle, 1);
    return blockCache[FileHeaderCacheIndex].data[0];
}

const char* CBFHP::Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    return TransferHandleData(*this, handle, static_cast<unsigned char*>(destination), offset, size,
        [this](void* buffer, unsigned int position, unsigned int count)
        {
            return backingStream->ReadAt(buffer, position, count, nullptr);
        });
}

const char* CBFHP::Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size)
{
    return TransferHandleData(*this, handle, static_cast<const unsigned char*>(source), offset, size,
        [this](const void* buffer, unsigned int position, unsigned int count)
        {
            return backingStream->WriteAt(buffer, position, count, nullptr);
        });
}

void CBFHP::SetHeaderAllocation(unsigned int allocation)
{
    if (fileHeader.headerAllocation != allocation)
    {
        headerDirty = true;
    }
    fileHeader.headerAllocation = allocation;
}

unsigned int CBFHP::GetHeaderAllocation()
{
    return fileHeader.headerAllocation;
}

__declspec(noinline) unsigned int CBFHP::ResolveDataBlock(unsigned int handle, unsigned int* offset, unsigned int* indices)
{
    SelectCachedBlock(kRootBlockCache, handle, true);
    const HandlePoolRootHeader root = ReadRootHeader(blockCache[kRootBlockCache].data);
    const short depth = root.depth;
    unsigned int blockOffset = *offset / fileHeader.blockSize;
    for (int level = depth; level >= 0; --level)
    {
        indices[level] = blockOffset % pointersPerBlock;
        blockOffset /= pointersPerBlock;
    }

    indices[0] += fileHeader.rootHeaderSize / sizeof(unsigned int);
    for (int level = 0; level < depth; ++level)
    {
        SelectCachedBlock(level + 2, blockCache[level + 1].data[indices[level]], true);
    }

    *offset %= fileHeader.blockSize;
    return blockCache[depth + 1].data[indices[depth]];
}

__declspec(noinline) const char* CBFHP::SelectCachedBlock(int cacheIndex, unsigned int block, int load)
{
    HandlePoolCacheEntry& entry = blockCache[cacheIndex];
    if (entry.block == block && load != 0)
    {
        return nullptr;
    }

    if ((entry.flags & kCachedBlockDirty) != 0 && entry.block != 0)
    {
        backingStream->WriteAt(entry.data, fileHeader.blockSize * entry.block, fileHeader.blockSize, nullptr);
    }
    entry.block = block;
    entry.flags = 0;
    if (block != 0 && load != 0)
    {
        return backingStream->ReadAt(entry.data, fileHeader.blockSize * block, fileHeader.blockSize, nullptr);
    }
    return nullptr;
}

__declspec(noinline) unsigned int CBFHP::AcquireBlockIndex()
{
    if (fileHeader.freeBlockCount == 0)
    {
        const unsigned int block = fileHeader.fileHeaderBlockCount;
        if (block >= fileHeader.blockLimit)
        {
            return 0;
        }
        headerDirty = true;
        fileHeader.fileHeaderBlockCount = block + 1;
        return block;
    }

    const unsigned int slot = (fileHeader.freeBlockCount - 1) % (fileHeader.blockSize / sizeof(unsigned int));
    SelectCachedBlock(kFreeBlockCache, fileHeader.freeBlockHead, true);
    unsigned int block;
    if (slot != 0)
    {
        block = blockCache[kFreeBlockCache].data[slot];
    }
    else
    {
        const unsigned int nextHead = blockCache[kFreeBlockCache].data[0];
        block = fileHeader.freeBlockHead;
        fileHeader.freeBlockHead = nextHead;
        blockCache[kFreeBlockCache].flags &= ~kCachedBlockDirty;
    }
    --fileHeader.freeBlockCount;
    headerDirty = true;
    return block;
}

__declspec(noinline) void CBFHP::ReleaseBlockIndex(unsigned int index)
{
    if (index >= fileHeader.fileHeaderBlockCount)
    {
        return;
    }

    const unsigned int lastBlock = fileHeader.fileHeaderBlockCount - 1;
    if (index == lastBlock)
    {
        const unsigned int endPosition = fileHeader.blockSize * lastBlock;
        fileHeader.fileHeaderBlockCount = lastBlock;
        headerDirty = true;
        backingStream->Seek(endPosition, kSeekFromBeginning);
        backingStream->TruncateAtPosition();
        return;
    }

    if (fileHeader.freeBlockCount == 0)
    {
        fileHeader.freeBlockHead = index;
        fileHeader.freeBlockCount = 1;
        headerDirty = true;
        return;
    }

    const unsigned int entriesPerBlock = fileHeader.blockSize / sizeof(unsigned int);
    const unsigned int slot = (fileHeader.freeBlockCount - 1) % entriesPerBlock;
    if (slot == entriesPerBlock - 1)
    {
        SelectCachedBlock(kFreeBlockCache, index, false);
        blockCache[kFreeBlockCache].data[0] = fileHeader.freeBlockHead;
        blockCache[kFreeBlockCache].flags |= kCachedBlockDirty;
        fileHeader.freeBlockHead = index;
    }
    else
    {
        SelectCachedBlock(kFreeBlockCache, fileHeader.freeBlockHead, true);
        blockCache[kFreeBlockCache].flags |= kCachedBlockDirty;
        blockCache[kFreeBlockCache].data[slot + 1] = index;
    }
    ++fileHeader.freeBlockCount;
    headerDirty = true;
}

const char* CHandlePool::CompactStep()
{
    return g_missingScriptValueSerializerError;
}
