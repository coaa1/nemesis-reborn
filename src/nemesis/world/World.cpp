#include "world/World.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "editor/AreaTool.h"
#include "editor/ConversationEditor.h"
#include "editor/ObjectPlacementTool.h"
#include "engine/Conversation.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "engine/Sequence.h"
#include "game/AI.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/CatapultSpotCache.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/DestinationLock.h"
#include "game/Exploration.h"
#include "game/GlobalSpells.h"
#include "game/NamedQuery.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectClassCollector.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/Unit.h"
#include "game/UnitTargetSearch.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ObjectPicking.h"
#include "ui/ScriptInterface.h"
#include "world/Area.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/PointVisibility.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainPassability.h"
#include "world/TerrainView.h"
#include "world/UnitPathDestination.h"
#include "world/Visible.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"

namespace
{
constexpr int SpatialCellSize = 256;
constexpr unsigned int SpatialColumns = 128;
constexpr unsigned int FactionBits = 0xffff;
constexpr unsigned int RestrictedPicking = 0x00200000;
constexpr unsigned int SuppressedMinimapObjects = 0x08040000;
constexpr unsigned int HiddenMinimapMarker = 0x00100000;
constexpr unsigned int HiddenUnitMarker = 0x04000000;
constexpr int VisualHitDistance = 200000000;

template<class Visitor>
void VisitRectangleCells(World& world, RectangleArea* area, unsigned int mask, Visitor visit)
{
    Rect32& query = area->bounds;
    int left = stl::max(query.left, world.bounds.left);
    int top = stl::max(query.top, world.bounds.top);
    int right = stl::min(query.right, world.bounds.right);
    int bottom = stl::min(query.bottom, world.bounds.bottom);
    int firstColumn = left / SpatialCellSize;
    int lastColumn = right / SpatialCellSize;
    unsigned int lastRow = static_cast<unsigned int>(bottom / SpatialCellSize);
    for (unsigned int row = static_cast<unsigned int>(top / SpatialCellSize); row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialColumns + column];
            if (cell.objectFlags & mask)
            {
                bool contained = cellBounds.IsContainedIn(&query) != 0;
                bool intersects = contained || cellBounds.Intersects(&query) != 0;
                if (intersects)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (!visit(object, contained))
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

bool ConsiderPartialPick(ObjectPickState* search, CVXMapObj* object)
{
    CVXVisibleEntity* visible = object->visibleObject
        ? static_cast<CVXVisibleEntity*>(object->visibleObject->CastTo(g_cvxVisibleEntityClassName)) : nullptr;
    if (!visible || (search->filter && !search->filter(object)))
    {
        return true;
    }

    int priority;
    Point32 position;
    if (visible->HitTest(search->screenX, search->screenY, &priority, 1))
    {
        if (search->bestHitPriority < priority ||
            (search->bestHitPriority == priority && search->bestHitY < object->GetPosition(&position)->y) ||
            (search->bestHitPriority == priority && search->bestHitY == object->GetPosition(&position)->y &&
                search->bestHitX < object->GetPosition(&position)->x) ||
            search->distanceSquared > VisualHitDistance)
        {
            search->bestHitPriority = priority;
            search->bestHitY = object->GetPosition(&position)->y;
            search->bestHitX = object->GetPosition(&position)->x;
            search->bestVisualHit = object;
            search->distanceSquared = VisualHitDistance;
        }
    }
    CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
    if (unit)
    {
        unsigned int dx = static_cast<unsigned int>(object->GetPosition(&position)->x) - search->worldX;
        unsigned int dy = static_cast<unsigned int>(object->GetPosition(&position)->y) - search->worldY;
        unsigned int radius = object->definition->stepLength;
        int distance = static_cast<int>(dx * dx + dy * dy);
        if (distance < static_cast<int>(radius * radius) && distance < search->distanceSquared)
        {
            search->distanceSquared = distance;
            search->nearestUnit = static_cast<CVXUnit*>(object);
        }
    }
    return true;
}

bool VisitPartialMinimapObject(MinimapMarkerVisitor* visitor, CVXMapObj* object)
{
    if (!(object->dwFlags & visitor->objectMask) || (object->dwFlags & SuppressedMinimapObjects))
    {
        return true;
    }
    CVXScriptObj* script = static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName));
    if (!script)
    {
        return true;
    }
    CVXUnit* unit = object->AsUnit();
    if (unit)
    {
        if (IsNullOrDead(unit) || unit->GetUnitFlags(HiddenUnitMarker))
        {
            return true;
        }
        if (visitor->player->visibilityMask & unit->dwFlags)
        {
            DrawMinimapObjectMarker(unit);
        }
        else if (!(unit->dwFlags & RestrictedPicking))
        {
            bool drawn = false;
            if (unit->definition->explorationMarkerEnabled)
            {
                int playerIndex = static_cast<int>(g_game->currentPlayer - g_game->players);
                Point32 position;
                if (g_world->explorationMap->IsPointExplored(unit->GetPosition(&position), playerIndex))
                {
                    DrawMinimapObjectMarker(unit);
                    drawn = true;
                }
            }
            if (!drawn)
            {
                object->AddFlags(HiddenMinimapMarker);
            }
        }
        return true;
    }
    CVXBuilding* building = object->AsBuilding();
    if (building)
    {
        if (IsNullOrDead(building))
        {
            return true;
        }
        if (visitor->player->visibilityMask & building->dwFlags)
        {
            CVXCatapult* catapult = static_cast<CVXCatapult*>(building->CastTo(g_cvxCatapultClassName));
            if (catapult)
            {
                DrawMinimapObjectDiamond(catapult);
            }
            if (building->sight > 0)
            {
                g_minimapSourceIds.push_back(object->Handle);
            }
        }
        else if (!(building->dwFlags & RestrictedPicking))
        {
            CVXCatapult* catapult = static_cast<CVXCatapult*>(building->CastTo(g_cvxCatapultClassName));
            if (!catapult)
            {
                return true;
            }
            bool drawn = false;
            if (catapult->definition->explorationMarkerEnabled)
            {
                Point32 position;
                if (g_world->explorationMap->IsPointExplored(
                    catapult->GetPosition(&position), visitor->player->playerIndex))
                {
                    DrawMinimapObjectDiamond(catapult);
                    drawn = true;
                }
            }
            if (!drawn)
            {
                object->AddFlags(HiddenMinimapMarker);
            }
        }
    }
    else if (!IsNullOrDead(script) && (script->dwFlags & visitor->player->visibilityMask) && script->sight > 0)
    {
        g_minimapSourceIds.push_back(object->Handle);
    }
    return true;
}

constexpr int DecorCellSize = 64;
constexpr unsigned int QueryExcludedFlag = 0x08000000;
constexpr unsigned int MessengerFlag = 0x04000000;

Rect32 ClipSpatialBounds(Rect32 rectangle, const Rect32& worldBounds)
{
    if (rectangle.left < worldBounds.left)
        rectangle.left = worldBounds.left;
    if (rectangle.top < worldBounds.top)
        rectangle.top = worldBounds.top;
    if (rectangle.right > worldBounds.right)
        rectangle.right = worldBounds.right;
    if (rectangle.bottom > worldBounds.bottom)
        rectangle.bottom = worldBounds.bottom;
    return rectangle;
}

template<class Visitor>
static void VisitRectangleObjects(World& world, Rect32* queryBounds, const Rect32& scanBounds,
                                  unsigned int mask, Visitor visitor)
{
    const int firstColumn = scanBounds.left / SpatialCellSize;
    const int lastColumn = scanBounds.right / SpatialCellSize;

    const unsigned int firstRow = scanBounds.top / SpatialCellSize;
    const unsigned int lastRow = scanBounds.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
                          (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        const unsigned int firstCell = row * SpatialColumns + firstColumn;
        const unsigned int endCell = row * SpatialColumns + lastColumn + 1;
        for (unsigned int cellIndex = firstCell; cellIndex < endCell; ++cellIndex)
        {
            SpatialObjectCell& cell = world.cells[cellIndex];
            if (cell.objectFlags & mask)
            {
                const bool contained = cellBounds.IsContainedIn(queryBounds) != 0;
                if (contained || cellBounds.Intersects(queryBounds))
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (!contained && !object->position.IsInside(queryBounds))
                            continue;
                        if (!(object->dwFlags & mask))
                            continue;
                        if (!visitor(object))
                            return;
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

CVXScriptObj* QueryScriptObject(CVXMapObj* object)
{
    return static_cast<CVXScriptObj*>(static_cast<CObject*>(object)->CastTo(g_scriptObjClassName));
}

ScriptClassDefinition* QueryObjectClass(CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

constexpr unsigned int SpatialGridColumns = 128;
constexpr int CandidateTileShift = 4;
constexpr int PointsPerCandidateBucket = 4;
constexpr int EmptyCandidateCoordinate = -1;
constexpr unsigned int DefinitionObstacleRadiusFlag = 0x400000;

enum class CellRelation
{
    Outside,
    Partial,
    Inside
};

int WrappedDifference(int first, int second)
{
    return static_cast<int>(static_cast<unsigned int>(first) - static_cast<unsigned int>(second));
}

int CoordinateMagnitude(int value)
{
    return value < 0 ? static_cast<int>(0u - static_cast<unsigned int>(value)) : value;
}

int SquaredCoordinateSum(int x, int y)
{
    const unsigned int unsignedX = static_cast<unsigned int>(x);
    const unsigned int unsignedY = static_cast<unsigned int>(y);
    return static_cast<int>(unsignedX * unsignedX + unsignedY * unsignedY);
}

CellRelation ClassifyCircleCellWrapped(Circle* circle, Rect32& cellBounds)
{
    Rect32 circleBounds;
    if (!circle->GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return CellRelation::Outside;
    }

    int nearX = CoordinateMagnitude(WrappedDifference(circle->center.x, cellBounds.left));
    int farX = CoordinateMagnitude(WrappedDifference(circle->center.x, cellBounds.right));
    int nearY = CoordinateMagnitude(WrappedDifference(circle->center.y, cellBounds.top));
    int farY = CoordinateMagnitude(WrappedDifference(circle->center.y, cellBounds.bottom));
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (SquaredCoordinateSum(farX, farY) <= circle->radiusSquared)
    {
        return CellRelation::Inside;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle->radius, 0, circle->radius, 0);
    Rect32 vertical = cellBounds;
    vertical.Inflate(0, circle->radius, 0, circle->radius);
    Point32 center(circle->center.x, circle->center.y);
    if (SquaredCoordinateSum(nearX, nearY) <= circle->radiusSquared ||
        center.IsInside(&horizontal) || center.IsInside(&vertical))
    {
        return CellRelation::Partial;
    }
    return CellRelation::Outside;
}

template<class Visit>
static void VisitCircleCells(SpatialObjectCell* cells, const Rect32& worldBounds, Circle* circle,
                             const Rect32& circleBounds, unsigned int mask, Visit visit)
{
    const Rect32 clipped = ClipSpatialBounds(circleBounds, worldBounds);
    const int firstColumn = clipped.left / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;
    const unsigned int firstRow = clipped.top / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                          static_cast<int>(row * SpatialCellSize + SpatialCellSize));
        const unsigned int rowBegin = row * SpatialGridColumns + firstColumn;
        SpatialObjectCell* end = &cells[rowBegin + columnCount];
        for (SpatialObjectCell* cell = &cells[rowBegin]; cell < end; ++cell)
        {
            if (cell->objectFlags & mask)
            {
                const CellRelation relation = ClassifyCircleCellWrapped(circle, cellBounds);
                if (relation != CellRelation::Outside)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CellRelation::Partial &&
                            SquaredCoordinateSum(WrappedDifference(object->position.x, circle->center.x),
                                                 WrappedDifference(object->position.y, circle->center.y)) >
                                circle->radiusSquared)
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visit(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

void DecrementCandidateCounts(PathDestinationCandidates& candidates, int x, int y)
{
    unsigned int borrow = 0;
    for (int offset = 0; offset < PointsPerCandidateBucket; ++offset)
    {
        unsigned char& count = candidates.candidateCounts[y][x + offset];
        const unsigned int decrement = 1u + borrow;
        borrow = count < decrement;
        count = static_cast<unsigned char>(count - decrement);
    }
}

void CullCandidatesForObstacle(PathDestinationQueryContext* context, CVXMapObj* object)
{
    if (!IsPathDestinationObstacle(object, 0))
    {
        return;
    }

    int radius = (object->dwFlags & DefinitionObstacleRadiusFlag)
        ? object->definition->stepLength : static_cast<CVXDestLock*>(object)->GetEffectiveRadius();
    Point32 center;
    object->GetPosition(&center);
    radius += context->candidates->unit->definition->stepLength;

    Rect32 candidateBounds((center.x - radius) >> CandidateTileShift,
                           (center.y - radius) >> CandidateTileShift,
                           (center.x + radius) >> CandidateTileShift,
                           (center.y + radius) >> CandidateTileShift);
    candidateBounds.Intersect(&context->candidates->tileBounds);
    Rect32 relativeBounds;
    candidateBounds = *candidateBounds.SubtractOffset(&relativeBounds, &context->candidates->tileOrigin);
    const unsigned int radiusSquared = static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius);

    for (int y = candidateBounds.top; y <= candidateBounds.bottom; ++y)
    {
        PathDestinationCandidates* candidates = context->candidates;
        int x = candidateBounds.left;
        if (!candidates->candidateCounts[y][x + PointsPerCandidateBucket - 1])
        {
            x += PointsPerCandidateBucket;
        }
        while (x <= candidateBounds.right)
        {
            Point32 (&points)[PointsPerCandidateBucket] = candidates->candidateBuckets[x][y];
            int keptCount = 0;
            int scannedCount = 0;
            for (; scannedCount < PointsPerCandidateBucket; ++scannedCount)
            {
                if (points[scannedCount].x < 0)
                {
                    break;
                }
                const unsigned int distance = CalculateSquaredDistance(
                    points[scannedCount].x, points[scannedCount].y, center.x, center.y);
                if (distance > radiusSquared)
                {
                    if (keptCount != scannedCount)
                    {
                        points[keptCount] = points[scannedCount];
                    }
                    ++keptCount;
                }
                else
                {
                    DecrementCandidateCounts(*context->candidates, x, y);
                }
            }
            for (int index = keptCount; index < scannedCount; ++index)
            {
                points[index].x = EmptyCandidateCoordinate;
            }
            candidates = context->candidates;
            x += candidates->candidateCounts[y][x + PointsPerCandidateBucket - 1]
                ? 1 : PointsPerCandidateBucket;
        }
    }
}

const unsigned int PlayerScopedObjectFlag = 0x00200000u;
const unsigned int PlayerFlagMask = 0x0000ffffu;
const int CircleContains = 2;

enum MapObjectFlags : unsigned int
{
    AllMapObjects = 0xffffffff,
    ExcludedFromAreaQueries = 0x08000000
};

constexpr unsigned int SpatialColumnsPerRow = 128;

int CircleCoordinateDistance(int coordinate, int boundary)
{
    const int difference = static_cast<int>(
        static_cast<unsigned int>(coordinate) - static_cast<unsigned int>(boundary));
    return difference < 0 ? static_cast<int>(0u - static_cast<unsigned int>(difference)) : difference;
}

CellRelation ClassifyCircleQueryCell(Circle& circle, Rect32& cellBounds)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return CellRelation::Outside;
    }

    int nearX = CircleCoordinateDistance(circle.center.x, cellBounds.left);
    int farX = CircleCoordinateDistance(circle.center.x, cellBounds.right);
    int nearY = CircleCoordinateDistance(circle.center.y, cellBounds.top);
    int farY = CircleCoordinateDistance(circle.center.y, cellBounds.bottom);
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (SquaredCoordinateSum(farX, farY) <= circle.radiusSquared)
    {
        return CellRelation::Inside;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical = cellBounds;
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    if (SquaredCoordinateSum(nearX, nearY) <= circle.radiusSquared ||
        static_cast<Point32*>(static_cast<void*>(&circle))->IsInside(&horizontal) || static_cast<Point32*>(static_cast<void*>(&circle))->IsInside(&vertical))
    {
        return CellRelation::Partial;
    }
    return CellRelation::Outside;
}

template<class Visitor>
static bool VisitCircleQueryCell(SpatialObjectCell& cell, Circle& circle, Rect32& cellBounds,
                                 unsigned int objectMask, Visitor& visit)
{
    if (!(cell.objectFlags & objectMask))
    {
        return true;
    }

    const CellRelation coverage = ClassifyCircleQueryCell(circle, cellBounds);
    if (coverage == CellRelation::Outside)
    {
        return true;
    }

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (coverage == CellRelation::Partial)
        {
            const int dx = static_cast<int>(
                static_cast<unsigned int>(object->position.x) - static_cast<unsigned int>(circle.center.x));
            const int dy = static_cast<int>(
                static_cast<unsigned int>(object->position.y) - static_cast<unsigned int>(circle.center.y));
            if (SquaredCoordinateSum(dx, dy) > circle.radiusSquared)
            {
                continue;
            }
        }
        if ((object->dwFlags & objectMask) && !visit(object))
        {
            return false;
        }
    }
    return true;
}

template<class Visitor>
static void VisitCircleQueryCells(SpatialObjectCell* cells, const Rect32& clippedBounds, Circle& circle,
                                  unsigned int objectMask, bool callColumnOffset, Visitor visit)
{
    const int firstColumn = clippedBounds.left / SpatialCellSize;
    const int lastColumn = clippedBounds.right / SpatialCellSize;
    const unsigned int firstRow = clippedBounds.top / SpatialCellSize;
    const unsigned int lastRow = clippedBounds.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, top,
                          (firstColumn + 1) * SpatialCellSize, top + SpatialCellSize);
        const unsigned int rowStart = row * SpatialColumnsPerRow;
        const unsigned int pastLastCell = rowStart + lastColumn + 1u;
        for (unsigned int index = rowStart + firstColumn; &cells[index] < &cells[pastLastCell]; ++index)
        {
            SpatialObjectCell& cell = cells[index];
            if (!VisitCircleQueryCell(cell, circle, cellBounds, objectMask, visit))
            {
                return;
            }
            if (callColumnOffset)
            {
                cellBounds.Offset(SpatialCellSize, 0);
            }
            else
            {
                cellBounds.left += SpatialCellSize;
                cellBounds.right += SpatialCellSize;
            }
        }
    }
}

constexpr int spatialCellSize = 256;
constexpr unsigned int spatialColumnCount = 128;
constexpr unsigned int playerFilteredObjectFlag = 0x200000;
constexpr unsigned int playerFlagsMask = 0xffff;
constexpr unsigned int starvationExcludedFlag = 0x08000000;
constexpr int starvationAmount = 20;
constexpr int foodCargoType = 1;
constexpr int goldResourceType = 0;

enum RectangleOverlap
{
    NoOverlap = 0,
    PartialOverlap = 1,
    FullOverlap = 2
};

constexpr unsigned int preferredDangerLimit = 3;

enum class RectangleVisitKind
{
    TargetSelection,
    Effect,
    FilteredCollection,
    FlagCollection
};

template<class Visitor>
static void VisitRectangleCells(World& world, RectangleArea& area, unsigned int mask,
                                RectangleVisitKind kind, Visitor visit)
{
    const bool useAreaClassification = kind == RectangleVisitKind::FilteredCollection ||
                                       kind == RectangleVisitKind::FlagCollection;
    Rect32 clipped = area.bounds;
    if (useAreaClassification)
    {
        clipped.Intersect(&world.bounds);
    }
    else
    {
        clipped.left = stl::max(clipped.left, world.bounds.left);
        clipped.top = stl::max(clipped.top, world.bounds.top);
        clipped.right = stl::min(clipped.right, world.bounds.right);
        clipped.bottom = stl::min(clipped.bottom, world.bounds.bottom);
    }
    const int firstColumn = clipped.left / spatialCellSize;
    const int columnCount = clipped.right / spatialCellSize - firstColumn + 1;
    const unsigned int lastRow = clipped.bottom / spatialCellSize;
    for (unsigned int row = clipped.top / spatialCellSize; row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * spatialCellSize);
        Rect32 cellBounds;
        if (kind == RectangleVisitKind::FilteredCollection)
        {
            cellBounds = Rect32(firstColumn * spatialCellSize, top,
                                (firstColumn + 1) * spatialCellSize, top + spatialCellSize);
        }
        else
        {
            cellBounds.left = firstColumn * spatialCellSize;
            cellBounds.top = top;
            cellBounds.right = (firstColumn + 1) * spatialCellSize;
            cellBounds.bottom = top + spatialCellSize;
        }
        const unsigned int rowStart = row * spatialColumnCount + firstColumn;
        SpatialObjectCell* rowEnd = &world.cells[rowStart + columnCount];
        for (unsigned int cellIndex = rowStart; &world.cells[cellIndex] < rowEnd; ++cellIndex)
        {
            SpatialObjectCell& cell = world.cells[cellIndex];
            if (cell.objectFlags & mask)
            {
                const int relation = useAreaClassification
                    ? area.ClassifyRectangleOverlap(&cellBounds)
                    : cellBounds.IsContainedIn(&area.bounds) ? FullOverlap
                      : cellBounds.Intersects(&area.bounds) ? PartialOverlap : NoOverlap;
                if (relation != NoOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == PartialOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visit(object))
                        {
                            return;
                        }
                    }
                }
            }
            if (kind != RectangleVisitKind::Effect)
            {
                cellBounds.Offset(spatialCellSize, 0);
            }
            else
            {
                cellBounds.left += spatialCellSize;
                cellBounds.right += spatialCellSize;
            }
        }
    }
}

