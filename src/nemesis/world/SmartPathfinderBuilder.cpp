#include "world/SmartPathfinderBuilder.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/SortRecords.h"
#include "engine/Scriptable.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptPathfinder.h"
#include "game/Transportation.h"
#include "resource/PersistStream.h"
#include "world/Path.h"
#include "world/PathArea.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"
#include "world/SpatialCoverage.h"

#include "stl/deque.h"
#include "stl/vector.h"

namespace
{
const char PathfinderInitScript[] = "data/pathfinderinit.vs";

enum PathfinderInitSchedule
{
    PathfinderInitScriptIndex = 10,
    PathfinderInitInterval = 100
};

enum RegionSeedScan
{
    SeedSpacing = 4,
    FirstSeedColumn = 3,
    PathCellShift = 4,
    PathCellHalfSize = 8,
    SpatialBitMask = 31
};

const unsigned int UnassignedRegion = 0xffff0000u;

SmartPathfinderInit* CreateInitWorkspace()
{
    return new SmartPathfinderInit;
}

SmartPathfinderBuildState* CreateBuildState()
{
    const Rect32 emptyBounds(0, 0, -1, -1);
    return new SmartPathfinderBuildState{new CVXSmartPathfinder(false), CreateInitWorkspace(), emptyBounds, 0, {}, 0};
}

bool IsSmartPathfinder(CObject* object)
{
    return object && object->CastTo(g_smartPathfinderClassName);
}

void DestroyBuildState(SmartPathfinderBuildState* state)
{
    if (!state)
    {
        return;
    }
    delete state->init;
    // The built pathfinder may be in use when the reference pathfinder is a smart one, so it is kept then.
    if (!IsSmartPathfinder(g_referencePathfinder))
    {
        delete state->pathfinder;
        state->pathfinder = nullptr;
    }
    delete state;
}

void RemoveAssignedTiles(stl::vector<IntPair>& tiles, PathAreaGrid& grid)
{
    PathTileFlagView flags{&grid};
    const int tileCount = static_cast<int>(tiles.size());
    int keptCount = 0;
    for (int index = 0; index < tileCount; ++index)
    {
        const IntPair tile = tiles[index];
        const bool assigned = static_cast<unsigned char>(flags.ReadUpperFlagsWithMismatchBit(tile.x, tile.y)) != 0;
        if (!assigned)
        {
            tiles[keptCount++] = tile;
        }
    }
    if (keptCount < tileCount)
    {
        tiles.resize(keptCount);
    }
}

bool IsCoverageBlocked(int cellX, int cellY)
{
    Point32 cell(cellX, cellY);
    Point32 centerOffset(PathCellHalfSize, PathCellHalfSize);
    Point32 scaled;
    Point32 center;
    cell.ShiftLeft(&scaled, PathCellShift)->Add(&center, &centerOffset);

    SpatialBitReference bit;
    g_world->coverageGrid.GetBitReference(&bit, center.x, center.y);
    return ((*bit.word >> (bit.bitIndex & SpatialBitMask)) & 1u) != 0;
}

const unsigned int kTileUpperFlagMask = 0xffff0000u;
const unsigned int kReservedTileUpperFlags = 0x00300000u;
const unsigned int kTilePatternMismatch = 1u;
constexpr unsigned int RegionIdMask = 0xffffu;
constexpr unsigned int UnassignedGrowthRegion = RegionIdMask;
constexpr unsigned int RegionDistanceShift = 16;
constexpr unsigned int SpatialWordBitMask = 31;
constexpr int RegionBlockWidth = 4;
constexpr unsigned int BoundaryPhaseOffset = 2;
constexpr int ForwardBoundaryPhase = 3;
constexpr int BackwardBoundaryPhase = 0;
constexpr int RegionNeighborCount = 4;

struct RegionBuildTile
{
    int x;
    int y;
    unsigned int distance;
};

struct RegionNeighborStep
{
    int x;
    int y;
};

bool DiffersFromRegionPredecessor(
    PathAreaGrid& grid, int x, int y, const PackedWord& predecessor)
{
    PackedWord cell;
    cell.value = *grid.GetCell(x, y);
    return cell.IsNotEqual(&predecessor) != 0;
}

bool CanReplaceRegionCell(PathAreaGrid& grid, const Point32& candidate, unsigned int region)
{
    if (((*grid.GetCell(candidate.x, candidate.y)) & RegionIdMask) == region)
    {
        return false;
    }
    if (((*grid.GetCell(candidate.x, candidate.y)) & RegionIdMask) == UnassignedGrowthRegion)
    {
        return false;
    }

    const unsigned int predecessorDistance =
        ((*grid.GetCell(candidate.x, candidate.y)) >> RegionDistanceShift) - 1u;
    const unsigned int previousRegion = (*grid.GetCell(candidate.x, candidate.y)) & RegionIdMask;
    const PackedWord predecessor(previousRegion, predecessorDistance);
    return DiffersFromRegionPredecessor(grid, candidate.x - 1, candidate.y, predecessor) &&
        DiffersFromRegionPredecessor(grid, candidate.x + 1, candidate.y, predecessor) &&
        DiffersFromRegionPredecessor(grid, candidate.x, candidate.y - 1, predecessor) &&
        DiffersFromRegionPredecessor(grid, candidate.x, candidate.y + 1, predecessor);
}

constexpr unsigned int RegionMask = 0xffffu;
constexpr unsigned int UnassignedBuildRegion = RegionMask;
constexpr int RegionDistanceLimit = 48;
constexpr unsigned int SpatialWordShift = 5;

void ReleaseBuildState(SmartPathfinderBuildState* state)
{
    delete state->init;

    CObject* reference = g_referencePathfinder;
    if (!reference || !reference->CastTo(g_smartPathfinderClassName))
    {
        delete state->pathfinder;
        state->pathfinder = nullptr;
    }
    delete state;
}
}

