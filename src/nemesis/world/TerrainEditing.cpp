#include "world/TerrainEditing.h"

#include "base/Geometry.h"
#include "editor/DecorationTool.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/PointVisibility.h"
#include "world/RandomMapGenerator.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRenderer.h"
#include "world/World.h"

#include "stl/algorithm.h"

namespace
{
const int BlurSampleLimit = 60000;
const int SampleSpacing = 32;
const int CellSpacing = 64;
const unsigned int SamplesPerWord = 4;
const unsigned int BitsPerSample = 8;
const unsigned int SampleMask = 255;
const int BrushRadius = 384;
const int BrushFalloff = 20;
const int LineStep = 150;
const int CenterScatter = 80;
const int OuterScatter = 350;
const int ScatterCount = 8;
const int EditRowStride = 1024;
const int PropagationMargin = 160;
const unsigned int ChangedCell = 6;
const int DistanceRadius = 10;
const int DistanceWidth = 21;
const int MaxSquaredDistance = 200;

unsigned int ReadSample(const PackedGrid32x8& grid, unsigned int x, unsigned int y)
{
    const unsigned int column = x / SampleSpacing;
    const unsigned int row = y / SampleSpacing;
    const unsigned int shift = column % SamplesPerWord * BitsPerSample;
    return (grid.data[row * grid.rowStrideWords + column / SamplesPerWord] >> shift) & SampleMask;
}

void WriteSample(PackedGrid32x8& grid, unsigned int x, unsigned int y, unsigned int value)
{
    const unsigned int column = x / SampleSpacing;
    const unsigned int row = y / SampleSpacing;
    unsigned int& word = grid.data[row * grid.rowStrideWords + column / SamplesPerWord];
    const unsigned int shift = column % SamplesPerWord * BitsPerSample;
    word = (word & ~(SampleMask << shift)) | (value << shift);
}

const int HeightCellSize = 32;
const int TerrainCellSize = 64;
const int HeightEditRowLength = 1024;
const int TerrainNeighborRadius = 4;
const int NoRedrawBoundary = -1;

enum TerrainLayer
{
    ShoreRocksLayer = 11,
    ShallowWaterLayer = 12,
    DeepWaterLayer = 13
};

template<class Grid>
static unsigned int ReadGridByte(const Grid& grid, unsigned int x, unsigned int y, unsigned int cellShift)
{
    const unsigned int column = x >> cellShift;
    const unsigned int row = y >> cellShift;
    const unsigned int shift = (column & 3) * 8;
    return (grid.data[row * grid.rowStrideWords + (column >> 2)] >> shift) & 0xffu;
}

template<class Grid>
static void WriteGridByte(Grid& grid, unsigned int x, unsigned int y,
                          unsigned int cellShift, unsigned int value)
{
    const unsigned int column = x >> cellShift;
    const unsigned int row = y >> cellShift;
    const unsigned int shift = (column & 3) * 8;
    unsigned int& word = grid.data[row * grid.rowStrideWords + (column >> 2)];
    word = (word & ~(0xffu << shift)) | (value << shift);
}

void ClampTerrainEditRectangle(Rect32& rectangle, const Rect32& bounds)
{
    rectangle.left = stl::max(rectangle.left, bounds.left);
    rectangle.top = stl::max(rectangle.top, bounds.top);
    rectangle.right = stl::min(rectangle.right, bounds.right);
    rectangle.bottom = stl::min(rectangle.bottom, bounds.bottom);
}

void IncludeTerrainEditRectangle(Rect32& area, const Rect32& affected)
{
    if (area.left > area.right || area.top > area.bottom)
    {
        area = affected;
        return;
    }
    area.left = stl::min(area.left, affected.left);
    area.top = stl::min(area.top, affected.top);
    area.right = stl::max(area.right, affected.right);
    area.bottom = stl::max(area.bottom, affected.bottom);
}

void AdjustNearbyTerrainTypes(unsigned int cellX, unsigned int cellY)
{
    World* world = g_world;
    unsigned int neighborX = cellX - TerrainNeighborRadius * TerrainCellSize;
    for (int dx = -TerrainNeighborRadius; dx <= TerrainNeighborRadius; ++dx, neighborX += TerrainCellSize)
    {
        if (static_cast<int>(neighborX) < 0)
            continue;
        world = g_world;
        if (static_cast<int>(neighborX) >= world->bounds.right - world->bounds.left + 1)
            break;
        unsigned int neighborY = cellY - TerrainNeighborRadius * TerrainCellSize;
        for (int dy = -TerrainNeighborRadius; dy <= TerrainNeighborRadius; ++dy, neighborY += TerrainCellSize)
        {
            if (static_cast<int>(neighborY) < 0)
                continue;
            if (static_cast<int>(neighborY) >= world->bounds.bottom - world->bounds.top + 1)
                break;
            if (ReadGridByte(world->terrainView->terrainGrid, neighborX, neighborY, 6) == DeepWaterLayer)
            {
                if (!IsSurroundedByWater(static_cast<int>(neighborX), static_cast<int>(neighborY)))
                    WriteGridByte(g_world->terrainView->terrainGrid, neighborX, neighborY, 6, ShallowWaterLayer);
            }
            world = g_world;
        }
    }
}

enum
{
    TerrainSampleSpacing = 32,
    TerrainEditRowStride = 1024,
    TerrainMaximumHeightDifference = 20,
    TerrainEditMargin = 160,
    TerrainFixedSample = 1,
    TerrainAdjustedSample = 255,
    TerrainFixedSampleRetryLimit = 32,
    TerrainDecorSpacing = 64,
    TerrainDecorBitsPerSample = 16,
    TerrainDecorSampleMask = (1u << TerrainDecorBitsPerSample) - 1,
    TerrainDecorSamplesPerWord = 2,
    TerrainHeightBitsPerSample = 8,
    TerrainHeightSamplesPerWord = 4
};

bool ConstrainTerrainNeighbor(int neighborIndex, int height, int coordinate,
                                    int& boundary, bool minimumBoundary, bool canChange)
{
    const int neighborHeight = g_terrainHeightEditValues[neighborIndex];
    const int difference = height - neighborHeight;
    if (difference <= TerrainMaximumHeightDifference && difference >= -TerrainMaximumHeightDifference)
        return false;

    if (canChange)
    {
        if (minimumBoundary ? coordinate < boundary : coordinate > boundary)
            boundary = coordinate;
        g_terrainHeightEditValues[neighborIndex] = static_cast<unsigned char>(
            height + (difference > 0 ? -TerrainMaximumHeightDifference : TerrainMaximumHeightDifference));
        g_terrainHeightEditMask[neighborIndex] = TerrainAdjustedSample;
    }
    g_terrainHeightUpdateQueue->push_front(neighborIndex);
    return true;
}

void MarkTerrainHeightEdits(int left, int top, int right, int bottom, unsigned char height,
                                   unsigned char* values, unsigned char* marked)
{
    const int firstY = top / TerrainSampleSpacing;
    const int lastY = bottom / TerrainSampleSpacing;
    const int lastX = right / TerrainSampleSpacing;
    for (int x = left / TerrainSampleSpacing; x <= lastX; ++x)
    {
        for (int y = firstY; y <= lastY; ++y)
        {
            values[y * TerrainEditRowStride + x] = height;
            marked[y * TerrainEditRowStride + x] = TerrainFixedSample;
        }
    }
}

void QueueTerrainHeightEdits(Rect32* affected)
{
    g_terrainHeightUpdateQueue->clear();
    for (int x = affected->left / TerrainSampleSpacing; x <= affected->right / TerrainSampleSpacing; ++x)
    {
        for (int y = affected->top / TerrainSampleSpacing; y <= affected->bottom / TerrainSampleSpacing; ++y)
        {
            int index = y * TerrainEditRowStride + x;
            g_terrainHeightUpdateQueue->push_front(index);
        }
    }

}
}