int SubtractStarvationAmount(int amount)
{
    return stl::max(static_cast<int>(static_cast<unsigned int>(amount) - starvationAmount), 0);
}

constexpr unsigned int SpatialRowCellCount = 128;

enum SpatialOverlap
{
    NoSpatialOverlap = 0,
    PartialSpatialOverlap = 1,
    FullSpatialOverlap = 2
};

constexpr unsigned int ScriptObjectCollectionExcluded = 1u << 27;

Rect32 ClipCircleBounds(const Circle& circle, const Rect32& worldBounds)
{
    Rect32 clipped(circle.center.x - circle.radius, circle.center.y - circle.radius,
                   circle.center.x + circle.radius, circle.center.y + circle.radius);
    if (clipped.left < worldBounds.left)
    {
        clipped.left = worldBounds.left;
    }
    if (clipped.top < worldBounds.top)
    {
        clipped.top = worldBounds.top;
    }
    if (clipped.right > worldBounds.right)
    {
        clipped.right = worldBounds.right;
    }
    if (clipped.bottom > worldBounds.bottom)
    {
        clipped.bottom = worldBounds.bottom;
    }
    return clipped;
}

SpatialOverlap ClassifyCircleCellOverlap(Circle& circle, const Rect32& cellBounds, int verticalBottom)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return NoSpatialOverlap;
    }

    int nearX = circle.center.x - cellBounds.left;
    int farX = circle.center.x - cellBounds.right;
    int nearY = circle.center.y - cellBounds.top;
    int farY = circle.center.y - cellBounds.bottom;
    if (nearX < 0)
    {
        nearX = -nearX;
    }
    if (farX < 0)
    {
        farX = -farX;
    }
    if (nearY < 0)
    {
        nearY = -nearY;
    }
    if (farY < 0)
    {
        farY = -farY;
    }
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (farY * farY + farX * farX <= circle.radiusSquared)
    {
        return FullSpatialOverlap;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical(cellBounds.left, cellBounds.top, cellBounds.right, verticalBottom);
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    const bool overlaps = nearY * nearY + nearX * nearX <= circle.radiusSquared ||
        circle.center.IsInside(&horizontal) ||
        circle.center.IsInside(&vertical);
    return overlaps ? PartialSpatialOverlap : NoSpatialOverlap;
}

