#include "world/Path.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/SortRecords.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/DestinationLock.h"
#include "game/Formation.h"
#include "game/Gate.h"
#include "game/Hero.h"
#include "game/NamedQuery.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"
#include "world/SpatialCoverage.h"
#include "world/UnitPathDestination.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
const int PersistentPathLoadingMode = 1;

enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};

const int kSuccessfulPathLengthBias = 32000;
const int kObstacleSearchPadding = 40;
const int kSpatialCellSize = 256;
const int kSpatialGridWidth = 128;
const unsigned int kFirstRetryDelay = 50;
const unsigned int kSecondRetryDelay = 75;
const unsigned int kThirdRetryDelay = 100;
const unsigned int kResolveObstacles = 666;
const int kCircleOverlapsRectangle = 1;
const int kCircleContainsRectangle = 2;
const int kPointInsideCircle = 2;

void CollectPathObstacles(World& world, Circle& circle, PathObstacleCollector& collector)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    const unsigned int objectFlags = collector.objectFlags;
    const int left = bounds.left / kSpatialCellSize;
    const int right = bounds.right / kSpatialCellSize;
    const unsigned int bottom = bounds.bottom / kSpatialCellSize;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * kSpatialCellSize, row * kSpatialCellSize,
                          (left + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialGridWidth + column];
            if (cell.objectFlags & objectFlags)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == kCircleOverlapsRectangle || relation == kCircleContainsRectangle)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == kCircleOverlapsRectangle &&
                            circle.ClassifyPoint(&object->position) != kPointInsideCircle)
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectFlags) && !collector.CollectObstacle(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

int ClampIntersectionDistance(int distance, int remainingLength)
{
    if (distance < 0)
    {
        return 0;
    }
    return distance > remainingLength ? remainingLength : distance;
}

constexpr unsigned int kFixedPointBits = 16;
constexpr unsigned int kUnitPositionMode = 2;

unsigned int SquaredDistance(const Point32& first, const Point32& second)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return dx * dx + dy * dy;
}

int SpacingError(unsigned int spacing, unsigned int desired)
{
    const int difference = static_cast<int>(spacing - desired);
    return difference < 0 ? static_cast<int>(0u - static_cast<unsigned int>(difference)) : difference;
}

int InterpolateCoordinate(int start, int delta, unsigned int step)
{
    const int offset = static_cast<int>(step * static_cast<unsigned int>(delta)) >> kFixedPointBits;
    return static_cast<int>(static_cast<unsigned int>(start) + static_cast<unsigned int>(offset));
}

enum PathDestinationMode
{
    PointDestination = 0,
    ObjectDestination = 1,
    FormationDestination = 2,
    UnsetDestination = 3
};

enum PathRetryFlags : unsigned int
{
    LockDestination = 0x1,
    DestinationChangeMask = 0x6,
    AlternateDestinationAttempted = 0x8,
    RebuildRequested = 0x10,
    AlternateDestinationUsed = 0x40,
    DestinationStateResetMask = 0x8e,
    SkipGateRetries = 0x100
};

const unsigned int TargetHandleMask = 0xffffu;
const unsigned int RetryResetFlag = 0x80u;
const int MaximumDestinationRange = 999;
const int MaximumObjectRange = 920;
const int DestinationCircleSpacing = 40;
const int DestinationCircleLimit = 6;
const int MinimumAlternateProgress = 200;
const int GateRetryPathLength = 1300;
const int NearbyGateDistance = 1500;
const int GateApproachDistance = 210;
const int NearbyGateState = 3;
const unsigned int AlliedRelation = 1;

int ValidateRetainedPath(CVXPathRetry& retry)
{
    if (!retry.path)
        return 0;

    const int remainingLength = retry.path->GetRemainingLength();
    for (unsigned int index = 0; index < retry.pathIntersections.size(); ++index)
    {
        if (retry.pathIntersections[index].distance > remainingLength)
            continue;
        return retry.GetGateTraversalFlags(index) == 1;
    }
    return 1;
}

void PrepareDestinationCandidates(int x, int y, int maximumRange, int minimumRange, CVXUnit* unit)
{
    g_pathDestinationCandidates.ResetAroundPoint(x, y, maximumRange, unit);
    int radius = maximumRange;
    for (int count = 0; count < DestinationCircleLimit && radius >= minimumRange; ++count)
    {
        AddPathDestinationCircle(&g_pathDestinationCandidates, x, y, radius);
        radius -= DestinationCircleSpacing;
    }
}

stl::pair<ScriptClassDefinition*, Point32*> GetDestinationLockParameters(CVXPath* path, Point32* position)
{
    const auto found = g_objectClassRegistry->classes.find("DestLock");
    ScriptClassDefinition* definition =
        found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
    return {definition, path->GetPosition(position)};
}

unsigned int SquaredDistance(int firstX, int firstY, int secondX, int secondY)
{
    const unsigned int differenceX = static_cast<unsigned int>(firstX) - secondX;
    const unsigned int differenceY = static_cast<unsigned int>(firstY) - secondY;
    return differenceX * differenceX + differenceY * differenceY;
}

enum PathfindingFlag
{
    UseUnitContext = 0x1,
    RetryStateMask = 0x6,
    RetryNextStep = 0x4,
    RecastPending = 0x10
};

const unsigned int HeroObjectFlag = 0x1000000;
const unsigned int FormationPathStepSize = 200;

int GetPathClearance(CVXFormObj* formation, unsigned int destinationMode, CVXUnit* unit)
{
    if (formation && destinationMode != FormationDestination)
        return formation->GetRadius();
    return unit->definition->stepLength;
}

constexpr unsigned int kClearanceRequired = 1;
constexpr unsigned int kRecastResetFlags = 6;
constexpr unsigned int kDestinationReached = 0x80;
constexpr unsigned short kNoTargetHandle = 0xffff;
constexpr unsigned int kLargeSquadSize = 25;
constexpr int kFormationGateMinimum = 275;
constexpr int kGateTraversalMargin = 210;
constexpr int kGateTraversalAllowed = 1;
constexpr int kGateTraversalWaiting = 3;
constexpr int kGateOpenState = 1;
constexpr unsigned int kFriendlyDiplomacy = 1;

bool UsesFormationPosition(const CVXPathRetry& retry)
{
    return retry.formationOwner && retry.destinationMode != FormationDestination;
}

int MoverRadiusForRetry(CVXPathRetry& retry)
{
    return UsesFormationPosition(retry)
        ? retry.formationOwner->GetRadius()
        : retry.unit->definition->stepLength;
}

Point32* MoverPositionForRetry(CVXPathRetry& retry, Point32* position)
{
    return UsesFormationPosition(retry)
        ? retry.formationOwner->GetCenterPosition(position)
        : retry.unit->GetPosition(position);
}

