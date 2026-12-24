#pragma once
#include "base/HandlePool.h"
#include "resource/HandleObject.h"

class CHandlePool;

#pragma pack(push, 2)
class IndexedHandlePool : public CHandlePool
{
public:
    virtual ~IndexedHandlePool();
    virtual unsigned int Allocate(unsigned int size);
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size);
    virtual void Free(unsigned int handle);
    virtual void* Lock(unsigned int handle);
    virtual void Unlock(unsigned int handle, int flags);
    virtual void* ResolveHandle(unsigned int handle);
    virtual unsigned int FindHandle(const void* buffer);
    virtual unsigned int GetSize(unsigned int handle);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    virtual const char* CompactStep();
    virtual const char* Flush();
    virtual void SetHeaderAllocation(unsigned int allocation);
    virtual unsigned int GetHeaderAllocation();
    IndexedHandlePool(CHandlePool* storage);

    unsigned int savedHeaderAllocation;
    unsigned int* handles;
    int mappingModified;
    unsigned int lastIndex;
    unsigned int indexCapacity;
    CHandlePool* storage;
};
#pragma pack(pop)

const char* ReplaceMappedHandle(unsigned int oldHandle, unsigned int newHandle, void* pool);
unsigned int ResolveMappedHandle(unsigned int handle, void* pool);

extern const char* g_invalidCompressionArgumentError;