int SmartPathfinderInit::FindNextRegionSeed(Point32* result)
{
    RemoveAssignedTiles(openTiles, grid);
    if (!openTiles.empty())
    {
        result->x = openTiles.front().x;
        result->y = openTiles.front().y;
        return 1;
    }

    for (; scanY < grid.size; scanY += SeedSpacing)
    {
        for (; scanX < grid.size; scanX += SeedSpacing)
        {
            if (!IsCoverageBlocked(scanX, scanY)
                && (grid.cells[grid.size * scanY + scanX] & UnassignedRegion) == UnassignedRegion)
            {
                result->x = scanX;
                result->y = scanY;
                return 1;
            }
        }
        scanX = FirstSeedColumn;
    }
    return 0;
}

unsigned int PathTileFlagView::ReadUpperFlagsWithMismatchBit(int x, int y)
{
    const unsigned int cellIndex = static_cast<unsigned int>(grid->size) * static_cast<unsigned int>(y)
        + static_cast<unsigned int>(x);
    const unsigned int flags = grid->cells[cellIndex] & kTileUpperFlagMask;
    return flags | (flags != kReservedTileUpperFlags ? kTilePatternMismatch : 0u);
}

void SmartPathfinderInit::GrowRegion(int startX, int startY, unsigned int region, int distanceLimit)
{
    stl::deque<RegionBuildTile> pendingTiles;
    pendingTiles.push_back(RegionBuildTile{startX, startY, 0});
    grid.cells[grid.size * startY + startX] = region & RegionIdMask;

    const RegionNeighborStep neighborSteps[] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}};
    Point32 worldPositions[RegionNeighborCount];
    SpatialBitReference references[RegionNeighborCount];
    while (!pendingTiles.empty())
    {
        const RegionBuildTile current = pendingTiles.front();
        pendingTiles.pop_front();
        const unsigned int distance = current.distance + 1u;

        for (int neighborIndex = 0; neighborIndex < RegionNeighborCount; ++neighborIndex)
        {
            const RegionNeighborStep& step = neighborSteps[neighborIndex];
            const Point32 candidate(current.x + step.x, current.y + step.y);
            Point32 input = candidate;
            Point32& worldPosition = worldPositions[neighborIndex];
            Point32* position = PathCellToWorldCenter(&worldPosition, &input);
            SpatialBitReference& reference = references[neighborIndex];
            const SpatialBitReference* bit =
                g_world->coverageGrid.GetBitReference(&reference, position->x, position->y);
            if (((*bit->word >> (bit->bitIndex & SpatialWordBitMask)) & 1u) != 0)
            {
                continue;
            }

            const bool horizontal = step.x != 0;
            const bool forward = step.x > 0 || step.y > 0;
            const int axis = horizontal ? current.x : current.y;
            const int phase =
                static_cast<int>(static_cast<unsigned int>(axis) + BoundaryPhaseOffset) % RegionBlockWidth;
            const bool crossesBlockBoundary =
                phase == (forward ? ForwardBoundaryPhase : BackwardBoundaryPhase);
            bool enqueue =
                (!crossesBlockBoundary &&
                    ((horizontal ? grid.cells[grid.size * candidate.y + candidate.x] :
                        (*grid.GetCell(candidate.x, candidate.y))) & RegionIdMask) != region) ||
                (static_cast<int>(distance) <= distanceLimit &&
                    distance < ((step.x < 0 ? grid.cells[grid.size * candidate.y + candidate.x] :
                        (*grid.GetCell(candidate.x, candidate.y))) >> RegionDistanceShift));

            if (!enqueue)
            {
                enqueue = CanReplaceRegionCell(grid, candidate, region);
                if (!enqueue && static_cast<int>(distance) > distanceLimit)
                {
                    openTiles.push_back(IntPair{candidate.x, candidate.y});
                }
            }

            if (!enqueue)
            {
                continue;
            }

            pendingTiles.push_back(RegionBuildTile{candidate.x, candidate.y, distance});
            const PackedWord replacement(region, distance);
            *grid.GetCell(candidate.x, candidate.y) = replacement.value;
        }
    }
}