void ApplyTerrainGradientBrush(int centerX, int centerY, int strength, World* terrain)
{
    if (!terrain)
        terrain = g_world;
    const int left = stl::max(terrain->bounds.left, centerX - BrushRadius);
    const int top = stl::max(terrain->bounds.top, centerY - BrushRadius);
    const int right = stl::min(terrain->bounds.right, centerX + BrushRadius);
    const int bottom = stl::min(terrain->bounds.bottom, centerY + BrushRadius);
    for (int y = top; y < bottom; y += SampleSpacing)
    {
        const int distanceY = centerY >= y ? centerY - y : y - centerY;
        for (int x = left; x < right; x += SampleSpacing)
        {
            const int distanceX = centerX >= x ? centerX - x : x - centerX;
            const int value = strength - (distanceX + distanceY) / SampleSpacing * BrushFalloff;
            PackedGrid32x8& heights = terrain->terrainView->heightGrid;
            if (static_cast<int>(ReadSample(heights, x, y)) < value)
                WriteSample(heights, x, y, value);
        }
    }
}

void MarkChangedTerrainGridCells(const PackedGrid32x8* first, const PackedGrid32x8* second, World* terrain)
{
    const int width = terrain->bounds.right - terrain->bounds.left + 1;
    const int height = terrain->bounds.bottom - terrain->bounds.top + 1;
    for (int x = 0; x < width; x += CellSpacing)
    {
        for (int y = 0; y < height; y += CellSpacing)
        {
            if (ReadSample(*first, x, y) == ReadSample(*second, x, y) &&
                ReadSample(*first, x + SampleSpacing, y + SampleSpacing) ==
                ReadSample(*second, x + SampleSpacing, y + SampleSpacing))
                continue;
            PackedGrid64x8& dirtyCells = terrain->terrainView->terrainGrid;
            const unsigned int column = static_cast<unsigned int>(x) / CellSpacing;
            const unsigned int row = static_cast<unsigned int>(y) / CellSpacing;
            unsigned int& word = dirtyCells.data[row * dirtyCells.rowStrideWords + column / SamplesPerWord];
            const unsigned int shift = column % SamplesPerWord * BitsPerSample;
            word = (word & ~(SampleMask << shift)) | (ChangedCell << shift);
        }
    }
}

