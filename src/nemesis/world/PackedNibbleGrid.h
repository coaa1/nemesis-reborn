#pragma once
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/GridStorage.h"
#include "platform/Win32.h"

class CFile;
class CVXPersistStream;
struct FogCellReference;
class PackedGridCellReference;

#pragma pack(push, 2)
// A packed two-bit fog cell represented by its storage word and shift.
struct FogCellReference
{
    FogCellReference()
    {
    }
    FogCellReference(unsigned int* word, unsigned int shift) : word(word), shift(shift)
    {
    }

    unsigned int* word;
    unsigned int shift;
};

class PackedGrid32x4 : public CVXPersistent
{
public:
    virtual ~PackedGrid32x4()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    FogCellReference LocateCell(unsigned int x, unsigned int y);
    void GetCellReference(PackedGridCellReference* result, unsigned int x, unsigned int y);
    PackedGrid32x4() : data(0), allocation(0), width(0), height(0),
        rowStrideWords(0), maxCellX(~0u), maxCellY(~0u)
    {
    }
    PackedGrid32x4(unsigned int gridWidth, unsigned int gridHeight, unsigned int strideWords,
        unsigned int lastCellX, unsigned int lastCellY)
        : width(gridWidth), height(gridHeight ? gridHeight : gridWidth), rowStrideWords(strideWords),
          maxCellX(lastCellX), maxCellY(lastCellY)
    {
        const unsigned int alignment = 32;
        const unsigned int bytes = ((((height << 1) >> 8) * width) >> 11) + alignment;
        allocation = GetMemoryPool()->Allocate(bytes);
        const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
        data = reinterpret_cast<unsigned int*>((storage + alignment) & ~UINT_PTR(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }
    FogCellReference* LocateCell(FogCellReference* result, unsigned int x, unsigned int y)
    {
        *result = LocateCell(x, y);
        return result;
    }
    void Clear()
    {
        FillMemory(data, 0, (((height << 1) >> 8) * width) >> 11);
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowStrideWords;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

class PackedGrid64x4 : public CVXPersistent
{
public:
    virtual ~PackedGrid64x4()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    PackedGrid64x4(unsigned int width, unsigned int height);
    const char* Load(CFile* stream);
    PackedGridCellReference GetCellReference(unsigned int x, unsigned int y);
    const char* Save(CFile* stream);
    PackedGrid64x4() : data(nullptr), allocation(nullptr), width(0), height(0), rowStrideWords(0), maxColumn(~0u), maxRow(~0u) {}
    template<class Reference = PackedGridCellReference>
    Reference* GetCellReference(Reference* result, unsigned int x, unsigned int y)
    {
        *result = GetCellReference(x, y);
        return result;
    }
    PackedGrid64x4* DeletingDestructor(unsigned char flags)
    {
        const unsigned char deallocateStorage = 1;
        PackedGrid64x4::~PackedGrid64x4();
        if (flags & deallocateStorage)
            operator delete(this);
        return this;
    }

    unsigned int* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowStrideWords;
    unsigned int maxColumn;
    unsigned int maxRow;
};

// Word stride and maximum cell indices for thirty-two-unit four-bit grids.
class GridLayout32x4
{
public:
    void Initialize(unsigned int width, unsigned int height);

    unsigned int rowStrideWords;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

// Word stride and maximum cell indices for sixty-four-unit four-bit grids.
class GridLayout64x4
{
public:
    GridLayout64x4(unsigned int width, unsigned int height);

    unsigned int wordStride;
    unsigned int maxCellX;
    unsigned int maxCellY;
};
#pragma pack(pop)
