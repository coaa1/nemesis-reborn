#include "world/TerrainPassability.h"

#include "base/Geometry.h"
#include "editor/DecorationTool.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/deque.h"

namespace
{
const int TerrainSampleSpacing = 16;
const int TerrainTileSize = 64;
const int OccupancyReach = 1024;
const unsigned int WaterTerrainType = 13;
const unsigned int ShoreTerrainType = 12;
const int ProjectionYMultiplier = 181;
const int ProjectionYShift = 8;
const int ProjectedBottomInset = 255;
const int ProjectedBorderInset = 287;
const int BrushRadius = 4;
const int BrushRowStride = 21;

int ScaleProjectionY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * ProjectionYMultiplier) >> ProjectionYShift;
}

unsigned int ReadTerrainType(const PackedGrid64x8& grid, unsigned int x, unsigned int y)
{
    unsigned int word = grid.data[(y >> 6) * grid.rowStrideWords + (x >> 8)];
    return (word >> (((x >> 6) & 3) * 8)) & 255;
}

unsigned int& BlockingWord(SpatialBitGrid& grid, unsigned int x, unsigned int y)
{
    return grid.words[(y >> 4) * grid.wordsPerRow + (x >> 9)];
}

unsigned int BlockingMask(unsigned int x)
{
    return 1u << ((x >> 4) & 31);
}

Rect32 ClipToWorld(Rect32 rectangle)
{
    const Rect32& bounds = g_world->bounds;
    if (rectangle.left < bounds.left)
        rectangle.left = bounds.left;
    if (rectangle.top < bounds.top)
        rectangle.top = bounds.top;
    if (rectangle.right > bounds.right)
        rectangle.right = bounds.right;
    if (rectangle.bottom > bounds.bottom)
        rectangle.bottom = bounds.bottom;
    return rectangle;
}

struct TerrainOccupancyUpdate
{
    int marker;
    Rect32 bounds;
};

enum RectangleOverlap
{
    OverlapPartial = 1,
    OverlapInside = 2
};

constexpr int SpatialCellSize = 256;
constexpr unsigned int SpatialCellsPerRow = 128;
constexpr unsigned int EditorObstacleFlags = 0x00400000;
constexpr unsigned int GameObstacleFlags = 0x00c00000;
constexpr int FootprintCellSize = 16;
constexpr int FootprintOriginX = 1016;
constexpr int FootprintOriginY = 1032;

// Vertical foreshortening of the terrain projection, as a fraction of 256.
constexpr int ProjectionScale = 181;

constexpr int ProjectionShift = 8;

int ProjectVertical(int distance)
{
    return distance * ProjectionScale >> ProjectionShift;
}

bool AreBoundsUnset(const Rect32& bounds)
{
    return bounds.left == 1 && bounds.top == 1 && bounds.right == -1 && bounds.bottom == -1;
}

Rect32 Translate(const Rect32& rectangle, int dx, int dy)
{
    return Rect32(rectangle.left + dx, rectangle.top + dy, rectangle.right + dx, rectangle.bottom + dy);
}

void CollectCellObstacles(const SpatialObjectCell& cell, const Rect32& cellBounds, RectangleArea& area,
                                 unsigned int obstacleFlags, stl::deque<CVXMapObj*>& obstacles)
{
    const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
    if (overlap != OverlapPartial && overlap != OverlapInside)
    {
        return;
    }

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (overlap == OverlapPartial && !object->position.IsInside(&area.bounds))
        {
            continue;
        }
        if (object->dwFlags & obstacleFlags)
        {
            obstacles.push_back(object);
        }
    }
}