bool IsInsideCircle(const Point32& position, const Circle& circle)
{
    const int dx = position.x - circle.center.x;
    const int dy = position.y - circle.center.y;
    return dx * dx + dy * dy <= circle.radiusSquared;
}

void CollectPartialCircleScriptObject(CVXMapObj* object, ScriptObjectClassCollector& collector)
{
    CObject* candidate = object;
    CVXScriptObj* scriptObject = candidate ?
        static_cast<CVXScriptObj*>(candidate->CastTo(g_scriptObjClassName)) : nullptr;
    if (IsNullOrDead(scriptObject))
    {
        return;
    }
    if (!object->GetSelectionClass()->IsDerivedFrom(collector.classFilter))
    {
        return;
    }
    if (object->dwFlags & ScriptObjectCollectionExcluded)
    {
        return;
    }
    collector.output->objectIds.push_back(object->Handle);
}

constexpr unsigned int PlayerOwnedObjectFlag = 0x00200000u;

int AbsoluteCoordinateDistance(int distance)
{
    return distance < 0 ? -distance : distance;
}

CellRelation ClassifyCircleCell(Circle& circle, Rect32& cellBounds)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return CellRelation::Outside;
    }

    int nearX = AbsoluteCoordinateDistance(circle.center.x - cellBounds.left);
    int farX = AbsoluteCoordinateDistance(circle.center.x - cellBounds.right);
    int nearY = AbsoluteCoordinateDistance(circle.center.y - cellBounds.top);
    int farY = AbsoluteCoordinateDistance(circle.center.y - cellBounds.bottom);
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (farY * farY + farX * farX <= circle.radiusSquared)
    {
        return CellRelation::Inside;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical = cellBounds;
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    if (nearY * nearY + nearX * nearX <= circle.radiusSquared ||
        circle.center.IsInside(&horizontal) || circle.center.IsInside(&vertical))
    {
        return CellRelation::Partial;
    }
    return CellRelation::Outside;
}

bool IsInCircleYFirst(const CVXMapObj& object, const Circle& circle)
{
    const int dy = object.position.y - circle.center.y;
    const int dx = object.position.x - circle.center.x;
    return dx * dx + dy * dy <= circle.radiusSquared;
}

// Objects that belong to a player are offered only when that player is one the search covers.
bool IsOfferedCandidate(const CVXMapObj& object, unsigned int mask, const ObjectPlayerQueryMasks& masks)
{
    const unsigned int flags = object.dwFlags;
    return (mask & flags) && (!(flags & PlayerOwnedObjectFlag) || (masks.playerMask & flags & PlayerFlagMask));
}

constexpr unsigned int ExcludedMilitaryFlag = 0x08000000u;

CellRelation ClassifyCircleCell(Circle& circle, Rect32& cellBounds, int verticalBottom)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return CellRelation::Outside;
    }

    int nearX = AbsoluteCoordinateDistance(circle.center.x - cellBounds.left);
    int farX = AbsoluteCoordinateDistance(circle.center.x - cellBounds.right);
    int nearY = AbsoluteCoordinateDistance(circle.center.y - cellBounds.top);
    int farY = AbsoluteCoordinateDistance(circle.center.y - cellBounds.bottom);
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (farY * farY + farX * farX <= circle.radiusSquared)
    {
        return CellRelation::Inside;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical(cellBounds.left, cellBounds.top, cellBounds.right, verticalBottom);
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    Point32 center(circle.center.x, circle.center.y);
    if (nearY * nearY + nearX * nearX <= circle.radiusSquared ||
        center.IsInside(&horizontal) || center.IsInside(&vertical))
    {
        return CellRelation::Partial;
    }
    return CellRelation::Outside;
}

bool IsInCircle(const CVXMapObj& object, const Circle& circle)
{
    const int dx = object.position.x - circle.center.x;
    const int dy = object.position.y - circle.center.y;
    return dx * dx + dy * dy <= circle.radiusSquared;
}

void CountMilitaryCandidate(CVXMapObj& object, SettlementMilitaryCountVisitor& query)
{
    CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(object.CastTo(g_scriptObjClassName));
    if (!IsNullOrDead(scriptObject) &&
        object.GetSelectionClass()->IsDerivedFrom(query.militaryClass) &&
        !(object.dwFlags & ExcludedMilitaryFlag))
    {
        ++*query.count;
    }
}

const int kSpatialCellSize = 256;
constexpr int InitialSettlementSlots = 10;
constexpr int SignedSpatialColumns = 128;

// The original sizes the array without the overflow check later compilers add to new[];
// the element count goes in the word before the array, as delete[] expects.
template<class T> T* NewArrayUnchecked(unsigned int count)
{
    void* memory = operator new[](count * sizeof(T) + sizeof(unsigned int));
    return new (memory) T[count];
}

constexpr int SpatialRowHeight = 256;
constexpr int SpatialCellsPerRow = 128;
constexpr unsigned int DecorCellBitShift = 4;
constexpr unsigned int DecorBlockBitShift = 6;
constexpr unsigned int DecorStorageByteShift = 9;

Logger* GetWorldLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int MapInitializationScriptCount = 11;
const unsigned int kSelectionSpatialCellSize = 256;
const unsigned int kSelectionSpatialRowCells = 128;
const int kPartiallyInsideCircle = 1;
const int kInsideCircle = 2;

template<class Visitor>
static bool VisitCircleCells(World& world, Circle& circle, const unsigned int& mask, Visitor visit)
{
    Rect32 searchBounds;
    circle.GetBoundingRectangle(&searchBounds);
    searchBounds.Intersect(&world.bounds);
    const int firstColumn = searchBounds.left / static_cast<int>(kSelectionSpatialCellSize);
    const unsigned int firstRow = searchBounds.top / static_cast<int>(kSelectionSpatialCellSize);
    const unsigned int lastRow = searchBounds.bottom / static_cast<int>(kSelectionSpatialCellSize);
    const int lastColumn = searchBounds.right / static_cast<int>(kSelectionSpatialCellSize);
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(
            static_cast<unsigned int>(firstColumn) * kSelectionSpatialCellSize, row * kSelectionSpatialCellSize,
            (static_cast<unsigned int>(firstColumn) + 1) * kSelectionSpatialCellSize, (row + 1) * kSelectionSpatialCellSize);
        const unsigned int firstCell = row * kSelectionSpatialRowCells + firstColumn;
        const unsigned int endCell = row * kSelectionSpatialRowCells + static_cast<unsigned int>(lastColumn) + 1;
        for (unsigned int cellIndex = firstCell; cellIndex < endCell; ++cellIndex)
        {
            SpatialObjectCell& cell = world.cells[cellIndex];
            if (cell.objectFlags & mask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == kPartiallyInsideCircle || relation == kInsideCircle)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == kPartiallyInsideCircle &&
                            circle.ClassifyPoint(&object->position) != kInsideCircle)
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visit(object))
                        {
                            return false;
                        }
                    }
                }
            }
            cellBounds.Offset(kSelectionSpatialCellSize, 0);
        }
    }
    return true;
}

Circle MakeSpatialQueryCircle(const Point32& center, int radius)
{
    Circle circle;
    circle.center.x = center.x;
    circle.center.y = center.y;
    circle.radius = radius;
    circle.radiusSquared = static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius);
    return circle;
}

const int kSelectCandidateAndStop = 0x55555555;
const int kSelectCandidate = 1;
constexpr int SpatialCellExtent = 256;

enum
{
    CircleIntersectsRectangle = 1
};

bool CollectCircleCell(Circle& circle, SpatialObjectCell& cell, const Rect32& cellBounds,
    unsigned int mask, SpatialObjectCollector& collector)
{
    if (!(cell.objectFlags & mask))
    {
        return true;
    }
    const int relation = circle.ClassifyRectangle(&cellBounds);
    if (relation != CircleIntersectsRectangle && relation != CircleContains)
    {
        return true;
    }
    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (relation == CircleIntersectsRectangle && circle.ClassifyPoint(&object->position) != CircleContains)
        {
            continue;
        }
        if ((object->dwFlags & mask) && collector.objectMask.MatchesPlayerMask(object)
            && collector.CollectObject(object) == 0)
        {
            return false;
        }
    }
    return true;
}

const int kPersistedSpatialCellSize = 256;
const int kSpatialRowCellCount = 128;
const int kIntersectingSpatialRegion = 1;
const int kContainedSpatialRegion = 2;
const int kLoadingPersistMode = 1;

template<class Visitor>
static void VisitCircleCells(SpatialObjectCell* cells, const Rect32& worldBounds, Circle& circle,
                            const unsigned int& objectMask, Visitor visit)
{
    Rect32 queryBounds;
    circle.GetBoundingRectangle(&queryBounds);
    queryBounds.Intersect(&worldBounds);
    const int firstColumn = queryBounds.left / kPersistedSpatialCellSize;
    const int lastColumn = queryBounds.right / kPersistedSpatialCellSize;
    const unsigned int firstRow = queryBounds.top / kPersistedSpatialCellSize;
    const unsigned int lastRow = queryBounds.bottom / kPersistedSpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kPersistedSpatialCellSize, row * kPersistedSpatialCellSize,
                         (firstColumn + 1) * kPersistedSpatialCellSize, (row + 1) * kPersistedSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * kSpatialRowCellCount + column];
            if (cell.objectFlags & objectMask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == kIntersectingSpatialRegion || relation == kContainedSpatialRegion)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == kIntersectingSpatialRegion &&
                            circle.ClassifyPoint(&object->position) != kContainedSpatialRegion)
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectMask) && !visit(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kPersistedSpatialCellSize, 0);
        }
    }
}

const int kClearedSpatialCellSize = 256;
const int kClearedSpatialRowCells = 128;

void ClearSpatialCells(SpatialObjectCell* cells, int cellCount)
{
    for (int index = 0; index < cellCount; ++index)
    {
        SpatialObjectCell& cell = cells[index];
        while (cell.firstObject)
        {
            delete cell.firstObject;
        }
        cell.tail = nullptr;
        cell.firstObject = nullptr;
        cell.objectFlags = 0;
    }
}

constexpr unsigned int VictoryConditionInterval = 3333;
constexpr unsigned int VictoryConditionOrdinaryPlayerCount = 7;
constexpr unsigned int FinalVictoryConditionPlayer = 8;
const unsigned int kSpatialColumns = 128;
const unsigned int kPlayerFilteredObject = 0x200000;
const unsigned int kPlayerFlags = 0xffff;

