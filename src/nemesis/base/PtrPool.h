#pragma once
#include "base/Object.h"
#include "platform/CRuntime.h"

class CRL;
class CRLCache;
class LockedPtrPool;
struct PoolFreeNode;

#pragma pack(push, 2)
class CPtrPool : virtual public CObject
{
public:
    virtual ~CPtrPool();
    virtual void* Allocate(unsigned int size) = 0;
    virtual void* Reallocate(void* allocation, unsigned int size) = 0;
    virtual void* Free(void* allocation) = 0;
    virtual unsigned int GetAllocationSize(const void* allocation);
    virtual unsigned int GetAllocationCount();
    virtual const char* ReportUnsupportedOperation(int (__cdecl *moveElement)(void*, void*, unsigned int), unsigned int context);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CPtrPool() : lastError(0) {}

    const char* lastError;
};

class CRL : virtual public CObject
{
public:
    virtual ~CRL();
    virtual const char* AcquireResource(unsigned int resourceType, const char* name, void* output, unsigned int size);
    virtual const char* SaveResource(int resourceType, char* name, void* resource, unsigned int context);
    virtual const char* ReleaseResource(unsigned int resourceType, void* resourceSlot);
    virtual unsigned int QueryProviderStatus();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CRL(CRL* resourceProvider);

    CRL* resourceProvider;
};

// A free pool element containing the next free element.
struct PoolFreeNode
{

    PoolFreeNode* next;
};

class FSPtrPool : public CPtrPool
{
public:
    virtual ~FSPtrPool();
    virtual void* Allocate(unsigned int size);
    virtual void* Reallocate(void* allocation, unsigned int size);
    virtual void* Free(void* allocation);
    virtual unsigned int GetAllocationSize(const void* allocation);
    virtual const char* ReportUnsupportedOperation(int (__cdecl *moveElement)(void*, void*, unsigned int), unsigned int context);
    virtual void SetBlockGeometry(unsigned int elementSize, unsigned int elementsPerBlock);
    virtual const char* Compact(int (__cdecl *moveElement)(void*, void*, unsigned int), unsigned int context);
    FSPtrPool();
    void AllocateBlock();

    void** blocks;
    unsigned int blockCount;
    unsigned int blockCapacity;
    unsigned int elementSize;
    unsigned int elementsPerBlock;
    PoolFreeNode* freeList;
    unsigned int compactionBlockIndex;
    unsigned int compactionProgress;
    unsigned int allocatedBytes;
    unsigned int peakAllocatedBytes;
};

// Provisional pointer-pool derivative retaining a constructor argument and virtual-base state; minimum observed size.
class TaggedPointerPool : public CRL
{
public:
    virtual ~TaggedPointerPool();
    virtual const char* AcquireResource(unsigned int resourceType, const char* name, void* output, unsigned int size);
    virtual const char* SaveResource(int resourceType, char* name, void* resource, unsigned int context);
    virtual const char* ReleaseResource(unsigned int resourceType, void* resourceSlot);
    TaggedPointerPool(CRLCache* owner);

    CRL* nextProvider;
};

class LockedPtrPool : public CPtrPool
{
public:
    virtual void* Allocate(unsigned int size);
    virtual void* Reallocate(void* allocation, unsigned int size);
    virtual void* Free(void* allocation);
    virtual unsigned int GetAllocationSize(const void* allocation);
    LockedPtrPool()
    {
    }
};
#pragma pack(pop)

void InitializeGlobalPointerPool();
void DestroyGlobalPointerPool();

extern const int kPointerPoolVirtualBaseOffset;
extern const char* g_pointerPoolClassToken;
extern const char* g_poolCompactionComplete;
extern const char* g_resourceLoaderClassToken;
extern LockedPtrPool g_initializedPointerPool;
extern const int* g_initializedPointerPoolVirtualBases;
