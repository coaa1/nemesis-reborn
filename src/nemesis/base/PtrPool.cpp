#include "base/PtrPool.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/UrlParts.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/RLCache.h"
#include "graphics/TextImage.h"
#include "media/AudioStream.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IndexedResourceReader.h"
#include "resource/IniConfiguration.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"

namespace
{
enum ResourceType
{
    IniResource = 7,
    BitmapResource = 9,
    FontResource = 10,
    VariantResource = 13,
    BitmapListResource = 25
};

const unsigned int CompactionFinished = ~0u;

void ReleasePoolBlock(FSPtrPool& pool, unsigned int index)
{
    --pool.blockCount;
    GetMemoryPool()->Free(pool.blocks[index]);
    pool.blocks[index] = pool.blocks[pool.blockCount];
}

const unsigned int DefaultElementSize = ~0u;
const unsigned int BlockCapacityGrowth = 16;
const unsigned int kMinimumElementSize = 4;
const unsigned int kMinimumElementsPerBlock = 16;
const unsigned int kCompactionNotStarted = ~0u;

unsigned char* ElementBytes(PoolFreeNode* element)
{
    return static_cast<unsigned char*>(static_cast<void*>(element));
}

bool IsInBlock(PoolFreeNode* element, unsigned char* block, unsigned int blockBytes)
{
    unsigned char* bytes = ElementBytes(element);
    return bytes >= block && bytes < block + blockBytes;
}

bool IsInBlock(const void* element, const void* block, const void* blockEnd)
{
    return element >= block && element < blockEnd;
}

typedef int (__cdecl *MoveElementCallback)(void* source, void* destination, unsigned int context);
}

TaggedPointerPool::TaggedPointerPool(CRLCache* owner)
    : CRL(nullptr), nextProvider(owner)
{
}

const char* TaggedPointerPool::AcquireResource(
    unsigned int resourceType, const char* name, void* output, unsigned int size)
{
    const char* error = nullptr;
    if (!name)
        return g_invalidCompressionArgumentError;

    void** resource = static_cast<void**>(output);
    switch (resourceType)
    {
    case IniResource:
    {
        if (!resource)
            return g_invalidCompressionArgumentError;
        IniFile* configuration = new IniFile(100, 1000, g_memoryPointerPool, 0);
        *resource = configuration;
        configuration->LoadFromFile(name);
        return error;
    }
    case BitmapResource:
        if (!resource)
            return g_invalidCompressionArgumentError;
        *resource = nullptr;
        *resource = LoadBitmapFromFile(name, &error, 0);
        return error;

    case FontResource:
    {
        if (!resource)
            return g_invalidCompressionArgumentError;
        CFile* file = g_openFile(name, 1, &error);
        if (!file)
            return g_invalidCompressionArgumentError;
        unsigned char signature[4];
        file->Read(signature, sizeof(signature), nullptr);
        file->Seek(0, 0);
        CFont* font;
        if (CompareMemory(signature, reinterpret_cast<const unsigned char*>(g_sFontFileSignature), 4) == 0)
            font = new CSFont;
        else
            font = new CBMPFont;
        *resource = font;
        if (font)
        {
            error = font->Load(file);
            if (error && *resource)
                delete static_cast<CFont*>(*resource);
        }
        delete file;
        return error;
    }
    case VariantResource:
        if (!resource)
            return g_invalidCompressionArgumentError;
        *resource = OpenIndexedResourceWithDefaultDecoder(name);
        return *resource ? error : g_variantSelectionError;

    case BitmapListResource:
    {
        char firstName[256];
        unsigned int length = 0;
        while (name[length] != ',' && name[length] != ';' && name[length] != '\0')
        {
            firstName[length] = name[length];
            ++length;
        }
        firstName[length] = '\0';
        if (!resource)
            return g_invalidCompressionArgumentError;
        *resource = LoadBitmapFromFile(firstName, &error, 0);
        return error;
    }
    default:
        return nextProvider ? nextProvider->AcquireResource(resourceType, name, output, size) : nullptr;
    }
}