template<class Visitor>
static bool VisitSpatialCells(World& world, Rect32 queryBounds, Visitor visitor, bool advanceWithOffset = false)
{
    if (queryBounds.left < world.bounds.left)
        queryBounds.left = world.bounds.left;
    if (queryBounds.top < world.bounds.top)
        queryBounds.top = world.bounds.top;
    if (queryBounds.right > world.bounds.right)
        queryBounds.right = world.bounds.right;
    if (queryBounds.bottom > world.bounds.bottom)
        queryBounds.bottom = world.bounds.bottom;

    int firstColumn = queryBounds.left / kSpatialCellSize;
    unsigned int firstRow = queryBounds.top / kSpatialCellSize;
    unsigned int lastRow = queryBounds.bottom / kSpatialCellSize;
    unsigned int columnCount = static_cast<unsigned int>(queryBounds.right / kSpatialCellSize) - firstColumn + 1;
    if (firstRow > lastRow || queryBounds.right / kSpatialCellSize < firstColumn)
        return false;

    unsigned int rowCount = lastRow - firstRow + 1;
    unsigned int row = firstRow;
    do
    {
        Rect32 cellBounds(
            static_cast<unsigned int>(firstColumn) * kSpatialCellSize, row * kSpatialCellSize,
            (static_cast<unsigned int>(firstColumn) + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (unsigned int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialColumns + firstColumn + column];
            if (visitor(cell, cellBounds))
                return true;
            if (advanceWithOffset)
            {
                cellBounds.Offset(kSpatialCellSize, 0);
            }
            else
            {
                cellBounds.left = static_cast<unsigned int>(cellBounds.left) + kSpatialCellSize;
                cellBounds.right = static_cast<unsigned int>(cellBounds.right) + kSpatialCellSize;
            }
        }
        ++row;
    } while (--rowCount);
    return false;
}

CellRelation ClassifyRectangleCell(Rect32& cellBounds, Rect32& areaBounds)
{
    if (cellBounds.IsContainedIn(&areaBounds))
        return CellRelation::Inside;
    return cellBounds.Intersects(&areaBounds) ? CellRelation::Partial : CellRelation::Outside;
}

int SquaredDistance(int dx, int dy)
{
    return static_cast<int>(static_cast<unsigned int>(dx) * dx + static_cast<unsigned int>(dy) * dy);
}

CellRelation ClassifyCircleCellBySquaredDistance(Circle& circle, Rect32& cellBounds)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
        return CellRelation::Outside;

    int nearX = circle.center.x - cellBounds.left;
    int farX = circle.center.x - cellBounds.right;
    int nearY = circle.center.y - cellBounds.top;
    int farY = circle.center.y - cellBounds.bottom;
    if (nearX < 0)
        nearX = -nearX;
    if (farX < 0)
        farX = -farX;
    if (nearY < 0)
        nearY = -nearY;
    if (farY < 0)
        farY = -farY;
    if (nearX > farX)
        stl::swap(nearX, farX);
    if (nearY > farY)
        stl::swap(nearY, farY);
    if (SquaredDistance(farX, farY) <= circle.radiusSquared)
        return CellRelation::Inside;

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical = cellBounds;
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    Point32 center = {circle.center.x, circle.center.y};
    if (SquaredDistance(nearX, nearY) <= circle.radiusSquared ||
        center.IsInside(&horizontal) || center.IsInside(&vertical))
        return CellRelation::Partial;
    return CellRelation::Outside;
}

constexpr unsigned int SpatialRowCells = 128;
constexpr unsigned int ObjectPlayerBits = 0xffff;

int AbsoluteCoordinateDistance(int first, int second)
{
    const int distance = first - second;
    return distance < 0 ? -distance : distance;
}

CellRelation ClassifyCircleCellWithVerticalBottom(Circle& circle, Rect32& cellBounds, int verticalBottom)
{
    Rect32 circleBounds;
    if (!circle.GetBoundingRectangle(&circleBounds)->Intersects(&cellBounds))
    {
        return CellRelation::Outside;
    }

    int nearX = AbsoluteCoordinateDistance(circle.center.x, cellBounds.left);
    int farX = AbsoluteCoordinateDistance(circle.center.x, cellBounds.right);
    int nearY = AbsoluteCoordinateDistance(circle.center.y, cellBounds.top);
    int farY = AbsoluteCoordinateDistance(circle.center.y, cellBounds.bottom);
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (farY * farY + farX * farX <= circle.radiusSquared)
    {
        return CellRelation::Inside;
    }

    Rect32 horizontal = cellBounds;
    horizontal.Inflate(circle.radius, 0, circle.radius, 0);
    Rect32 vertical(cellBounds.left, cellBounds.top, cellBounds.right, verticalBottom);
    vertical.Inflate(0, circle.radius, 0, circle.radius);
    Point32& center = circle.center;
    if (nearY * nearY + nearX * nearX <= circle.radiusSquared ||
        center.IsInside(&horizontal) || center.IsInside(&vertical))
    {
        return CellRelation::Partial;
    }
    return CellRelation::Outside;
}

void ApplyObjectOccupancy(CVXMapObj& object, OccupancyQueryContext& filter)
{
    EntityResource* entity = reinterpret_cast<EntityResource*>(object.GetDefinitionData());
    ApplyEntityOccupancyToTerrain(entity, object.position.x, object.position.y,
        filter.bounds.left, filter.bounds.top, filter.bounds.right, filter.bounds.bottom);
}

const int kObjectScanSpatialCellSize = 256;
const unsigned int kExcludedFromExplorationAndTotals = 0x08000000u;
const unsigned int kUnitObjectFlag = 0x00400000u;
const unsigned int kUnitStrengthMask = 0xffffu;
const int kFirstWagonCargoType = 0;

template<class Visitor>
static void VisitRectangleObjects(SpatialObjectCell* cells, const Rect32& worldBounds,
                                  Rect32& requested, unsigned int objectMask, Visitor visitor,
                                  const Rect32* viewBounds = nullptr)
{
    const Rect32& scanBounds = viewBounds ? *viewBounds : requested;
    const int left = stl::max(scanBounds.left, worldBounds.left);
    const int top = stl::max(scanBounds.top, worldBounds.top);
    const int right = stl::min(scanBounds.right, worldBounds.right);
    const int bottom = stl::min(scanBounds.bottom, worldBounds.bottom);
    const int firstColumn = left / kObjectScanSpatialCellSize;
    const int lastColumn = right / kObjectScanSpatialCellSize;
    const unsigned int firstRow = static_cast<unsigned int>(top / kObjectScanSpatialCellSize);
    const unsigned int lastRow = static_cast<unsigned int>(bottom / kObjectScanSpatialCellSize);

    if (firstRow > lastRow)
    {
        return;
    }

    const unsigned int rowCount = lastRow - firstRow + 1;
    for (unsigned int rowOffset = 0; rowOffset < rowCount; ++rowOffset)
    {
        const unsigned int row = firstRow + rowOffset;
        const unsigned int firstCell = row * kSpatialColumns + static_cast<unsigned int>(firstColumn);
        const unsigned int endCell = row * kSpatialColumns + static_cast<unsigned int>(lastColumn) + 1;
        SpatialObjectCell* rowEnd = &cells[endCell];
        int column = firstColumn;
        for (unsigned int cellIndex = firstCell; &cells[cellIndex] < rowEnd; ++cellIndex, ++column)
        {
            SpatialObjectCell& cell = cells[cellIndex];
            if (!(cell.objectFlags & objectMask))
            {
                continue;
            }

            Rect32 cellBounds(column * kObjectScanSpatialCellSize, static_cast<int>(row * kObjectScanSpatialCellSize),
                              (column + 1) * kObjectScanSpatialCellSize, static_cast<int>((row + 1) * kObjectScanSpatialCellSize));
            const bool contained = cellBounds.IsContainedIn(&requested) != 0;
            if (!contained && !cellBounds.Intersects(&requested))
            {
                continue;
            }

            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
            {
                if (!contained && !object->position.IsInside(&requested))
                {
                    continue;
                }
                if (!(object->dwFlags & objectMask))
                {
                    continue;
                }
                if (!visitor(object))
                {
                    return;
                }
            }
        }
    }
}

constexpr unsigned int spatialGridColumns = 128;

struct SpatialQueryRange
{
    Rect32 clippedBounds;
    int firstColumn;
    int lastColumn;
    unsigned int firstRow;
    unsigned int lastRow;
};

SpatialQueryRange GetSpatialQueryRange(const Rect32& queryBounds, const Rect32& worldBounds)
{
    SpatialQueryRange range;
    range.clippedBounds = queryBounds;
    range.clippedBounds.left = stl::max(range.clippedBounds.left, worldBounds.left);
    range.clippedBounds.top = stl::max(range.clippedBounds.top, worldBounds.top);
    range.clippedBounds.right = stl::min(range.clippedBounds.right, worldBounds.right);
    range.clippedBounds.bottom = stl::min(range.clippedBounds.bottom, worldBounds.bottom);
    range.firstColumn = range.clippedBounds.left / spatialCellSize;
    range.lastColumn = range.clippedBounds.right / spatialCellSize;
    range.firstRow = static_cast<unsigned int>(range.clippedBounds.top / spatialCellSize);
    range.lastRow = static_cast<unsigned int>(range.clippedBounds.bottom / spatialCellSize);
    return range;
}

Rect32 GetSpatialCellBounds(int column, unsigned int row)
{
    return Rect32(column * spatialCellSize, row * spatialCellSize,
                  (column + 1) * spatialCellSize, (row + 1) * spatialCellSize);
}
}

void World::RenderMinimapMarkersInRegion(RectangleArea* query, MinimapMarkerVisitor* visitor)
{
    unsigned int mask = visitor->objectMask;
    VisitRectangleCells(*this, query, mask, [&](CVXMapObj* object, bool contained)
    {
        if (contained)
        {
            return !(object->dwFlags & mask) || visitor->VisitObject(object);
        }
        return !object->position.IsInside(&query->bounds) || VisitPartialMinimapObject(visitor, object);
    });
}

DecorExclusionRegion* DecorExclusionRegion::InvalidateAndCopyBounds(const Rect32* rectangle)
{
    regionWord = -1;
    bounds = *rectangle;
    return this;
}

void World::FindPickCandidatesInArea(RectangleArea* area, ObjectPickState* search)
{
    unsigned int mask = search->objectMask;
    VisitRectangleCells(*this, area, mask, [&](CVXMapObj* object, bool contained)
    {
        if (!contained && !object->position.IsInside(&area->bounds))
        {
            return true;
        }
        unsigned int flags = object->dwFlags;
        if (!(mask & flags) ||
            ((flags & RestrictedPicking) && !(search->factionMask & flags & FactionBits)))
        {
            return true;
        }
        return contained ? search->ConsiderObject(object) : ConsiderPartialPick(search, object);
    });
}

void World::ReapplyPositionsInArea(RectangleArea* area, const unsigned int* mask)
{
    const Rect32 scanBounds = ClipSpatialBounds(area->bounds, bounds);
    VisitRectangleObjects(*this, &area->bounds, scanBounds, *mask, [](CVXMapObj* object)
    {
        if (!object->visibleObject)
        {
            Point32 position = object->position;
            object->SetPosition(&position, 1, 1);
        }
        return true;
    });
}

void World::CreateDecorOutsideExcludedBounds(const Rect32* area, const DecorExclusionRegion* excludedRegion)
{
    Point32 position;
    position.x = area->left - area->left % DecorCellSize;
    position.y = area->top - area->top % DecorCellSize;
    int right = area->right;
    int bottom = area->bottom;
    if (position.x < bounds.left)
        position.x = bounds.left;
    if (position.y < bounds.top)
        position.y = bounds.top;
    if (right > bounds.right)
        right = bounds.right;
    if (bottom > bounds.bottom)
        bottom = bounds.bottom;
    const int firstX = position.x;
    for (; position.y <= bottom; position.y += DecorCellSize)
    {
        for (position.x = firstX; position.x <= right; position.x += DecorCellSize)
        {
            const unsigned int x = position.x;
            const unsigned int y = position.y;
            const unsigned int encoded = (decorGrid.cells[(y >> 6) * decorGrid.rowStride + (x >> 7)]
                                          >> ((x >> 6 & 1) * 16)) & 0xffff;
            if (!encoded)
                continue;
            Rect32 graphicBounds;
            GetProjectedGraphicBounds(encoded, position.x, position.y, &graphicBounds);
            const Rect32& excluded = excludedRegion->bounds;
            if (graphicBounds.right < excluded.left || excluded.right < graphicBounds.left ||
                graphicBounds.bottom < excluded.top || excluded.bottom < graphicBounds.top)
            {
                if (g_mapView->viewport.Intersects(&graphicBounds))
                {
                    CVXVisibleDecorObj* object = new CVXVisibleDecorObj(&position, encoded);
                    object->RestartAnimationScheduling();
                }
            }
        }
    }
}