CVXUnit* ClearanceSubjectForRetry(CVXPathRetry& retry)
{
    if (retry.formationOwner && retry.formationOwner->should_lock &&
        !retry.formationOwner->HasNoUnresolvedRetry())
        return retry.unit;
    if (!retry.formationOwner && (retry.pathfindingFlags & kClearanceRequired))
        return retry.unit;
    return nullptr;
}

bool RequiresRetryClearance(CVXPathRetry& retry)
{
    if (retry.formationOwner && retry.formationOwner->should_lock &&
        !retry.formationOwner->HasNoUnresolvedRetry())
        return true;
    return !retry.formationOwner && (retry.pathfindingFlags & kClearanceRequired);
}

int PathPositionDistance(int firstX, int firstY, int secondX, int secondY)
{
    unsigned int deltaX = static_cast<unsigned int>(firstX) - static_cast<unsigned int>(secondX);
    unsigned int deltaY = static_cast<unsigned int>(firstY) - static_cast<unsigned int>(secondY);
    return static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY));
}

enum
{
    SampleDestination = 2
};

enum RetryPathFlags
{
    CheckOwnerClearance = 0x01,
    Cancelled = 0x02,
    StoppedMask = 0x06,
    RecastRequested = 0x20,
    StepAvailable = 0x40,
    SampleBlocked = 0x80
};

const int SampleLengthAllowance = 133;
const int MaximumSampleAttempts = 100;
const int DurationSnapTolerance = 100;
const unsigned short NoGate = 0xffff;
const int DestinationHandleMask = 0xffff;
const unsigned int UnitTraversalFlag = 0x10000;
const int GatePassable = 1;
const int GateRequiresRecast = 3;

void ClearOwnedRetryPath(CVXPathRetry& retry)
{
    if (!retry.path)
        return;

    if (retry.destinationLock)
    {
        delete retry.destinationLock;
        retry.destinationLock = nullptr;
    }
    if (retry.path)
    {
        delete retry.path;
        retry.path = nullptr;
    }
}

bool IsAtFormationExit(const CVXUnit& unit)
{
    return unit.position.x == unit.formation->exitPosition.x &&
           unit.position.y == unit.formation->exitPosition.y;
}

bool RefreshSamplePath(CVXPathRetry& retry)
{
    if (IsAtFormationExit(*retry.unit))
    {
        ClearOwnedRetryPath(retry);
        return true;
    }
    if (retry.RecastPathfind(-1, -1))
        return true;

    if (!retry.formationOwner->HasNoUnresolvedRetry())
        retry.pathfindingFlags |= SampleBlocked;
    return false;
}

Point32 GetRetryMoverPosition(CVXPathRetry& retry)
{
    Point32 position;
    if (retry.formationOwner && retry.destinationMode != SampleDestination)
        return *retry.formationOwner->GetCenterPosition(&position);

    return retry.unit->position;
}

bool UpdateSampleBlockingGate(CVXPathRetry& retry)
{
    const int remainingLength = retry.path->GetRemainingLength();
    for (unsigned int index = 0; index < retry.pathIntersections.size(); ++index)
    {
        if (retry.pathIntersections[index].distance > remainingLength)
            continue;

        if (retry.GetGateTraversalFlags(index) == GatePassable)
            return false;

        retry.formationOwner->blocking_gate = retry.pathIntersections[index].gate->Handle;
        return true;
    }
    return false;
}

bool FirstGateRequiresRecast(CVXPathRetry& retry, int remainingLength)
{
    for (unsigned int index = 0; index < retry.pathIntersections.size(); ++index)
    {
        if (retry.pathIntersections[index].distance <= remainingLength)
            return retry.GetGateTraversalFlags(index) == GateRequiresRecast;
    }
    return false;
}
}

void* CreatePathRetry()
{
    return new CVXPathRetry;
}

Point32* CVXPathRetry::GetPosition(Point32* result)
{
    Point32 position;
    Point32* sourcePosition = path ? path->GetPosition(&position) : unit->GetPosition(&position);
    *result = *sourcePosition;
    return result;
}

int CVXPathRetry::GetRemainingLength()
{
    const bool successful = path->IsSuccessful() != 0;
    const int remainingLength = path->GetRemainingLength();
    if (!successful)
    {
        return remainingLength;
    }
    return static_cast<int>(static_cast<unsigned int>(remainingLength) + kSuccessfulPathLengthBias);
}

void* CreatePathCoop()
{
    return new CVXPathCoop;
}

unsigned int CVXPathCoop::GetStepLength()
{
    return path->GetStepLength();
}

Point32* CVXPathCoop::GetPosition(Point32* result)
{
    path->GetPosition(result);
    return result;
}

int CVXPathCoop::GetRemainingLength()
{
    return path->GetRemainingLength();
}

unsigned int CVXPathCoop::IsSuccessful()
{
    return path->IsSuccessful();
}

int CVXPathCoop::IsDestinationFound()
{
    return path ? path->IsDestinationFound() : 0;
}

CVXPathCoop::~CVXPathCoop()
{
    if (path)
    {
        delete path;
        path = nullptr;
    }
}

void* CreateSPath()
{
    return new CVXSPath(PersistentPathLoadingMode);
}

unsigned int CVXSPath::GetStepLength()
{
    return static_cast<unsigned int>(steplen) >> kFixedPointBits;
}

Point32* CVXSPath::GetPosition(Point32* result)
{
    const Point32& last = points[points.size() - 1];
    result->x = last.x;
    result->y = last.y;
    return result;
}

int CVXSPath::GetRemainingLength()
{
    return pathleft >> kFixedPointBits;
}

unsigned int CVXSPath::IsSuccessful()
{
    return destinationState;
}

void PersistPointVector(CVXPersistStream* stream, stl::vector<IntPair>* points,
                        const char* name, const char* context)
{
    PersistTagScope vectorScope(stream, name);
    int count = 0;
    {
        XmlTagScope propertiesScope(stream, "properties");
        if (!stream->loading)
        {
            count = static_cast<int>(points->size());
            stream->SerializeInt(&count, "count");
        }
        else
        {
            stream->SerializeInt(&count, "count");
            points->clear();
        }
    }

    auto current = points->begin();
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (!stream->loading)
        {
            stream->SerializeIntPair(&current->x, context);
            ++current;
        }
        else
        {
            IntPair point;
            DoNothing();
            stream->SerializeIntPair(&point.x, context);
            points->push_back(point);
        }
    }
}

const char* CVXPath::GetClassName()
{
    return g_pathClassName;
}