void SnapshotTerrainGrid(World* terrain)
{
    if (!terrain)
        terrain = g_world;
    g_terrainGridSnapshot = new PackedGrid32x8(
        terrain->bounds.right - terrain->bounds.left + 1,
        terrain->bounds.bottom - terrain->bounds.top + 1);
    const unsigned int byteCount =
        ((((g_terrainGridSnapshot->height << 3) >> 5) * g_terrainGridSnapshot->width) >> 8);
    const unsigned char* source = reinterpret_cast<const unsigned char*>(terrain->terrainView->heightGrid.data);
    unsigned char* destination = reinterpret_cast<unsigned char*>(g_terrainGridSnapshot->data);
    stl::copy(source, source + byteCount, destination);
}

void ApplyScatteredTerrainGradient(
    int startX, int startY, int startStrength, int endX, int endY, int endStrength)
{
    const int deltaX = static_cast<int>(static_cast<unsigned int>(endX) - startX);
    const int deltaY = static_cast<int>(static_cast<unsigned int>(endY) - startY);
    const int distance = IntegerSquareRoot(
        static_cast<unsigned int>(deltaX) * deltaX + static_cast<unsigned int>(deltaY) * deltaY);
    const int stepX = static_cast<int>(static_cast<unsigned int>(deltaX) * LineStep) / distance;
    const int stepY = static_cast<int>(static_cast<unsigned int>(deltaY) * LineStep) / distance;
    const int stepStrength = static_cast<int>(
        (static_cast<unsigned int>(endStrength) - startStrength) * LineStep) / distance;
    int yOffset = 0;
    int strength = startStrength;
    for (int count = distance / LineStep; count > 0; --count)
    {
        const int centerY = startY + yOffset;
        int offsetY = g_game->randomGenerators[0].NextInt(-CenterScatter, CenterScatter);
        int offsetX = g_game->randomGenerators[0].NextInt(-CenterScatter, CenterScatter);
        ApplyTerrainGradientBrush(startX + offsetX, centerY + offsetY, strength, nullptr);
        for (int scatter = 0; scatter < ScatterCount; ++scatter)
        {
            offsetY = g_game->randomGenerators[0].NextInt(-OuterScatter, OuterScatter);
            offsetX = g_game->randomGenerators[0].NextInt(-OuterScatter, OuterScatter);
            const unsigned int radius = IntegerSquareRoot(
                static_cast<unsigned int>(offsetX) * offsetX + static_cast<unsigned int>(offsetY) * offsetY);
            const int scatteredStrength = strength - static_cast<unsigned int>(strength) * radius /
                (2 * OuterScatter);
            ApplyTerrainGradientBrush(startX + offsetX, centerY + offsetY, scatteredStrength, nullptr);
        }
        yOffset += stepY;
        strength += stepStrength;
        startX += stepX;
    }
}

