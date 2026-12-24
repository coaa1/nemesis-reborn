#include "world/ExplorationMap.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/Fog.h"
#include "world/GridStorage.h"
#include "world/PackedNibbleGrid.h"
#include "world/PackedWordGrid.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/memory.h"

namespace
{
constexpr unsigned int explorationThreadId = 13;
constexpr int visibilityCellSpacing = 16;
constexpr int explorationFalloff = 96;

enum
{
    ExplorationTileSize = 1024,
    ExplorationTileLast = 1023,
    ExplorationCellSize = 16,
    ExplorationRadiusPadding = 48,
    ExplorationLayerMask = 255,
    TileUnexplored = 0,
    TilePartial = 2,
    TileExplored = 3
};

enum ExplorationGridLayout
{
    TileSize = 1024,
    TileStatesPerWord = 2,
    BitsPerLayerState = 2,
    LayerStateMask = 3,
    MaskCellSize = 32,
    MaskCellsPerWord = 8,
    BitsPerMaskCell = 4,
    MaxIntensity = 15,
    FogPixelSize = 16,
    FogUnitsPerIntensity = 1024
};

enum RadialMaskLayout
{
    RadialSampleSize = 16,
    RadialSamplesPerRow = 128,
    RadialIntensityShift = 9
};

enum TileState
{
    FogMaskTileUnexplored = 0,
    FogMaskTilePartial = 2,
    FogMaskTileExplored = 3
};

// A tile next to the one being drawn: a mask when partially explored, otherwise one intensity for the whole tile.
struct NeighborTile
{
    const ExplorationMaskGrid* mask;
    int uniformIntensity;