void* CVXPath::CastTo(const char* className)
{
    if (className == g_pathClassName)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

const char* CVXPathCoop::GetClassName()
{
    return kCooperativePathClassName;
}

void* CVXPathCoop::CastTo(const char* className)
{
    if (className == kCooperativePathClassName)
    {
        return this;
    }
    return CVXPath::CastTo(className);
}

void CVXPathCoop::Cancel()
{
    path->Cancel();
}

int CVXPathCoop::GetNextStep(Point32* position, unsigned int* duration)
{
    if (!path->GetNextStep(position, duration))
    {
        return 0;
    }

    PathObstacleCollector collector(owner, *position);
    Circle circle;
    circle.center.x = position->x;
    circle.center.y = position->y;
    circle.radius = owner->definition->stepLength + kObstacleSearchPadding;
    circle.radiusSquared = static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius);
    CollectPathObstacles(*g_world, circle, collector);

    if (collector.targetReady)
    {
        retrytime = 0;
        const unsigned int dx = static_cast<unsigned int>(owner->position.x) - position->x;
        const unsigned int dy = static_cast<unsigned int>(owner->position.y) - position->y;
        const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
        const unsigned int movementTiming = owner->GetPathMovementTiming();
        *duration = *duration * distance / movementTiming;
        return 1;
    }

    switch (retrytime)
    {
    case 0:
        retrytime = kFirstRetryDelay;
        break;
    case kFirstRetryDelay:
        retrytime = kSecondRetryDelay;
        break;
    case kSecondRetryDelay:
        retrytime = kThirdRetryDelay;
        break;
    case kThirdRetryDelay:
        retrytime = kResolveObstacles;
        break;
    }

    if (collector.hasBlockingOverlap || g_game->randomGenerators[0].NextInt(1, 7) == 1)
    {
        retrytime = kResolveObstacles;
    }

    if (retrytime == kResolveObstacles)
    {
        Point32 currentPosition;
        if (position->IsNotEqual(path->GetPosition(&currentPosition)))
        {
            collector.AdjustTargetPosition();
        }
        *position = collector.targetPosition;
        *duration = owner->ComputeScaledPathMovementTiming();
        retrytime = 0;
        return 1;
    }

    *position = owner->position;
    *duration = retrytime;
    return 1;
}

void CVXPathCoop::AdvanceStep()
{
    if (retrytime == 0)
    {
        path->AdvanceStep();
    }
}

void CVXPathCoop::Persist(CVXPersistStream* stream)
{
    stream->SerializeInt(&retrytime, "retrytime");
    path = static_cast<CVXPath*>(stream->SerializeObject(path, "path_media", 0));
    owner = static_cast<CVXUnit*>(stream->SerializeObject(owner, "owner", 0));
}

bool FindPathIntersectionDistance(CVXSPath* path, int x1, int y1, int x2, int y2,
                                  unsigned int* distance)
{
    auto current = path->points.begin();
    *distance = 0;
    Point32 previous = *current++;
    for (; current != path->points.end(); ++current)
    {
        Point32 next = *current;
        Point32 intersection;
        bool intersects = IntersectLineSegments(x1, y1, x2, y2, previous.x, previous.y,
                                               next.x, next.y, &intersection);
        const Point32& endpoint = intersects ? intersection : next;
        unsigned int dx = static_cast<unsigned int>(endpoint.x) - static_cast<unsigned int>(previous.x);
        unsigned int dy = static_cast<unsigned int>(endpoint.y) - static_cast<unsigned int>(previous.y);
        *distance += IntegerSquareRoot(dx * dx + dy * dy);
        if (intersects)
        {
            return true;
        }
        previous = next;
    }
    return false;
}

bool PathIntersectsRectangleBoundary(void* path, const Rect32* rectangle)
{
    CVXSPath* simplifiedPath = static_cast<CVXSPath*>(path);
    unsigned int distance;
    return FindPathIntersectionDistance(simplifiedPath, rectangle->left, rectangle->top,
                                        rectangle->right, rectangle->top, &distance)
        || FindPathIntersectionDistance(simplifiedPath, rectangle->left, rectangle->bottom,
                                        rectangle->right, rectangle->bottom, &distance)
        || FindPathIntersectionDistance(simplifiedPath, rectangle->left, rectangle->top,
                                        rectangle->left, rectangle->bottom, &distance)
        || FindPathIntersectionDistance(simplifiedPath, rectangle->right, rectangle->top,
                                        rectangle->right, rectangle->bottom, &distance);
}

const char* CVXPathRetry::GetClassName()
{
    return kRetryPathClassName;
}

void* CVXPathRetry::CastTo(const char* className)
{
    if (className == kRetryPathClassName)
    {
        return this;
    }
    return CVXPath::CastTo(className);
}

CVXPathRetry::CVXPathRetry(CVXUnit* owner)
    : CVXPath(), path(nullptr), formationOwner(nullptr), pathfindingFlags(LockDestination),
      destinationLock(nullptr), destinationMode(UnsetDestination), unit(owner)
{
}

int CVXPathRetry::UpdatePathToPoint(int force, int destX, int destY, int range, int minRange, CVXFormObj* formation, int enable)
{
    if (range > MaximumDestinationRange)
        range = MaximumDestinationRange;

    if (!(pathfindingFlags & DestinationChangeMask) && destinationMode == PointDestination &&
        destinationXOrMaximumRange == destX && destinationYOrMinimumRange == destY && destinationRangeOrTarget == range &&
        minrange == minRange && formationOwner == formation)
    {
        pathfindingFlags &= ~DestinationChangeMask;
        if (force || (path && path->GetRemainingLength()) || HasReachedDestination())
            return ValidateRetainedPath(*this);
        pathfindingFlags |= RebuildRequested;
    }
    else
    {
        if (enable)
            pathfindingFlags |= LockDestination;
        else
            pathfindingFlags &= ~LockDestination;
        destinationMode = PointDestination;
        destinationXOrMaximumRange = destX;
        destinationYOrMinimumRange = destY;
        destinationRangeOrTarget = range;
        minrange = minRange;
        formationOwner = formation;
        pathfindingFlags = (pathfindingFlags & ~DestinationStateResetMask) | RebuildRequested;
    }
    return RecastPathfind(-1, -1);
}

int CVXPathRetry::UpdatePathToObject(int force, CVXScriptObj* target, int range, int minRange, CVXFormObj* formation, int enable)
{
    const int cappedRange = range > MaximumDestinationRange ? MaximumDestinationRange : range;
    if (!(pathfindingFlags & DestinationChangeMask) && destinationMode == ObjectDestination &&
        ResolveHandle((static_cast<unsigned int>(range) & ~TargetHandleMask) | static_cast<unsigned short>(destinationRangeOrTarget)) == target &&
        destinationXOrMaximumRange == cappedRange && destinationYOrMinimumRange == minRange &&
        formationOwner == formation)
    {
        pathfindingFlags &= ~DestinationChangeMask;
        if (force || (path && path->GetRemainingLength()) || HasReachedDestination())
            return ValidateRetainedPath(*this);
        pathfindingFlags |= RebuildRequested;
    }
    else
    {
        if (enable)
            pathfindingFlags |= LockDestination;
        else
            pathfindingFlags &= ~LockDestination;
        destinationMode = ObjectDestination;
        destinationRangeOrTarget = (static_cast<unsigned int>(destinationRangeOrTarget) & ~TargetHandleMask) |
                                   target->Handle;
        destinationXOrMaximumRange = cappedRange < MaximumObjectRange ? cappedRange : MaximumObjectRange;
        destinationYOrMinimumRange = minRange;
        formationOwner = formation;
        pathfindingFlags = (pathfindingFlags & ~DestinationStateResetMask) | RebuildRequested;
    }
    return RecastPathfind(-1, -1);
}