const char* TaggedPointerPool::SaveResource(
    int operation, char* resourceUrl, void* resource, unsigned int context)
{
    if (!resourceUrl || !resource)
        return g_invalidCompressionArgumentError;

    UrlParts parsed = ParseUrl(resourceUrl);
    char* filenameEnd = const_cast<char*>(parsed.filename + parsed.filenameLength);
    char savedCharacter = *filenameEnd;
    *filenameEnd = '\0';

    const char* filename;
    if (!parsed.schemeLength ||
        CompareMemory(reinterpret_cast<const unsigned char*>(parsed.scheme),
            reinterpret_cast<const unsigned char*>("file:"), 5) == 0)
        filename = parsed.directory ? parsed.directory : parsed.filename;
    else
        filename = parsed.scheme;

    const char* error = static_cast<const char*>(resource);
    switch (operation)
    {
    case IniResource:
        static_cast<IniConfiguration*>(resource)->SaveToFile(filename);
        break;
    case BitmapResource:
        error = SaveBitmapToFile(filename, static_cast<CBitmap*>(resource), -1);
        break;
    case FontResource:
    {
        CFile* file = g_openFile(filename, 15, &error);
        static_cast<CFont*>(resource)->Save(file);
        delete file;
        break;
    }
    default:
        if (nextProvider)
            nextProvider->SaveResource(operation, resourceUrl, resource, context);
        break;
    }

    *filenameEnd = savedCharacter;
    return error;
}

const char* TaggedPointerPool::ReleaseResource(unsigned int type, void* resourceSlot)
{
    void** objectSlot = static_cast<void**>(resourceSlot);
    switch (type)
    {
    case IniResource:
        if (objectSlot && *objectSlot)
        {
            delete static_cast<IniFile*>(*objectSlot);
            *objectSlot = nullptr;
        }
        break;
    case BitmapResource:
        if (objectSlot && *objectSlot)
        {
            delete static_cast<CBitmap*>(*objectSlot);
            *objectSlot = nullptr;
        }
        break;
    case FontResource:
        if (objectSlot && *objectSlot)
        {
            delete static_cast<CFont*>(*objectSlot);
            *objectSlot = nullptr;
        }
        break;
    case VariantResource:
        if (objectSlot && *objectSlot)
        {
            delete static_cast<IndexedResourceReader*>(*objectSlot);
            *objectSlot = nullptr;
        }
        break;
    default:
        return g_invalidCompressionArgumentError;
    }
    return nullptr;
}

const char* CPtrPool::GetClassName()
{
    return g_pointerPoolClassToken;
}

void* CPtrPool::CastTo(const char* className)
{
    if (className == g_pointerPoolClassToken)
        return this;
    return CObject::CastTo(className);
}

CPtrPool::~CPtrPool()
{
}

void InitializeGlobalPointerPool()
{
    new (&g_initializedPointerPool) LockedPtrPool();
    atexit(DestroyGlobalPointerPool);
}

void DestroyGlobalPointerPool()
{
    g_initializedPointerPool.~LockedPtrPool();
}

void* __stdcall AllocateMemory(unsigned int size)
{
    g_audioDecoderLock.Enter();
    void* allocation = malloc(size);
    g_audioDecoderLock.Leave();
    return allocation;
}

void* LockedPtrPool::Reallocate(void* allocation, unsigned int size)
{
    g_audioDecoderLock.Enter();
    if (allocation)
    {
        GetAllocationSize(allocation);
    }
    void* moved = realloc(allocation, size);
    g_audioDecoderLock.Leave();
    return moved;
}

void* LockedPtrPool::Free(void* allocation)
{
    g_audioDecoderLock.Enter();
    if (allocation)
    {
        GetAllocationSize(allocation);
    }
    free(allocation);
    g_audioDecoderLock.Leave();
    return allocation;
}

unsigned int __stdcall GetAllocationSizeLocked(const void* memory)
{
    g_audioDecoderLock.Enter();
    unsigned int size = _msize(const_cast<void*>(memory));
    g_audioDecoderLock.Leave();
    return size;
}