void CollectObstacles(const Rect32& bounds, unsigned int obstacleFlags, stl::deque<CVXMapObj*>& obstacles)
{
    RectangleArea area(bounds);
    Rect32 covered;
    area.CopyViewBounds(&covered);
    covered.Intersect(&g_world->bounds);

    const int firstColumn = covered.left / SpatialCellSize;
    const int lastColumn = covered.right / SpatialCellSize;
    const unsigned int firstRow = covered.top / SpatialCellSize;
    const unsigned int lastRow = covered.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const SpatialObjectCell* rowCells = g_world->cells + row * SpatialCellsPerRow;
        const int top = row * SpatialCellSize;
        Rect32 cellBounds(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                          top + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            const SpatialObjectCell& cell = rowCells[column];
            if (cell.objectFlags & obstacleFlags)
            {
                CollectCellObstacles(cell, cellBounds, area, obstacleFlags, obstacles);
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

bool IsFootprintCellOccupied(const SpatialBitGrid& mask, unsigned int x, unsigned int y)
{
    const unsigned int column = x / FootprintCellSize;
    const unsigned int row = y / FootprintCellSize;
    return (mask.words[row * mask.wordsPerRow + column / 32] >> (column % 32)) & 1;
}

bool IsFootprintEdge(SpatialBitGrid& mask, const Rect32& limits, int x, int y)
{
    // The lower limit follows x rather than y; placement results depend on it.
    const int lastSampleY = x + FootprintCellSize;
    if (x - FootprintCellSize < limits.left || x + FootprintCellSize > limits.right ||
        y - FootprintCellSize < limits.top || lastSampleY > limits.bottom)
    {
        return true;
    }

    for (int sampleY = y - FootprintCellSize; sampleY <= lastSampleY; sampleY += FootprintCellSize)
    {
        for (int sampleX = x - FootprintCellSize; sampleX < x + FootprintCellSize; sampleX += FootprintCellSize)
        {
            SpatialBitReference buffer;
            const SpatialBitReference* cell = mask.GetBitReference(&buffer, sampleX, sampleY);
            if (!((*cell->word >> (cell->bitIndex % 32)) & 1))
            {
                return true;
            }
        }
    }
    return false;
}

constexpr int kSampleSpacing = 16;
constexpr int kObjectClearance = 8;

bool IsMaskCellSet(const SpatialBitGrid& grid, int x, int y)
{
    const unsigned int wordIndex =
        (static_cast<unsigned int>(y) >> 4) * grid.wordsPerRow +
        (static_cast<unsigned int>(x) >> 9);
    const unsigned int bit = (static_cast<unsigned int>(x) >> 4) & 31;
    return ((grid.words[wordIndex] >> bit) & 1) != 0;
}
}

void ApplyEntityOccupancyToTerrain(MapResourceData* entity, int worldX, int worldY,
                                  int left, int top, int right, int bottom)
{
    SpatialBitGrid* destination = &g_world->coverageGrid;
    Rect32 clip(left, top, right, bottom);
    if (!entity || !entity->occupiedCellMask)
        return;

    Rect32 uncomputedBounds(1, 1, -1, -1);
    if (entity->occupiedBounds.Equals(&uncomputedBounds))
        entity->UpdateOccupiedBounds();
    Rect32 bounds = entity->occupiedBounds;
    const Rect32& worldBounds = g_world->bounds;
    Rect32 projectedBounds;
    ScaleRectYForProjection(&projectedBounds, worldBounds.left, worldBounds.top,
                            worldBounds.right, worldBounds.bottom);
    projectedBounds.bottom -= ProjectedBottomInset;
    projectedBounds.Inflate(0, 0, -32, -32);

    Point32 origin;
    ProjectWorldPosition(&origin, worldX, worldY);
    int previousY = 0;
    for (int x = bounds.left; x <= bounds.right; x += TerrainSampleSpacing)
    {
        bool connected = false;
        int negativeY = -bounds.top;
        for (int y = bounds.top; y <= bounds.bottom; y += TerrainSampleSpacing, negativeY -= TerrainSampleSpacing)
        {
            SpatialBitReference sourceStorage;
            SpatialBitReference* source = entity->occupiedCellMask->GetBitReference(&sourceStorage, x, y);
            if (((*source->word >> (source->bitIndex & 31)) & 1) == 0)
            {
                connected = false;
                continue;
            }

            Point32 input = {x, negativeY};
            Point32 offset = {1016, -1032};
            Point32 adjusted;
            input.Subtract(&adjusted, &offset);
            Point32 projectionStorage;
            Point32* projection = ScalePointYForProjection(&projectionStorage, adjusted.x, adjusted.y);
            Point32 translated;
            origin.Add(&translated, projection);
            translated.ClampToRect(&projectedBounds);
            Point32 target;
            UnprojectTerrainPoint(&target, translated.x, translated.y);
            if (!target.IsInside(&clip))
                continue;

            SpatialBitReference targetStorage;
            SpatialBitReference* targetBit = destination->GetBitReference(&targetStorage, target.x, target.y);
            volatile unsigned int& targetWord = *targetBit->word;
            targetWord &= ~(1u << (targetBit->bitIndex & 31));
            targetWord |= 1u << (targetBit->bitIndex & 31);
            if (connected)
            {
                for (int fillY = target.y; fillY <= previousY; fillY += TerrainSampleSpacing)
                {
                    SpatialBitReference fillStorage;
                    SpatialBitReference* fill = destination->GetBitReference(&fillStorage, target.x, fillY);
                    fill->Assign(1);
                }
            }
            connected = true;
            previousY = target.y;
        }
    }
}

__declspec(noinline) Point32* __stdcall ScalePointYForProjection(Point32* result, int x, int y)
{
    result->x = x;
    result->y = ScaleProjectionY(y);
    return result;
}

__declspec(noinline) Rect32* __stdcall ScaleRectYForProjection(Rect32* result, int left, int top, int right, int bottom)
{
    result->left = left;
    result->top = ScaleProjectionY(top);
    result->right = right;
    result->bottom = ScaleProjectionY(bottom);
    return result;
}

void RebuildTerrainBlockingInRect(int left, int top, int right, int bottom)
{
    Rect32 changed = ClipToWorld(Rect32(left, top, right, bottom));
    for (int x = changed.left; x <= changed.right; x += TerrainSampleSpacing)
    {
        unsigned int mask = ~BlockingMask(x);
        for (int y = changed.top; y <= changed.bottom; y += TerrainSampleSpacing)
            BlockingWord(g_world->coverageGrid, x, y) &= mask;
    }
    UpdateTerrainBlocking(changed.left, changed.top, changed.right, changed.bottom);
    Rect32 expanded = ClipToWorld(Rect32(changed.left - OccupancyReach, changed.top - OccupancyReach,
                                        changed.right + OccupancyReach, changed.bottom + OccupancyReach));
    TerrainOccupancyUpdate update = {-1, changed};
    {
        RectangleArea query(expanded);
        g_world->ApplyOccupancyInQueryRectangle(&query, &update);
    }
    int startX = expanded.left - expanded.left % TerrainTileSize;
    int startY = expanded.top - expanded.top % TerrainTileSize;
    for (int x = startX; x <= expanded.right; x += TerrainTileSize)
    {
        for (int y = startY; y <= expanded.bottom; y += TerrainTileSize)
        {
            const PackedGrid64x16& grid = g_world->decorGrid;
            unsigned int decor = (grid.cells[(static_cast<unsigned int>(y) >> 6) * grid.rowStride +
                                             (static_cast<unsigned int>(x) >> 7)] >>
                                  (((static_cast<unsigned int>(x) >> 6) & 1) * 16)) & 65535;
            if (!decor)
                continue;
            Point32 position = {x, y};
            Point32 offset;
            Point32* decorOffset = GetDecorPositionOffset(&offset, decor);
            position.Offset(decorOffset);
            MapResourceData* resource = g_decorEntityResourceIds[decor & 255];
            if (resource)
            {
                const Rect32& bounds = g_world->bounds;
                ApplyEntityOccupancyToTerrain(resource, position.x, position.y,
                                              bounds.left, bounds.top, bounds.right, bounds.bottom);
            }
        }
    }
    BlockMapBorders();
}

void RebuildTerrainBlockingForObject(void* objectData, int offsetX, int offsetY)
{
    MapResourceData* object = static_cast<MapResourceData*>(objectData);
    if (!object || !object->occupiedCellMask)
        return;
    Rect32 storage;
    const Rect32* bounds = object->GetTerrainOccupancyBounds(&storage);
    RebuildTerrainBlockingInRect(bounds->left + offsetX, bounds->top + offsetY,
                                bounds->right + offsetX, bounds->bottom + offsetY);
}

unsigned int BlockMapBorders()
{
    Rect32 bounds = g_world->bounds;
    int top = ScaleProjectionY(bounds.top);
    int bottom = ScaleProjectionY(bounds.bottom) - ProjectedBorderInset;
    for (unsigned int y = 0; y < g_world->coverageGrid.height; y += TerrainSampleSpacing)
    {
        BlockingWord(g_world->coverageGrid, 0, y) |= 1u;
        BlockingWord(g_world->coverageGrid, 0, y) |= 2u;
        unsigned int x = g_world->coverageGrid.width - TerrainSampleSpacing;
        unsigned int& rightWord = BlockingWord(g_world->coverageGrid, x, y);
        rightWord = (rightWord & ~BlockingMask(x)) | BlockingMask(x);
        x = g_world->coverageGrid.width - 2 * TerrainSampleSpacing;
        unsigned int& innerWord = BlockingWord(g_world->coverageGrid, x, y);
        innerWord = (innerWord & ~BlockingMask(x)) | BlockingMask(x);
    }
    unsigned int width = g_world->coverageGrid.width;
    if (!width)
        return reinterpret_cast<unsigned int>(g_world);
    for (unsigned int x = 0; x < width; x += TerrainSampleSpacing)
    {
        Point32 upper;
        UnprojectTerrainPoint(&upper, x, top);
        upper.y += (static_cast<unsigned int>(-TerrainSampleSpacing - upper.y) & TerrainSampleSpacing);
        int end = upper.y + 3 * TerrainSampleSpacing;
        for (int y = 0; y < end; y += TerrainSampleSpacing)
        {
            unsigned int& word = BlockingWord(g_world->coverageGrid, x, y);
            word = (word & ~BlockingMask(x)) | BlockingMask(x);
        }
        Point32 lowerStorage;
        Point32* lower = UnprojectTerrainPoint(&lowerStorage, x, bottom);
        upper = *lower;
        upper.y -= static_cast<unsigned int>(upper.y) & TerrainSampleSpacing;
        for (int y = upper.y - 2 * TerrainSampleSpacing;
             y < static_cast<int>(g_world->coverageGrid.height); y += TerrainSampleSpacing)
        {
            unsigned int& word = BlockingWord(g_world->coverageGrid, x, y);
            word = (word & ~BlockingMask(x)) | BlockingMask(x);
        }
        width = g_world->coverageGrid.width;
    }
    return width;
}

void ApplyTerrainDecorBlocking(unsigned int decorCode, int x, int y)
{
    const Point32& offset = g_decorPositionOffsets[decorCode >> 8];
    x += offset.x;
    y += offset.y;
    MapResourceData* resource = g_decorEntityResourceIds[decorCode & 255];
    if (resource)
    {
        const Rect32& bounds = g_world->bounds;
        ProjectOccupiedMaskOntoTerrain(resource, x, y, bounds.left, bounds.top, bounds.right, bounds.bottom,
                                       &g_world->coverageGrid);
    }
}

int IsTerrainTypeBoundary(int x, int y, unsigned int terrainType)
{
    const PackedGrid64x8& grid = g_world->terrainView->terrainGrid;
    unsigned int snappedX = static_cast<unsigned int>(x) - static_cast<unsigned int>(x % 16) + 32;
    unsigned int snappedY = static_cast<unsigned int>(y) - static_cast<unsigned int>(y % 16) + 32;
    int offsetX = static_cast<int>(snappedX) % TerrainTileSize;
    int offsetY = static_cast<int>(snappedY) % TerrainTileSize;
    unsigned int baseX = snappedX - offsetX;
    unsigned int baseY = snappedY - offsetY;
    bool left = offsetX == 0;
    bool top = offsetY == 0;
    bool right = offsetX == 48;
    bool bottom = offsetY == 48;
    if (!left && !top && !right && !bottom)
        return false;

    int column = static_cast<int>(snappedX) / TerrainTileSize;
    int row = static_cast<int>(snappedY) / TerrainTileSize;
    bool hasLeft = column > 0;
    bool hasTop = row > 0;
    bool hasRight = column < g_world->bounds.right / TerrainTileSize;
    bool hasBottom = row < g_world->bounds.bottom / TerrainTileSize;
    bool horizontalMatches = true;
    bool verticalMatches = true;
    bool diagonalMatches = true;
    if (left)
    {
        if (top && hasLeft && hasTop)
            diagonalMatches = ReadTerrainType(grid, baseX - TerrainTileSize, baseY - TerrainTileSize) == terrainType;
        if (bottom && hasLeft && hasBottom)
            diagonalMatches = ReadTerrainType(grid, baseX - TerrainTileSize, baseY + TerrainTileSize) == terrainType;
    }
    if (right)
    {
        if (top && hasRight && hasTop)
            diagonalMatches = ReadTerrainType(grid, baseX + TerrainTileSize, baseY - TerrainTileSize) == terrainType;
        if (bottom && hasRight && hasBottom)
            diagonalMatches = ReadTerrainType(grid, baseX + TerrainTileSize, baseY + TerrainTileSize) == terrainType;
    }
    if (left && hasLeft)
        horizontalMatches = ReadTerrainType(grid, baseX - TerrainTileSize, baseY) == terrainType;
    if (top && hasTop)
        verticalMatches = ReadTerrainType(grid, baseX, baseY - TerrainTileSize) == terrainType;
    if (right && hasRight)
        horizontalMatches = ReadTerrainType(grid, baseX + TerrainTileSize, baseY) == terrainType;
    if (bottom && hasBottom)
        verticalMatches = ReadTerrainType(grid, baseX, baseY + TerrainTileSize) == terrainType;
    return !(horizontalMatches && verticalMatches && diagonalMatches);
}

void UpdateTerrainBlocking(int left, int top, int right, int bottom)
{
    World* world = g_world;
    if (left < world->bounds.left)
        left = world->bounds.left;
    if (top < world->bounds.top)
        top = world->bounds.top;
    if (right > world->bounds.right)
        right = world->bounds.right;
    if (bottom > world->bounds.bottom)
        bottom = world->bounds.bottom;
    const Point32 neighbors[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, 1}, {-1, -1}, {1, -1}, {1, 1}};
    for (int x = left; x <= right; x += TerrainSampleSpacing)
    {
        if (x + 32 >= world->bounds.right - world->bounds.left + 1)
            return;
        for (int y = top; y <= bottom; y += TerrainSampleSpacing)
        {
            if (y + 32 >= world->bounds.bottom - world->bounds.top + 1)
                break;
            unsigned int type = ReadTerrainType(world->terrainView->terrainGrid, x + 32, y + 32);
            unsigned int mask = BlockingMask(x);
            unsigned int shift = (static_cast<unsigned int>(x) >> 4) & 31;
            unsigned int& word = BlockingWord(world->coverageGrid, x, y);
            word = (word & ~mask) | ((g_game->terrainLayers[type].passable == 0 ? 1u : 0u) << shift);
            if (g_game->terrainLayers[type].passableWater)
            {
                world = g_world;
                unsigned int& boundaryWord = BlockingWord(world->coverageGrid, x, y);
                unsigned int blocked = IsTerrainTypeBoundary(x, y, WaterTerrainType);
                boundaryWord = (boundaryWord & ~mask) | (blocked << shift);
                world = g_world;
                continue;
            }

            world = g_world;
            if ((BlockingWord(world->coverageGrid, x, y) & mask) != 0)
                continue;
            PackedGrid64x8* tiles = &world->terrainView->terrainGrid;
            unsigned int found = 0;
            PackedGridCellReference tileStorage;
            for (int index = 0; index < 8; ++index)
            {
                int neighborX = x + neighbors[index].x * TerrainSampleSpacing;
                int neighborY = y + neighbors[index].y * TerrainSampleSpacing;
                if (neighborX < 0 || neighborY < 0 ||
                    neighborX >= world->bounds.right - 33 || neighborY >= world->bounds.bottom - 33)
                    continue;
                PackedGridCellReference* tile = tiles->GetCellLocation(&tileStorage, neighborX + 32, neighborY + 32);
                bool matches = static_cast<unsigned char>(*tile->word >> (tile->bitOffset & 31)) == WaterTerrainType;
                world = g_world;
                if (matches)
                {
                    found = 1;
                    break;
                }
            }
            SpatialBitReference flagStorage;
            SpatialBitReference* flag = world->coverageGrid.GetBitReference(&flagStorage, x, y);
            *flag->word &= ~(1u << (flag->bitIndex & 31));
            *flag->word |= found << (flag->bitIndex & 31);
            world = g_world;
        }
    }
}

int IsSurroundedByTerrainTypes12Or13(int x, int y)
{
    Rect32 area(0, 0, 511, 511);
    area.Offset(static_cast<unsigned int>(x) - 255u, static_cast<unsigned int>(y) - 255u);
    World* world = g_world;
    for (int dx = -BrushRadius; dx <= BrushRadius; ++dx)
    {
        unsigned int sampleX = static_cast<unsigned int>(x) + dx * TerrainTileSize;
        unsigned int sampleY = static_cast<unsigned int>(y) - BrushRadius * TerrainTileSize;
        for (int dy = -BrushRadius; dy <= BrushRadius; ++dy, sampleY += TerrainTileSize)
        {
            if (dx == 0 && dy == 0)
                continue;
            if (static_cast<int>(sampleX) < world->bounds.left || static_cast<int>(sampleX) > world->bounds.right ||
                static_cast<int>(sampleY) < world->bounds.top || static_cast<int>(sampleY) > world->bounds.bottom)
                continue;
            if (g_decorBrushDistances[dx * BrushRowStride + dy] > BrushRadius)
                continue;
            unsigned int type = ReadTerrainType(world->terrainView->terrainGrid, sampleX, sampleY);
            if (type != ShoreTerrainType && type != WaterTerrainType)
                return false;
        }
    }
    return true;
}

int IsNearTerrainType13Boundary(unsigned int x, unsigned int y)
{
    unsigned int type = ReadTerrainType(g_world->terrainView->terrainGrid, x, y);
    if (type == WaterTerrainType)
        return !IsSurroundedByTerrainTypes12Or13(x, y);
    Rect32 area(0, 0, 511, 511);
    area.Offset(x - 255u, y - 255u);
    World* world = g_world;
    for (int dx = -BrushRadius; dx <= BrushRadius; ++dx)
    {
        unsigned int sampleX = x + dx * TerrainTileSize;
        unsigned int sampleY = y - BrushRadius * TerrainTileSize;
        for (int dy = -BrushRadius; dy <= BrushRadius; ++dy, sampleY += TerrainTileSize)
        {
            if (dx == 0 && dy == 0)
                continue;
            if (static_cast<int>(sampleX) < world->bounds.left || static_cast<int>(sampleX) > world->bounds.right ||
                static_cast<int>(sampleY) < world->bounds.top || static_cast<int>(sampleY) > world->bounds.bottom)
                continue;
            if (g_decorBrushDistances[dx * BrushRowStride + dy] > BrushRadius)
                continue;
            if (ReadTerrainType(world->terrainView->terrainGrid, sampleX, sampleY) == WaterTerrainType)
                return true;
        }
    }
    return false;
}

int CanPlaceResourceFootprint(EntityResource* resource, int offsetX, int offsetY)
{
    MapResourceData* footprint = reinterpret_cast<MapResourceData*>(resource);
    if (!footprint || !footprint->occupiedCellMask)
    {
        return 1;
    }
    if (AreBoundsUnset(footprint->occupiedBounds))
    {
        footprint->UpdateOccupiedBounds();
    }

    const Rect32 limits = footprint->occupiedBounds;
    const unsigned int obstacleFlags = g_editorMode ? EditorObstacleFlags : GameObstacleFlags;
    stl::deque<CVXMapObj*> obstacles;
    CollectObstacles(Translate(footprint->GetTerrainOccupancyBounds(), offsetX, offsetY), obstacleFlags, obstacles);

    Point32 origin(offsetX, offsetY);
    const int height = g_world->SampleHeight(&origin);
    origin.y = ProjectVertical(origin.y) - height;

    Point32 previous;
    for (int x = limits.left; x <= limits.right; x += FootprintCellSize)
    {
        bool hasPrevious = false;
        for (int y = limits.top; y <= limits.bottom; y += FootprintCellSize)
        {
            SpatialBitGrid& mask = *footprint->occupiedCellMask;
            if (!IsFootprintCellOccupied(mask, x, y))
            {
                hasPrevious = false;
                continue;
            }

            const bool isEdge = IsFootprintEdge(mask, limits, x, y);
            Point32 projected(x - FootprintOriginX + origin.x, ProjectVertical(FootprintOriginY - y) + origin.y);
            projected.ClampToRect(&g_mapView->projectedMapBounds);
            Point32 current;
            UnprojectTerrainPoint(&current, projected.x, projected.y);
            if (!current.IsInside(&g_world->bounds))
            {
                continue;
            }
            if (!IsPlacementSampleClear(&current, isEdge, &obstacles))
            {
                return 0;
            }

            // Steep terrain spreads neighbouring samples apart, so the gap between them is tested too.
            if (hasPrevious && abs(current.y - previous.y) > FootprintCellSize)
            {
                Point32 sum;
                Point32 midpoint;
                const Point32* middle = current.Add(&sum, &previous)->Divide(&midpoint, 2);
                if (!IsPlacementSampleClear(middle, isEdge, &obstacles))
                {
                    return 0;
                }
            }
            hasPrevious = true;
            previous = current;
        }
    }
    return 1;
}

bool IsPlacementSampleClear(const Point32* position, bool edgeSample, const stl::deque<CVXMapObj*>* objects)
{
    if (edgeSample)
    {
        SpatialBitReference reference;
        g_world->coverageGrid.GetBitReference(&reference, position->x, position->y);
        return ((*reference.word >> (reference.bitIndex & 31)) & 1) == 0;
    }

    const int centerX = position->x;
    const int centerY = position->y;
    World* world = g_world;
    int left = centerX - kSampleSpacing;
    int top = centerY - kSampleSpacing;
    int right = centerX + kSampleSpacing;
    int bottom = centerY + kSampleSpacing;
    if (left < world->bounds.left)
    {
        right += world->bounds.left - left;
        left = world->bounds.left;
    }
    if (right > world->bounds.right)
    {
        left += world->bounds.right - right;
        right = world->bounds.right;
    }
    if (top < world->bounds.top)
    {
        bottom += world->bounds.top - top;
        top = world->bounds.top;
    }
    if (bottom > world->bounds.bottom)
    {
        top += world->bounds.bottom - bottom;
        bottom = world->bounds.bottom;
    }

    for (int x = left; x <= right; x += kSampleSpacing)
    {
        for (int y = top; y <= bottom; y += kSampleSpacing)
        {
            if (IsMaskCellSet(world->coverageGrid, x, y))
            {
                return false;
            }
        }
    }

    for (const CVXMapObj* object : *objects)
    {
        if (object->position.x >= centerX - kObjectClearance &&
            object->position.x <= centerX + kObjectClearance &&
            object->position.y >= centerY - kObjectClearance &&
            object->position.y <= centerY + kObjectClearance)
        {
            return false;
        }
    }
    return true;
}
