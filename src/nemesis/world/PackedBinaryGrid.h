#pragma once
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;

#pragma pack(push, 2)
class PackedGrid128x1 : public CVXPersistent
{
public:
    virtual ~PackedGrid128x1()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = 0;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    PackedGrid128x1() {}

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int wordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

// Word stride and inclusive cell bounds for a 128-unit binary grid.
class GridLayout128x1
{
public:
    void Initialize(unsigned int width, unsigned int height);

    unsigned int wordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};
#pragma pack(pop)

void InitializePackedGridEmptyIteratorAndRegisterCleanup();
