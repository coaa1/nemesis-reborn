#pragma once
#include "stl/vector.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/EntityResource.h"
#include "platform/Win32.h"

class CFile;
class CRunLengthImage;
class CVXPersistStream;
class CVXPersistent;
class EntityResource;
class GridLayout16x1;
class MapResourceData;
struct RegionBuildContext;
class SpatialBitGrid;
class SpatialBitReference;
class SpatialBitSaveCursor;
class SpatialBitWriteCursor;

#pragma pack(push, 2)
// Word stride and maximum cell indices for sixteen-unit binary grids.
class GridLayout16x1
{
public:
    void Initialize(unsigned int width, unsigned int height);

    unsigned int wordsPerRow;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

// Word pointer and bit index identifying a spatial mask cell.
class SpatialBitReference
{
public:
    void Assign(int value);

    unsigned int* word;
    unsigned int bitIndex;
};

class SpatialBitGrid : public CVXPersistent
{
public:
    virtual ~SpatialBitGrid()
    {
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }
    virtual void Persist(CVXPersistStream* stream);
    const char* Load(CFile* stream);
    SpatialBitReference* GetBitReference(SpatialBitReference* reference, unsigned int x, unsigned int y);
    void RebuildEntityCoverage();
    void MergeEntityCoverage(EntityResource* resource, int x, int y);
    enum LayoutSetup { InitializeLayout };
    SpatialBitGrid()
        : words(nullptr), allocation(nullptr), width(0), height(0)
    {
        layout.wordsPerRow = 0;
        layout.maxCellX = ~0u;
        layout.maxCellY = ~0u;
    }
    template<class Layout>
    SpatialBitGrid(unsigned int gridWidth, unsigned int gridHeight, Layout& layout)
        : CVXPersistent(), width(gridWidth), height(gridHeight)
    {
        layout.Initialize(gridWidth, gridHeight);
        wordsPerRow = layout.wordsPerRow;
        maxCellX = layout.maxCellX;
        maxCellY = layout.maxCellY;
        if (!height)
        {
            height = width;
        }

        constexpr unsigned int CellShift = 4;
        constexpr unsigned int Alignment = 32;
        const unsigned int storageBytes = ((height >> CellShift) * width) >> 7;
        const unsigned int allocationBytes = storageBytes + Alignment;
        allocation = GetMemoryPool()->Allocate(allocationBytes);
        words = reinterpret_cast<unsigned int*>(
            (reinterpret_cast<unsigned int>(allocation) + Alignment) & ~(Alignment - 1u));
        FillMemory(allocation, 0, allocationBytes);
    }
    SpatialBitGrid(unsigned int gridWidth, unsigned int gridHeight)
            : width(gridWidth), height(gridHeight ? gridHeight : gridWidth),
              layout{gridWidth >> 9, (gridWidth >> 4) - 1u,
              ((gridHeight ? gridHeight : gridWidth) >> 4) - 1u}
        {
            const unsigned int alignment = 32;
            const unsigned int bytes = (((height >> 4) * width) >> 7) + alignment;
            allocation = GetMemoryPool()->Allocate(bytes);
            const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
            words = reinterpret_cast<unsigned int*>((storage + alignment) & ~UINT_PTR(alignment - 1));
            FillMemory(allocation, 0, bytes);
        }
    SpatialBitGrid(unsigned int gridWidth, unsigned int gridHeight, int initialize)
        : width(gridWidth), height(gridHeight ? gridHeight : gridWidth),
          layout{gridWidth >> 9, (gridWidth >> 4) - 1u,
          ((gridHeight ? gridHeight : gridWidth) >> 4) - 1u}
    {
        const unsigned int alignment = 32;
        const unsigned int bytes = (((height >> 4) * width) >> 7) + alignment;
        allocation = GetMemoryPool()->Allocate(bytes);
        const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
        words = reinterpret_cast<unsigned int*>((storage + alignment) & ~UINT_PTR(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }
    // Same grid, but the layout is computed by GridLayout16x1::Initialize.
    SpatialBitGrid(unsigned int gridWidth, unsigned int gridHeight, LayoutSetup)
        : width(gridWidth), height(gridHeight)
    {
        layout.Initialize(gridWidth, gridHeight ? gridHeight : gridWidth);
        if (!height)
        {
            height = width;
        }
        const unsigned int alignment = 32;
        const unsigned int bytes = (((height >> 4) * width) >> 7) + alignment;
        allocation = GetMemoryPool()->Allocate(bytes);
        words = reinterpret_cast<unsigned int*>((reinterpret_cast<UINT_PTR>(allocation) + alignment) & ~UINT_PTR(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }
    unsigned int& GetWordsPerRow() { return layout.wordsPerRow; }
    unsigned int GetWordsPerRow() const { return layout.wordsPerRow; }
    void SetWordsPerRow(unsigned int value) { layout.wordsPerRow = value; }
    __declspec(property(get=GetWordsPerRow, put=SetWordsPerRow)) unsigned int wordsPerRow;
    unsigned int& GetMaxCellX() { return layout.maxCellX; }
    unsigned int GetMaxCellX() const { return layout.maxCellX; }
    void SetMaxCellX(unsigned int value) { layout.maxCellX = value; }
    __declspec(property(get=GetMaxCellX, put=SetMaxCellX)) unsigned int maxCellX;
    unsigned int& GetMaxCellY() { return layout.maxCellY; }
    unsigned int GetMaxCellY() const { return layout.maxCellY; }
    void SetMaxCellY(unsigned int value) { layout.maxCellY = value; }
    __declspec(property(get=GetMaxCellY, put=SetMaxCellY)) unsigned int maxCellY;

    unsigned int* words;
    void* allocation;
    unsigned int width;
    unsigned int height;
    GridLayout16x1 layout;
};

// References a byte vector recording spatial bits before they are set.
class SpatialBitSaveCursor
{
public:
    int SaveAndSetCellPair(unsigned int x, unsigned int y);

    stl::vector<unsigned char>* history;
};

// Indirect byte-array source and consumption position for terrain spatial-bit writes.
class SpatialBitWriteCursor
{
public:
    int WriteVerticalBitPair(unsigned int x, unsigned int y);

    stl::vector<unsigned char>* source;
    unsigned int position;
};
#pragma pack(pop)

void RasterizeRleImageCoverage(CRunLengthImage* image, SpatialBitGrid* map, int x, int y);
void BuildEntityCoverageMask(EntityResource* resource);
void SaveAndSetSpatialBitsAlongLine(int startX, int startY, int endX, int endY, SpatialBitSaveCursor* cursor);
void WriteSpatialBitsAlongLine(int x0, int y0, int x1, int y1, SpatialBitWriteCursor* reader);
void ProjectOccupiedMaskOntoTerrain(MapResourceData* resource, int x, int y, int clipLeft, int clipTop, int clipRight, int clipBottom, SpatialBitGrid* destination);
bool IsTerrainBlockClear(RegionBuildContext* context, int x, int y);