void World::CullOccupiedPathDestinations(RectangleArea* query, PathDestinationQueryContext* context)
{
    Rect32& queryBounds = query->bounds;
    const Rect32 clipped = ClipSpatialBounds(queryBounds, bounds);
    const unsigned int mask = context->objectFlagsMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;
    const unsigned int firstRow = clipped.top / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                          static_cast<int>(row * SpatialCellSize + SpatialCellSize));
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialGridColumns + firstColumn + column];
            if (cell.objectFlags & mask)
            {
                const bool contained = cellBounds.IsContainedIn(&queryBounds) != 0;
                const bool overlaps = contained || cellBounds.Intersects(&queryBounds);
                if (overlaps)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (contained)
                        {
                            if ((object->dwFlags & mask) && !context->CullOverlappingPoints(object))
                            {
                                return;
                            }
                        }
                        else if (object->position.IsInside(&queryBounds) && (object->dwFlags & mask))
                        {
                            CullCandidatesForObstacle(context, object);
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

__declspec(noinline) bool ObjectPlayerQueryMasks::MatchesPlayerMask(const CVXMapObj* target)
{
    if (target->dwFlags & PlayerScopedObjectFlag)
        return (playerMask & target->dwFlags & PlayerFlagMask) != 0;
    return true;
}

ClassListAreaQuery::ClassListAreaQuery(unsigned int collectIds, ScriptObjectList* output, stl::string classNames)
    : objectMask(AllMapObjects), results(output), classes(), collect(collectIds), found(0)
{
    stl::string::size_type offset = 0;
    while (offset < classNames.size())
    {
        stl::string::size_type delimiter = classNames.find(',', offset);
        if (delimiter == stl::string::npos)
        {
            delimiter = classNames.size();
        }

        const stl::string className = stl::string(classNames.c_str()).substr(offset, delimiter - offset);
        offset = delimiter + 1;

        const auto entry = g_objectClassRegistry->classes.find(className.c_str());
        if (entry != g_objectClassRegistry->classes.end() && entry->second)
        {
            classes.push_back(entry->second);
        }
    }
}

bool ClassListAreaQuery::VisitObject(CVXMapObj* object)
{
    CObject* candidate = object;
    CVXScriptObj* scriptObject =
        candidate ? static_cast<CVXScriptObj*>(candidate->CastTo(g_scriptObjClassName)) : nullptr;
    if (IsNullOrDead(scriptObject) || (object->dwFlags & ExcludedFromAreaQueries))
    {
        return true;
    }

    for (ScriptClassDefinition* classDefinition : classes)
    {
        if (!object->GetSelectionClass()->IsDerivedFrom(classDefinition))
        {
            continue;
        }
        if (!collect)
        {
            found = 1;
            return false;
        }
        results->objectIds.push_back(object->Handle);
        return true;
    }
    return true;
}

void World::CollectLiveClassObjectIdsInArea(RectangleArea* region, ClassPlayerAreaQueryCollector* query)
{
    Rect32 scanBounds;
    region->CopyViewBounds(&scanBounds);
    scanBounds = ClipSpatialBounds(scanBounds, bounds);
    VisitRectangleObjects(*this, &region->bounds, scanBounds, query->playerMask, [query](CVXMapObj* object)
    {
        if (!IsNullOrDead(QueryScriptObject(object)) &&
            QueryObjectClass(object)->IsDerivedFrom(query->classInfo) &&
            !(object->dwFlags & QueryExcludedFlag))
        {
            query->results->objectIds.push_back(object->Handle);
        }
        return true;
    });
}

void World::FindOrCollectFlaggedClassObjectsInArea(RectangleArea* region, FlaggedClassAreaQuery* query)
{
    Rect32 scanBounds;
    region->CopyViewBounds(&scanBounds);
    scanBounds = ClipSpatialBounds(scanBounds, bounds);
    VisitRectangleObjects(*this, &region->bounds, scanBounds, query->objectMask, [query](CVXMapObj* object)
    {
        if (!(object->dwFlags & query->objectMask))
            return true;
        if (!QueryObjectClass(object)->IsDerivedFrom(query->classInfo))
            return true;
        if (IsNullOrDead(QueryScriptObject(object)))
            return true;
        const unsigned int flags = object->dwFlags;
        if (flags & QueryExcludedFlag)
            return true;
        if (query->excludeMessengers && (flags & MessengerFlag))
            return true;
        if (!query->collect)
        {
            query->found = 1;
            return false;
        }
        query->results->objectIds.push_back(object->Handle);
        return true;
    });
}

void World::QueryObjectsInRectangle(RectangleArea* region, ClassListAreaQuery* query)
{
    Rect32 scanBounds;
    region->CopyViewBounds(&scanBounds);
    scanBounds = ClipSpatialBounds(scanBounds, bounds);
    VisitRectangleObjects(*this, &region->bounds, scanBounds, query->objectMask, [query](CVXMapObj* object)
    {
        if (IsNullOrDead(QueryScriptObject(object)) || (object->dwFlags & QueryExcludedFlag))
            return true;
        for (ScriptClassDefinition* classInfo : query->classes)
        {
            if (!QueryObjectClass(object)->IsDerivedFrom(classInfo))
                continue;
            if (!query->collect)
            {
                query->found = 1;
                return false;
            }
            query->results->objectIds.push_back(object->Handle);
            break;
        }
        return true;
    });
}

void World::VisitObjectsInCircle(Circle* circle, ClassListAreaQuery* visitor)
{
    Rect32 queryBounds;
    circle->GetBoundingRectangle(&queryBounds);
    VisitCircleQueryCells(cells, ClipSpatialBounds(queryBounds, bounds), *circle, visitor->objectMask, false,
                          [visitor](CVXMapObj* object) { return visitor->VisitObject(object); });
}

void World::CollectFlaggedObjectsInCircle(Circle* circle, FlaggedSpatialObjectCollector* visitor)
{
    Rect32 queryBounds(circle->center.x - circle->radius, circle->center.y - circle->radius,
                       circle->center.x + circle->radius, circle->center.y + circle->radius);
    VisitCircleQueryCells(cells, ClipSpatialBounds(queryBounds, bounds), *circle, visitor->objectMask, false,
                          [visitor](CVXMapObj* object) { return visitor->CollectObject(object); });
}

void World::VisitObjectsInRectangle(RectangleArea* area, FlaggedSpatialObjectCollector* visitor)
{
    Rect32& queryBounds = area->bounds;
    const Rect32 clipped = ClipSpatialBounds(queryBounds, bounds);
    const unsigned int mask = visitor->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;
    const unsigned int firstRow = clipped.top / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                          static_cast<int>(row * SpatialCellSize + SpatialCellSize));
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialGridColumns + firstColumn + column];
            if (cell.objectFlags & mask)
            {
                const bool contained = cellBounds.IsContainedIn(&queryBounds) != 0;
                const bool overlaps = contained || cellBounds.Intersects(&queryBounds);
                if (overlaps)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if ((contained || object->position.IsInside(&queryBounds)) &&
                            (object->dwFlags & mask) && !visitor->CollectObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

void World::FindVisibilityQueryMatchInCircle(Circle* circle, BuildingVisibilitySearchContext* query)
{
    Rect32 queryBounds(circle->center.x - circle->radius, circle->center.y - circle->radius,
                       circle->center.x + circle->radius, circle->center.y + circle->radius);
    const auto continueSearch = [query](CVXMapObj* object)
    {
        CVXScriptObj* observer = static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName));
        if (!observer || observer->IsDead() || !observer->IsInSight(query->building))
        {
            return true;
        }
        query->found = true;
        return false;
    };
    VisitCircleQueryCells(cells, ClipSpatialBounds(queryBounds, bounds), *circle, query->objectMask, true,
                          continueSearch);
}

void World::SelectBuildingTargetInRectangle(RectangleArea* area, BuildingTargetSelection* selection)
{
    const unsigned int mask = selection->objectMask;
    VisitRectangleCells(*this, *area, mask, RectangleVisitKind::TargetSelection, [selection](CVXMapObj* object)
    {
        if ((object->dwFlags & playerFilteredObjectFlag) &&
            !(selection->playerMask & object->dwFlags & playerFlagsMask))
        {
            return true;
        }
        CVXUnit* candidate = object->AsUnit();
        CVXUnit* selector = selection->selector;
        if (!selector->CanAttackTarget(candidate))
        {
            return true;
        }
        if (candidate->definition->targetEligibility < 0 || (candidate->dwFlags & playerFilteredObjectFlag))
        {
            return true;
        }
        const int score = selector->GetSeparationDistance(candidate);
        selector = selection->selector;
        if (score > selector->sight)
        {
            return true;
        }
        if (!selection->selectedTarget)
        {
            selection->selectedPreferred = candidate->GetDanger() <= preferredDangerLimit;
            selection->selectedTarget = candidate;
            selection->selectedScore = score;
            return true;
        }
        if (score < selector->minrange)
        {
            return true;
        }
        if (score <= selector->range)
        {
            selection->selectedTarget = candidate;
            return false;
        }
        if (candidate->GetDanger() <= preferredDangerLimit &&
            (!selection->selectedPreferred || score <= selection->selectedScore))
        {
            selection->selectedTarget = candidate;
            selection->selectedScore = score;
        }
        return true;
    });
}

void World::ApplyGoldenRainInRectangle(RectangleArea* area, GoldenRainContext* context)
{
    VisitRectangleCells(*this, *area, context->objectMask, RectangleVisitKind::Effect, [context](CVXMapObj* object)
    {
        ScriptClassDefinition* definition = QueryObjectClass(object);
        if (!definition->IsDerivedFrom(context->classFilters[0]) &&
            !definition->IsDerivedFrom(context->classFilters[1]) &&
            !definition->IsDerivedFrom(context->classFilters[2]))
        {
            return true;
        }
        CObject* castableObject = object;
        CVXBuilding* building = castableObject
            ? static_cast<CVXBuilding*>(castableObject->CastTo(g_buildingClassName)) : nullptr;
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse)
        {
            ++context->affectedCount;
            warehouse->AddResource(context->amount, goldResourceType);
        }
        return true;
    });
}

void World::ApplyStarvationInArea(RectangleArea* area, StarvationContext* filter)
{
    VisitRectangleCells(*this, *area, filter->objectMask, RectangleVisitKind::Effect, [filter](CVXMapObj* object)
    {
        ScriptClassDefinition* definition = QueryObjectClass(object);
        if (definition->IsDerivedFrom(filter->classFilters[0]) ||
            definition->IsDerivedFrom(filter->classFilters[1]) ||
            definition->IsDerivedFrom(filter->classFilters[2]))
        {
            CObject* castableObject = object;
            CVXBuilding* building = castableObject
                ? static_cast<CVXBuilding*>(castableObject->CastTo(g_buildingClassName)) : nullptr;
            if (building)
            {
                CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
                CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
                if (warehouse)
                {
                    warehouse->cur_food = SubtractStarvationAmount(warehouse->cur_food);
                }
            }
        }
        else if (definition->IsDerivedFrom(filter->classFilters[3]) &&
                 !(object->dwFlags & starvationExcludedFlag))
        {
            CObject* castableObject = object;
            CVXWagon* wagon = castableObject
                ? static_cast<CVXWagon*>(castableObject->CastTo(g_cvxWagonClassName)) : nullptr;
            if (wagon && wagon->cargoType == foodCargoType && !IsNullOrDead(wagon))
            {
                wagon->SetAmount(SubtractStarvationAmount(wagon->cargoAmount));
            }
        }
        return true;
    });
}