FSPtrPool::FSPtrPool()
    : CPtrPool(), blocks(nullptr), blockCount(0), blockCapacity(0), elementSize(0), elementsPerBlock(0),
      freeList(nullptr), compactionBlockIndex(0), compactionProgress(kCompactionNotStarted),
      allocatedBytes(0), peakAllocatedBytes(0)
{
    lastError = nullptr;
}

FSPtrPool::~FSPtrPool()
{
    while (blockCount-- != 0)
    {
        if (blocks[blockCount] != nullptr)
        {
            GetMemoryPool()->Free(blocks[blockCount]);
            blocks[blockCount] = nullptr;
        }
    }

    if (blocks != nullptr)
    {
        GetMemoryPool()->Free(blocks);
        blocks = nullptr;
    }

    FormatSharedString("\nFSPtrPool %08x, block size %d, max blocks %d, max mem %d\n",
                       this, elementSize, peakAllocatedBytes / elementSize, peakAllocatedBytes);
}

void FSPtrPool::SetBlockGeometry(unsigned int requestedElementSize, unsigned int requestedElementsPerBlock)
{
    elementSize = stl::max(requestedElementSize, kMinimumElementSize);
    elementsPerBlock = stl::max(requestedElementsPerBlock, kMinimumElementsPerBlock);
}

void FSPtrPool::AllocateBlock()
{
    if (blockCount >= blockCapacity)
    {
        blockCapacity += BlockCapacityGrowth;
        CPtrPool* allocator = GetMemoryPool();
        void* expanded = blocks
            ? allocator->Reallocate(blocks, blockCapacity * sizeof(void*))
            : allocator->Allocate(blockCapacity * sizeof(void*));
        if (!expanded)
        {
            lastError = g_outOfMemoryError;
            blockCapacity -= BlockCapacityGrowth;
            return;
        }
        blocks = static_cast<void**>(expanded);
    }

    unsigned char* storage = static_cast<unsigned char*>(
        GetMemoryPool()->Allocate(elementSize * elementsPerBlock));
    if (!storage)
    {
        lastError = g_outOfMemoryError;
        return;
    }
    blocks[blockCount] = storage;
    PoolFreeNode* node = reinterpret_cast<PoolFreeNode*>(storage);
    for (unsigned int remaining = elementsPerBlock; --remaining != 0;)
    {
        storage += elementSize;
        PoolFreeNode* next = reinterpret_cast<PoolFreeNode*>(storage);
        node->next = next;
        node = next;
    }
    node->next = freeList;
    freeList = static_cast<PoolFreeNode*>(blocks[blockCount]);
    ++blockCount;
}

void* FSPtrPool::Allocate(unsigned int size)
{
    if (!freeList)
    {
        AllocateBlock();
        if (!freeList)
            return nullptr;
    }
    PoolFreeNode* allocation = freeList;
    freeList = allocation->next;
    allocatedBytes += elementSize;
    if (allocatedBytes > peakAllocatedBytes)
        peakAllocatedBytes = allocatedBytes;
    return allocation;
}

void* FSPtrPool::Reallocate(void* allocation, unsigned int size)
{
    if (size == DefaultElementSize)
        size = elementSize;
    if (size > elementSize)
    {
        lastError = g_fixedPoolSizeError;
        return nullptr;
    }
    return allocation;
}

void* FSPtrPool::Free(void* allocation)
{
    PoolFreeNode* node = static_cast<PoolFreeNode*>(allocation);
    node->next = freeList;
    freeList = node;
    compactionProgress = 0;
    allocatedBytes -= elementSize;
    return allocation;
}

unsigned int FSPtrPool::GetAllocationSize(const void* allocation)
{
    return elementSize;
}

