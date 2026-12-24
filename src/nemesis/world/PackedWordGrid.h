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
class CVXPersistent;
class GridLayout1024x16;
class GridLayout64x16;
class PackedGridCellReference;
struct PackedGridStorage;

#pragma pack(push, 2)
class PackedGrid4x16 : public CVXPersistent
{
public:
    virtual ~PackedGrid4x16();
    virtual void Persist(CVXPersistStream* stream);
    PackedGridCellReference GetCellReference(unsigned int x, unsigned int y);
    PackedGrid4x16() : data(0), allocation(0), width(0), height(0), rowWordStride(0), maxCellX(~0u), maxCellY(~0u) {}
    template<class Reference>
    Reference* GetCellReference(Reference* reference, unsigned int x, unsigned int y)
    {
        *reference = GetCellReference(x, y);
        return reference;
    }
    explicit PackedGrid4x16(const PackedGridStorage& storage)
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

// Three-word layout storing half the quantized width and inclusive grid limits.
class GridLayout1024x16
{
public:
    void SetQuantizedBounds(unsigned int width, unsigned int height);

    unsigned int rowStrideWords;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

class PackedGrid1024x16 : public CVXPersistent
{
public:
    virtual ~PackedGrid1024x16();
    virtual void Persist(CVXPersistStream* stream);
    PackedGridCellReference GetCellReference(unsigned int x, unsigned int y);
    PackedGrid1024x16()
        : data(0), allocation(0), width(0), height(0)
    {
        layout.rowStrideWords = 0;
        layout.maxCellX = ~0u;
        layout.maxCellY = ~0u;
    }
    PackedGrid1024x16(unsigned int extent) : width(extent), height(0)
    {
        layout.SetQuantizedBounds(extent, extent);
        if (!height)
            height = width;
        unsigned int bytes = ((((height << 4) >> 10) * width) >> 13) + 32;
        allocation = [](auto* pool, unsigned int size) { return pool->Allocate(size); }(GetMemoryPool(), bytes);
        data = reinterpret_cast<unsigned short*>((reinterpret_cast<unsigned int>(allocation) + 32) & ~31u);
        FillMemory(allocation, 0, bytes);
    }
    PackedGrid1024x16(unsigned int requestedWidth, unsigned int requestedHeight)
        : data(0), allocation(0), width(requestedWidth), height(requestedHeight)
    {
        layout.SetQuantizedBounds(requestedWidth, requestedHeight);
    }
    template<class Reference>
    Reference* GetCellReference(Reference* reference, unsigned int x, unsigned int y)
    {
        *reference = GetCellReference(x, y);
        return reference;
    }

    unsigned short* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    GridLayout1024x16 layout;
};

// Word stride and maximum cell indices for sixty-four-unit sixteen-bit grids.
class GridLayout64x16
{
public:
    GridLayout64x16(unsigned int width, unsigned int height);
    GridLayout64x16() {}

    unsigned int rowStrideWords;
    unsigned int lastColumn;
    unsigned int lastRow;
};

class PackedGrid64x16 : public CVXPersistent
{
public:
    virtual ~PackedGrid64x16()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    PackedGridCellReference GetCellReference(unsigned int x, unsigned int y);
    const char* Load(CFile* stream);
    const char* Save(CFile* stream);
    template<class Reference>
    Reference* GetCellReference(Reference* reference, unsigned int x, unsigned int y)
    {
        *reference = GetCellReference(x, y);
        return reference;
    }
    PackedGrid64x16()
        : cells(nullptr), allocation(nullptr), width(0), height(0)
    {
    }
    PackedGrid64x16(unsigned int gridWidth, unsigned int gridHeight)
        : CVXPersistent(), width(gridWidth), height(gridHeight), layout(gridWidth, gridHeight ? gridHeight : gridWidth)
    {
        if (!height)
        {
            height = width;
        }
        const unsigned int alignment = 32;
        const unsigned int bytes = ((((height << 4) >> 6) * width) >> 9) + alignment;
        allocation = GetMemoryPool()->Allocate(bytes);
        cells = reinterpret_cast<unsigned int*>((reinterpret_cast<UINT_PTR>(allocation) + alignment) & ~UINT_PTR(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }
    unsigned int& GetRowStride() { return layout.rowStrideWords; }
    unsigned int GetRowStride() const { return layout.rowStrideWords; }
    void SetRowStride(unsigned int value) { layout.rowStrideWords = value; }
    __declspec(property(get=GetRowStride, put=SetRowStride)) unsigned int rowStride;
    unsigned int& GetMaxCellX() { return layout.lastColumn; }
    unsigned int GetMaxCellX() const { return layout.lastColumn; }
    void SetMaxCellX(unsigned int value) { layout.lastColumn = value; }
    __declspec(property(get=GetMaxCellX, put=SetMaxCellX)) unsigned int maxCellX;
    unsigned int& GetMaxCellY() { return layout.lastRow; }
    unsigned int GetMaxCellY() const { return layout.lastRow; }
    void SetMaxCellY(unsigned int value) { layout.lastRow = value; }
    __declspec(property(get=GetMaxCellY, put=SetMaxCellY)) unsigned int maxCellY;

    unsigned int* cells;
    void* allocation;
    unsigned int width;
    unsigned int height;
    GridLayout64x16 layout;
};

// Word stride and maximum cell indices for four-unit sixteen-bit grids.
class GridLayout4x16
{
public:
    void InitializeDimensions(unsigned int width, unsigned int height);

    unsigned int rowStrideWords;
    unsigned int maxCellX;
    unsigned int maxCellY;
};
#pragma pack(pop)