void FinishTerrainGridUpdate(World* terrain)
{
    if (!terrain)
        terrain = g_world;
    MarkChangedTerrainGridCells(g_terrainGridSnapshot, &terrain->terrainView->heightGrid, terrain);
    UpdateTerrainShadingInRect(
        &terrain->terrainView->heightGrid, &terrain->terrainView->lightingGrid,
        terrain->bounds.left, terrain->bounds.top, terrain->bounds.right, terrain->bounds.bottom);
    delete g_terrainGridSnapshot;
    g_terrainGridSnapshot = nullptr;
}

void SmoothTerrainSamples(const Rect32* area, short radius)
{
    const int width = g_world->terrainView->heightGrid.width / SampleSpacing;
    const int height = g_world->terrainView->heightGrid.height / SampleSpacing;
    const int left = stl::max(area->left, 0);
    const int top = stl::max(area->top, 0);
    const int right = stl::min(area->right, width - 1);
    const int bottom = stl::min(area->bottom, height - 1);
    for (int y = top; y <= bottom; ++y)
    {
        for (int x = left; x <= right; ++x)
        {
            unsigned int sum = 0;
            int count = 0;
            for (int dx = -int(radius); short(dx) <= radius; ++dx)
            {
                const int neighborX = x + short(dx);
                if (neighborX < 0 || neighborX >= width)
                    continue;
                int neighborY = y + short(-int(radius));
                for (int dy = -int(radius); short(dy) <= radius; ++dy, ++neighborY)
                {
                    if (neighborY < 0 || neighborY >= height || (short(dx) == 0 && short(dy) == 0))
                        continue;
                    sum += ReadSample(g_world->terrainView->heightGrid,
                        static_cast<unsigned int>(neighborX) * SampleSpacing, static_cast<unsigned int>(neighborY) * SampleSpacing);
                    ++count;
                }
            }
            WriteSample(g_world->terrainView->heightGrid,
                static_cast<unsigned int>(x) * SampleSpacing, static_cast<unsigned int>(y) * SampleSpacing,
                static_cast<int>(sum) / count);
        }
    }
}

void BlurTerrain(int value)
{
    const Rect32 area = {0, 0, BlurSampleLimit, BlurSampleLimit};
    SmoothTerrainSamples(&area, static_cast<short>(value));
}

void InitializeLocalDistanceTable()
{
    int roundedRoots[MaxSquaredDistance + 1];
    int nextIndex = 0;
    for (int root = 0; root <= MaxSquaredDistance; ++root)
    {
        const int limit = stl::min(root * root, MaxSquaredDistance);
        while (nextIndex <= limit)
            roundedRoots[nextIndex++] = root;
    }
    for (int y = 0; y <= DistanceRadius; ++y)
    {
        for (int x = 0; x <= DistanceRadius; ++x)
        {
            const unsigned char distance = static_cast<unsigned char>(roundedRoots[x * x + y * y]);
            g_decorBrushDistances[y * DistanceWidth + x] = distance;
            g_decorBrushDistances[y * DistanceWidth - x] = distance;
            g_decorBrushDistances[x - y * DistanceWidth] = distance;
            g_decorBrushDistances[-y * DistanceWidth - x] = distance;
        }
    }
}