void World::CollectFilteredObjectsInArea(stl::deque<CVXMapObj*>* results, RectangleArea* area,
                                       unsigned int playerMask, int (*filter)(CVXMapObj*, unsigned int),
                                       unsigned int filterContext, unsigned int objectMask)
{
    results->clear();
    SpatialObjectCollector collector;
    collector.objectMask.Initialize(objectMask, playerMask);
    collector.filter = filter;
    collector.filterContext = filterContext;
    Rect32 clipped = area->bounds;
    collector.results = results;
    clipped.Intersect(&bounds);
    const unsigned int spatialMask = collector.objectMask.spatialMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int lastColumn = clipped.right / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int cellTop = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, cellTop,
                          (firstColumn + 1) * SpatialCellSize, cellTop + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialColumns + column];
            if (cell.objectFlags & spatialMask)
            {
                const int overlap = area->ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialSpatialOverlap || overlap == FullSpatialOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialSpatialOverlap && !object->position.IsInside(&area->bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & spatialMask) && collector.objectMask.MatchesPlayerMask(object) &&
                            !collector.CollectObject(object))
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

int SpatialObjectCollector::CollectObject(CVXMapObj* object)
{
    if (!filter || filter(object, filterContext))
    {
        results->push_back(object);
    }
    return 1;
}

void World::CollectObjectsByFlagsInArea(stl::deque<CVXMapObj*>* results, RectangleArea* area,
                                      unsigned int objectMask)
{
    results->clear();
    FlaggedSpatialObjectCollector collector = {objectMask, reinterpret_cast<stl::deque<void*>*>(results)};
    Rect32 clipped = area->bounds;
    clipped.Intersect(&bounds);
    const int firstColumn = clipped.left / SpatialCellSize;
    const int lastColumn = clipped.right / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int cellTop = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, cellTop,
                          (firstColumn + 1) * SpatialCellSize, cellTop + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialColumns + column];
            if (cell.objectFlags & objectMask)
            {
                const int overlap = area->ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialSpatialOverlap || overlap == FullSpatialOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialSpatialOverlap && !object->position.IsInside(&area->bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectMask) && !collector.CollectObject(object))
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

void World::CollectScriptObjectsInCircle(Circle* circle, ScriptObjectClassCollector* collector)
{
    const Rect32 clipped = ClipCircleBounds(*circle, bounds);
    const unsigned int objectMask = collector->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int cellTop = row * SpatialCellSize;
        Rect32 cellBounds(firstColumn * SpatialCellSize, cellTop,
                          (firstColumn + 1) * SpatialCellSize, cellTop + SpatialCellSize);
        for (int column = 0; column < columnCount;
             ++column, cellBounds.left += SpatialCellSize, cellBounds.right += SpatialCellSize)
        {
            SpatialObjectCell& cell = cells[row * SpatialRowCellCount + firstColumn + column];
            if (!(cell.objectFlags & objectMask))
            {
                continue;
            }
            const SpatialOverlap overlap = ClassifyCircleCellOverlap(*circle, cellBounds, clipped.left);
            if (overlap == PartialSpatialOverlap)
            {
                for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                {
                    if (IsInsideCircle(object->position, *circle) && (object->dwFlags & objectMask))
                    {
                        CollectPartialCircleScriptObject(object, *collector);
                    }
                }
            }
            else if (overlap == FullSpatialOverlap)
            {
                for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                {
                    if ((object->dwFlags & objectMask) && !collector->CollectObject(object))
                    {
                        return;
                    }
                }
            }
        }
    }
}

void World::EnumerateBestTargetCandidatesInCircle(Circle* circle, BestTargetSearchContext* visitor)
{
    const Rect32 clipped = ClipCircleBounds(*circle, bounds);
    const unsigned int mask = visitor->queryMasks.spatialMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;

    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int cellTop = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, cellTop,
                          (firstColumn + 1) * SpatialCellSize, cellTop + SpatialCellSize);
        for (int column = 0; column < columnCount; ++column,
             cellBounds.left += SpatialCellSize, cellBounds.right += SpatialCellSize)
        {
            SpatialObjectCell& cell = cells[row * SpatialColumns + firstColumn + column];
            if (!(cell.objectFlags & mask))
            {
                continue;
            }

            const CellRelation relation = ClassifyCircleCell(*circle, cellBounds);
            if (relation == CellRelation::Partial)
            {
                for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                {
                    if (IsInCircleYFirst(*object, *circle) && IsOfferedCandidate(*object, mask, visitor->queryMasks) &&
                        !visitor->ConsiderTarget(object))
                    {
                        return;
                    }
                }
            }
            else if (relation == CellRelation::Inside)
            {
                for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                {
                    if (IsOfferedCandidate(*object, mask, visitor->queryMasks) && !visitor->ConsiderTarget(object))
                    {
                        return;
                    }
                }
            }
        }
    }
}

void World::CountMilitaryInCircle(Circle* circle, SettlementMilitaryCountVisitor* query)
{
    const Rect32 clipped = ClipCircleBounds(*circle, bounds);
    const unsigned int mask = query->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int columnCount = clipped.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;
    const unsigned int firstRow = clipped.top / SpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int cellTop = static_cast<int>(row * SpatialCellSize);
        Rect32 cellBounds(firstColumn * SpatialCellSize, cellTop,
                          (firstColumn + 1) * SpatialCellSize, cellTop + SpatialCellSize);
        for (int column = 0; column < columnCount; ++column,
             cellBounds.left += SpatialCellSize, cellBounds.right += SpatialCellSize)
        {
            SpatialObjectCell& cell = cells[row * SpatialColumns + firstColumn + column];
            if (!(cell.objectFlags & mask))
            {
                continue;
            }

            const CellRelation relation = ClassifyCircleCell(*circle, cellBounds, clipped.left);
            if (relation == CellRelation::Outside)
            {
                continue;
            }

            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
            {
                if (relation == CellRelation::Partial)
                {
                    if (IsInCircle(*object, *circle) && (object->dwFlags & mask))
                    {
                        CountMilitaryCandidate(*object, *query);
                    }
                }
                else if ((object->dwFlags & mask) && !query->Visit(object))
                {
                    return;
                }
            }
        }
    }
}

void ObjectPlayerQueryMasks::Initialize(unsigned int playerIndex, unsigned int objectMask)
{
    spatialMask = objectMask;
    playerMask = g_game->players[playerIndex].visibilityMask;
}

void __stdcall RecalculateSpatialCellFlags(SpatialObjectCell* cell)
{
    cell->objectFlags = 0;
    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
    {
        cell->objectFlags |= object->dwFlags;
    }
}

World::World(int width, int height)
    : CVXScriptable(g_game->threadManagers[0], 0, 0, 1),
      settlements(InitialSettlementSlots, nullptr),
      coverageGrid(width, height, SpatialBitGrid::InitializeLayout),
      decorGrid(width, height)
{
    sequenceManager = nullptr;
    explorationMap = new ExplorationMap(width);
    explorationMap->InitializeThreads();
    bounds = Rect32(0, 0, width - 1, height - 1);
    cells = NewArrayUnchecked<SpatialObjectCell>(height / SpatialCellSize * SignedSpatialColumns);
    terrainView = new TerrainView(0, 0, width - 1, height - 1);
    terrainView->InitializeThreadsAndScheduleInitialCommand();
    minimapSourceBounds = Rect16{0, 0, 0, 0};
    minimapBitmap = nullptr;
    auxiliaryLists = new UnitFeeder;
    clearingObjects = 0;
    settlementObjectCacheValid = false;
}

void World::ClearObjects()
{
    clearingObjects = true;
    for (int index = 0; index < (bounds.bottom / SpatialRowHeight) * SpatialCellsPerRow; ++index)
    {
        while (cells[index].firstObject)
        {
            delete cells[index].firstObject;
        }
        cells[index].tail = nullptr;
        cells[index].firstObject = nullptr;
        cells[index].objectFlags = 0;
    }
    clearingObjects = false;
    const unsigned int bytes =
        (((decorGrid.height << DecorCellBitShift) >> DecorBlockBitShift) * decorGrid.width) >> DecorStorageByteShift;
    FillMemory(decorGrid.cells, 0, bytes);
    const auto end = settlements.end();
    for (auto entry = settlements.begin(); entry != end; ++entry)
    {
        delete *entry;
    }
    settlements.clear();
}

CVXSettlement* World::GetOrCreateSettlement(
    int index, unsigned int playerIndex, unsigned int kind, unsigned int maxPopulation,
    unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood,
    unsigned int unusedOption, unsigned int population, unsigned int currentFood,
    unsigned int currentGold, const char* const* iconName)
{
    if (index >= static_cast<int>(settlements.size()))
    {
        settlements.resize(static_cast<unsigned int>(index) + 1, nullptr);
    }
    if (!settlements[index])
    {
        settlements[index] = new CVXSettlement(
            0, index, playerIndex, kind, maxPopulation, maxGarrisonUnits, maxGold,
            maxFood, unusedOption, population, currentGold, currentFood, *iconName);
        settlements[index]->InitializeThreads();
    }
    return settlements[index];
}

CVXSettlement* World::GetOrCreateSettlementFromString(
    int index, unsigned int playerIndex, ScriptClassDefinition* definition, unsigned int maxPopulation,
    unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood,
    unsigned int unusedOption, unsigned int population, unsigned int currentFood,
    unsigned int currentGold, stl::string iconName)
{
    if (index >= static_cast<int>(settlements.size()))
    {
        settlements.resize(static_cast<unsigned int>(index) + 1, nullptr);
    }
    if (!settlements[index])
    {
        settlements[index] = new CVXSettlement(
            index, playerIndex, definition, maxPopulation, maxGarrisonUnits, maxGold,
            maxFood, unusedOption, population, currentFood, currentGold, iconName);
        settlements[index]->InitializeThreads();
    }
    return settlements[index];
}

void World::DestroySettlement(int index)
{
    if (settlements[index])
    {
        delete settlements[index];
        settlements[index] = nullptr;
    }
}

const char* World::LoadSequences()
{
    sequenceManager = new CVXSequenceManager(g_game->threadManagers[0]);
    const char* localError = sequenceManager->LoadSequences("CurrentMap/Sequences/sequences.xml", 1);
    if (localError && localError == g_iniKeyNotFoundError)
    {
        if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(), "local sequences file not found");
        }
        else if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(), "local sequences load error");
        }
    }

    const char* error = sequenceManager->LoadSequences("CurrentGame/Sequences/sequences.xml", 0);
    if (error)
    {
        if (error == g_iniKeyNotFoundError)
        {
            if (GetWorldLogger()->reportInvalidThread)
            {
                LogFormatted(GetWorldLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(GetWorldLogger(), "global sequences file not found");
            }
            error = nullptr;
        }
        else if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(), "global sequences load error");
        }
    }
    sequenceManager->InitializeScriptsUsingStoredMode();
    return error;
}

const char* World::LoadConversationsAndTransitionMasks()
{
    InitializeScripts(MapInitializationScriptCount);
    g_globalConversations = new CVXConvRegistry;
    g_localConversations = new CVXConvRegistry;

    if (g_globalConversations->Load("CurrentGame/conversations"))
    {
        if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(), "global conversations load error");
        }
    }
    if (g_localConversations->Load("CurrentMap/conversations"))
    {
        if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(), "local conversations load error");
        }
    }
    return g_world->terrainView->LoadTransitionMasks();
}

// The original built the conversation registry's destructor into the world's; defined here too so this file can do the same.
__forceinline CVXConvRegistry::~CVXConvRegistry()
{
}

// Compiler gap: not proven equal to the original (different: 253 of 269 trials agree. First difference: call #5: original calls 00000000, rebuilt calls 0070aa80). The game runs the original machine code for this function.
World::~World()
{
    clearingObjects = 1;
    ClearThreads();
    if (g_globalConversations)
    {
        delete g_globalConversations;
        g_globalConversations = nullptr;
    }
    if (g_localConversations)
    {
        delete g_localConversations;
        g_localConversations = nullptr;
    }
    delete terrainView;
    DestroyStoreBinObjects();
    delete[] cells;
    delete sequenceManager;
    if (minimapBitmap)
    {
        delete minimapBitmap;
        minimapBitmap = nullptr;
    }
    const auto end = settlements.end();
    for (auto entry = settlements.begin(); entry != end; ++entry)
    {
        delete *entry;
    }
    settlements.clear();
    delete auxiliaryLists;
    delete explorationMap;
    clearingObjects = 0;
}

