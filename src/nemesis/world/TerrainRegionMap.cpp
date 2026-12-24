#include "world/TerrainRegionMap.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/RandomGenerator.h"
#include "game/GaikaManager.h"
#include "game/GlobalAI.h"
#include "game/ScriptAI.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "world/PackedBinaryGrid.h"
#include "world/PackedByteGrid.h"
#include "world/SpatialCoverage.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int Black = 0x000000;
constexpr unsigned int White = 0xffffff;
constexpr unsigned int MarkerYellow = 0xffff00;
constexpr unsigned short FirstMixedRegionId = 0x8000;
constexpr unsigned short FirstUncoloredRegionId = 0xc000;
constexpr unsigned int kPackedCoordinateBits = 16;
constexpr unsigned int kPackedCoordinateMask = (1u << kPackedCoordinateBits) - 1;

enum
{
    RegionSampleSpacing = 16,
    MinimumRegionRepeatedVisits = 256,
    SelectedTerrain = 13,
    BlackRegionColor = 0,
    WhiteRegionColor = 0xffffff,
    MarkerColor = 0xffff00,
    FirstSecondaryRegionId = 0x8000,
    FirstWhiteRegionId = 0xc000
};

struct RegionSample
{
    unsigned short x;
    unsigned short y;
};

void EnqueueUnmarkedSample(stl::deque<RegionSample>& samples, SpatialBitGrid* mask,
                                 unsigned int x, unsigned int y, unsigned int& pending)
{
    unsigned int index = (y >> 4) * mask->wordsPerRow + (x >> 9);
    unsigned int bit = 1u << ((x >> 4) & 31);
    if (mask->words[index] & bit)
        return;
    RegionSample sample = { static_cast<unsigned short>(x), static_cast<unsigned short>(y) };
    samples.push_back(sample);
    ++pending;
    mask->words[index] |= bit;
}

const unsigned int kRegionCellCenter = 64;
const unsigned int kRegionCellSpacing = 128;
const int kTerrain13Region = 1;
const int kOtherTerrainRegion = 2;
const unsigned short kUnreachableRegionDistance = 0xffff;

__declspec(noinline) static SpatialBitGrid* CopyRegionCoverageMask(const SpatialBitGrid& coverage)
{
    SpatialBitGrid* mask = new SpatialBitGrid(coverage.width, coverage.height);
    const unsigned int byteCount = ((mask->height >> 4) * mask->width) >> 7;
    memcpy(mask->words, coverage.words, byteCount);
    return mask;
}

enum
{
    kTerrain13 = 13,
    kRegionPlayerCount = 16,
    kRegionDirectionCount = 8
};

unsigned int SampleTerrainAtRegionCell(unsigned int worldX, unsigned int worldY)
{
    return g_world->terrainView->terrainGrid.GetCell(worldX >> 6, worldY >> 6);
}
}

void RenderRegionDebugBitmap(
    const char* unused, const unsigned short* cells, int size, stl::vector<Point32> markers)
{
    CBitmap image;
    stl::map<unsigned short, unsigned int> colors;
    colors[0] = Black;
    colors[1] = White;
    image.Create(size, static_cast<short>(size), 4, nullptr, 1, 0);

    for (int y = 0; y < size; ++y)
    {
        for (int x = 0; x < size; ++x)
        {
            const unsigned short identifier = cells[y * size + x];
            const auto found = colors.find(identifier);
            unsigned int color;
            if (found == colors.end())
            {
                color = White;
                if (identifier < FirstMixedRegionId)
                {
                    color = g_game->randomGenerators[1].NextInt(0, 16) * 7u + 0x80;
                }
                else if (identifier < FirstUncoloredRegionId)
                {
                    ParkMillerRandomGenerator& random = g_game->randomGenerators[1];
                    const unsigned int red = random.NextInt(0, 16);
                    const unsigned int green = random.NextInt(0, 16);
                    color = (red << 12) | (green << 20);
                }
                colors[identifier] = color;
            }
            else
            {
                color = found->second;
            }
            image.SetPixel(x, y, color);
        }
    }

    for (const Point32& marker : markers)
    {
        const unsigned short x = static_cast<unsigned short>(marker.x);
        const unsigned short y = static_cast<unsigned short>(marker.y);
        image.SetPixel(x, y, MarkerYellow);
        image.SetPixel(static_cast<unsigned short>(x + 1), y, MarkerYellow);
        image.SetPixel(x, static_cast<unsigned short>(y + 1), MarkerYellow);
        image.SetPixel(static_cast<unsigned short>(x - 1), y, MarkerYellow);
        image.SetPixel(x, static_cast<unsigned short>(y - 1), MarkerYellow);
    }
}

