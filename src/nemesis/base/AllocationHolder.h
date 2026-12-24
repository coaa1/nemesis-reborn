#pragma once
#include "stl/map.h"
#include "stl/string.h"



#pragma pack(push, 2)
// Single allocator-owned pointer with an explicit release operation.
class AllocationHolder
{
public:
    void Release();
    void DeleteStoredAllocation();
    void DeleteAllocationIfSet();

    void* allocation;
};

// Two buffer pointer triplets whose allocations are released using capacity endpoints.
class PairedBufferOwner
{
public:
    PairedBufferOwner* ReleaseBuffersAndMaybeDelete(unsigned char flags);

    char* firstBuffer;
    char* firstBufferEnd;
    char* firstCapacityEnd;
    char* secondBuffer;
    char* secondBufferEnd;
    char* secondCapacityEnd;
};
#pragma pack(pop)

unsigned int AlignSizeToEight(unsigned int size);
unsigned char FreeTreePointerValues(stl::map<stl::string, void*>::iterator first, stl::map<stl::string, void*>::iterator last, unsigned char result);