    int GetIntensity(unsigned int x, unsigned int y) const
    {
        if (!mask)
            return uniformIntensity;
        const unsigned int column = x / MaskCellSize;
        const unsigned int row = y / MaskCellSize;
        const unsigned int* words = static_cast<const unsigned int*>(mask->data);
        const unsigned int word = words[row * mask->rowStrideWords + column / MaskCellsPerWord];
        return (word >> (column % MaskCellsPerWord * BitsPerMaskCell)) & MaxIntensity;
    }
};

int Interpolate(int from, int to, int position, int distance)
{
    return from + (to - from) * position / distance;
}

int TruncateToMaskCell(int coordinate)
{
    return coordinate / MaskCellSize * MaskCellSize;
}

int FirstMaskCellWithin(int start, int lowerBound)
{
    const int cell = TruncateToMaskCell(stl::max(start, lowerBound));
    return cell < lowerBound ? cell + MaskCellSize : cell;
}

// Exploration masks share the storage layout of the packed 32x4 grid.
PackedGrid32x4& AsPackedGrid(ExplorationMaskGrid& mask)
{
    return reinterpret_cast<PackedGrid32x4&>(mask);
}

unsigned int ReadMaskCell(PackedGrid32x4& grid, unsigned int x, unsigned int y)
{
    PackedGridCellReference cell;
    grid.GetCellReference(&cell, x, y);
    return (*cell.word >> cell.bitOffset) & MaxIntensity;
}

void WriteMaskCell(PackedGrid32x4& grid, unsigned int x, unsigned int y, unsigned int intensity)
{
    const unsigned int column = x / MaskCellSize;
    const unsigned int row = y / MaskCellSize;
    const unsigned int shift = column % MaskCellsPerWord * BitsPerMaskCell;
    unsigned int& word = grid.data[row * grid.rowStrideWords + column / MaskCellsPerWord];
    word = (word & ~(MaxIntensity << shift)) | (intensity << shift);
}

unsigned int ReadTileState(const PackedGrid1024x16& states, unsigned int x, unsigned int y, int layer)
{
    const unsigned int rowStart = y / TileSize * states.layout.rowStrideWords * TileStatesPerWord;
    const unsigned int layerStates = states.data[rowStart + x / TileSize];
    return (layerStates >> (layer * BitsPerLayerState)) & LayerStateMask;
}

// The maps of the eight layers lie one after another, so the first one serves as the start of an array.
stl::map<Point16, ExplorationMaskGrid*>& GetPartialTiles(ExplorationMap& map, int layer)
{
    stl::map<Point16, ExplorationMaskGrid*>* const layers = &map.partialTiles0;
    return layers[layer];
}

NeighborTile FindNeighborTile(ExplorationMap& map, unsigned int x, unsigned int y, int layer)
{
    NeighborTile tile = {nullptr, 0};
    if (x >= map.mapSize || y >= map.mapSize)
        return tile;

    const unsigned int state = ReadTileState(map.tileStates, x, y, layer);
    if (state == FogMaskTileExplored)
    {
        tile.uniformIntensity = MaxIntensity;
    }
    else if (state == FogMaskTilePartial)
    {
        const Point16 position = {static_cast<short>(x), static_cast<short>(y)};
        tile.mask = GetPartialTiles(map, layer)[position];
    }
    return tile;
}

constexpr int kExplorationTileExtent = 1024;
constexpr int kExplorationRadiusPadding = 48;
constexpr unsigned int kExplorationPlayerMask = 255;
constexpr unsigned int kPartialExploration = 2;
constexpr unsigned int kPackedTileMask = 65535;
constexpr int ExploreCircleTileSize = 1024;
constexpr int ExploreCircleTileLast = ExploreCircleTileSize - 1;
constexpr int ExploreCircleRadiusPadding = 48;
constexpr unsigned int ExplorationLayerCount = 8;
constexpr unsigned int ExploreCircleLayerMask = (1u << ExplorationLayerCount) - 1;
constexpr unsigned int ExplorationStateBits = 2;
constexpr unsigned int ExplorationStateMask = 3;
constexpr unsigned int ExplorationBitsPerTile = ExplorationLayerCount * ExplorationStateBits;
constexpr unsigned int ExplorationTileStateMask = (1u << ExplorationBitsPerTile) - 1;
constexpr unsigned int ExplorationBitsPerSample = 4;
constexpr unsigned int ExplorationIntensity = (1u << ExplorationBitsPerSample) - 1;

enum CircleCoverage
{
    NoCircleCoverage = -1,
    PartialCircleCoverage = 0,
    FullCircleCoverage = 1
};

enum ExplorationTileState
{
    UnexploredTile = 0,
    PartialTile = 2,
    ExploredTile = 3
};

void InitializeExplorationMaskStorage(ExplorationMaskGrid& grid)
{
    GridLayout32x4 layout;
    layout.Initialize(grid.width, grid.width);
    grid.rowStrideWords = layout.rowStrideWords;
    grid.maxCellX = layout.maxCellX;
    grid.maxCellY = layout.maxCellY;
    if (!grid.height)
        grid.height = grid.width;
    constexpr unsigned int alignment = 32;
    const unsigned int bytes = (((grid.height << 2) >> 5) * grid.width >> 8) + alignment;
    grid.allocation = GetMemoryPool()->Allocate(bytes);
    grid.data = reinterpret_cast<void*>(
        (reinterpret_cast<UINT_PTR>(grid.allocation) + alignment) & ~UINT_PTR(alignment - 1));
    FillMemory(grid.allocation, 0, bytes);
}

stl::map<Point16, ExplorationMaskGrid*>& PartialTiles(ExplorationMap& exploration, int layer)
{
    stl::map<Point16, ExplorationMaskGrid*>* layers[ExplorationLayerCount] =
    {
        &exploration.partialTiles0, &exploration.partialTiles1,
        &exploration.partialTiles2, &exploration.partialTiles3,
        &exploration.partialTiles4, &exploration.partialTiles5,
        &exploration.partialTiles6, &exploration.partialTiles7
    };
    return *layers[layer];
}

unsigned short& TileBits(PackedGrid1024x16& grid, unsigned int x, unsigned int y)
{
    return grid.data[(y / ExploreCircleTileSize) * grid.layout.rowStrideWords * 2 + x / ExploreCircleTileSize];
}

unsigned int ReadExplorationSample(
    PackedGrid32x4* grid, PackedGridCellReference& cell, unsigned int x, unsigned int y)
{
    grid->GetCellReference(&cell, x, y);
    return (*cell.word >> (cell.bitOffset & 31)) & ExplorationIntensity;
}

enum ExplorationTiles
{
    RegionTileSize = 1024,
    LayerCount = 8,
    RegionBitsPerLayerState = 2,
    RegionLayerStateMask = 3,
    RegionTileStatesPerWord = 2
};

enum
{
    RegionTileUnexplored = 0,
    RegionTilePartial = 2
};

int AlignDownToTile(int coordinate)
{
    return coordinate / RegionTileSize * RegionTileSize;
}

Rect32 GetCoveringTileBounds(const Rect32& region, const Rect32& worldBounds)
{
    return Rect32(stl::max(AlignDownToTile(region.left), worldBounds.left),
        stl::max(AlignDownToTile(region.top), worldBounds.top),
        stl::min(AlignDownToTile(region.right) + RegionTileSize, worldBounds.right),
        stl::min(AlignDownToTile(region.bottom) + RegionTileSize, worldBounds.bottom));
}

// Exploration masks share the storage layout of the packed 32x4 grid.
PackedGrid32x4* AsPackedGridPointer(ExplorationMaskGrid* mask)
{
    return reinterpret_cast<PackedGrid32x4*>(mask);
}

unsigned int ReadExplorationState(const PackedGrid1024x16& grid, unsigned int x, unsigned int y)
{
    const unsigned int cell = (y >> 10) * grid.layout.rowStrideWords * 2 + (x >> 10);
    return grid.data[cell];
}

unsigned int ReadExplorationSample(const ExplorationMaskGrid& grid, unsigned int x, unsigned int y)
{
    return (static_cast<const unsigned int*>(grid.data)[(y >> 5) * grid.rowStrideWords + (x >> 8)] >> (((x >> 5) & 7) * 4)) & 15;
}

stl::map<Point16, ExplorationMaskGrid*>& PartialExplorationTiles(ExplorationMap& map, unsigned int layer)
{
    stl::map<Point16, ExplorationMaskGrid*>* layers[] =
    {
        &map.partialTiles0, &map.partialTiles1, &map.partialTiles2, &map.partialTiles3,
        &map.partialTiles4, &map.partialTiles5, &map.partialTiles6, &map.partialTiles7
    };
    return *layers[layer];
}

constexpr unsigned int kMaskCellsPerSide = 32;
constexpr unsigned int kMaskCellsPerWord = 8;
constexpr unsigned int kMaskBitsPerCell = 4;
constexpr unsigned int kFullExploration = 15;
constexpr unsigned int kExplorationLayers = 8;
constexpr unsigned int kLayerFlagBits = 2;
constexpr unsigned int kLayerFlagMask = 3;
constexpr unsigned int kTileFlagMask = 0xffff;
constexpr unsigned int kChangedMaskFlag = 1;
constexpr unsigned int kIncrementMaskFlag = 2;
constexpr unsigned int kIncrementStartUnfilledCellLimit = 102;
constexpr unsigned int kTileUpdateDelay = 129;
constexpr unsigned int kWordBits = 32;
constexpr unsigned int kWordShiftMask = kWordBits - 1;

unsigned int ReadTileFlags(PackedGrid1024x16& grid, int x, int y)
{
    const PackedGridCellReference cell = grid.GetCellReference(x, y);
    return (*cell.word >> (cell.bitOffset & kWordShiftMask)) & kTileFlagMask;
}

void ReplaceLayerFlags(PackedGrid1024x16& grid, int x, int y,
                              unsigned int layer, unsigned int flags)
{
    const unsigned int layerShift = (layer * kLayerFlagBits) & kWordShiftMask;
    const unsigned int preservedMask = ~(kLayerFlagMask << layerShift);
    const unsigned int replacement = (flags << layerShift) | (ReadTileFlags(grid, x, y) & preservedMask);
    const PackedGridCellReference cell = grid.GetCellReference(x, y);
    const unsigned int shift = cell.bitOffset & kWordShiftMask;
    *cell.word = (*cell.word & ~(kTileFlagMask << shift)) | (replacement << shift);
}

void AdvanceTileScan(ExplorationMap& map)
{
    map.scanX += kExplorationTileExtent;
    if (map.scanX < static_cast<int>(map.mapSize))
        return;

    map.scanX = 0;
    map.scanY += kExplorationTileExtent;
    if (map.scanY >= static_cast<int>(map.mapSize))
        map.scanY = 0;
}

unsigned int CountUnfilledMaskCells(const ExplorationMaskGrid& mask)
{
    const unsigned int* pixels = static_cast<const unsigned int*>(mask.data);
    unsigned int count = 0;
    for (unsigned int x = 0; x < kMaskCellsPerSide; ++x)
    {
        const unsigned int shift = (x % kMaskCellsPerWord) * kMaskBitsPerCell;
        for (unsigned int y = 0; y < kMaskCellsPerSide; ++y)
        {
            const unsigned int word = pixels[y * mask.rowStrideWords + x / kMaskCellsPerWord];
            if (((word >> shift) & kFullExploration) != kFullExploration)
                ++count;
        }
    }
    return count;
}

bool MaskCornersAreUnfilled(const ExplorationMaskGrid& mask)
{
    const unsigned int* pixels = static_cast<const unsigned int*>(mask.data);
    const unsigned int lastRow = (kMaskCellsPerSide - 1) * mask.rowStrideWords;
    const unsigned int lastWord = kMaskCellsPerSide / kMaskCellsPerWord - 1;
    const unsigned int lastCellShift = (kMaskCellsPerWord - 1) * kMaskBitsPerCell;
    const unsigned int lastCellMask = kFullExploration << lastCellShift;
    return (pixels[0] & kFullExploration) != kFullExploration &&
           (pixels[lastRow] & kFullExploration) != kFullExploration &&
           (pixels[lastRow + lastWord] & lastCellMask) != lastCellMask &&
           (pixels[lastWord] & lastCellMask) != lastCellMask;
}

void IncrementMaskCells(ExplorationMaskGrid& mask)
{
    unsigned int* pixels = static_cast<unsigned int*>(mask.data);
    for (unsigned int x = 0; x < kMaskCellsPerSide; ++x)
    {
        const unsigned int shift = (x % kMaskCellsPerWord) * kMaskBitsPerCell;
        for (unsigned int y = 0; y < kMaskCellsPerSide; ++y)
        {
            unsigned int& word = pixels[y * mask.rowStrideWords + x / kMaskCellsPerWord];
            const unsigned int value = (word >> shift) & kFullExploration;
            if (value != kFullExploration)
                word = (word & ~(kFullExploration << shift)) | ((value + 1) << shift);
        }
    }
}

constexpr unsigned int ExplorationTileExtent = 1024;
constexpr int PersistedExplorationLayerCount = 8;
constexpr unsigned int LayerStateBits = 2;
constexpr unsigned int PartialTileState = 2;
constexpr unsigned int CellsPerStrideWord = 2;
}

