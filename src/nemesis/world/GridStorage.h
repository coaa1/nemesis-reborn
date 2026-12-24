#pragma once
#include "base/Memory.h"
#include "base/PtrPool.h"



#pragma pack(push, 2)
// GRID signature followed by four initialization values.
class GridHeader
{
public:
    GridHeader(unsigned int firstValue, unsigned int secondValue, unsigned int fallbackValue, unsigned int finalValue);
    GridHeader() {}

    unsigned int signature;
    unsigned int firstInitializationValue;
    unsigned int secondInitializationValue;
    unsigned int fallbackInitializationValue;
    unsigned int finalInitializationValue;
};

// Storage word pointer and bit offset identifying a packed grid cell.
class PackedGridCellReference
{
public:
    unsigned int Assign16BitValue(int value);
    void Assign2BitValue(unsigned int value);
    void SetByte(int value);

    unsigned int* word;
    unsigned int bitOffset;
};

// Square word grid with eight-unit spacing, supplied size, and cached row shift.
class SpatialWordGrid8
{
public:
    SpatialWordGrid8(unsigned int gridSize)
    {
        const unsigned int gridSpacingShift = 3;
        const unsigned int wordBitCount = 32;
        size = gridSize;
        const unsigned int side = gridSize >> gridSpacingShift;
        const unsigned int byteCount = side * side * sizeof(unsigned int);
        cells = static_cast<unsigned int*>(GetMemoryPool()->Allocate(byteCount));
        FillMemory(cells, 0, byteCount);
        rowShift = 0;
        for (unsigned int shift = 1; shift < wordBitCount; ++shift)
        {
            if (side == (1u << shift))
            {
                rowShift = shift;
                return;
            }
        }
    }

    unsigned int* cells;
    unsigned int size;
    unsigned int rowShift;
};

// Allocated packed-grid storage and its dimensions before ownership passes to a grid.
struct PackedGridStorage
{

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowWordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};
#pragma pack(pop)

unsigned char* StoreDestinationAddressLowByte(unsigned char* destination);