void CVXPathRetry::ResetPath(CVXFormObj* formation)
{
    pathfindingFlags &= ~(DestinationChangeMask | RetryResetFlag);
    destinationMode = FormationDestination;
    formationOwner = formation;
    destinationXOrMaximumRange = 0;
    destinationYOrMinimumRange = -1;
    destinationRangeOrTarget = (static_cast<unsigned int>(destinationRangeOrTarget) & ~TargetHandleMask) |
                               TargetHandleMask;
    if (destinationLock)
    {
        delete destinationLock;
        destinationLock = nullptr;
    }
    if (path)
    {
        delete path;
        path = nullptr;
    }
}

void CVXPathRetry::SetPath(CVXPath* replacement)
{
    if (path)
    {
        if (destinationLock)
        {
            delete destinationLock;
            destinationLock = nullptr;
        }
        if (path)
        {
            delete path;
            path = nullptr;
        }
    }

    path = unit ? new CVXPathCoop(replacement, unit) : replacement;
    CVXFormObj* formation = formationOwner;
    if (!((formation && formation->should_lock && !formation->HasNoUnresolvedRetry()) ||
          (!formation && (pathfindingFlags & LockDestination))) || !unit)
    {
        destinationLock = nullptr;
        return;
    }

    Point32 position;
    destinationLock = new CVXDestLock(GetDestinationLockParameters(path, &position), unit);
    destinationLock->Initialize();
}

// Compiler gap: not proven equal to the original (different: 266 of 269 trials agree. First difference: call #44 to 004e2e40: ecx is 0x186f000 in the original, 0x450000 in the rebuilt). The game runs the original machine code for this function.
void __stdcall CollectPathIntersections(CVXPath* path, stl::vector<PathGateEntry>* intersections)
{
    intersections->clear();
    auto gates = GetCachedGroupObjectCasts(g_world);
    for (auto current = gates->begin(); current != gates->end(); ++current)
    {
        CVXGate* gate = static_cast<CVXGate*>(*current);
        Point32 passageStart;
        Point32 passageEnd;
        gate->GetPassageStart(&passageStart);
        gate->GetPassageEnd(&passageEnd);

        unsigned int intersectionDistance;
        if (!FindPathIntersectionDistance(static_cast<CVXSPath*>(path),
                                          passageStart.x, passageStart.y, passageEnd.x, passageEnd.y,
                                          &intersectionDistance))
        {
            continue;
        }

        int distance = static_cast<int>(intersectionDistance);
        int remainingLength = path->GetRemainingLength();
        distance = ClampIntersectionDistance(distance, remainingLength);
        int totalLength = path->GetRemainingLength();

        PathGateEntry entry;
        entry.gate = gate;
        entry.distance = totalLength - distance;
        intersections->push_back(entry);
    }

    if (intersections->empty())
    {
        return;
    }
    stl::sort(intersections->begin(), intersections->end(),
              [](PathGateEntry first, const PathGateEntry& second)
              {
                  return first.CompareDescendingDistance(&second);
              });
}

unsigned int CVXPathRetry::FindPath(
    int destinationX, int destinationY, int maximumRange, int minimumRange, int startX, int startY,
    int primaryClearance, int secondaryClearance, CVXUnit* movingUnit, CVXPath** outputPath,
    stl::vector<PathGateEntry>* intersections)
{
    PrepareDestinationCandidates(destinationX, destinationY, maximumRange, minimumRange, movingUnit);
    unsigned int outcome = g_referencePathfinder->FindPath(
        startX, startY, primaryClearance, secondaryClearance, movingUnit, *outputPath);

    if (movingUnit && !outcome)
    {
        if ((*outputPath)->IsSuccessful() != 1 ||
            (pathfindingFlags & (AlternateDestinationAttempted | AlternateDestinationUsed)))
            return 0;

        pathfindingFlags |= AlternateDestinationAttempted;
        Point32 alternate;
        FindClearPointAlongRandomRay(&alternate, movingUnit, destinationX, destinationY);
        unsigned int differenceX = static_cast<unsigned int>(movingUnit->position.x) - destinationX;
        unsigned int differenceY = static_cast<unsigned int>(movingUnit->position.y) - destinationY;
        const unsigned int oldDistance = IntegerSquareRoot(differenceX * differenceX + differenceY * differenceY);
        differenceX = static_cast<unsigned int>(alternate.x) - destinationX;
        differenceY = static_cast<unsigned int>(alternate.y) - destinationY;
        const unsigned int newDistance = IntegerSquareRoot(differenceX * differenceX + differenceY * differenceY);
        if (alternate.x == -1 || static_cast<int>(oldDistance - newDistance) <= MinimumAlternateProgress)
            return 0;

        PrepareDestinationCandidates(alternate.x, alternate.y, 0, 0, movingUnit);
        outcome = g_referencePathfinder->FindPath(
            startX, startY, primaryClearance, secondaryClearance, movingUnit, *outputPath);
        pathfindingFlags |= AlternateDestinationUsed;
    }

    if (!outcome)
        return 0;

    CollectPathIntersections(*outputPath, intersections);
    if (destinationMode == FormationDestination)
        return outcome;
    if (intersections->empty() || (pathfindingFlags & SkipGateRetries))
        return 1;

    stl::vector<CVXMapObj*> hostileIntersections;
    for (unsigned int index = 0; index < intersections->size(); ++index)
    {
        const PathGateEntry& intersection = (*intersections)[index];
        CVXUnit* mover = formationOwner && destinationMode != FormationDestination
            ? formationOwner->owner : unit;
        CVXScriptObj* gate = static_cast<CVXScriptObj*>(intersection.gate);
        if (!(gate->player->diplomacyFlags[mover->player->playerIndex] & AlliedRelation))
            hostileIntersections.push_back(intersection.gate);
    }
    if (hostileIntersections.empty())
        return 1;

    stl::vector<CVXGate*> excludedGates;
    const stl::vector<CVXMapObj*>* gates = GetCachedGroupObjectCasts(g_world);
    for (auto gateIterator = gates->begin(); gateIterator != gates->end(); ++gateIterator)
    {
        CVXMapObj* object = *gateIterator;
        if (!object)
            continue;
        CVXGate* gate = static_cast<CVXGate*>(object);
        CVXUnit* mover = formationOwner && destinationMode != FormationDestination
            ? formationOwner->owner : unit;
        if (gate->player->diplomacyFlags[mover->player->playerIndex] & AlliedRelation)
            continue;

        const unsigned int differenceX = static_cast<unsigned int>(startX) - gate->position.x;
        const unsigned int differenceY = static_cast<unsigned int>(startY) - gate->position.y;
        const int distance = IntegerSquareRoot(differenceX * differenceX + differenceY * differenceY);
        if (gate->state == NearbyGateState && distance <= NearbyGateDistance)
            continue;
        if (gate->IsOpened())
            continue;

        excludedGates.push_back(gate);
        g_referencePathfinder->AddObstacle(gate);
    }

    const bool replacePath = (*outputPath)->GetRemainingLength() > GateRetryPathLength ||
                             hostileIntersections.size() != 1;
    CVXSPath* freshPath;
    if (replacePath)
    {
        const unsigned int stepLength = (*outputPath)->GetStepLength();
        delete *outputPath;
        freshPath = new CVXSPath(stepLength);
        *outputPath = freshPath;
    }
    else
    {
        freshPath = new CVXSPath((*outputPath)->GetStepLength());
    }

    PrepareDestinationCandidates(destinationX, destinationY, maximumRange, minimumRange, movingUnit);
    outcome = g_referencePathfinder->FindPath(
        startX, startY, primaryClearance, secondaryClearance, movingUnit, replacePath ? *outputPath : freshPath);
    for (unsigned int index = 0; index < excludedGates.size(); ++index)
        g_referencePathfinder->RemoveObstacle(excludedGates[index]);

    if (replacePath)
    {
        if (outcome)
            CollectPathIntersections(*outputPath, intersections);
        else
            intersections->clear();
        return outcome;
    }

    if (!freshPath->IsSuccessful())
    {
        CollectPathIntersections(freshPath, intersections);
        delete *outputPath;
        *outputPath = freshPath;
        return outcome;
    }

    delete freshPath;
    const int distance = static_cast<CVXScriptObj*>(intersections->front().gate)->GetDistanceToPoint(startX, startY);
    return distance > GateApproachDistance;
}