void* CreateExplorationMap()
{
    return new ExplorationMap();
}

void ExplorationMap::DispatchThread(void* context)
{
    auto* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == explorationThreadId)
    {
        ProcessPendingTile(thread);
        return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

ExplorationMap::ExplorationMap(unsigned int extent)
    : CVXThreadable(g_game->threadManagers[0], 0, 1),
      tileStates(extent),
      partialTiles0(stl::less<Point16>()),
      partialTiles1(stl::less<Point16>()),
      partialTiles2(stl::less<Point16>()),
      partialTiles3(stl::less<Point16>()),
      partialTiles4(stl::less<Point16>()),
      partialTiles5(stl::less<Point16>()),
      partialTiles6(stl::less<Point16>()),
      partialTiles7(stl::less<Point16>()),
      pendingTileFlags(extent),
      scanX(0),
      scanY(0),
      scanLayer(0),
      radialMasks(explorationFalloff),
      updatePhase(0)
{
    mapSize = extent;
}

void ExplorationMap::InitializeThreads()
{
    CVXThreadable::InitializeThreads();
    ScheduleThread(explorationThreadId, 0);
}

ExplorationMap::~ExplorationMap()
{
    stl::map<Point16, ExplorationMaskGrid*>* layers[] =
    {&partialTiles0, &partialTiles1, &partialTiles2, &partialTiles3, &partialTiles4, &partialTiles5, &partialTiles6, &partialTiles7};
    for (int layer = 0; layer < 8; ++layer)
    {
        for (stl::map<Point16, ExplorationMaskGrid*>::iterator tile = (*layers[layer]).begin();
             tile != (*layers[layer]).end(); ++tile)
            delete tile->second;
    }
}

void ExplorationMap::AccumulateCachedRadialMask(ExplorationMaskGrid* destination, int left, int top,
    int right, int bottom, int centerX, int centerY, unsigned int radius)
{
    PackedGrid32x4& grid = AsPackedGrid(*destination);
    const unsigned int* samples = radialMasks.GetMask(radius);
    const int extent = (ComputeFogCellSpan(radius) + 1) * MaskCellSize;
    Rect32 bounds(0, 0, extent, extent);
    Point32 center;
    bounds.GetCenter(&center);
    bounds.Offset(centerX - center.x, centerY - center.y);

    // Interpolation needs a neighboring sample on every side, so the outermost samples are only read, never drawn.
    const int firstX = FirstMaskCellWithin(left, bounds.left + RadialSampleSize);
    const int firstY = FirstMaskCellWithin(top, bounds.top + RadialSampleSize);
    const int lastX = TruncateToMaskCell(stl::min(right, bounds.right - RadialSampleSize));
    const int lastY = TruncateToMaskCell(stl::min(bottom, bounds.bottom - RadialSampleSize));

    for (int x = firstX; x <= lastX; x += MaskCellSize)
    {
        const int sampleX = x - bounds.left;
        const int column = sampleX / RadialSampleSize;
        const int fractionX = sampleX % RadialSampleSize;
        for (int y = firstY; y <= lastY; y += MaskCellSize)
        {
            const int sampleY = y - bounds.top;
            const int fractionY = sampleY % RadialSampleSize;
            const unsigned int* upperRow = samples + sampleY / RadialSampleSize * RadialSamplesPerRow;
            const unsigned int* lowerRow = upperRow + RadialSamplesPerRow;
            const int upper = Interpolate(upperRow[column], upperRow[column + 1], fractionX, RadialSampleSize);
            const int lower = Interpolate(lowerRow[column], lowerRow[column + 1], fractionX, RadialSampleSize);
            const int sample = Interpolate(upper, lower, fractionY, RadialSampleSize);

            const unsigned short intensity = static_cast<unsigned short>(sample >> RadialIntensityShift);
            if (ReadMaskCell(grid, x - left, y - top) < intensity)
                WriteMaskCell(grid, x - left, y - top, intensity);
        }
    }
}

unsigned int ExplorationMap::AddExploration(int x, int y, int radius, unsigned int playerMask)
{
    playerMask &= kExplorationPlayerMask;
    if (!radius || !playerMask)
        return radius;

    radius += kExplorationRadiusPadding;
    Rect32 area(0, 0, radius * 2, radius * 2);
    Point32 center;
    area.GetCenter(&center);
    area.Offset(x - center.x, y - center.y);

    const int baseX = x / kExplorationTileExtent * kExplorationTileExtent;
    const int baseY = y / kExplorationTileExtent * kExplorationTileExtent;
    unsigned int lastValue = baseY;
    stl::map<Point16, ExplorationMaskGrid*>* layers[] =
    {
        &partialTiles0, &partialTiles1, &partialTiles2, &partialTiles3,
        &partialTiles4, &partialTiles5, &partialTiles6, &partialTiles7
    };

    for (int tileX = baseX - kExplorationTileExtent; tileX <= baseX + kExplorationTileExtent;
         tileX += kExplorationTileExtent)
    {
        for (int tileY = baseY - kExplorationTileExtent; tileY <= baseY + kExplorationTileExtent;
             tileY += kExplorationTileExtent)
        {
            if (tileX < g_world->bounds.left || tileX > g_world->bounds.right ||
                tileY < g_world->bounds.top || tileY > g_world->bounds.bottom)
                continue;

            lastValue = tileX + kExplorationTileExtent - 1;
            if (area.left > tileX + kExplorationTileExtent - 1 || area.right < tileX ||
                area.top > tileY + kExplorationTileExtent - 1 || area.bottom < tileY)
                continue;

            const unsigned int row = static_cast<unsigned int>(tileY) >> 10;
            const unsigned int column = static_cast<unsigned int>(tileX) >> 11;
            const unsigned int bitOffset = ((static_cast<unsigned int>(tileX) >> 10) & 1) * 16;
            unsigned int* stateWord = static_cast<unsigned int*>(static_cast<void*>(tileStates.data)) +
                tileStates.layout.rowStrideWords * row + column;
            unsigned int original = (*stateWord >> bitOffset) & kPackedTileMask;
            unsigned int updated = original;

            for (unsigned int layer = 0, remaining = playerMask; remaining;
                 ++layer, remaining >>= 1, original >>= 2)
            {
                if (!(remaining & 1))
                    continue;

                const unsigned int state = original & 3;
                if (state != 0 && state != kPartialExploration)
                    continue;

                Point16 key = {static_cast<short>(tileX), static_cast<short>(tileY)};
                auto& partialTiles = *layers[layer];
                ExplorationMaskGrid* mask;
                if (state == kPartialExploration)
                {
                    auto found = partialTiles.lower_bound(key);
                    if (found == partialTiles.end() || key.IsLessLexicographically(&found->first))
                        found = partialTiles.insert(found, stl::make_pair(key, static_cast<ExplorationMaskGrid*>(nullptr)));
                    mask = found->second;
                }
                else
                {
                    mask = new ExplorationMaskGrid([](ExplorationMaskGrid& grid)
                    {
                        GridLayout32x4 layout;
                        layout.Initialize(grid.width, grid.width);
                        grid.rowStrideWords = layout.rowStrideWords;
                        grid.maxCellX = layout.maxCellX;
                        grid.maxCellY = layout.maxCellY;
                        if (!grid.height)
                            grid.height = grid.width;
                        const unsigned int alignment = 32;
                        const unsigned int bytes = (((grid.height << 2) >> 5) * grid.width >> 8) + alignment;
                        grid.allocation = GetMemoryPool()->Allocate(bytes);
                        grid.data = reinterpret_cast<void*>(
                            (reinterpret_cast<unsigned int>(grid.allocation) + alignment) & ~(alignment - 1));
                        FillMemory(grid.allocation, 0, bytes);
                    });
                    partialTiles.insert(stl::make_pair(key, mask));
                    updated |= kPartialExploration << (layer * 2);
                }

                AccumulateCachedRadialMask(mask, tileX, tileY,
                    tileX + kExplorationTileExtent - 1, tileY + kExplorationTileExtent - 1, x, y, radius);
                unsigned int& dirtyWord = static_cast<unsigned int*>(static_cast<void*>(pendingTileFlags.data))[
                    pendingTileFlags.layout.rowStrideWords * row + column];
                const unsigned int dirty = ((dirtyWord >> bitOffset) & kPackedTileMask) | (1u << (layer * 2));
                dirtyWord = (dirtyWord & ~(kPackedTileMask << bitOffset)) | (dirty << bitOffset);
            }
            PackedGridCellReference cell = {stateWord, bitOffset};
            lastValue = cell.Assign16BitValue(updated);
        }
    }
    return lastValue;
}

void ExplorationMap::ExploreCircle(int centerX, int centerY, int radius, unsigned int layerMask)
{
    layerMask &= ExploreCircleLayerMask;
    if (!radius || !layerMask)
        return;

    const int outerRadius = radius + ExploreCircleRadiusPadding;
    Rect32 area(0, 0, outerRadius * 2, outerRadius * 2);
    Point32 midpoint;
    area.GetCenter(&midpoint);
    area.Offset(centerX - midpoint.x, centerY - midpoint.y);
    area.left = area.left / ExploreCircleTileSize * ExploreCircleTileSize;
    area.top = area.top / ExploreCircleTileSize * ExploreCircleTileSize;
    area.right = (area.right / ExploreCircleTileSize + 1) * ExploreCircleTileSize;
    area.bottom = (area.bottom / ExploreCircleTileSize + 1) * ExploreCircleTileSize;

    for (int x = area.left; x < area.right; x += ExploreCircleTileSize)
    {
        for (int y = area.top; y < area.bottom; y += ExploreCircleTileSize)
        {
            if (x < g_world->bounds.left || x > g_world->bounds.right
                || y < g_world->bounds.top || y > g_world->bounds.bottom)
                continue;

            Rect32 tile(x, y, x + ExploreCircleTileLast, y + ExploreCircleTileLast);
            if (ClassifyRectangleCircleIntersection(&tile, centerX, centerY, outerRadius) == NoCircleCoverage)
                continue;

            const short relation = ClassifyRectangleCircleIntersection(
                &tile, centerX, centerY, outerRadius - 2 * ExploreCircleRadiusPadding);
            if (relation != PartialCircleCoverage && relation != FullCircleCoverage)
                continue;

            unsigned int oldStates = TileBits(tileStates, x, y);
            unsigned int newStates = oldStates;
            for (unsigned int remaining = layerMask, layer = 0; remaining; remaining >>= 1, ++layer)
            {
                const unsigned int state = oldStates & ExplorationStateMask;
                const unsigned int shift = layer * ExplorationStateBits;
                oldStates >>= ExplorationStateBits;
                if (!(remaining & 1))
                    continue;

                auto& partialTiles = PartialTiles(*this, layer);
                Point16 key = {static_cast<short>(x), static_cast<short>(y)};
                if (relation == FullCircleCoverage)
                {
                    if (state == UnexploredTile)
                        newStates |= ExploredTile << shift;
                    else if (state == PartialTile)
                    {
                        newStates |= ExploredTile << shift;
                        partialTiles.erase(key);
                        TileBits(pendingTileFlags, x, y) &= ~(1u << shift);
                    }
                    continue;
                }

                if (state == UnexploredTile)
                {
                    ExplorationMaskGrid* mask = new ExplorationMaskGrid(InitializeExplorationMaskStorage);
                    partialTiles.insert(stl::make_pair(key, mask));
                    newStates |= PartialTile << shift;
                    AccumulateRadialGridMask(mask, tile.left, tile.top, tile.right, tile.bottom,
                        centerX, centerY, outerRadius);
                }
                else if (state == PartialTile)
                {
                    AccumulateRadialGridMask(partialTiles[key], tile.left, tile.top, tile.right, tile.bottom,
                        centerX, centerY, outerRadius);
                }
                if (state == UnexploredTile || state == PartialTile)
                    TileBits(pendingTileFlags, x, y) |= 1u << shift;
            }
            TileBits(tileStates, x, y) = static_cast<unsigned short>(newStates);
        }
    }
}

void ExplorationMap::AccumulateInterpolatedTileMask(PackedGrid32x4* current, int originX, int originY,
    int endX, int endY, int clipX, int clipY, int clipEndX, int clipEndY, CVXFog* destination, int layerIndex)
{
    const int left = stl::max(originX, clipX);
    const int top = stl::max(originY, clipY);
    const int right = stl::min(endX, clipEndX);
    const int bottom = stl::min(endY, clipEndY);

    const NeighborTile rightTile = FindNeighborTile(*this, originX + TileSize, originY, layerIndex);
    const NeighborTile diagonalTile = FindNeighborTile(*this, originX + TileSize, originY + TileSize, layerIndex);
    const NeighborTile lowerTile = FindNeighborTile(*this, originX, originY + TileSize, layerIndex);

    const auto readIntensity = [&](int x, int y, bool pastRight, bool pastBottom) -> int
    {
        if (pastRight && pastBottom)
            return diagonalTile.GetIntensity(0, 0);
        if (pastRight)
            return rightTile.GetIntensity(0, y);
        if (pastBottom)
            return lowerTile.GetIntensity(x, 0);
        return ReadMaskCell(*current, x, y);
    };

    for (int x = left; x <= right; x += FogPixelSize)
    {
        for (int y = top; y <= bottom; y += FogPixelSize)
        {
            Point32 worldPosition(x, y);
            Point32 relativePosition;
            Point32 pixel;
            worldPosition.Subtract(&relativePosition, &destination->bufferOrigin)->Divide(&pixel, FogPixelSize);

            Point32 pixelOffset;
            Point32 pixelPosition;
            pixel.Multiply(&pixelOffset, FogPixelSize)->Add(&pixelPosition, &destination->bufferOrigin);

            const int tileX = pixelPosition.x - originX;
            const int tileY = pixelPosition.y - originY;
            const int nextX = tileX + MaskCellSize;
            const int nextY = tileY + MaskCellSize;
            const bool pastRight = nextX >= TileSize;
            const bool pastBottom = nextY >= TileSize;
            const int upperLeft = readIntensity(tileX, tileY, false, false) * FogUnitsPerIntensity;
            const int upperRight = readIntensity(nextX, tileY, pastRight, false) * FogUnitsPerIntensity;
            const int lowerRight = readIntensity(nextX, nextY, pastRight, pastBottom) * FogUnitsPerIntensity;
            const int lowerLeft = readIntensity(tileX, nextY, false, pastBottom) * FogUnitsPerIntensity;

            const int fractionX = tileX % MaskCellSize;
            const int upper = Interpolate(upperLeft, upperRight, fractionX, MaskCellSize);
            const int lower = Interpolate(lowerLeft, lowerRight, fractionX, MaskCellSize);
            const int fog = Interpolate(upper, lower, tileY % MaskCellSize, MaskCellSize);

            unsigned short& visibility =
                destination->visibilityWorkBuffer[destination->bufferStride * pixel.y + pixel.x];
            visibility = stl::min(visibility, static_cast<unsigned short>(fog));
        }
    }
}

void __stdcall ClearClippedExplorationMask(Rect32 rectangle, Rect32 clip, CVXFog* destination)
{
    rectangle = Rect32(
        stl::max(rectangle.left, clip.left) - destination->bufferOrigin.x,
        stl::max(rectangle.top, clip.top) - destination->bufferOrigin.y,
        stl::min(rectangle.right, clip.right) - destination->bufferOrigin.x,
        stl::min(rectangle.bottom, clip.bottom) - destination->bufferOrigin.y);
    const int firstColumn = rectangle.left / visibilityCellSpacing;
    const int columnCount = rectangle.right / visibilityCellSpacing - firstColumn + 1;
    if (columnCount <= 0)
    {
        return;
    }
    const int firstRow = rectangle.top / visibilityCellSpacing;
    const int lastRow = rectangle.bottom / visibilityCellSpacing;
    for (int row = firstRow; row <= lastRow; ++row)
    {
        unsigned short* cells = destination->visibilityWorkBuffer + destination->bufferStride * row + firstColumn;
        stl::fill_n(cells, columnCount, static_cast<unsigned short>(0));
    }
}

void ExplorationMap::AccumulateRegionMask(CVXFog* destination, Rect32 region, int layer)
{
    // The layer just past the last one has no stored states, so it reads as entirely unexplored.
    if (layer > LayerCount)
        return;

    const Rect32 covered = GetCoveringTileBounds(region, g_world->bounds);
    for (int x = covered.left; x < covered.right; x += RegionTileSize)
    {
        for (int y = covered.top; y < covered.bottom; y += RegionTileSize)
        {
            const Rect32 tile(x, y, x + RegionTileSize - 1, y + RegionTileSize - 1);
            const unsigned int state = ReadTileState(tileStates, x, y, layer);
            if (state == RegionTileUnexplored)
            {
                ClearClippedExplorationMask(tile, region, destination);
            }
            else if (state == RegionTilePartial)
            {
                const Point16 origin = {static_cast<short>(x), static_cast<short>(y)};
                ExplorationMaskGrid* mask = GetPartialTiles(layer)[origin];
                AccumulateInterpolatedTileMask(AsPackedGridPointer(mask), tile.left, tile.top, tile.right, tile.bottom,
                    region.left, region.top, region.right, region.bottom, destination, layer);
            }
        }
    }
}

void ExplorationMap::ExploreAll()
{
    updatePhase = 1;
    for (unsigned int x = 0; x < mapSize; x += ExplorationTileSize)
    {
        for (unsigned int y = 0; y < mapSize; y += ExplorationTileSize)
        {
            const unsigned int cell = (y >> 10) * tileStates.layout.rowStrideWords * 2 + (x >> 10);
            tileStates.data[cell] = ExplorationTileStateMask;
        }
    }
    for (unsigned int layer = 0; layer < ExplorationLayerCount; ++layer)
    {
        auto& tiles = PartialExplorationTiles(*this, layer);
        for (auto& entry : tiles)
            delete entry.second;
        tiles.clear();
    }
    const unsigned int bytes = (((pendingTileFlags.height << 4) >> 10) * pendingTileFlags.width) >> 13;
    FillMemory(pendingTileFlags.data, 0, bytes);
}

ThreadRecord* ExplorationMap::ProcessPendingTile(ThreadRecord* thread)
{
    const int startX = scanX;
    const int startY = scanY;
    unsigned int flags = ReadTileFlags(pendingTileFlags, scanX, scanY) >>
                         ((static_cast<unsigned int>(scanLayer) * kLayerFlagBits) & kWordShiftMask);
    for (;;)
    {
        while (flags != 0)
        {
            if ((flags & kLayerFlagMask) == 0)
            {
                flags >>= kLayerFlagBits;
                ++scanLayer;
                continue;
            }

            auto& tiles = PartialExplorationTiles(*this, scanLayer);
            const Point16 key = {static_cast<short>(scanX), static_cast<short>(scanY)};
            flags &= kLayerFlagMask;
            ExplorationMaskGrid* mask = tiles[key];
            const unsigned int unfilledCells = CountUnfilledMaskCells(*mask);
            if (unfilledCells == 0)
            {
                const Point32 position(scanX, scanY);
                Point16 eraseKey;
                eraseKey.AssignFromPoint32(&position);
                tiles.erase(eraseKey);
                delete mask;
                ReplaceLayerFlags(tileStates, scanX, scanY, scanLayer, kLayerFlagMask);
                flags &= ~kIncrementMaskFlag;
            }
            else if (unfilledCells <= kIncrementStartUnfilledCellLimit && MaskCornersAreUnfilled(*mask))
            {
                flags |= kIncrementMaskFlag;
            }

            if ((flags & kIncrementMaskFlag) != 0)
                IncrementMaskCells(*mask);

            ReplaceLayerFlags(pendingTileFlags, scanX, scanY, scanLayer, flags & ~kChangedMaskFlag);
            if (++scanLayer == kExplorationLayers)
            {
                scanLayer = 0;
                AdvanceTileScan(*this);
            }
            return CVXThreadable::RescheduleThread(thread, kTileUpdateDelay);
        }

        AdvanceTileScan(*this);
        flags = ReadTileFlags(pendingTileFlags, scanX, scanY);
        scanLayer = 0;
        if (flags != 0 || (scanX == startX && scanY == startY))
            return CVXThreadable::RescheduleThread(thread, kTileUpdateDelay);
    }
}

bool ExplorationMap::IsPointExplored(const Point32* point, unsigned int layer)
{
    if (layer >= ExplorationLayerCount)
        return true;
    const unsigned int state = (ReadExplorationState(tileStates, point->x, point->y) >> (layer * 2)) & 3;
    if (state == 0)
        return false;
    if (state == 3)
        return true;
    for (const auto& entry : PartialExplorationTiles(*this, layer))
    {
        const int originX = entry.first.x;
        const int originY = entry.first.y;
        const ExplorationMaskGrid& mask = *entry.second;
        if (point->x >= originX &&
            point->x < static_cast<int>(static_cast<unsigned int>(originX) + mask.width) &&
            point->y >= originY &&
            point->y < static_cast<int>(static_cast<unsigned int>(originY) + mask.height))
        {
            return ReadExplorationSample(mask, static_cast<unsigned int>(point->x) - originX,
                static_cast<unsigned int>(point->y) - originY) != 0;
        }
    }
    return false;
}

void ExplorationMap::PersistTileMask(CVXPersistStream* stream, int x, int y, unsigned int layer)
{
    const Point16 origin = {static_cast<short>(x), static_cast<short>(y)};
    stl::map<Point16, ExplorationMaskGrid*>& partialTiles = GetPartialTiles(layer);
    if (!stream->loading)
    {
        stream->SerializeObjectReference(partialTiles[origin], "explslot");
        return;
    }

    ExplorationMaskGrid* mask = new ExplorationMaskGrid(static_cast<unsigned int>(RegionTileSize));
    partialTiles.insert(stl::make_pair(origin, mask));
    stream->SerializeObjectReference(mask, "explslot");
}

void ExplorationMap::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Exploration");
    CVXThreadable::Persist(stream);
    stream->SerializeInt(reinterpret_cast<int*>(&mapSize), "dwsize");
    stream->SerializeObjectReference(&tileStates, "slotgrid");

    for (unsigned int x = 0; x < mapSize; x += ExplorationTileExtent)
    {
        for (unsigned int y = 0; y < mapSize; y += ExplorationTileExtent)
        {
            const unsigned int cellX = x / ExplorationTileExtent;
            const unsigned int cellY = y / ExplorationTileExtent;
            unsigned int states = tileStates.data[
                cellY * tileStates.layout.rowStrideWords * CellsPerStrideWord + cellX];
            for (int layer = 0; layer < PersistedExplorationLayerCount; ++layer)
            {
                if ((states & LayerStateMask) == PartialTileState)
                {
                    PersistTileMask(stream, x, y, layer);
                }
                states >>= LayerStateBits;
            }
        }
    }
}
