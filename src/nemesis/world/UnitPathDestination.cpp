#include "world/UnitPathDestination.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/SortRecords.h"
#include "engine/ScriptGeometry.h"
#include "game/ArmySquad.h"
#include "game/DestinationLock.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "ui/GameConsole.h"
#include "world/Area.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/SmartPathfinder.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"

namespace
{
enum
{
    kUnitObjectFlag = 0x400000,
    kDestinationLockFlag = 0x40000,
    kIgnoredObstacleFlag = 0x20000,
    kSpatialCellSize = 256,
    kSpatialRowCells = 128,
    kCircleSampleCount = 16,
    kRayAttemptCount = 40,
    kDefaultObstacleSearchRadius = 40
};

int ObstacleRadius(CVXMapObj* object)
{
    if (object && (object->dwFlags & kUnitObjectFlag))
        return object->definition->stepLength;
    CVXDestLock* lock = static_cast<CVXDestLock*>(object);
    return lock->radius ? lock->radius : lock->owner->definition->stepLength;
}

const int kDirectionCount = 16;

unsigned int PointerValue(const void* pointer)
{
    return reinterpret_cast<unsigned int>(pointer);
}

const unsigned int UnitObjectFlag = 0x400000;
const unsigned int DestinationLockFlag = 0x40000;
const unsigned int NonBlockingUnitFlag = 0x20000;
const int TileShift = 4;
const int PointsPerCell = 4;

void UpdateCandidateCounts(unsigned char (&counts)[132][135], unsigned int row,
                                  unsigned int column, unsigned int adjustment)
{
    unsigned int value = 0;
    for (unsigned int byte = 0; byte < 4; ++byte)
        value |= static_cast<unsigned int>(counts[row][column + byte]) << (byte * 8);
    value += adjustment;
    for (unsigned int byte = 0; byte < 4; ++byte)
        counts[row][column + byte] = static_cast<unsigned char>(value >> (byte * 8));
}

constexpr int SpatialCellSize = 256;
constexpr int SpatialCellsPerRow = 128;
constexpr int PartiallyOverlappingCell = 1;
constexpr int FullyOverlappingCell = 2;
constexpr int CandidateTileShift = 4;
constexpr int CandidateBucketCapacity = 4;
constexpr unsigned int CandidateCountRowLength = 135;
constexpr unsigned int WaterTerrain = 13;
constexpr int TerrainSampleOffset = 32;
constexpr int LateralSampleExtent = 2;
constexpr int LateralSamplePenalty = 5;
constexpr int InitialOverlapScore = 0xffff;

void IncrementCandidateCounts(unsigned char (&counts)[132][135], unsigned int index)
{
    unsigned int carry = 0;
    for (unsigned int byte = 0; byte < sizeof(unsigned int); ++byte)
    {
        unsigned char& count = counts[(index + byte) / CandidateCountRowLength]
                                     [(index + byte) % CandidateCountRowLength];
        const unsigned int incremented = count + 1u + carry;
        count = static_cast<unsigned char>(incremented);
        carry = incremented >> 8;
    }
}

bool IsTerrainCompatibleDestination(Point32& candidate, Point32& target, bool usesWaterApproach)
{
    if (!candidate.IsInside(&g_world->bounds))
    {
        return false;
    }

    SpatialBitReference candidateStorage;
    SpatialBitReference* candidateBits = g_world->coverageGrid.GetBitReference(
        &candidateStorage, candidate.x, candidate.y);
    if ((*candidateBits->word >> (candidateBits->bitIndex & 31)) & 1u)
    {
        return false;
    }

    Point32 sumStorage;
    Point32 midpointStorage;
    Point32* sum = candidate.Add(&sumStorage, &target);
    Point32* midpoint = sum->Divide(&midpointStorage, 2);
    SpatialBitReference midpointStorageBits;
    SpatialBitReference* midpointBits = g_world->coverageGrid.GetBitReference(
        &midpointStorageBits, midpoint->x, midpoint->y);
    if ((*midpointBits->word >> (midpointBits->bitIndex & 31)) & 1u)
    {
        return false;
    }

    PackedGridCellReference terrainStorage;
    PackedGridCellReference* terrain = g_world->terrainView->terrainGrid.GetCellLocation(
        &terrainStorage, candidate.x + TerrainSampleOffset, candidate.y + TerrainSampleOffset);
    const bool isWater =
        static_cast<unsigned char>(*terrain->word >> (terrain->bitOffset & 31)) == WaterTerrain;
    return isWater == usesWaterApproach;
}

const int kDestinationClearanceSearchRadius = 40;
}