Point32 CVXPathRetry::GetDestinationPosition()
{
    switch (destinationMode)
    {
    case PointDestination:
        return Point32(destinationXOrMaximumRange, destinationYOrMinimumRange);
    case FormationDestination:
        return formationOwner->GetDestinationPosition();
    case ObjectDestination:
    {
        unsigned short targetHandle = static_cast<unsigned short>(destinationRangeOrTarget);
        Point32 position;
        if (ResolveHandle(targetHandle))
            return *static_cast<CVXScriptObj*>(ResolveHandle(targetHandle))->GetTargetPosition(&position);
        if (formationOwner && destinationMode != FormationDestination)
            return *formationOwner->GetCenterPosition(&position);
        return unit->position;
    }
    default:
        return Point32(0, 0);
    }
}

int CVXPathRetry::RecastPathfind(int startX, int startY)
{
    pathfindingFlags &= ~RetryStateMask;
    if (startX < 0)
    {
        Point32 moverPosition;
        Point32* start = formationOwner && destinationMode != FormationDestination
                             ? formationOwner->GetCenterPosition(&moverPosition)
                             : unit->GetPosition(&moverPosition);
        startX = start->x;
        startY = start->y;
    }

    if (HasReachedDestination())
    {
        pathfindingFlags &= ~RecastPending;
        return 0;
    }

    Point32 destination;
    int maximumRange;
    int minimumRange;

    switch (destinationMode)
    {
    case PointDestination:
        destination = Point32(destinationXOrMaximumRange, destinationYOrMinimumRange);
        maximumRange = destinationRangeOrTarget;
        minimumRange = minrange;
        break;
    case ObjectDestination:
    {
        CVXScriptObj* target =
            static_cast<CVXScriptObj*>(ResolveHandle(static_cast<unsigned short>(destinationRangeOrTarget)));
        if (IsNullOrDead(target))
        {
            pathfindingFlags &= ~RecastPending;
            return 0;
        }

        maximumRange = destinationXOrMaximumRange;
        minimumRange = destinationYOrMinimumRange;
        Point32 targetPosition;
        destination = *target->GetTargetPosition(&targetPosition);
        if (destination.x == g_invalidPosition.x && destination.y == g_invalidPosition.y)
            return 0;

        maximumRange += target->definition->stepLength + GetPathClearance(formationOwner, destinationMode, unit);
        break;
    }
    case FormationDestination:
        destination = unit->formation->exitPosition;
        destinationXOrMaximumRange = formationOwner->sampleCount;
        destinationYOrMinimumRange = formationOwner->sampleTime;
        maximumRange = 0;
        minimumRange = 0;

        if (unit && (unit->dwFlags & HeroObjectFlag))
        {
            CVXHero* hero = static_cast<CVXHero*>(unit);
            if (hero->formObject)
            {
                DebugLogOutput* log = static_cast<DebugLogOutput*>(static_cast<void*>(hero->log));
                DebugLogSection section;
                section.BeginSection(log);
                PrintIndentedDebugLog(log, "Hero(form slave):: RecastPathfind - dest: %d,%d\n",
                                      destination.x, destination.y);
                section.EndSection();
            }
        }
        break;
    }

    ++g_pathfindingRequestCount;
    stl::vector<PathGateEntry> candidateIntersections;
    CVXPath* candidatePath = new CVXSPath(formationOwner && destinationMode != FormationDestination
                                              ? FormationPathStepSize
                                              : unit->GetPathMovementTiming());

    CVXUnit* context = nullptr;
    if (formationOwner && formationOwner->should_lock && !formationOwner->HasNoUnresolvedRetry())
        context = unit;
    else if (!formationOwner && (pathfindingFlags & UseUnitContext))
        context = unit;

    int secondClearance = GetPathClearance(formationOwner, destinationMode, unit);
    int firstClearance = GetPathClearance(formationOwner, destinationMode, unit);
    if (!FindPath(destination.x, destination.y, maximumRange, minimumRange, startX, startY, firstClearance,
                  secondClearance, context, &candidatePath, &candidateIntersections))
    {
        delete candidatePath;
        if (!formationOwner)
            pathfindingFlags |= RetryNextStep;
        if (unit)
            UpdateAIUnitSquadForDestination(unit, unit->position.x, unit->position.y);
        pathfindingFlags &= ~RecastPending;

        if (pathfindingFlags & RetryNextStep)
        {
            Point32 nextPosition;
            unsigned int stepDuration;
            return GetNextStep(&nextPosition, &stepDuration);
        }
        return path && path->GetRemainingLength();
    }

    SetPath(candidatePath);
    pathIntersections = candidateIntersections;
    if (unit)
    {
        destination = GetDestinationPosition();
        UpdateAIUnitSquadForDestination(unit, destination.x, destination.y);
    }
    pathfindingFlags &= ~RecastPending;
    return 1;
}