unsigned int World::SampleHeight(const Point32* position)
{
    return terrainView->SampleHeight(position->x, position->y);
}

__declspec(noinline) int SpatialObjectSelection::ConsiderObject(CVXMapObj* candidate)
{
    if (!selectedObject)
    {
        selectedObject = candidate;
        return compare != nullptr;
    }
    const int decision = compare(candidate, selectedObject, context);
    if (decision == kSelectCandidate || decision == kSelectCandidateAndStop)
    {
        selectedObject = candidate;
    }
    return decision != kSelectCandidateAndStop;
}

CVXMapObj* World::SelectObjectInCircle(const Point32* center, int radius, unsigned int mask,
    int (__cdecl *compare)(CVXMapObj*, CVXMapObj*, unsigned int), unsigned int context, unsigned int playerMask)
{
    SpatialObjectSelection query;
    query.masks.Initialize(playerMask, mask);
    query.context = context;
    query.compare = compare;
    Circle circle = MakeSpatialQueryCircle(*center, radius);
    query.selectedObject = nullptr;
    VisitCircleCells(*this, circle, query.masks.spatialMask,
        [&query](CVXMapObj* object)
        {
            return !query.masks.MatchesPlayerMask(object) || query.ConsiderObject(object) != 0;
        });
    return query.selectedObject;
}

void World::CollectRectangleQueryResults(stl::deque<CVXMapObj*>* results, const Rect32* rectangle,
    unsigned int objectMask, int (*filter)(CVXMapObj*, unsigned int), unsigned int filterContext, int playerIndex)
{
    results->clear();
    SpatialObjectCollector collector;
    collector.objectMask.Initialize(playerIndex, objectMask);
    collector.filter = filter;
    collector.results = results;
    collector.filterContext = filterContext;
    RectangleArea area(*rectangle);
    CollectObjectsInRectangle(&area, &collector);
}

void World::CollectObjectsInCircle(stl::deque<CVXMapObj*>* results, const Point32* center, int radius,
    unsigned int mask, int (__cdecl *callback)(CVXMapObj*, unsigned int), unsigned int context,
    unsigned int playerMask)
{
    results->clear();
    SpatialObjectCollector collector;
    collector.objectMask.Initialize(playerMask, mask);
    collector.filterContext = context;
    collector.filter = callback;
    Circle circle = {{center->x, center->y}, radius,
        static_cast<int>(static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius))};
    collector.results = results;
    Rect32 queryBounds;
    circle.GetBoundingRectangle(&queryBounds);
    queryBounds.Intersect(&bounds);
    const unsigned int activeMask = collector.objectMask.spatialMask;
    const int firstColumn = queryBounds.left / SpatialCellExtent;
    const unsigned int firstRow = queryBounds.top / SpatialCellExtent;
    const unsigned int lastRow = queryBounds.bottom / SpatialCellExtent;
    const unsigned int columnCount = static_cast<unsigned int>(queryBounds.right / SpatialCellExtent)
        - static_cast<unsigned int>(firstColumn) + 1;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellExtent, row * SpatialCellExtent,
            (firstColumn + 1) * SpatialCellExtent, (row + 1) * SpatialCellExtent);
        SpatialObjectCell* cell = &cells[row * SignedSpatialColumns + firstColumn];
        SpatialObjectCell* end = &cells[row * SignedSpatialColumns + firstColumn + columnCount];
        for (; cell < end; ++cell)
        {
            if (!CollectCircleCell(circle, *cell, cellBounds, activeMask, collector))
            {
                return;
            }
            cellBounds.Offset(SpatialCellExtent, 0);
        }
    }
}

int FlaggedSpatialObjectCollector::CollectObject(CVXMapObj* object)
{
    const unsigned int HolderObjectFlag = 1u << 23;
    if (object && (object->dwFlags & HolderObjectFlag))
    {
        CVXMapObj* holder = static_cast<CVXMapObj*>(
            static_cast<CVXScriptObj*>(object)->ResolveContainingObject());
        if (holder && stl::find(results->begin(), results->end(), holder) == results->end())
        {
            results->push_back(holder);
        }
    }

    CObject* classObject = object;
    if (!classObject)
    {
        return 1;
    }

    CVXShip* ship = static_cast<CVXShip*>(classObject->CastTo(g_cvxShipClassName));
    if (!ship)
    {
        return 1;
    }

    CVXMapObj* holder = static_cast<CVXMapObj*>(ship->ResolveContainingObject());
    if (holder)
    {
        results->push_back(holder);
    }
    return 1;
}

void World::Persist(CVXPersistStream* stream)
{
    PersistTagScope mapScope(stream, "Map");
    CVXScriptable::Persist(stream);
    if (stream->loading == kLoadingPersistMode)
    {
        delete explorationMap;
        explorationMap = new ExplorationMap(bounds.right - bounds.left + 1);
    }
    explorationMap->Persist(stream);
    stream->SerializeObjectReference(terrainView, "terrain");
    stream->SerializeObjectReference(&coverageGrid, "pass");
    stream->SerializeObjectReference(&decorGrid, "decor");
    if (stream->loading == kLoadingPersistMode)
    {
        settlementObjectCacheValid = false;
        g_globalConversations = new CVXConvRegistry;
        g_localConversations = new CVXConvRegistry;
        if (g_editableGameSettings->configurationValue && !g_editableGameSettings->random)
        {
            const char* error = static_cast<const char*>(g_localConversations->Load("CurrentMap/conversations"));
            if (error)
            {
                throw error;
            }
            error = static_cast<const char*>(g_globalConversations->Load("CurrentGame/conversations"));
            if (error)
            {
                throw error;
            }
        }
    }
    sequenceManager = static_cast<CVXSequenceManager*>(stream->SerializeObject(sequenceManager, "seqmgr", 0));
    int settlementCount = settlements.size();
    if (stream->loading == kLoadingPersistMode)
    {
        clearingObjects = 1;
        const int cellCount = (bounds.bottom / kPersistedSpatialCellSize) * kSpatialRowCellCount;
        for (int index = 0; index < cellCount; ++index)
        {
            SpatialObjectCell& cell = cells[index];
            while (cell.firstObject)
            {
                delete cell.firstObject;
            }
            cell.tail = nullptr;
            cell.firstObject = nullptr;
            cell.objectFlags = 0;
        }
        clearingObjects = 0;
        for (int index = 0; index < settlementCount; ++index)
        {
            if (settlements[index])
            {
                delete settlements[index];
                settlements[index] = nullptr;
            }
        }
    }
    const int cellCount = ((bounds.bottom - bounds.top + 1) / kPersistedSpatialCellSize) * kSpatialRowCellCount;
    for (int index = 0; index < cellCount; ++index)
    {
        stream->SerializeObjectReference(&cells[index], "slot");
    }
    {
        XmlTagScope settlementsScope(stream, "Settlements");
        stream->SerializeLong(&settlementCount, "count");
    }
    if (stream->loading == kLoadingPersistMode)
    {
        settlements.resize(settlementCount, nullptr);
    }
    for (int index = 0; index < settlementCount; ++index)
    {
        settlements[index] = static_cast<CVXSettlement*>(
            stream->SerializeObject(settlements[index], "settlement", 0));
    }
    if (stream->loading == kLoadingPersistMode)
    {
        ResetCatapultSpotCache(g_world->settlements.size());
    }
    auxiliaryLists->Persist(stream);
}

void World::DestroyAllSpatialObjects()
{
    clearingObjects = 1;
    ClearSpatialCells(cells, (bounds.bottom / kClearedSpatialCellSize) * kClearedSpatialRowCells);
    clearingObjects = 0;
}

SpatialObjectCell::SpatialObjectCell() : firstObject(nullptr), tail(nullptr), objectFlags(0)
{
}

SpatialObjectCell::~SpatialObjectCell()
{
    while (firstObject)
    {
        firstObject->ClearThreads();
        delete firstObject;
    }
}

void SpatialObjectCell::Persist(CVXPersistStream* stream)
{
    PersistTagScope slotScope(stream, "Slot");
    int count = 0;
    if (!stream->loading)
    {
        for (CVXMapObj* object = firstObject; object; object = object->nextInCell)
        {
            ++count;
        }
    }
    {
        XmlTagScope listScope(stream, "list");
        stream->SerializeInt(&count, "count");
    }
    if (!stream->loading)
    {
        for (CVXMapObj* object = firstObject; object;)
        {
            object = static_cast<CVXMapObj*>(stream->SerializeObject(object, "mapobj", 1));
            object = object->nextInCell;
        }
        return;
    }
    CVXPersistent* object;
    while (count)
    {
        object = stream->SerializeObject(object, "mapobj", 1);
        --count;
    }
}

void World::CompileVictoryConditionScript()
{
    stl::string filename = "data/GameScripts/" + g_game->victoryConditionScript + g_aiScriptFileSuffix;
    char message[256];
    sprintf(message, "\r\nNow compiling '%s'...\r\n", filename.c_str());
    if (g_scriptCompilationOutput)
    {
        g_scriptCompilationOutput->Write(message, strlen(message), nullptr);
    }

    const char* error = g_scriptLibrary->CompileScriptFile(
        filename.c_str(), filename.c_str(), "void, int player, str param", 0);
    if (error)
    {
        if (GetWorldLogger()->reportInvalidThread)
        {
            LogFormatted(GetWorldLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetWorldLogger(),
                "Error compiling victory condition script %s", filename.c_str());
        }
        return;
    }

    for (unsigned int player = 0; player < VictoryConditionOrdinaryPlayerCount; ++player)
    {
        ::ScheduleScriptCall(this, player, filename.c_str(), 0, VictoryConditionInterval, player, "");
    }
    ::ScheduleScriptCall(this, VictoryConditionOrdinaryPlayerCount, filename.c_str(), 0,
        VictoryConditionInterval, FinalVictoryConditionPlayer, g_game->scenarioVariant.c_str());
}

void World::TestPointVisibilityInCircle(Circle* circle, PointVisibilitySearch* search)
{
    Rect32 circleBounds;
    circle->GetBoundingRectangle(&circleBounds);
    const unsigned int objectMask = search->objectMask;
    VisitSpatialCells(*this, circleBounds, [&](SpatialObjectCell& cell, Rect32& cellBounds)
    {
        if (!(cell.objectFlags & objectMask))
            return false;
        CellRelation relation = ClassifyCircleCellBySquaredDistance(*circle, cellBounds);
        if (relation == CellRelation::Outside)
            return false;
        for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
        {
            if (relation == CellRelation::Partial &&
                SquaredDistance(object->position.x - circle->center.x, object->position.y - circle->center.y) >
                    circle->radiusSquared)
                continue;
            if (!(object->dwFlags & objectMask))
                continue;
            CObject* base = object;
            if (!base)
                continue;
            CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
            if (!scriptObject || scriptObject->IsDead())
                continue;
            if (scriptObject->IsPointInSight(search->pointX, search->pointY))
            {
                search->found = true;
                return true;
            }
        }
        return false;
    }, true);
}

void World::CollectObjectsInRectangle(RectangleArea* area, SpatialObjectCollector* collector)
{
    Rect32 queryBounds;
    area->CopyViewBounds(&queryBounds);
    const unsigned int objectMask = collector->objectMask;
    VisitSpatialCells(*this, queryBounds, [&](SpatialObjectCell& cell, Rect32& cellBounds)
    {
        if (!(cell.objectFlags & objectMask))
            return false;
        CellRelation relation = ClassifyRectangleCell(cellBounds, area->bounds);
        if (relation == CellRelation::Outside)
            return false;
        for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
        {
            if (relation == CellRelation::Partial && !object->position.IsInside(&area->bounds))
                continue;
            if (!(object->dwFlags & objectMask))
                continue;
            if ((object->dwFlags & kPlayerFilteredObject) &&
                !(collector->playerMask & object->dwFlags & kPlayerFlags))
                continue;
            if (!collector->filter || collector->filter(object, collector->filterContext))
                collector->results->push_back(object);
        }
        return false;
    });
}