unsigned int TerrainRegionMap::GetCell(unsigned int x, unsigned int y)
{
    const unsigned int index =
        static_cast<unsigned int>(columns) * static_cast<unsigned short>(y) + static_cast<unsigned short>(x);
    return (index & ~kPackedCoordinateMask) | regionIds[index];
}

TerrainRegionMap::TerrainRegionMap()
    : regionIds(0), regions(), regionsReady(0), buildBuffer(0), cellStates(0)
{
    stl::fill(workspaceIndices, workspaceIndices + 7, -1);
}

TerrainRegionMap::~TerrainRegionMap()
{
    for (stl::vector<TerrainRegion*>::iterator region = regions.begin(); region != regions.end(); ++region)
    {
        if (*region)
            delete *region;
    }
    regions.clear();
    if (regionIds)
        delete[] regionIds;
    delete[] cellStates;
    unsigned int* buffer = buildBuffer;
    cellStates = 0;
    delete[] buffer;
    buildBuffer = 0;
}

TerrainRegion* FloodFillTerrainRegion(unsigned short startX, unsigned short startY,
                                     unsigned short regionId, SpatialBitGrid* mask, TerrainRegionMap* map, unsigned int argument)
{
    stl::deque<RegionSample> samples;
    unsigned int height = mask->height;
    unsigned int width = mask->width;
    PackedGrid128x1 visited;
    visited.width = width;
    visited.height = height;
    GridLayout128x1 layout;
    layout.Initialize(width, height ? height : width);
    visited.wordStride = layout.wordStride;
    visited.maxCellX = layout.maxCellX;
    visited.maxCellY = layout.maxCellY;
    if (!visited.height)
        visited.height = visited.width;
    unsigned int bytes = (((visited.height >> 7) * visited.width) >> 10) + 32;
    visited.allocation = GetMemoryPool()->Allocate(bytes);
    visited.data = reinterpret_cast<unsigned int*>(
        (reinterpret_cast<size_t>(visited.allocation) + 32) & ~size_t(31));
    FillMemory(visited.allocation, 0, bytes);
    TerrainRegion* region = new TerrainRegion(regionId);
    bool hasRepresentative = false;
    FillMemory(visited.data, 0, ((visited.height >> 7) * visited.width) >> 10);
    RegionSample seed = { startX, startY };
    samples.push_back(seed);
    unsigned int pending = 1;
    mask->words[(startY >> 4) * mask->wordsPerRow + (startX >> 9)] |= 1u << ((startX >> 4) & 31);
    do
    {
        RegionSample sample = samples.front();
        samples.pop_front();
        pending += 0xffff;
        unsigned int x = sample.x;
        unsigned int y = sample.y;
        unsigned int word = (x >> 12) + (y >> 7) * visited.wordStride;
        unsigned int bit = 1u << ((x >> 7) & 31);
        if (!(visited.data[word] & bit))
        {
            visited.data[word] |= bit;
            unsigned short cellIndex = static_cast<unsigned short>((y >> 7) * map->columns + (x >> 7));
            map->cellStates[cellIndex].pending = 1;
        }
        else
        {
            if (!hasRepresentative)
            {
                region->representativeX = x + RegionSampleSpacing / 2;
                hasRepresentative = true;
                region->representativeY = y + RegionSampleSpacing / 2;
            }
            ++region->repeatedCoarseCellVisits;
        }
        if (sample.x >= RegionSampleSpacing)
            EnqueueUnmarkedSample(samples, mask, x - RegionSampleSpacing, y, pending);
        if (sample.y >= RegionSampleSpacing)
            EnqueueUnmarkedSample(samples, mask, x, y - RegionSampleSpacing, pending);
        if (static_cast<int>(x + RegionSampleSpacing) < static_cast<int>(mask->width))
            EnqueueUnmarkedSample(samples, mask, x + RegionSampleSpacing, y, pending);
        if (static_cast<int>(y + RegionSampleSpacing) < static_cast<int>(mask->height))
            EnqueueUnmarkedSample(samples, mask, x, y + RegionSampleSpacing, pending);
    } while (static_cast<unsigned short>(pending));
    for (unsigned short y = 0; y < map->rows; ++y)
    {
        for (unsigned short x = 0; x < map->columns; ++x)
        {
            unsigned short cellIndex = static_cast<unsigned short>(y * map->columns + x);
            TerrainRegionCellState& state = map->cellStates[cellIndex];
            if (!state.pending || state.committed)
                continue;
            ++region->assignedCellCount;
            state.committed = state.pending;
            unsigned int index = static_cast<unsigned int>(map->columns) * y + x;
            unsigned short oldId = map->regionIds[index];
            if (oldId && map->regions[oldId])
                --map->regions[oldId]->assignedCellCount;
            map->regionIds[index] = regionId;
        }
    }
    return region;
}