int CVXPathRetry::HasTargetMovedAwayFromPath()
{
    if (destinationMode != ObjectDestination)
        return false;

    CVXScriptObj* target = static_cast<CVXScriptObj*>(
        ResolveHandle(static_cast<unsigned short>(destinationRangeOrTarget)));
    if (IsNullOrDead(target))
        return true;

    ArmySquad* squad = unit ? GetUnitSquad(unit) : nullptr;
    const bool hasAttackTarget = unit && unit->foeHandle != kNoTargetHandle;
    if (squad && squad->enemies.objectIds.size() >= kLargeSquadSize && hasAttackTarget)
        return false;

    Point32 moverBuffer;
    Point32* moverPosition;
    if (UsesFormationPosition(*this))
        moverPosition = formationOwner->GetCenterPosition(&moverBuffer);
    else
    {
        moverBuffer = unit->position;
        moverPosition = &moverBuffer;
    }
    const int moverX = moverPosition->x;
    const int moverY = moverPosition->y;
    Point32 pathBuffer;
    Point32* pathPosition = path->GetPosition(&pathBuffer);
    const int moverDistance = PathPositionDistance(moverX, moverY, pathPosition->x, pathPosition->y);

    Point32 targetBuffer;
    Point32* targetPosition = target->GetTargetPosition(&targetBuffer);
    const int targetX = targetPosition->x;
    const int targetY = targetPosition->y;
    Point32 secondPathBuffer;
    pathPosition = path->GetPosition(&secondPathBuffer);
    const int targetDistance = PathPositionDistance(targetX, targetY, pathPosition->x, pathPosition->y);
    const int moverRadius = MoverRadiusForRetry(*this);
    const int threshold = static_cast<int>(static_cast<unsigned int>(targetDistance) -
        target->definition->stepLength - destinationXOrMaximumRange - moverRadius);
    return moverDistance < threshold;
}

int CVXPathRetry::HasReachedDestination()
{
    if (pathfindingFlags & kRecastResetFlags)
        return 0;
    if (pathfindingFlags & kDestinationReached)
        return 1;

    switch (destinationMode)
    {
    case PointDestination:
    {
        Point32 positionBuffer;
        Point32* position = formationOwner ? formationOwner->GetCenterPosition(&positionBuffer)
                                          : unit->GetPosition(&positionBuffer);
        int distance = PathPositionDistance(position->x, position->y,
                                            destinationXOrMaximumRange, destinationYOrMinimumRange);
        if (distance < minrange || distance > destinationRangeOrTarget)
            return 0;
        if (!RequiresRetryClearance(*this) || !unit)
            return 1;

        int radius = MoverRadiusForRetry(*this);
        position = MoverPositionForRetry(*this, &positionBuffer);
        int x = position->x;
        int y = position->y;
        CVXUnit* const subject = ClearanceSubjectForRetry(*this);
        return IsDestinationClear(subject, x, y, radius) != 0;
    }

    case ObjectDestination:
    {
        CVXScriptObj* target = static_cast<CVXScriptObj*>(
            ResolveHandle(static_cast<unsigned short>(destinationRangeOrTarget)));
        if (IsNullOrDead(target))
            return 0;
        Point32 positionBuffer;
        Point32* position = MoverPositionForRetry(*this, &positionBuffer);
        int x = position->x;
        int y = position->y;
        Point32 targetBuffer;
        Point32* targetPosition = target->GetTargetPosition(&targetBuffer);
        int distance = PathPositionDistance(x, y, targetPosition->x, targetPosition->y);
        int radius = MoverRadiusForRetry(*this);
        distance = static_cast<int>(static_cast<unsigned int>(distance) -
            (static_cast<unsigned int>(target->definition->stepLength) + static_cast<unsigned int>(radius)));
        if (distance < destinationYOrMinimumRange || distance > destinationXOrMaximumRange)
            return 0;
        if (!RequiresRetryClearance(*this) || !unit)
            return 1;

        radius = GetMoverRadius();
        position = GetMoverPosition(&positionBuffer);
        x = position->x;
        y = position->y;
        CVXMapObj* const subject = GetClearanceCheckObject();
        return IsDestinationClear(static_cast<CVXUnit*>(subject), x, y, radius) != 0;
    }

    case FormationDestination:
    {
        if (formationOwner->HasNoUnresolvedRetry())
            return 0;
        const Point32* destination = &unit->formation->exitPosition;
        Point32 positionBuffer;
        Point32* position = unit->GetInterpolatedPosition(&positionBuffer);
        return position->x == destination->x && position->y == destination->y;
    }

    default:
        return 0;
    }
}

int CVXPathRetry::GetGateTraversalFlags(int gateIndex)
{
    const PathGateEntry* intersections = pathIntersections.data();
    const int remainingLength = path->GetRemainingLength();
    const int elapsed = remainingLength - intersections[gateIndex].distance;
    const int minimumRadius = UsesFormationPosition(*this) ? kFormationGateMinimum : 0;
    const int radius = MoverRadiusForRetry(*this);
    const int threshold = radius > minimumRadius
        ? MoverRadiusForRetry(*this)
        : (UsesFormationPosition(*this) ? kFormationGateMinimum : 0);

    if (elapsed > threshold + kGateTraversalMargin)
        return kGateTraversalAllowed;

    CVXGate* gate = static_cast<CVXGate*>(pathIntersections[gateIndex].gate);
    PlayerState* moverPlayer = UsesFormationPosition(*this) ? formationOwner->owner->player : unit->player;
    PlayerState* gatePlayer = gate->player;
    if (((gatePlayer->diplomacyFlags[moverPlayer->playerIndex] & kFriendlyDiplomacy) == 0 ||
         gate->method[0] == 'c' || gate->enemiesaround != 0) &&
        !gate->IsPassable() && gate->state != kGateOpenState)
        return kGateTraversalWaiting;
    return kGateTraversalAllowed;
}

