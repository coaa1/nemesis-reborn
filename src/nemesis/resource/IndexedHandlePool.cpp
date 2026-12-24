#include "resource/IndexedHandlePool.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "engine/ScriptRegistry.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int MappingCapacityIncrement = 256;
const int BackingUnlockFlags = 1;

bool HasMappedAllocation(const IndexedHandlePool& pool, unsigned int index)
{
    return index != 0 && index <= pool.lastIndex && pool.handles[index] != 0;
}

const unsigned int MinimumIndexCapacity = 256;
}

const char* ReplaceMappedHandle(unsigned int oldHandle, unsigned int newHandle, void* pool)
{
    IndexedHandlePool* indexedPool = static_cast<IndexedHandlePool*>(pool);
    if (!indexedPool || !indexedPool->handles)
        return g_variantSelectionError;

    for (unsigned int index = 0; index <= indexedPool->lastIndex; ++index)
    {
        if (indexedPool->handles[index] == oldHandle)
        {
            indexedPool->handles[index] = newHandle;
            indexedPool->mappingModified = true;
            return nullptr;
        }
    }
    return g_variantSelectionError;
}

unsigned int ResolveMappedHandle(unsigned int handle, void* pool)
{
    IndexedHandlePool* indexedPool = static_cast<IndexedHandlePool*>(pool);
    if (indexedPool->handleTransform)
        handle = indexedPool->handleTransform(handle, indexedPool->handleTransformContext);

    if (indexedPool && indexedPool->handles && handle <= indexedPool->lastIndex)
        return indexedPool->handles[handle];

    return 0;
}

IndexedHandlePool::IndexedHandlePool(CHandlePool* backingStorage)
    : CHandlePool(0)
{
    storage = backingStorage;
    mappingModified = 0;
    savedHeaderAllocation = 0;

    const unsigned int mappingAllocation = storage->GetHeaderAllocation();
    lastIndex = 0;
    if (mappingAllocation != 0)
    {
        unsigned int mappingSize = storage->GetSize(mappingAllocation);
        if (mappingSize < sizeof(unsigned int))
        {
            mappingSize = sizeof(unsigned int);
        }
        else
        {
            mappingSize = storage->GetSize(mappingAllocation);
        }
        lastIndex = mappingSize / sizeof(unsigned int) - 1;
    }

    indexCapacity = stl::max(lastIndex, MinimumIndexCapacity);
    handles = static_cast<unsigned int*>(
        GetMemoryPool()->Allocate(indexCapacity * sizeof(unsigned int) + sizeof(unsigned int)));
    if (handles == nullptr)
    {
        lastError = g_outOfMemoryError;
    }

    if (mappingAllocation != 0 && handles != nullptr)
    {
        storage->Read(mappingAllocation, handles, 0, lastIndex * sizeof(unsigned int) + sizeof(unsigned int));
        savedHeaderAllocation = handles[0];
        handles[0] = mappingAllocation;
    }
    else
    {
        handles[0] = 0;
    }

    storage->reservedValue = nullptr;
    storage->handleTransform = ResolveMappedHandle;
    storage->handleTransformContext = this;
}

IndexedHandlePool::~IndexedHandlePool()
{
    Flush();
    if (handles)
    {
        GetMemoryPool()->Free(handles);
        handles = nullptr;
    }
    if (storage)
    {
        delete storage;
        storage = nullptr;
    }
}

unsigned int IndexedHandlePool::Allocate(unsigned int size)
{
    unsigned int index = 1;
    while (handles[index] != 0)
    {
        if (index > lastIndex)
            break;
        ++index;
    }
    if (index > lastIndex)
    {
        if (lastIndex >= indexCapacity)
        {
            if (!GetMemoryPool()->Reallocate(
                    handles, (indexCapacity + MappingCapacityIncrement + 1) * sizeof(unsigned int)))
            {
                lastError = g_errorHandleReallocationFailed;
                return 0;
            }
            indexCapacity += MappingCapacityIncrement;
        }
        index = ++lastIndex;
    }

    handles[index] = storage->Allocate(size);
    lastError = storage->lastError;
    mappingModified = true;
    return handles[index] != 0 ? index : 0;
}

unsigned int IndexedHandlePool::Reallocate(unsigned int handle, unsigned int size)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return 0;
    }

    unsigned int updatedHandle = storage->Reallocate(handles[handle], size);
    lastError = storage->lastError;
    if (!updatedHandle)
        return 0;

    handles[handle] = updatedHandle;
    mappingModified = true;
    return handle;
}

void IndexedHandlePool::Free(unsigned int handle)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return;
    }

    storage->Free(handles[handle]);
    lastError = storage->lastError;
    handles[handle] = 0;
    mappingModified = true;
}

void* IndexedHandlePool::Lock(unsigned int handle)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return nullptr;
    }

    void* buffer = storage->Lock(handles[handle]);
    lastError = storage->lastError;
    return buffer;
}

void IndexedHandlePool::Unlock(unsigned int handle, int flags)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return;
    }

    storage->Unlock(handles[handle], BackingUnlockFlags);
    lastError = storage->lastError;
}

void* IndexedHandlePool::ResolveHandle(unsigned int handle)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return nullptr;
    }

    void* buffer = storage->ResolveHandle(handles[handle]);
    lastError = storage->lastError;
    return buffer;
}

unsigned int IndexedHandlePool::FindHandle(const void* buffer)
{
    unsigned int backingHandle = storage->FindHandle(buffer);
    if (!backingHandle)
        return 0;

    for (unsigned int index = 1; index <= lastIndex; ++index)
    {
        if (handles[index] == backingHandle)
            return index;
    }
    return 0;
}

unsigned int IndexedHandlePool::GetSize(unsigned int handle)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return 0;
    }

    unsigned int size = storage->GetSize(handles[handle]);
    lastError = storage->lastError;
    return size;
}

const char* IndexedHandlePool::Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_invalidCompressionArgumentError;
        return lastError;
    }

    lastError = storage->Read(handles[handle], destination, offset, size);
    return lastError;
}

const char* IndexedHandlePool::Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size)
{
    if (!HasMappedAllocation(*this, handle))
    {
        lastError = g_variantSelectionError;
        return lastError;
    }

    lastError = storage->Write(handles[handle], source, offset, size);
    return lastError;
}

const char* IndexedHandlePool::CompactStep()
{
    storage->reservedValue = ReplaceMappedHandle;
    lastError = storage->CompactStep();
    storage->reservedValue = nullptr;
    return lastError;
}

const char* IndexedHandlePool::Flush()
{
    if (mappingModified)
    {
        unsigned int mappingHandle;
        if (handles[0] == 0)
        {
            mappingHandle = storage->Allocate(lastIndex * sizeof(unsigned int) + sizeof(unsigned int));
        }
        else
        {
            mappingHandle = storage->Reallocate(
                handles[0], lastIndex * sizeof(unsigned int) + sizeof(unsigned int));
        }

        if (mappingHandle != 0)
        {
            handles[0] = savedHeaderAllocation;
            storage->Write(mappingHandle, handles, 0, lastIndex * sizeof(unsigned int) + sizeof(unsigned int));
            handles[0] = mappingHandle;
            storage->SetHeaderAllocation(mappingHandle);
            mappingModified = false;
        }
    }

    lastError = storage->Flush();
    return lastError;
}

void IndexedHandlePool::SetHeaderAllocation(unsigned int allocation)
{
    mappingModified = true;
    savedHeaderAllocation = allocation;
}
