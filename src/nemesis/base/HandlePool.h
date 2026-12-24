#pragma once
#include "base/Object.h"
#include "base/PtrPool.h"
#include "resource/File.h"
#include "resource/HandleObject.h"

class CFile;
class CHandlePool;
class CPtrPool;
struct HandlePoolCacheEntry;
struct HandlePoolFileHeader;
struct LockedHandleBlock;
class MemoryEntryAllocator;

#pragma pack(push, 2)
class CHandlePool : virtual public CObject
{
public:
    virtual ~CHandlePool()
    {
    }
    virtual unsigned int Allocate(unsigned int size) = 0;
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size) = 0;
    virtual void Free(unsigned int handle) = 0;
    virtual void* Lock(unsigned int handle) = 0;
    virtual void Unlock(unsigned int handle, int flags) = 0;
    virtual void* ResolveHandle(unsigned int handle);
    virtual unsigned int FindHandle(const void* buffer);
    virtual unsigned int GetSize(unsigned int handle);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    virtual const char* GetAllocationCount();
    virtual const char* CompactStep();
    virtual const char* Flush();
    virtual void SetHeaderAllocation(unsigned int allocation);
    virtual unsigned int GetHeaderAllocation();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CHandlePool() : lastError(nullptr), handleTransformContext(nullptr), defaultAllocationSize(0), reservedValue(0), handleTransform(nullptr)
    {
    }
    CHandlePool(int allocationSize)
        : lastError(nullptr), handleTransformContext(nullptr), defaultAllocationSize(allocationSize),
          reservedValue(0), handleTransform(nullptr)
    {
    }

    const char* lastError;
    void* handleTransformContext;
    int defaultAllocationSize;
    const char* (__cdecl *reservedValue)(unsigned int, unsigned int, void*);
    unsigned int (__cdecl *handleTransform)(unsigned int, void*);
};

// A cached handle block with its lock count, pending flags, list link and trailing data.
struct LockedHandleBlock
{

    unsigned int handle;
    unsigned int referenceCount;
    unsigned int flags;
    LockedHandleBlock* next;
    unsigned char data[4];
};

class LockableHandlePool : public CHandlePool
{
public:
    virtual ~LockableHandlePool();
    virtual void* Lock(unsigned int handle);
    virtual void Unlock(unsigned int handle, int flags);
    virtual void* ResolveHandle(unsigned int handle);
    virtual unsigned int FindHandle(const void* buffer);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    LockableHandlePool(CPtrPool* allocator, int ownsAllocator);

    int ownsBlockAllocator;
    CPtrPool* blockAllocator;
    LockedHandleBlock* lockedBlocks;
};

// The serialized header of a block backed handle pool.
struct HandlePoolFileHeader
{

    unsigned int signature;
    unsigned int blockSize;
    unsigned int fileHeaderBlockCount;
    unsigned int blockLimit;
    unsigned int freeBlockCount;
    unsigned int freeBlockHead;
    unsigned int rootHeaderSize;
    unsigned int headerAllocation;
};

// A cached block with its buffer, flags and block index.
struct HandlePoolCacheEntry
{

    unsigned int* data;
    unsigned short flags;
    unsigned int block;
};

class CBFHP : public LockableHandlePool, virtual public CObject
{
public:
    virtual ~CBFHP();
    virtual unsigned int Allocate(unsigned int size);
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size);
    virtual void Free(unsigned int handle);
    virtual unsigned int GetSize(unsigned int handle);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    virtual const char* Flush();
    virtual void SetHeaderAllocation(unsigned int allocation);
    virtual unsigned int GetHeaderAllocation();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CBFHP(CPtrPool* allocator, int ownsAllocator);
    const char* CreateFromFileReference(const char* filename, unsigned int blockSize, unsigned int blockLimit);
    const char* Create(CFile* stream, unsigned int blockSize, unsigned int blockLimit);
    const char* OpenFile(const char* filename);
    const char* Open(CFile* stream);
    unsigned int ResolveDataBlock(unsigned int handle, unsigned int* offset, unsigned int* indices);
    const char* SelectCachedBlock(int cacheIndex, unsigned int block, int load);
    unsigned int AcquireBlockIndex();
    void ReleaseBlockIndex(unsigned int index);

    HandlePoolCacheEntry* blockCache;
    unsigned char* blockCacheBuffer;
    HandlePoolFileHeader fileHeader;
    int headerDirty;
    CFile* backingStream;
    unsigned int pointersPerRootBlock;
    unsigned int pointersPerBlock;
};