void InitializePathfindingGlobals()
{
    new (&g_pathDestinationCandidates) PathDestinationCandidates();
    atexit(DestroyPathfindingGlobals);
}

void DestroyPathfindingGlobals()
{
    g_pathDestinationCandidates.~PathDestinationCandidates();
}

PathDestinationWorkspace::PathDestinationWorkspace()
{
    for (int index = 0; index < kDirectionCount; ++index)
    {
        const double angle = index * g_directionAngleStep;
        directions[index].x = cos(angle);
        directions[index].y = sin(angle);
    }
}

void PathDestinationCandidates::ResetAroundPoint(int x, int y, int radius, CVXUnit* unit)
{
    const int xPlus = static_cast<unsigned int>(x) + static_cast<unsigned int>(radius);
    const int xMinus = static_cast<unsigned int>(x) - static_cast<unsigned int>(radius);
    const int yPlus = static_cast<unsigned int>(y) + static_cast<unsigned int>(radius);
    const int yMinus = static_cast<unsigned int>(y) - static_cast<unsigned int>(radius);
    Rect32 bounds(stl::min(xMinus, xPlus), stl::min(yMinus, yPlus),
        stl::max(xMinus, xPlus), stl::max(yMinus, yPlus));
    Reset(&bounds, unit);
}

void PathDestinationCandidates::Reset(const Rect32* rectangle, CVXUnit* queryingUnit)
{
    referencePoint.x = static_cast<int>(static_cast<unsigned int>(rectangle->left) + rectangle->right) / 2;
    referencePoint.y = static_cast<int>(static_cast<unsigned int>(rectangle->bottom) + rectangle->top) / 2;
    prepared = 0;
    for (unsigned int index = 0; index < trackedPointCount; ++index)
    {
        Point32* point = trackedPoints[index];
        if (point->x >= 0)
        {
            unsigned int row = static_cast<unsigned int>(point->y / 16) - tileOrigin.y;
            unsigned int column = static_cast<unsigned int>(point->x / 16) - tileOrigin.x;
            UpdateCandidateCounts(candidateCounts, row, column, 0xfefefeffu);
        }
        point->x = -1;
    }
    unit = queryingUnit;
    trackedPointCount = 0;
    totalPointCount = 0;
    tileBounds = Rect32(rectangle->left >> TileShift, rectangle->top >> TileShift,
                        rectangle->right >> TileShift, rectangle->bottom >> TileShift);
    tileOrigin = {tileBounds.left, tileBounds.top};
    nearestPoint = {-1, -1};
}