void BeginTerrainHeightEdit(unsigned char** outValues, unsigned char** outMask)
{
    *outValues = g_terrainHeightEditValues;
    *outMask = g_terrainHeightEditMask;
    for (int x = 0; x < (g_world->bounds.right - g_world->bounds.left + 1) / SampleSpacing; ++x)
    {
        for (int y = 0; y < (g_world->bounds.bottom - g_world->bounds.top + 1) / SampleSpacing; ++y)
        {
            const int index = y * EditRowStride + x;
            g_terrainHeightEditValues[index] = static_cast<unsigned char>(
                ReadSample(g_world->terrainView->heightGrid, x * SampleSpacing, y * SampleSpacing));
            g_terrainHeightEditMask[index] = 0;
        }
    }
}

void PropagateTerrainHeightChangesInRect(Rect32* area)
{
    const int left = area->left - PropagationMargin;
    const int top = area->top - PropagationMargin;
    const int right = area->right + PropagationMargin;
    const int bottom = area->bottom + PropagationMargin;
    area->left = left;
    area->top = top;
    area->right = right;
    area->bottom = bottom;

    const Rect32& bounds = g_world->bounds;
    if (bounds.left > left)
        area->left = bounds.left;
    if (bounds.top > top)
        area->top = bounds.top;
    if (bounds.right < right)
        area->right = bounds.right;
    if (bounds.bottom < bottom)
        area->bottom = bounds.bottom;

    g_terrainHeightUpdateQueue->clear();
    for (int x = area->left / SampleSpacing; x <= area->right / SampleSpacing; ++x)
    {
        int y = area->top / SampleSpacing;
        int cell = y * EditRowStride + x;
        for (; y <= area->bottom / SampleSpacing; ++y, cell += EditRowStride)
            g_terrainHeightUpdateQueue->push_front(cell);
    }
    EnforceTerrainHeightSlopeLimit(area);
}

void ApplyTerrainHeightEdits(Rect32* area, int updateNeighbors)
{
    for (int tileX = area->left / HeightCellSize; tileX <= area->right / HeightCellSize; ++tileX)
    {
        for (int tileY = area->top / HeightCellSize; tileY <= area->bottom / HeightCellSize; ++tileY)
        {
            const unsigned int x = static_cast<unsigned int>(tileX) * HeightCellSize;
            const unsigned int y = static_cast<unsigned int>(tileY) * HeightCellSize;
            const unsigned int sourceIndex = static_cast<unsigned int>(tileY) * HeightEditRowLength + tileX;
            WriteGridByte(g_world->terrainView->heightGrid, x, y, 5, g_terrainHeightEditValues[sourceIndex]);

            if (!updateNeighbors || g_terrainHeightEditValues[sourceIndex] == 0)
                continue;

            Rect32 affected(static_cast<int>(x), static_cast<int>(y),
                            static_cast<int>(x), static_cast<int>(y));
            if (tileX % 2 != 0)
            {
                affected.left = static_cast<int>(x - HeightCellSize);
                affected.right = static_cast<int>(x + HeightCellSize);
            }
            if (tileY % 2 != 0)
            {
                affected.top = static_cast<int>(y - HeightCellSize);
                affected.bottom = static_cast<int>(y + HeightCellSize);
            }
            World* world = g_world;
            ClampTerrainEditRectangle(affected, world->bounds);
            if (affected.left > affected.right)
                continue;

            for (unsigned int cellX = affected.left; static_cast<int>(cellX) <= affected.right;
                 cellX += TerrainCellSize)
            {
                for (unsigned int cellY = affected.top; static_cast<int>(cellY) <= affected.bottom;
                     cellY += TerrainCellSize)
                {
                    const unsigned int terrainType = ReadGridByte(world->terrainView->terrainGrid, cellX, cellY, 6);
                    if (terrainType != DeepWaterLayer && terrainType != ShallowWaterLayer)
                        continue;
                    WriteGridByte(world->terrainView->terrainGrid, cellX, cellY, 6, ShoreRocksLayer);
                    AdjustNearbyTerrainTypes(cellX, cellY);
                    world = g_world;
                }
            }
            if (affected.top <= affected.bottom)
                IncludeTerrainEditRectangle(*area, affected);
        }
    }

    area->left -= TerrainCellSize;
    area->top -= TerrainCellSize;
    area->right += TerrainCellSize;
    area->bottom += TerrainCellSize;
    ClampTerrainEditRectangle(*area, g_world->bounds);

    Rect32 redrawBounds(NoRedrawBoundary, NoRedrawBoundary, NoRedrawBoundary, NoRedrawBoundary);
    RemoveTerrainIncompatibleObjectsInRect(area->left, area->top, area->right, area->bottom, &redrawBounds);
    if (redrawBounds.left != NoRedrawBoundary)
        g_mapView->InvalidateRectangle(&redrawBounds);
}