int SmartPathfinderInit::AdvanceRegionBuild()
{
    Point32 seed;
    if (FindNextRegionSeed(&seed))
    {
        GrowRegion(seed.x, seed.y, areaCount, RegionDistanceLimit);
        areaCenters.push_back(IntPair{seed.x, seed.y});
        ++areaCount;
        return 1;
    }

    SpatialBitGrid& coverage = g_world->coverageGrid;
    for (int row = 0; row < grid.size; ++row)
    {
        for (int column = 0; column < grid.size; ++column)
        {
            if ((grid.cells[grid.size * row + column] & RegionMask) == UnassignedBuildRegion)
            {
                coverage.words[row * coverage.wordsPerRow + (static_cast<unsigned int>(column) >> SpatialWordShift)] |=
                    1u << (column & SpatialBitMask);
            }
        }
    }
    return 0;
}

void SmartPathfinderBuildState::Serialize(CVXPersistStream* archive)
{
    PersistTagScope delayedScope(archive, "spfdelayed");
    pathfinder = static_cast<CVXSmartPathfinder*>(archive->SerializeObject(pathfinder, "pf", 0));
    if (archive->loading == 1)
    {
        init = CreateInitWorkspace();
    }
    {
        SmartPathfinderInit* workspace = init;
        PersistTagScope initScope(archive, "smartpathfinderinit");
        PersistPointVector(archive, &workspace->openTiles, "opentiles", "tile");
        archive->SerializeLong(&workspace->scanX, kCoordinateXText);
        archive->SerializeLong(&workspace->scanY, kCoordinateYText);
        archive->SerializeLong(&workspace->areaCount, "areas");
        workspace->grid.Serialize(archive);
        PersistPointVector(archive, &workspace->areaCenters, "areacenters", "center");
    }

    archive->SerializeLong(&left.left, "left");
    archive->SerializeLong(&left.top, "top");
    archive->SerializeLong(&left.right, "right");
    archive->SerializeLong(&left.bottom, "bottom");
    archive->SerializeLong(&currentRow, "ly");

    unsigned int linkCount = newLinks.size();
    archive->SerializeInt(&linkCount, "linkssize");
    newLinks.resize(linkCount, IntPair{0, 0});
    archive->SerializeBytes(newLinks.data(), linkCount * sizeof(IntPair), "newlinks");
    archive->SerializeInt(&nextConnection, "dwidx");
}

void BeginSmartPathfinderBuild()
{
    if (g_smartPathfinderBuildState)
    {
        return;
    }
    if (g_scriptLibrary->CompileScriptFile(PathfinderInitScript, PathfinderInitScript, g_scriptVoidTypeName, 1))
    {
        return;
    }

    g_smartPathfinderBuildState = CreateBuildState();
    if (ScheduleScriptCall(g_world, PathfinderInitScriptIndex, PathfinderInitScript, 0, PathfinderInitInterval))
    {
        DestroyBuildState(g_smartPathfinderBuildState);
        g_smartPathfinderBuildState = nullptr;
    }
}

void DestroySmartPathfinderBuildState()
{
    if (!g_smartPathfinderBuildState)
    {
        return;
    }
    ReleaseBuildState(g_smartPathfinderBuildState);
    g_smartPathfinderBuildState = nullptr;
}

void SerializeSmartPathfinderBuildState(CVXPersistStream* stream)
{
    unsigned char delayed;
    if (!stream->loading)
    {
        delayed = g_smartPathfinderBuildState != nullptr;
        stream->SerializeUChar(&delayed, "delayed");
        if (delayed)
        {
            g_smartPathfinderBuildState->Serialize(stream);
        }
        return;
    }

    stream->SerializeUChar(&delayed, "delayed");
    if (delayed)
    {
        g_smartPathfinderBuildState = new SmartPathfinderBuildState;
        g_smartPathfinderBuildState->Serialize(stream);
    }
}