void PathDestinationCandidates::PrepareForPathfinding()
{
    if (prepared)
        return;
    prepared = 1;
    if (nearestPoint.x < 0)
        nearestPoint = referencePoint;
    if (unit && unit->debugGeneration == g_debugGeneration)
        PrintConsoleFormatted(g_game->console, "Recast!");
    if (unit)
    {
        int radius = 40;
        if (unit->definition->usesWaterApproach)
        {
            auto entry = g_objectClassRegistry->classes.find(stl::string("ShipL"));
            ScriptClassDefinition* definition =
                entry == g_objectClassRegistry->classes.end() ? nullptr : entry->second;
            radius = definition->stepLength;
        }
        g_pathfindingUnit = unit;
        int expansion = radius * 2;
        Rect32 rectangle((tileBounds.left << TileShift) - expansion,
                      (tileBounds.top << TileShift) - expansion,
                      (tileBounds.right << TileShift) + 15 + expansion,
                      (tileBounds.bottom << TileShift) + 15 + expansion);
        PathDestinationQueryContext context;
        context.objectFlagsMask = ~0u;
        context.candidates = this;
        RectangleArea query(rectangle);
        g_world->CullOccupiedPathDestinations(&query, &context);
    }
    if (!totalPointCount)
        totalPointCount = 1;
    selectedPoints.clear();
    for (unsigned int index = 0; index < trackedPointCount; ++index)
    {
        const Point32& point = *trackedPoints[index];
        if (point.x >= 0)
            selectedPoints.push_back(IntPair{point.x, point.y});
    }
}

unsigned int PathDestinationCandidates::AddPoint(int x, int y)
{
    World* world = g_world;
    if (x < world->bounds.left || x > world->bounds.right ||
        y < world->bounds.top || y > world->bounds.bottom)
    {
        return PointerValue(world);
    }

    const unsigned int gridX = static_cast<unsigned int>(x);
    const unsigned int gridY = static_cast<unsigned int>(y);
    unsigned int* occupancyWord =
        &world->coverageGrid.words[(gridY >> 4) * world->coverageGrid.wordsPerRow + (gridX >> 9)];
    if ((*occupancyWord >> ((gridX >> 4) & 31)) & 1u)
    {
        return PointerValue(occupancyWord);
    }

    Point32 tile(x >> CandidateTileShift, y >> CandidateTileShift);
    Point32* bucket = nullptr;
    if (tile.x >= tileBounds.left && tile.x <= tileBounds.right &&
        tile.y >= tileBounds.top && tile.y <= tileBounds.bottom)
    {
        Point32 relative;
        tile.Subtract(&relative, &tileOrigin);
        bucket = candidateBuckets[relative.x][relative.y];
    }

    int slot = 0;
    while (bucket[slot].x >= 0)
    {
        if (++slot == CandidateBucketCapacity)
        {
            return PointerValue(bucket);
        }
    }

    Point32* point = &bucket[slot];
    point->x = x;
    point->y = y;
    trackedPoints[trackedPointCount] = point;
    ++totalPointCount;
    ++trackedPointCount;

    const unsigned int oldDx = static_cast<unsigned int>(nearestPoint.x) - referencePoint.x;
    const unsigned int oldDy = static_cast<unsigned int>(nearestPoint.y) - referencePoint.y;
    const unsigned int dx = static_cast<unsigned int>(x) - referencePoint.x;
    const unsigned int dy = static_cast<unsigned int>(y) - referencePoint.y;
    if (dx * dx + dy * dy < oldDx * oldDx + oldDy * oldDy)
    {
        nearestPoint.x = x;
        nearestPoint.y = y;
    }

    const unsigned int index = (static_cast<unsigned int>(tile.y) - tileOrigin.y) * CandidateCountRowLength
                             + static_cast<unsigned int>(tile.x) - tileOrigin.x;
    IncrementCandidateCounts(candidateCounts, index);
    return index;
}

void AddPathDestinationCircle(PathDestinationCandidates* candidates, int x, int y, int radius)
{
    const double distance = radius ? static_cast<int>(static_cast<unsigned int>(radius) - 1u) : 0;
    for (int index = 0; index < kCircleSampleCount; ++index)
    {
        const double targetY = y + distance * g_pathDestinationDirections[index].y;
        const int targetX = static_cast<int>(distance * g_pathDestinationDirections[index].x + x);
        candidates->AddPoint(targetX, static_cast<int>(targetY));
        if (!radius)
            return;
    }
}