void TerrainRegionMap::CollectRegionsByTerrain(int matchSelectedTerrain, SpatialBitGrid* mask, unsigned int argument)
{
    PackedGrid64x8& terrain = g_world->terrainView->terrainGrid;
    unsigned int regionIndex = regions.size();
    const unsigned int width = mask->width;
    const unsigned int height = mask->height;
    for (unsigned int y = 0; y < height; y += RegionSampleSpacing)
    {
        for (unsigned int x = 0; x < width; x += RegionSampleSpacing)
        {
            unsigned int word = mask->words[(y >> 4) * mask->wordsPerRow + (x >> 9)];
            if ((word >> ((x >> 4) & 31)) & 1)
                continue;
            unsigned int centerX = x + 32;
            unsigned int centerY = y + 32;
            unsigned int terrainWord = terrain.data[(centerY >> 6) * terrain.rowStrideWords + (centerX >> 8)];
            unsigned char terrainValue = static_cast<unsigned char>(
                terrainWord >> (((centerX >> 6) & 3) << 3));
            if (matchSelectedTerrain ? terrainValue != SelectedTerrain : terrainValue == SelectedTerrain)
                continue;
            TerrainRegion* volatile region = FloodFillTerrainRegion(static_cast<unsigned short>(x),
                static_cast<unsigned short>(y), static_cast<unsigned short>(regionIndex), mask, this, argument);
            if (static_cast<const volatile TerrainRegion*>(region)->repeatedCoarseCellVisits < MinimumRegionRepeatedVisits)
            {
                if (region)
                    delete region;
                for (unsigned int cell = 0; cell < static_cast<unsigned int>(rows) * columns; ++cell)
                {
                    if (regionIds[cell] == static_cast<unsigned short>(regionIndex))
                        regionIds[cell] = 0;
                }
            }
            else
            {
                ++regionIndex;
                TerrainRegion* acceptedRegion = region;
                regions.push_back(acceptedRegion);
            }
        }
    }
}

void TerrainRegionMap::AllocateCellGrids(const SpatialBitGrid* dimensions)
{
    columns = static_cast<unsigned short>((dimensions->width >> 7) + ((dimensions->width & 0x7f) != 0));
    rows = static_cast<unsigned short>((dimensions->height >> 7) + ((dimensions->height & 0x7f) != 0));
    if (regionIds)
        delete[] regionIds;
    unsigned int cellCount = static_cast<unsigned int>(columns) * rows;
    regionIds = new unsigned short[cellCount]();
    if (cellStates)
        delete[] cellStates;
    cellStates = new TerrainRegionCellState[cellCount]();
}

void TerrainRegionMap::BuildRegions(const char* slotFilename, const char* detailFilename)
{
    SpatialBitGrid* mask = CopyRegionCoverageMask(g_world->coverageGrid);
    AllocateCellGrids(mask);
    regions.clear();
    regions.push_back(nullptr);
    CollectRegionsByTerrain(1, mask, 0);
    CollectRegionsByTerrain(0, mask, 0);
    delete mask;

    unsigned int cellIndex = 0;
    for (unsigned int y = 0; y < rows; ++y)
    {
        for (unsigned int x = 0; x < columns; ++x, ++cellIndex)
        {
            unsigned short& regionId = regionIds[static_cast<unsigned short>(cellIndex)];
            if (!regions[regionId])
            {
                regionId = 0;
            }
        }
    }

    BuildRegionGraph();
    regionsReady = 1;
}