void World::ApplyOccupancyInQueryRectangle(RectangleArea* query, OccupancyQueryContext* occupancyFilter)
{
    Rect32& area = query->bounds;
    const Rect32 clipped = ClipSpatialBounds(area, bounds);
    const unsigned int mask = occupancyFilter->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int lastColumn = clipped.right / SpatialCellSize;
    const unsigned int firstRow = clipped.top / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialRowCells + column];
            if (cell.objectFlags & mask)
            {
                const CellRelation relation = cellBounds.IsContainedIn(&area) ? CellRelation::Inside :
                    (cellBounds.Intersects(&area) ? CellRelation::Partial : CellRelation::Outside);
                if (relation == CellRelation::Inside)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (object->dwFlags & mask)
                        {
                            ApplyObjectOccupancy(*object, *occupancyFilter);
                        }
                    }
                }
                else if (relation == CellRelation::Partial)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (object->position.IsInside(&area) && (object->dwFlags & mask))
                        {
                            ApplyObjectOccupancy(*object, *occupancyFilter);
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

void World::RefreshObjectPositionsInRegion(RectangleArea* region, void* auxiliaryStorage)
{
    VisitSpatialCells(*this, region->bounds, [&](SpatialObjectCell& cell, Rect32& cellBounds)
    {
        if (!cell.objectFlags)
            return false;
        CellRelation relation = ClassifyRectangleCell(cellBounds, region->bounds);
        if (relation == CellRelation::Outside)
            return false;
        for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
        {
            if (relation == CellRelation::Partial && !object->position.IsInside(&region->bounds))
                continue;
            if (!object->dwFlags)
                continue;
            if (object->visibleObject)
            {
                delete object->visibleObject;
                object->visibleObject = nullptr;
            }
            Point32 position = object->position;
            object->SetPosition(&position, 1, 1);
        }
        return false;
    });
}

void World::PlaceSettlementTemplatesInRegion(RectangleArea* region, SettlementTemplatePlacementContext* context)
{
    const unsigned int objectMask = context->objectMask;
    VisitSpatialCells(*this, region->bounds, [&](SpatialObjectCell& cell, Rect32& cellBounds)
    {
        if (!(cell.objectFlags & objectMask))
            return false;
        CellRelation relation = ClassifyRectangleCell(cellBounds, region->bounds);
        if (relation == CellRelation::Outside)
            return false;
        for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
        {
            if (relation == CellRelation::Partial && !object->position.IsInside(&region->bounds))
                continue;
            if (!(object->dwFlags & objectMask))
                continue;
            const stl::string& templateName = object->definition->settlementTemplateName;
            if (templateName.empty())
                continue;
            CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(object);
            int player = scriptObject->player->playerIndex + 1;
            int y = object->position.y;
            Point32 position;
            int x = object->GetPosition(&position)->x;
            context->library->PlaceSettlementTemplate(-1, templateName.c_str(), x, y, player, 0, 1);
            context->placedAny = 1;
        }
        return false;
    });
}

void World::FindMutableSettlement(RectangleArea* area, MutableSettlementSearchContext* result)
{
    VisitRectangleObjects(cells, bounds, area->bounds, result->objectMask, [result](CVXMapObj* object)
    {
        if (!static_cast<CObject*>(object)->CastTo(g_scriptObjClassName))
        {
            return true;
        }

        ScriptClassDefinition* definition = QueryObjectClass(object);
        if (!definition->IsDerivedFrom(result->strongholdClass) &&
            !definition->IsDerivedFrom(result->villageClass))
        {
            return true;
        }

        result->found = true;
        return false;
    });
}

void World::CollectScriptObjectsInRectangle(RectangleArea* area, RectangleScriptObjectQuery* query)
{
    VisitRectangleObjects(cells, bounds, area->bounds, query->objectMask, [query](CVXMapObj* object)
    {
        CVXScriptObj* scriptObject =
            static_cast<CVXScriptObj*>(static_cast<CObject*>(object)->CastTo(g_scriptObjClassName));
        if (!scriptObject)
        {
            return true;
        }

        ScriptClassDefinition* definition = QueryObjectClass(object);
        if (definition->IsDerivedFrom(query->firstClassFilter) ||
            definition->IsDerivedFrom(query->secondClassFilter))
        {
            query->results.push_back(scriptObject);
        }
        return true;
    });
}

void World::ClearScriptObjectCommandsInRectangle(RectangleArea* query, const unsigned int* objectMask)
{
    Rect32 viewBounds;
    query->CopyViewBounds(&viewBounds);
    VisitRectangleObjects(cells, bounds, query->bounds, *objectMask, [](CVXMapObj* object)
    {
        CVXScriptObj* scriptObject =
            static_cast<CVXScriptObj*>(static_cast<CObject*>(object)->CastTo(g_scriptObjClassName));
        if (scriptObject)
        {
            scriptObject->ClearCommands(false);
            scriptObject->RemoveCommand(0);
        }
        return true;
    }, &viewBounds);
}

void World::AddObjectExplorationInArea(RectangleArea* area, ExplorationSourceVisitor* context)
{
    VisitRectangleObjects(cells, bounds, area->bounds, context->objectMask, [context](CVXMapObj* object)
    {
        CVXScriptObj* scriptObject =
            static_cast<CVXScriptObj*>(static_cast<CObject*>(object)->CastTo(g_scriptObjClassName));
        if (scriptObject && !(scriptObject->dwFlags & kExcludedFromExplorationAndTotals))
        {
            g_world->explorationMap->AddExploration(scriptObject->position.x, scriptObject->position.y,
                                                   scriptObject->sight, context->playerMask);
        }
        return true;
    });
}

void World::AccumulateUnitAndWagonTotals(RectangleArea* query, PlayerScoreTotals* totals)
{
    VisitRectangleObjects(cells, bounds, query->bounds, totals->scanMask, [totals](CVXMapObj* object)
    {
        const unsigned int flags = object->dwFlags;
        if ((flags & kExcludedFromExplorationAndTotals) || !(flags & kUnitObjectFlag))
        {
            return true;
        }

        CVXUnit* unit = object->AsUnit();
        totals->worldUnitValue += CalculateUnitStrength(unit) & kUnitStrengthMask;
        unit = object->AsUnit();
        if (!unit)
        {
            return true;
        }

        CVXWagon* wagon = static_cast<CVXWagon*>(static_cast<CObject*>(unit)->CastTo(g_cvxWagonClassName));
        if (wagon)
        {
            if (wagon->cargoType == kFirstWagonCargoType)
            {
                totals->primaryResources += wagon->cargoAmount;
            }
            else
            {
                totals->secondaryResources += wagon->cargoAmount;
            }
        }
        return true;
    });
}

void World::CollectAreasInRectangle(RectangleArea* region, const unsigned int* filter)
{
    Rect32& queryBounds = region->bounds;
    SpatialQueryRange range = GetSpatialQueryRange(queryBounds, bounds);
    unsigned int objectMask = *filter;
    for (unsigned int row = range.firstRow; row <= range.lastRow; ++row)
    {
        for (int column = range.firstColumn; column <= range.lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * spatialGridColumns + column];
            if (!(cell.objectFlags & objectMask))
                continue;

            Rect32 cellBounds = GetSpatialCellBounds(column, row);
            CellRelation relation = ClassifyRectangleCell(cellBounds, queryBounds);
            if (relation == CellRelation::Outside)
                continue;

            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
            {
                if (relation == CellRelation::Partial && !object->position.IsInside(&queryBounds))
                    continue;
                if (!(object->dwFlags & objectMask))
                    continue;

                CVXArea* area = static_cast<CVXArea*>(object->CastTo(g_areaClassName));
                if (area)
                    g_areaQueryResults.push_back(area);
            }
        }
    }
}

void World::SelectObjectsInRectangle(RectangleArea* area, RectangleSelectionQuery* selection)
{
    Rect32& queryBounds = area->bounds;
    SpatialQueryRange range = GetSpatialQueryRange(queryBounds, bounds);
    unsigned int objectMask = selection->objectMask;
    for (unsigned int row = range.firstRow; row <= range.lastRow; ++row)
    {
        for (int column = range.firstColumn; column <= range.lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * spatialGridColumns + column];
            if (!(cell.objectFlags & objectMask))
                continue;

            Rect32 cellBounds = GetSpatialCellBounds(column, row);
            CellRelation relation = ClassifyRectangleCell(cellBounds, queryBounds);
            if (relation == CellRelation::Outside)
                continue;

            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
            {
                if (relation == CellRelation::Partial && !object->position.IsInside(&queryBounds))
                    continue;
                if ((object->dwFlags & objectMask) && object->definition->IsDerivedFrom(selection->classDefinition))
                    selection->tool->SelectObject(object);
            }
        }
    }
}

void World::FindSettlementPlacementCandidates(Circle* circle, SettlementPlacementSearch* search)
{
    const CRect requested(circle->center.x - circle->radius, circle->center.y - circle->radius,
        circle->center.x + circle->radius, circle->center.y + circle->radius);
    const Rect32 requestedBounds(requested.left, requested.top, requested.right, requested.bottom);
    const Rect32 clipped = ClipSpatialBounds(requestedBounds, bounds);
    const unsigned int mask = search->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int lastColumn = clipped.right / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;

    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const unsigned int rowStart = row * SpatialRowCells;
        SpatialObjectCell* cell = &cells[rowStart + firstColumn];
        SpatialObjectCell* endCell = &cells[rowStart + lastColumn + 1];
        for (int column = firstColumn; cell < endCell; ++cell, ++column)
        {
            if (cell->objectFlags & mask)
            {
                Rect32 cellBounds(column * SpatialCellSize, row * SpatialCellSize,
                    (column + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
                const CellRelation relation = ClassifyCircleCellWithVerticalBottom(*circle, cellBounds, clipped.left);
                if (relation != CellRelation::Outside)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CellRelation::Partial && !IsInsideCircle(object->position, *circle))
                        {
                            continue;
                        }
                        const unsigned int flags = object->dwFlags;
                        if (!(mask & flags) ||
                            ((flags & PlayerOwnedObjectFlag) && !(search->playerMask & flags & ObjectPlayerBits)))
                        {
                            continue;
                        }
                        if (!search->ConsiderBuilding(static_cast<CVXBuilding*>(object)))
                        {
                            return;
                        }
                    }
                }
            }
        }
    }
}

void World::FindOwnedObjectInCircle(Circle* circle, ObjectDefinitionCircleQuery* query)
{
    const CRect requested(circle->center.x - circle->radius, circle->center.y - circle->radius,
        circle->center.x + circle->radius, circle->center.y + circle->radius);
    const Rect32 requestedBounds(requested.left, requested.top, requested.right, requested.bottom);
    const Rect32 clipped = ClipSpatialBounds(requestedBounds, bounds);
    const unsigned int mask = query->objectMask;
    const int firstColumn = clipped.left / SpatialCellSize;
    const int lastColumn = clipped.right / SpatialCellSize;
    const unsigned int lastRow = clipped.bottom / SpatialCellSize;

    for (unsigned int row = clipped.top / SpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * SpatialRowCells + column];
            if (cell.objectFlags & mask)
            {
                const CellRelation relation = ClassifyCircleCellWithVerticalBottom(*circle, cellBounds, cellBounds.bottom);
                if (relation != CellRelation::Outside)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CellRelation::Partial && !IsInsideCircle(object->position, *circle))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && object->definition == query->definition)
                        {
                            query->found = true;
                            return;
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}