void EnforceTerrainHeightSlopeLimit(Rect32* dirty)
{
    const int columns = (g_world->bounds.right - g_world->bounds.left + 1) / TerrainSampleSpacing;
    const int rows = (g_world->bounds.bottom - g_world->bounds.top + 1) / TerrainSampleSpacing;

    while (!g_terrainHeightUpdateQueue->empty())
    {
        const int index = g_terrainHeightUpdateQueue->back();
        g_terrainHeightUpdateQueue->pop_back();
        const int x = index % TerrainEditRowStride;
        const int y = index / TerrainEditRowStride;
        const int height = g_terrainHeightEditValues[index];
        bool requeue = false;

        if (y - 1 >= 0)
        {
            requeue |= ConstrainTerrainNeighbor(index - TerrainEditRowStride, height,
                (y - 1) * TerrainSampleSpacing, dirty->top, true,
                g_terrainHeightEditMask[index - TerrainEditRowStride] != TerrainFixedSample ||
                g_terrainHeightEditMask[index] == TerrainFixedSample);
        }
        if (y + 1 < rows)
        {
            requeue |= ConstrainTerrainNeighbor(index + TerrainEditRowStride, height,
                (y + 1) * TerrainSampleSpacing, dirty->bottom, false,
                g_terrainHeightEditMask[index + TerrainEditRowStride] != TerrainFixedSample ||
                g_terrainHeightEditMask[index] == TerrainFixedSample);
        }
        if (x - 1 >= 0)
        {
            requeue |= ConstrainTerrainNeighbor(index - 1, height,
                (x - 1) * TerrainSampleSpacing, dirty->left, true,
                g_terrainHeightEditMask[index - 1] != TerrainFixedSample ||
                g_terrainHeightEditMask[index] == TerrainFixedSample);
        }
        if (x + 1 < columns && g_terrainHeightEditMask[index + 1] != TerrainFixedSample)
        {
            requeue |= ConstrainTerrainNeighbor(index + 1, height,
                (x + 1) * TerrainSampleSpacing, dirty->right, false, true);
        }
        if (!requeue)
            continue;

        g_terrainHeightUpdateQueue->push_front(index);
        if (g_terrainHeightEditMask[index] == TerrainFixedSample)
        {
            const unsigned char oldCount = g_pathCellVisitCounts[index];
            g_pathCellVisitCounts[index] = static_cast<unsigned char>(oldCount + 1);
            if (oldCount == TerrainFixedSampleRetryLimit)
                g_terrainHeightEditMask[index] = TerrainAdjustedSample;
        }
    }

    const int firstColumn = dirty->left / TerrainSampleSpacing;
    const unsigned int columnCount = static_cast<unsigned int>(
        dirty->right / TerrainSampleSpacing - firstColumn + 1);
    for (int row = dirty->top / TerrainSampleSpacing; row <= dirty->bottom / TerrainSampleSpacing; ++row)
    {
        stl::fill_n(g_pathCellVisitCounts + row * TerrainEditRowStride + firstColumn, columnCount, 0);
    }
}

