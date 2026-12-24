#pragma once
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/GridStorage.h"

class CFile;
class CVXPersistStream;
class PackedGridCellReference;

#pragma pack(push, 2)
class PackedGrid32x8 : public CVXPersistent
{
public:
    virtual ~PackedGrid32x8()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    const char* Load(CFile* stream);
    const char* Save(CFile* stream);
    PackedGrid32x8(unsigned int gridWidth, unsigned int gridHeight)
        : data(nullptr), allocation(nullptr), width(gridWidth), height(gridHeight),
          rowStrideWords(gridWidth >> 7), maxColumn((gridWidth >> 5) - 1),
          maxRow(((gridHeight ? gridHeight : gridWidth) >> 5) - 1)
    {
        if (!height)
            height = width;
        const unsigned int alignment = 32;
        const unsigned int byteCount = ((((height << 3) >> 5) * width) >> 8) + alignment;
        allocation = GetMemoryPool()->Allocate(byteCount);
        data = reinterpret_cast<unsigned int*>(
            (reinterpret_cast<unsigned int>(allocation) + alignment) & ~(alignment - 1));
        FillMemory(allocation, 0, byteCount);
    }
    unsigned int GetCell(int column, int row) const
    {
        const unsigned int word = data[row * rowStrideWords + (column >> 2)];
        return (word >> ((column & 3) * 8)) & 0xff;
    }
    void SetCell(int column, int row, unsigned int value)
    {
        unsigned int& word = data[row * rowStrideWords + (column >> 2)];
        const int shift = (column & 3) * 8;
        word = (word & ~(0xffu << shift)) | (value << shift);
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowStrideWords;
    unsigned int maxColumn;
    unsigned int maxRow;
};

class PackedGrid64x8 : public CVXPersistent
{
public:
    virtual ~PackedGrid64x8()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    PackedGridCellReference GetCellLocation(unsigned int x, unsigned int y);
    const char* Load(CFile* stream);
    const char* Save(CFile* stream);
    PackedGrid64x8(unsigned int gridWidth, unsigned int gridHeight)
        : data(nullptr), allocation(nullptr), width(gridWidth), height(gridHeight),
          rowStrideWords(gridWidth >> 8), maxColumn((gridWidth >> 6) - 1),
          maxRow(((gridHeight ? gridHeight : gridWidth) >> 6) - 1)
    {
        if (!height)
            height = width;
        const unsigned int alignment = 32;
        const unsigned int byteCount = ((((height << 3) >> 6) * width) >> 9) + alignment;
        allocation = GetMemoryPool()->Allocate(byteCount);
        data = reinterpret_cast<unsigned int*>(
            (reinterpret_cast<unsigned int>(allocation) + alignment) & ~(alignment - 1));
        FillMemory(allocation, 0, byteCount);
    }
    PackedGridCellReference* GetCellLocation(
        PackedGridCellReference* location, unsigned int x, unsigned int y)
    {
        *location = GetCellLocation(x, y);
        return location;
    }
    PackedGrid64x8()
        : data(nullptr), allocation(nullptr), width(0), height(0),
          rowStrideWords(0), maxColumn(~0u), maxRow(~0u)
    {
    }
    unsigned int GetCell(int column, int row) const
    {
        const unsigned int word = data[row * rowStrideWords + (column >> 2)];
        return (word >> ((column & 3) * 8)) & 0xff;
    }
    void SetCell(int column, int row, unsigned int value)
    {
        unsigned int& word = data[row * rowStrideWords + (column >> 2)];
        const int shift = (column & 3) * 8;
        word = (word & ~(0xffu << shift)) | (value << shift);
    }
    bool HasOtherValueNearby(int column, int row, int radius) const
    {
        const unsigned int value = GetCell(column, row);
        const int side = width >> 6;
        for (int nearbyRow = row - radius; nearbyRow <= row + radius; ++nearbyRow)
        {
            for (int nearbyColumn = column - radius; nearbyColumn <= column + radius; ++nearbyColumn)
            {
                const bool isInside = nearbyRow >= 0 && nearbyRow < side && nearbyColumn >= 0 && nearbyColumn < side;
                if (isInside && GetCell(nearbyColumn, nearbyRow) != value)
                {
                    return true;
                }
            }
        }
        return false;
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowStrideWords;
    unsigned int maxColumn;
    unsigned int maxRow;
};

// Layout descriptor containing word stride and maximum cell indices for 32-unit eight-bit grids.
class GridLayout32x8
{
public:
    void SetDimensions(unsigned int width, unsigned int height);

    unsigned int rowStrideWords;
    unsigned int maxColumn;
    unsigned int maxRow;
};

// Layout descriptor containing word stride and maximum cell indices for 64-unit eight-bit grids.
class GridLayout64x8
{
public:
    void SetDimensions(unsigned int width, unsigned int height);

    unsigned int rowStrideWords;
    unsigned int maxColumn;
    unsigned int maxRow;
};
#pragma pack(pop)

extern const char* g_invalidGridMagicError;