int IsPathDestinationObstacle(CVXMapObj* object, unsigned int context)
{
    CVXUnit* current = g_pathfindingUnit;
    if (object && (object->dwFlags & kUnitObjectFlag) && static_cast<CVXUnit*>(object)->health &&
        object != current && !(object->dwFlags & kIgnoredObstacleFlag))
        return 1;
    if (!(object->dwFlags & kDestinationLockFlag))
        return 0;
    if (current && current->path && object == static_cast<CVXPathRetry*>(current->path)->destinationLock)
        return 0;
    return 1;
}

int PathDestinationQueryContext::CullOverlappingPoints(CVXMapObj* object)
{
    CVXUnit* current = g_pathfindingUnit;
    unsigned int flags;
    if (!object || !((flags = object->dwFlags) & UnitObjectFlag) ||
        !static_cast<CVXUnit*>(object)->health || object == current || (flags & NonBlockingUnitFlag))
    {
        flags = object->dwFlags;
        if (!(flags & DestinationLockFlag) ||
            (current && current->path &&
             object == static_cast<CVXPathRetry*>(current->path)->destinationLock))
            return 1;
    }
    int radius;
    if (flags & UnitObjectFlag)
        radius = object->definition->stepLength;
    else
    {
        CVXDestLock* lock = static_cast<CVXDestLock*>(object);
        radius = lock->radius;
        if (!radius)
            radius = lock->owner->definition->stepLength;
    }
    const int centerX = object->position.x;
    const int centerY = object->position.y;
    PathDestinationCandidates* grid = candidates;
    radius += grid->unit->definition->stepLength;
    int right = (centerX + radius) >> TileShift;
    int left = (centerX - radius) >> TileShift;
    int top = (centerY - radius) >> TileShift;
    int bottom = (centerY + radius) >> TileShift;
    if (left < grid->tileBounds.left)
        left = grid->tileBounds.left;
    if (top < grid->tileBounds.top)
        top = grid->tileBounds.top;
    if (right > grid->tileBounds.right)
        right = grid->tileBounds.right;
    if (bottom > grid->tileBounds.bottom)
        bottom = grid->tileBounds.bottom;
    right -= grid->tileOrigin.x;
    left -= grid->tileOrigin.x;
    top -= grid->tileOrigin.y;
    bottom -= grid->tileOrigin.y;
    const unsigned int radiusSquared = static_cast<unsigned int>(radius) * radius;
    for (int y = top; y <= bottom; ++y)
    {
        int x = left;
        if (!grid->candidateCounts[y][x + 3])
            x += 4;
        while (x <= right)
        {
            auto& points = grid->candidateBuckets[x][y];
            int kept = 0;
            int visited = 0;
            for (; visited < PointsPerCell; ++visited)
            {
                if (points[visited].x < 0)
                    break;
                unsigned int dx = static_cast<unsigned int>(points[visited].x) - centerX;
                unsigned int dy = static_cast<unsigned int>(points[visited].y) - centerY;
                if (dx * dx + dy * dy > radiusSquared)
                {
                    if (kept != visited)
                        points[kept] = points[visited];
                    ++kept;
                }
                else
                    UpdateCandidateCounts(candidates->candidateCounts, y, x, 0xfefefeffu);
            }
            for (int index = kept; index < visited; ++index)
                points[index].x = -1;
            grid = candidates;
            if (!grid->candidateCounts[y][x + 3])
                x += 4;
            else
                ++x;
        }
    }
    return 1;
}

int IsPointClearOfObjects(const stl::deque<CVXMapObj*>* objects, int x, int y, int extraRadius)
{
    for (CVXMapObj* object : *objects)
    {
        const int radius = ObstacleRadius(object);
        const unsigned int dx = static_cast<unsigned int>(object->position.x) - static_cast<unsigned int>(x);
        const unsigned int dy = static_cast<unsigned int>(object->position.y) - static_cast<unsigned int>(y);
        const int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
        if (distance < static_cast<int>(static_cast<unsigned int>(radius) + static_cast<unsigned int>(extraRadius)))
            return 0;
    }
    return 1;
}

