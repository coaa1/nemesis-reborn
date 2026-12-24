#include "base/AllocationHolder.h"

#include "base/Memory.h"
#include "base/PtrPool.h"

#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int AllocationAlignment = 8;
const unsigned char DeleteOwner = 1;
}

void AllocationHolder::Release()
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
}

PairedBufferOwner* PairedBufferOwner::ReleaseBuffersAndMaybeDelete(unsigned char flags)
{
    if (secondBuffer)
    {
        stl::allocator<char>().deallocate(secondBuffer, secondCapacityEnd - secondBuffer);
    }
    if (firstBuffer)
    {
        stl::allocator<char>().deallocate(firstBuffer, firstCapacityEnd - firstBuffer);
    }
    if (flags & DeleteOwner)
    {
        delete this;
    }
    return this;
}

void AllocationHolder::DeleteStoredAllocation()
{
    ::operator delete(allocation);
}

unsigned int AlignSizeToEight(unsigned int size)
{
    return (size + AllocationAlignment - 1) & ~(AllocationAlignment - 1);
}

void AllocationHolder::DeleteAllocationIfSet()
{
    if (allocation)
    {
        ::operator delete(allocation);
    }
}

unsigned char FreeTreePointerValues(stl::map<stl::string, void*>::iterator first,
    stl::map<stl::string, void*>::iterator last, unsigned char result)
{
    for (; first != last; ++first)
    {
        if (first->second)
        {
            ::operator delete(first->second);
        }
    }
    return result;
}