int CVXPathRetry::GetNextSampledStep(Point32* position, unsigned int* stepDuration)
{
    formationOwner->UpdateMinSpeed(0);
    if (!path)
    {
        if (!formationOwner->sampleCount)
        {
            if (!formationOwner->path || !formationOwner->CreateNextSample())
                return false;
        }
        if (!RefreshSamplePath(*this))
            return false;
    }

    if (static_cast<unsigned int>(destinationXOrMaximumRange) != formationOwner->sampleCount &&
        !RefreshSamplePath(*this))
        return false;

    int baseSpeed;
    int adjustedSpeed;
    int attempts = 0;
    for (;;)
    {
        unit->GetBaseAndAdjustedMovementSpeed(&baseSpeed, &adjustedSpeed);
        bool hasPosition = false;
        if (path && path->GetNextStep(position, stepDuration))
        {
            hasPosition = true;
            const Point32 goal = GetRetryMoverPosition(*this);
            if (position->x == goal.x && position->y == goal.y)
                return true;
        }
        else
            pathfindingFlags &= ~StepAvailable;

        if (formationOwner->HasNoUnresolvedRetry())
        {
            if (path && path->GetRemainingLength() > baseSpeed / 2 + SampleLengthAllowance)
                break;
        }
        else if (hasPosition)
            break;

        if (!formationOwner->HasNoUnresolvedRetry())
        {
            unit->SetDirection(formationOwner->sampleDirection.x, formationOwner->sampleDirection.y);
            pathfindingFlags |= SampleBlocked;
            return false;
        }
        if (!formationOwner->CreateNextSample())
            return false;

        if (!RefreshSamplePath(*this))
            return false;

        if (++attempts >= MaximumSampleAttempts)
        {
            PrintConsoleFormatted(g_game->console, "CVXPathObjRetry::EndlessLoop() - kill Sergei!");
            break;
        }
    }

    if (!path)
        return false;

    const bool gateChanged = UpdateSampleBlockingGate(*this);

    const unsigned short blockingGate = formationOwner->blocking_gate;
    if (blockingGate != NoGate &&
        static_cast<unsigned short>(destinationRangeOrTarget) != blockingGate)
    {
        destinationRangeOrTarget = (destinationRangeOrTarget & ~DestinationHandleMask) | blockingGate;
        CVXGate* gate = static_cast<CVXGate*>(ResolveHandle(formationOwner->blocking_gate));
        const int ownerRoute = gate->HasEmptyPathToSettlementDestination(formationOwner->owner);
        const int unitRoute = gate->HasEmptyPathToSettlementDestination(unit);
        if (ownerRoute != unitRoute)
        {
            unit->ClearCommands(true);
            unit->DetachHero();
            return false;
        }
    }

    if (gateChanged)
    {
        unit->unitFlags &= ~UnitTraversalFlag;
        return false;
    }

    const int remainingTime = destinationYOrMinimumRange - g_game->threadManagers[0]->currentTime;
    const int remainingLength = path->GetRemainingLength();
    const bool retrying = formationOwner->HasNoUnresolvedRetry();
    const int estimate = remainingTime > 0
        ? remainingTime * baseSpeed / (remainingLength - (retrying ? SampleLengthAllowance : 0))
        : 1;
    *stepDuration = estimate;

    const int speedNumerator = formationOwner->speedNumerator;
    const int speedDenominator = formationOwner->speedDenominator;
    const int stepLength = path->GetStepLength();
    const int duration = BoundSampleAmountByScaledRatios(
        stepLength, estimate, speedNumerator, speedDenominator, speedNumerator, speedDenominator);
    *stepDuration = duration;

    if (remainingTime > 0)
    {
        const int difference = duration - remainingTime;
        const int magnitude = difference < 0 ? -difference : difference;
        if (magnitude < DurationSnapTolerance)
            *stepDuration = remainingTime;
    }
    return true;
}

int CVXPathRetry::GetNextStep(Point32* position, unsigned int* duration)
{
    if (pathfindingFlags & StoppedMask)
    {
        if (!(formationOwner && formationOwner->should_lock &&
              !formationOwner->HasNoUnresolvedRetry()))
        {
            if (formationOwner || !(pathfindingFlags & CheckOwnerClearance))
                return 0;
        }
        if (!unit || !path)
            return 0;

        Point32 moverPosition = GetRetryMoverPosition(*this);
        SpatialBitReference coverage;
        g_world->coverageGrid.GetBitReference(&coverage, moverPosition.x, moverPosition.y);
        if (((*coverage.word >> (coverage.bitIndex & 31)) & 1) == 0)
        {
            moverPosition = GetRetryMoverPosition(*this);
            CVXUnit* clearanceUnit = ClearanceSubjectForRetry(*this);
            if (IsDestinationClear(clearanceUnit, moverPosition.x, moverPosition.y, unit->definition->stepLength))
                return 0;
        }

        const int remainingLength = path->GetRemainingLength();
        if (FirstGateRequiresRecast(*this, remainingLength))
            return 0;
        return path->GetNextStep(position, duration);
    }

    if (pathfindingFlags & RecastRequested)
    {
        pathfindingFlags &= ~RecastRequested;
        RecastPathfind(-1, -1);
    }
    if (HasReachedDestination())
        return 0;
    if (destinationMode == SampleDestination)
        return GetNextSampledStep(position, duration);
    if (!path && !RecastPathfind(-1, -1))
        return 0;
    if (HasTargetMovedAwayFromPath())
        RecastPathfind(-1, -1);

    if (path->GetNextStep(position, duration))
    {
        const int remainingLength = path->GetRemainingLength();
        if (!FirstGateRequiresRecast(*this, remainingLength))
            return 1;
        if (!RecastPathfind(-1, -1))
            return 0;
        const int recastLength = path->GetRemainingLength();
        if (FirstGateRequiresRecast(*this, recastLength))
            return 0;
        return path->GetNextStep(position, duration);
    }

    if (HasReachedDestination() || !RecastPathfind(-1, -1))
    {
        pathfindingFlags &= ~StepAvailable;
        return 0;
    }
    const int remainingLength = path->GetRemainingLength();
    if (FirstGateRequiresRecast(*this, remainingLength))
        return 0;
    pathfindingFlags &= ~StepAvailable;
    return path->GetNextStep(position, duration);
}

void CVXPathRetry::AdvanceStep()
{
    path->AdvanceStep();
}

void CVXPath::AdvanceStepCallback(int unusedArgument)
{
    AdvanceStep();
}

void CVXPathRetry::Cancel()
{
    pathfindingFlags |= Cancelled;
    if (path)
        path->Cancel();
}