void ClearTerrainDecorInRect(int left, int top, int right, int bottom)
{
    if (left < g_world->bounds.left)
        left = g_world->bounds.left;
    if (top < g_world->bounds.top)
        top = g_world->bounds.top;
    if (right > g_world->bounds.right)
        right = g_world->bounds.right;
    if (bottom > g_world->bounds.bottom)
        bottom = g_world->bounds.bottom;

    for (unsigned int x = static_cast<unsigned int>(left); static_cast<int>(x) <= right; x += TerrainDecorSpacing)
    {
        const unsigned int mask = ~(static_cast<unsigned int>(TerrainDecorSampleMask) << ((x / TerrainDecorSpacing % TerrainDecorSamplesPerWord) * TerrainDecorBitsPerSample));
        for (unsigned int y = static_cast<unsigned int>(top); static_cast<int>(y) <= bottom; y += TerrainDecorSpacing)
        {
            PackedGrid64x16& decor = g_world->decorGrid;
            const unsigned int index = (y / TerrainDecorSpacing) * decor.rowStride + x / (TerrainDecorSpacing * TerrainDecorSamplesPerWord);
            decor.cells[index] &= mask;
        }
    }
    RebuildTerrainBlockingInRect(left, top, right, bottom);
}

void SetTerrainHeightInRect(int left, int top, int right, int bottom, unsigned char height, Rect32* affected)
{
    *affected = Rect32(left, top, right, bottom);

    unsigned char* values = g_terrainHeightEditValues;
    unsigned char* marked = g_terrainHeightEditMask;
    for (int x = 0; x < (g_world->bounds.right - g_world->bounds.left + 1) / TerrainSampleSpacing; ++x)
    {
        for (int y = 0; y < (g_world->bounds.bottom - g_world->bounds.top + 1) / TerrainSampleSpacing; ++y)
        {
            PackedGrid32x8& heights = g_world->terrainView->heightGrid;
            g_terrainHeightEditValues[y * TerrainEditRowStride + x] =
                static_cast<unsigned char>(heights.GetCell(x, y));
            g_terrainHeightEditMask[y * TerrainEditRowStride + x] = 0;
        }
    }

    MarkTerrainHeightEdits(left, top, right, bottom, height, values, marked);

    affected->right += TerrainEditMargin;
    affected->left -= TerrainEditMargin;
    affected->top -= TerrainEditMargin;
    affected->bottom += TerrainEditMargin;
    affected->Intersect(&g_world->bounds);
    QueueTerrainHeightEdits(affected);

    EnforceTerrainHeightSlopeLimit(affected);
    {
        Rect32& area = *affected;
        const Rect32& bounds = g_world->bounds;
        if (area.left < bounds.left)
            area.left = bounds.left;
        if (area.top < bounds.top)
            area.top = bounds.top;
        if (area.right > bounds.right)
            area.right = bounds.right;
        if (area.bottom > bounds.bottom)
            area.bottom = bounds.bottom;
    }
    ApplyTerrainHeightEdits(affected, 1);
    {
        Rect32& area = *affected;
        const Rect32& bounds = g_world->bounds;
        if (area.left < bounds.left)
            area.left = bounds.left;
        if (area.top < bounds.top)
            area.top = bounds.top;
        if (area.right > bounds.right)
            area.right = bounds.right;
        if (area.bottom > bounds.bottom)
            area.bottom = bounds.bottom;
    }
    UpdateTerrainShadingInRect(&g_world->terrainView->heightGrid, &g_world->terrainView->lightingGrid,
        affected->left, affected->top, affected->right, affected->bottom);
    {
        Rect32& area = *affected;
        const Rect32& bounds = g_world->bounds;
        if (area.left < bounds.left)
            area.left = bounds.left;
        if (area.top < bounds.top)
            area.top = bounds.top;
        if (area.right > bounds.right)
            area.right = bounds.right;
        if (area.bottom > bounds.bottom)
            area.bottom = bounds.bottom;
    }
}