unsigned int IsDestinationClear(CVXUnit* unit, unsigned int x, unsigned int y, int clearance)
{
    g_pathfindingUnit = unit;
    stl::deque<CVXMapObj*> objects;
    int searchRadius = kDestinationClearanceSearchRadius;
    if (unit->definition->usesWaterApproach)
    {
        const auto ship = g_objectClassRegistry->classes.find(g_largestShipClassName);
        ScriptClassDefinition* definition =
            ship == g_objectClassRegistry->classes.end() ? nullptr : ship->second;
        searchRadius = definition->stepLength;
    }
    Point32 center(static_cast<int>(x), static_cast<int>(y));
    g_world->CollectObjectsInCircle(&objects, &center, searchRadius + clearance, ~0u,
        IsPathDestinationObstacle, 0, 0);
    return IsPointClearOfObjects(&objects, static_cast<int>(x), static_cast<int>(y), clearance);
}

void MarkAttachedPathsCrossingRectangle(Rect32 rectangle)
{
    World* world = g_world;
    RectanglePathMarkVisitor visitor(rectangle, world->bounds);
    Rect32 scan = visitor.area.bounds;
    scan.Intersect(&world->bounds);
    const unsigned int mask = visitor.objectFlagsMask;
    const int firstColumn = scan.left / SpatialCellSize;
    const int columnCount = scan.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = scan.bottom / SpatialCellSize;

    for (unsigned int row = scan.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const unsigned int top = row * SpatialCellSize;
        Rect32 cellBounds(firstColumn * SpatialCellSize, top,
                          (firstColumn + 1) * SpatialCellSize, top + SpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialCellsPerRow + firstColumn + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = visitor.area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartiallyOverlappingCell || overlap == FullyOverlappingCell)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartiallyOverlappingCell && !object->position.IsInside(&visitor.area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visitor.MarkIntersectingAttachedPath(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

bool RectanglePathMarkVisitor::MarkIntersectingAttachedPath(CVXMapObj* target)
{
    CVXPath* attached = static_cast<CVXUnit*>(target)->path;
    if (attached)
    {
        void* boundaryPath = reinterpret_cast<void*>(attached->IsDestinationFound());
        if (boundaryPath && PathIntersectsRectangleBoundary(boundaryPath, &rectangle))
            static_cast<CVXPathRetry*>(attached)->pathfindingFlags |= 0x20;
    }
    return true;
}

bool PathObstacleCollector::CollectObstacle(CVXMapObj* object)
{
    CVXUnit* unit = object && (object->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(object) : nullptr;
    if (IsNullOrDead(unit) || unit == source || HaveMatchingUnitAttachmentKeys(unit, source))
    {
        CObject* properties = object;
        if (!properties || !properties->CastTo(g_cvxDestLockClassName))
            return true;
        if (static_cast<CVXDestLock*>(object)->owner)
            return true;
    }
    obstacles.push_back(object);
    int radius;
    if (unit)
        radius = unit->definition->stepLength;
    else
    {
        CVXDestLock* lock = static_cast<CVXDestLock*>(object);
        radius = lock->radius;
        if (!radius)
            radius = lock->owner->definition->stepLength;
    }
    unsigned int dx = static_cast<unsigned int>(object->position.x) - targetPosition.x;
    unsigned int dy = static_cast<unsigned int>(object->position.y) - targetPosition.y;
    int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
    if (distance < static_cast<int>(static_cast<unsigned int>(source->definition->stepLength) + radius))
    {
        targetReady = 0;
        if (!unit || !(unit->dwFlags & NonBlockingUnitFlag))
            hasBlockingOverlap = 1;
    }
    return true;
}

void PathObstacleCollector::AdjustTargetPosition()
{
    if (targetPosition.x == source->position.x && targetPosition.y == source->position.y)
    {
        targetReady = 1;
        return;
    }

    const int stepY = (targetPosition.x - source->position.x) / 4;
    const int stepX = -(targetPosition.y - source->position.y) / 4;
    const bool usesWaterApproach = source->definition->usesWaterApproach != 0;
    Point32 bestPosition = targetPosition;
    int bestScore = InitialOverlapScore;
    int offsetX = -LateralSampleExtent * stepX;
    int offsetY = -LateralSampleExtent * stepY;

    for (int sample = -LateralSampleExtent; sample <= LateralSampleExtent;
         ++sample, offsetX += stepX, offsetY += stepY)
    {
        Point32 currentTarget = targetPosition;
        Point32 candidate(targetPosition.x + offsetX, targetPosition.y + offsetY);
        if (!IsTerrainCompatibleDestination(candidate, currentTarget, usesWaterApproach))
        {
            continue;
        }

        int overlap = 0;
        for (auto obstacle = obstacles.begin(); obstacle != obstacles.end(); ++obstacle)
        {
            const int dx = candidate.x - (*obstacle)->position.x;
            const int dy = candidate.y - (*obstacle)->position.y;
            const unsigned int distance = IntegerSquareRoot(
                static_cast<unsigned int>(dx) * dx + static_cast<unsigned int>(dy) * dy);
            const int penetration = static_cast<int>(
                static_cast<unsigned int>((*obstacle)->definition->stepLength)
                + source->definition->stepLength - distance);
            if (penetration > 0 && penetration > overlap)
            {
                overlap = penetration;
            }
        }

        const int score = (sample < 0 ? -sample : sample) * LateralSamplePenalty + overlap;
        if (score < bestScore)
        {
            bestScore = score;
            bestPosition = candidate;
        }
    }

    targetPosition = bestPosition;
    targetReady = 1;
}

bool PathGateEntry::CompareDescendingDistance(const PathGateEntry* other)
{
    return distance > other->distance;
}

void FindClearPointAlongRandomRay(Point32* result, CVXUnit* unit, unsigned int x, unsigned int y)
{
    ArmySquad* squad = GetUnitSquad(unit);
    if (!squad || squad->enemies.objectIds.size() <= 10 || unit->foeHandle == 0xffff)
    {
        const int degrees = g_game->randomGenerators[0].NextInt(0, 359);
        const double angle = degrees * kRadiansPerDegree;
        const int distance = unit->definition->stepLength;
        const int dx = static_cast<int>(sin(angle) * distance);
        const int dy = static_cast<int>(cos(angle) * distance);
        World* world = g_world;
        for (int attempt = 0; attempt < kRayAttemptCount; ++attempt)
        {
            if (!(world->coverageGrid.words[(y >> 4) * world->coverageGrid.wordsPerRow + (x >> 9)] &
                (1u << ((x >> 4) & 31))))
            {
                if (IsDestinationClear(unit, x, y, unit->definition->stepLength))
                {
                    result->x = x;
                    result->y = y;
                    return;
                }
                world = g_world;
            }
            x += dx;
            y += dy;
            if (static_cast<int>(x) < world->bounds.left || static_cast<int>(x) > world->bounds.right ||
                static_cast<int>(y) < world->bounds.top || static_cast<int>(y) > world->bounds.bottom)
                break;
        }
    }
    result->x = -1;
    result->y = -1;
}

void* PathDestinationCandidates::GetCell(int x, int y)
{
    if (x < tileBounds.left || x > tileBounds.right || y < tileBounds.top || y > tileBounds.bottom)
        return nullptr;
    unsigned int column = static_cast<unsigned int>(x) - tileOrigin.x;
    unsigned int row = static_cast<unsigned int>(y) - tileOrigin.y;
    return &candidateBuckets[column][row];
}