// Compiler gap: not proven equal to the original (different: 70 of 238 trials agree. First difference: call #0: original calls 006eb3f0, rebuilt calls 0070aa80). The game runs the original machine code for this function.
void TerrainRegionMap::BuildRegionGraph()
{
    const unsigned int regionCount = regions.size();
    stl::vector<LsaRegion>& graph = g_globalAI->objectRegionIndices.regionRecords;
    graph.erase(graph.begin(), graph.end());
    {
        LsaRegion initialRegion;
        graph.resize(regionCount, initialRegion);
    }
    graph[0].category = 0;
    graph[0].neighborCount = 0;
    graph[0].neighbors = nullptr;
    graph[0].distances = nullptr;

    unsigned int worldY = kRegionCellCenter;
    for (int y = 0; y < rows; ++y, worldY += kRegionCellSpacing)
    {
        unsigned int worldX = kRegionCellCenter;
        for (int x = 0; x < columns; ++x, worldX += kRegionCellSpacing)
        {
            unsigned short regionId = regionIds[y * columns + x];
            if (!regionId)
            {
                continue;
            }
            if (SampleTerrainAtRegionCell(worldX, worldY) == kTerrain13)
            {
                ++regions[regionId]->terrain13CellCount;
            }
            ++regions[regionId]->sampledCellCount;
        }
    }

    for (unsigned int regionId = 1; regionId < regionCount; ++regionId)
    {
        TerrainRegion& source = *regions[regionId];
        LsaRegion& region = graph[regionId];
        region.category = (source.sampledCellCount >> 1) < source.terrain13CellCount
            ? kTerrain13Region : kOtherTerrainRegion;
        region.repeatedCoarseCellVisits = source.repeatedCoarseCellVisits;
        region.neighborCount = 0;
        if (region.category == kTerrain13Region)
        {
            stl::fill_n(region.categoryValues, static_cast<unsigned int>(kRegionPlayerCount), 0u);
            stl::fill_n(region.unitCounters, static_cast<unsigned int>(kRegionPlayerCount), 0u);
        }
    }

    unsigned char* adjacency = new unsigned char[regionCount * regionCount]();
    for (int y = 0; y < rows; ++y)
    {
        for (int x = 0; x < columns; ++x)
        {
            unsigned short regionId = regionIds[y * columns + x];
            if (!regionId)
            {
                continue;
            }
            for (int direction = 0; direction < kRegionDirectionCount; ++direction)
            {
                int neighborX = x + kRegionGraphNeighborOffsets[direction].x;
                int neighborY = y + kRegionGraphNeighborOffsets[direction].y;
                if (neighborX < 0 || neighborY < 0 || neighborX >= columns || neighborY >= rows)
                {
                    continue;
                }
                unsigned short neighborId = regionIds[neighborY * columns + neighborX];
                if (!neighborId || neighborId == regionId || graph[regionId].category == graph[neighborId].category)
                {
                    continue;
                }
                if (!adjacency[regionId * regionCount + neighborId])
                {
                    ++graph[neighborId].neighborCount;
                    ++graph[regionId].neighborCount;
                }
                adjacency[regionId * regionCount + neighborId] = 1;
                adjacency[neighborId * regionCount + regionId] = 1;
            }
        }
    }

    for (unsigned int regionId = 1; regionId < regionCount; ++regionId)
    {
        LsaRegion& region = graph[regionId];
        region.neighbors = region.neighborCount ? new unsigned short[region.neighborCount] : nullptr;
        unsigned int written = 0;
        for (unsigned int neighborId = 1; neighborId < regionCount; ++neighborId)
        {
            if (adjacency[neighborId * regionCount + regionId] == 1)
            {
                region.neighbors[written++] = static_cast<unsigned short>(neighborId);
            }
        }
    }
    delete[] adjacency;

    for (unsigned int regionId = 1; regionId < regionCount; ++regionId)
    {
        LsaRegion& region = graph[regionId];
        region.distances = new unsigned short[regionCount];
        stl::fill_n(region.distances, regionCount, static_cast<unsigned short>(kUnreachableRegionDistance));
        for (unsigned int neighbor = 0; neighbor < region.neighborCount; ++neighbor)
        {
            region.distances[region.neighbors[neighbor]] = 1;
        }
        region.distances[regionId] = 0;
    }

    for (unsigned int intermediate = 1; intermediate < regionCount; ++intermediate)
    {
        for (unsigned int destination = 1; destination < regionCount; ++destination)
        {
            for (unsigned int source = 1; source < regionCount; ++source)
            {
                unsigned short* distances = graph[source].distances;
                unsigned int candidate = graph[intermediate].distances[destination] + distances[intermediate];
                if (distances[destination] >= candidate)
                {
                    distances[destination] = static_cast<unsigned short>(candidate);
                }
            }
        }
    }
}

void TerrainRegionMap::ReleaseRegionBuildBuffers()
{
    delete[] cellStates;
    unsigned int* buffer = buildBuffer;
    cellStates = 0;
    delete[] buffer;
    buildBuffer = 0;
}