const char* FSPtrPool::ReportUnsupportedOperation(
    int (__cdecl *moveElement)(void*, void*, unsigned int), unsigned int context)
{
    if (compactionProgress >= blockCount)
    {
        compactionProgress = CompactionFinished;
        return g_poolCompactionComplete;
    }
    ++compactionProgress;
    if (blockCount <= 1 || !freeList)
        return 0;

    // Split the free list into the elements inside the block and those outside; both lists start with a sentinel.
    char* block = static_cast<char*>(blocks[compactionBlockIndex]);
    const char* blockEnd = block + elementsPerBlock * elementSize;
    PoolFreeNode outside;
    PoolFreeNode* outsideTail = &outside;
    PoolFreeNode inside;
    inside.next = freeList;
    PoolFreeNode* insideTail = &inside;
    PoolFreeNode* node = freeList;
    unsigned int insideCount = 0;
    unsigned int outsideCount = 0;
    while (node)
    {
        while (IsInBlock(node, block, blockEnd))
        {
            insideTail = node;
            node = node->next;
            ++insideCount;
        }
        outsideTail->next = node;
        while (node && !IsInBlock(node, block, blockEnd))
        {
            outsideTail = node;
            node = node->next;
            ++outsideCount;
        }
        insideTail->next = node;
    }
    // Elements of the block go last, so that cutting the list at outsideTail drops them with the block.
    outsideTail->next = inside.next;

    const unsigned int usedCount = elementsPerBlock - insideCount;
    if (usedCount == 0)
    {
        ReleasePoolBlock(*this, compactionBlockIndex);
        outsideTail->next = 0;
    }
    else if (moveElement && usedCount <= outsideCount
        && usedCount <= (elementsPerBlock * blockCount - outsideCount) / elementsPerBlock)
    {
        const unsigned int blockBytes = elementsPerBlock * elementSize;
        char* occupied = static_cast<char*>(GetMemoryPool()->Allocate(blockBytes));
        if (occupied)
        {
            unsigned int offset;
            for (offset = 0; offset < blockBytes; offset += elementSize)
                occupied[offset] = true;
            block = static_cast<char*>(blocks[compactionBlockIndex]);
            for (PoolFreeNode* element = insideTail; element; element = element->next)
                occupied[reinterpret_cast<char*>(element) - block] = false;

            for (offset = 0; offset < blockBytes; offset += elementSize)
            {
                if (!occupied[offset])
                    continue;

                // The move overwrites the link stored in the destination.
                PoolFreeNode* nextFree = outside.next->next;
                PoolFreeNode* source = reinterpret_cast<PoolFreeNode*>(block + offset);
                if (moveElement(source, outside.next, context))
                {
                    outside.next->next = nextFree;
                    break;
                }
                insideTail->next = source;
                source->next = 0;
                outside.next = nextFree;
            }
            if (offset >= blockBytes)
            {
                ReleasePoolBlock(*this, compactionBlockIndex);
                outsideTail->next = 0;
            }
            GetMemoryPool()->Free(occupied);
        }
    }
    freeList = outside.next;
    return 0;
}

const char* FSPtrPool::Compact(MoveElementCallback moveElement, unsigned int context)
{
    const char* error;
    do
    {
        error = ReportUnsupportedOperation(moveElement, context);
    } while (!error);
    return error == g_poolCompactionComplete ? nullptr : error;
}

const char* CRL::GetClassName()
{
    return g_resourceLoaderClassToken;
}

void* CRL::CastTo(const char* className)
{
    if (className == g_resourceLoaderClassToken)
        return this;
    return CObject::CastTo(className);
}

CRL::CRL(CRL* provider) : resourceProvider(provider)
{
}

CRL::~CRL()
{
}

const char* CRL::AcquireResource(unsigned int resourceType, const char* name, void* output, unsigned int size)
{
    return g_missingScriptValueSerializerError;
}

const char* CPtrPool::ReportUnsupportedOperation(MoveElementCallback, unsigned int)
{
    return g_missingScriptValueSerializerError;
}

unsigned int CRL::QueryProviderStatus()
{
    return resourceProvider ? resourceProvider->QueryProviderStatus() : 0;
}
