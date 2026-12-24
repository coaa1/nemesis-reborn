#pragma once
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/GridStorage.h"

class CVXPersistStream;
class GridLayout128x2;
struct PackedGridStorage;

#pragma pack(push, 2)
class PackedGrid1x2 : public CVXPersistent
{
public:
    virtual ~PackedGrid1x2();
    virtual void Persist(CVXPersistStream* stream);
    PackedGrid1x2() : data(0), allocation(0), width(0), height(0), rowWordStride(0), maxCellX(~0u), maxCellY(~0u) {}
    explicit PackedGrid1x2(const PackedGridStorage& storage)
        : data(storage.data), allocation(storage.allocation), width(storage.width), height(storage.height),
          rowWordStride(storage.rowWordStride), maxCellX(storage.maxCellX), maxCellY(storage.maxCellY)
    {
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowWordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

// Word stride and maximum cell indices for 128-unit two-bit grids.
class GridLayout128x2
{
public:
    void Initialize(unsigned int width, unsigned int height);

    unsigned int wordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

class PackedGrid128x2 : public CVXPersistent
{
public:
    virtual ~PackedGrid128x2();
    virtual void Persist(CVXPersistStream* stream);
    PackedGrid128x2(unsigned int gridWidth, unsigned int gridHeight)
        : width(gridWidth), height(gridHeight)
    {
        layout.Initialize(width, height ? height : width);
        if (!height)
        {
            height = width;
        }
        const unsigned int alignment = 32;
        const unsigned int byteCount = ((((height << 1) >> 7) * width) >> 10) + alignment;
        allocation = GetMemoryPool()->Allocate(byteCount);
        data = reinterpret_cast<unsigned int*>(
            (reinterpret_cast<unsigned int>(allocation) + alignment) & ~(alignment - 1));
        FillMemory(allocation, 0, byteCount);
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    GridLayout128x2 layout;
};

// Word stride and maximum cell indices for unit-spaced two-bit grids.
class GridLayout1x2
{
public:
    void InitializeDimensions(unsigned int width, unsigned int height);

    unsigned int wordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};
#pragma pack(pop)