class MemoryEntryAllocator : public CHandlePool
{
public:
    virtual unsigned int Allocate(unsigned int size);
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size);
    virtual void Free(unsigned int handle);
    virtual void* Lock(unsigned int handle);
    virtual void Unlock(unsigned int handle, int flags);
    virtual void* ResolveHandle(unsigned int handle);
    virtual unsigned int FindHandle(const void* buffer);
    virtual unsigned int GetSize(unsigned int handle);
    MemoryEntryAllocator() : CHandlePool()
    {
    }
};

class SizedBlockAllocator : public CPtrPool
{
public:
    virtual ~SizedBlockAllocator();
    virtual void* Allocate(unsigned int size);
    virtual void* Reallocate(void* allocation, unsigned int size);
    virtual void* Free(void* allocation);
    virtual unsigned int GetAllocationSize(const void* allocation);
    SizedBlockAllocator() : CPtrPool() { lastError = 0; }
};

class MemoryHandlePool : public CHandlePool
{
public:
    virtual ~MemoryHandlePool();
    virtual unsigned int Allocate(unsigned int size);
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size);
    virtual void Free(unsigned int handle);
    virtual void* Lock(unsigned int handle);
    virtual void Unlock(unsigned int handle, int flags);
    virtual unsigned int GetSize(unsigned int handle);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    virtual unsigned int ForwardUnsignedByteResult(unsigned int argument);
    MemoryHandlePool();
};

// A cached block buffer with dirty flags and its physical block index.
struct HandlePoolCachedBlock
{

    unsigned int* data;
    unsigned short flags;
    unsigned int block;
};

// The byte size and pointer tree depth stored at the start of a root block.
struct HandlePoolRootHeader
{

    unsigned int size;
    short depth;
};
#pragma pack(pop)

int InsertMemoryHandleEntry(unsigned int* entriesHandle, unsigned int* entryCount, const void* entry);
int RemoveMemoryHandleEntry(unsigned int* entriesHandle, unsigned int* entryCount, unsigned int index);
unsigned int AllocateMemoryHandle(unsigned int size);
int ReallocateMemoryHandle(unsigned int handle, unsigned int size);
void FreeMemoryHandle(unsigned int handle);
void* LockMemory(unsigned int handle);
void UnlockMemory(unsigned int handle);
unsigned int ReleaseSharedScratchBuffer(unsigned int argument);
void* GetLockedMemory(unsigned int handle);
void InitializeGlobalHandlePool();
void DestroyGlobalHandlePool();
CHandlePool* GetMemoryHandlePool();

extern const int kHandlePoolVirtualBaseOffset;
extern const char* g_errorHandleLockFailed;
extern const char* g_blockLockFailureError;
extern const char* g_handlePoolClassName;
extern int g_freeMemoryHandleEntryHead;
extern const char* g_fixedPoolSizeError;
extern const char* g_cbfhpClassName;
extern MemoryEntryAllocator g_memoryEntryAllocator;
extern const int* g_memoryEntryAllocatorVirtualBases;
extern const void* g_memoryEntryAllocatorBaseVtable;
extern MemoryEntryAllocator g_initializedHandlePool;
extern const int* g_initializedHandlePoolVirtualBases;
extern unsigned int g_memoryHandleEntriesHandle;
extern unsigned int g_memoryHandleEntryCount;
extern CHandlePool* g_memoryHandlePool;