void CVXPathRetry::Persist(CVXPersistStream* stream)
{
    {
        PersistTagScope section(stream, "VXPathRetry");
        XmlTagScope properties(stream, "properties");
        stream->SerializeUnsignedInt(&destinationMode, "kind");
        stream->SerializeUnsignedInt(&pathfindingFlags, "flags");
        switch (destinationMode)
        {
        case PointDestination:
            stream->SerializeLong(&destinationXOrMaximumRange, "destx");
            stream->SerializeLong(&destinationYOrMinimumRange, "desty");
            stream->SerializeLong(&destinationRangeOrTarget, "range");
            stream->SerializeLong(&minrange, "minrange");
            break;
        case ObjectDestination:
            stream->SerializeLong(&destinationXOrMaximumRange, "range");
            stream->SerializeLong(&destinationYOrMinimumRange, "minrange");
            stream->SerializeUShort(&destinationRangeOrTarget, "dest_handle");
            break;
        case SampleDestination:
            stream->SerializeLong(&destinationXOrMaximumRange, "sample_num");
            stream->SerializeInt(&destinationYOrMinimumRange, "sample_end");
            stream->SerializeUShort(&destinationRangeOrTarget, "gate_checked");
            break;
        }
    }

    int gateCount = static_cast<int>(pathIntersections.size());
    stream->SerializeInt(&gateCount, "gatescount");
    if (!stream->loading)
    {
        for (PathGateEntry& entry : pathIntersections)
        {
            stream->SerializeObject(entry.gate, "gate", 0);
            stream->SerializeLong(&entry.distance, "dist");
        }
    }
    else
    {
        pathIntersections.clear();
        PathGateEntry entry = {nullptr, 0};
        for (; gateCount != 0; --gateCount)
        {
            CObject* object = stream->SerializeObject(entry.gate, "gate", 0);
            entry.gate = object ? static_cast<CVXGate*>(object->CastTo(kGateRuntimeClassName)) : nullptr;
            stream->SerializeLong(&entry.distance, "dist");
            pathIntersections.push_back(entry);
        }
    }

    {
        PersistTagScope section(stream, "path_media");
        path = static_cast<CVXPath*>(stream->SerializeObject(path, "path", 0));
    }
    {
        PersistTagScope section(stream, "dstlock");
        destinationLock = static_cast<CVXDestLock*>(stream->SerializeObject(destinationLock, "path", 0));
    }
    {
        PersistTagScope section(stream, "owner");
        unit = static_cast<CVXUnit*>(stream->SerializeObject(unit, "owner", 0));
    }
    if (stream->loading == 1)
    {
        formationOwner = nullptr;
    }
}

CVXPathRetry::~CVXPathRetry()
{
    ClearOwnedRetryPath(*this);
}

CVXMapObj* CVXPathRetry::GetClearanceCheckObject()
{
    return ClearanceSubjectForRetry(*this);
}

int CVXPathRetry::GetMoverRadius()
{
    if (formationOwner && destinationMode != SampleDestination)
        return formationOwner->GetRadius();

    return unit->definition->stepLength;
}

Point32* CVXPathRetry::GetMoverPosition(Point32* result)
{
    if (!formationOwner || destinationMode == kUnitPositionMode)
    {
        *result = unit->position;
        return result;
    }

    Point32 center;
    *result = *formationOwner->GetCenterPosition(&center);
    return result;
}

const char* CVXSPath::GetClassName()
{
    return g_cvxsPathClassName;
}

void* CVXSPath::CastTo(const char* className)
{
    if (className == g_cvxsPathClassName)
        return this;

    return CVXPath::CastTo(className);
}

void CVXSPath::Persist(CVXPersistStream* stream)
{
    unsigned int pointCount = 0;
    Point32 unreadPoint;
    PersistTagScope section(stream, "VXSPath");
    {
        XmlTagScope properties(stream, "properties");
        stream->SerializeLong(&stepsize, "stepsize");
        stream->SerializeUnsignedInt(&destinationState, "success");
        stream->SerializeLong(&pathleft, "pathleft");
        stream->SerializeInt(&segment, "segment");
        stream->SerializeInt(&steps, "steps");
        stream->SerializeInt(&stepsdone, "stepsdone");
        stream->SerializeInt(&steplen, "steplen");
        stream->SerializeIntPair(&currentPosition.x, "step");
        if (!stream->loading)
        {
            pointCount = points.size();
            stream->SerializeInt(&pointCount, "pointcount");
        }
        else
        {
            stream->SerializeInt(&pointCount, "pointcount");
            points.resize(pointCount, unreadPoint);
        }
    }

    for (unsigned int index = 0; index < pointCount; ++index)
    {
        XmlTagScope pointScope(stream, "point");
        stream->SerializeIntPair(&points[index].x, "pt");
    }
}

int CVXSPath::GetNextStep(Point32* position, unsigned int* duration)
{
    if (!pathleft)
        return 0;

    if (steps == stepsdone)
    {
        segment = static_cast<int>(static_cast<unsigned int>(segment) + 1u);
        if (static_cast<unsigned int>(segment) == points.size())
            return 0;

        const Point32& end = points[segment];
        const Point32& start = points[segment - 1];
        const int dx = static_cast<int>(static_cast<unsigned int>(end.x) - static_cast<unsigned int>(start.x));
        const int dy = static_cast<int>(static_cast<unsigned int>(end.y) - static_cast<unsigned int>(start.y));
        const unsigned int length = IntegerSquareRoot(SquaredDistance(end, start));
        const unsigned int lowerCount = length / static_cast<unsigned int>(stepsize);
        const unsigned int lowerSpacing = lowerCount ? (length << kFixedPointBits) / lowerCount : 0;
        const unsigned int upperCount = lowerCount + 1;
        const unsigned int upperSpacing = (length << kFixedPointBits) / upperCount;
        const unsigned int desiredSpacing = static_cast<unsigned int>(stepsize) << kFixedPointBits;
        const bool useUpper = !lowerCount ||
            SpacingError(upperSpacing, desiredSpacing) < SpacingError(lowerSpacing, desiredSpacing);

        steps = static_cast<int>(useUpper ? upperCount : lowerCount);
        currentPosition.x = static_cast<int>(static_cast<unsigned int>(dx) << kFixedPointBits) / steps;
        currentPosition.y = static_cast<int>(static_cast<unsigned int>(dy) << kFixedPointBits) / steps;
        steplen = static_cast<int>(useUpper ? upperSpacing : lowerSpacing);
        stepsdone = 0;
        if (!currentPosition.x && !currentPosition.y)
            return 0;
    }

    const unsigned int nextStep = static_cast<unsigned int>(stepsdone) + 1;
    if (nextStep == static_cast<unsigned int>(steps))
    {
        *position = points[segment];
        return 1;
    }

    const Point32& start = points[segment - 1];
    position->x = InterpolateCoordinate(start.x, currentPosition.x, nextStep);
    position->y = InterpolateCoordinate(start.y, currentPosition.y, nextStep);
    return 1;
}

void CVXSPath::AdvanceStep()
{
    stepsdone = static_cast<int>(static_cast<unsigned int>(stepsdone) + 1u);
    pathleft = static_cast<int>(static_cast<unsigned int>(pathleft) - static_cast<unsigned int>(steplen));
    if (stepsdone == steps && static_cast<unsigned int>(segment) + 1u == points.size())
        pathleft = 0;
}

void CVXSPath::RecalculateLength()
{
    steplen = static_cast<int>(static_cast<unsigned int>(stepsize) << kFixedPointBits);
    pathleft = 0;
    for (unsigned int index = 0; index + 1 < points.size(); ++index)
    {
        const unsigned int distance = IntegerSquareRoot(SquaredDistance(points[index], points[index + 1]));
        pathleft = static_cast<int>(static_cast<unsigned int>(pathleft) + (distance << kFixedPointBits));
    }
}

int CVXSPath::IsDestinationFound()
{
    return reinterpret_cast<int>(this);
}
