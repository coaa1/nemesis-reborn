#include "game/ScriptUnits.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/AISpatialEvaluation.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/CounterUnitTable.h"
#include "game/Druid.h"
#include "game/FlyingUnit.h"
#include "game/Formation.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/GaikaState.h"
#include "game/GlobalAI.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ObjectSelection.h"
#include "game/Party.h"
#include "game/PlayerState.h"
#include "game/Sacrifice.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/SightQuery.h"
#include "game/Squad.h"
#include "game/Teleport.h"
#include "game/Unit.h"
#include "game/UnitBonuses.h"
#include "game/UnitTargetSearch.h"
#include "platform/CRuntime.h"
#include "platform/Diagnostics.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/Path.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"
#include "world/TerrainView.h"
#include "world/UnitPathDestination.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kAirborneUnitFlag = 0x400000;
constexpr int kTerrainFlightHeight = -1;
constexpr int kMaximumFlightHeight = 1024;
constexpr int kFlightBoundaryMargin = 800;
constexpr int kFullCircleDegrees = 360;
constexpr int kFlightSampleAngleStep = 30;
constexpr int kInitialFlyingPointScore = 10000;
constexpr int kGoodFlyingPointScore = 60;
constexpr int kForwardCosineThreshold = 57;
constexpr int kLandingJitter = 100;
constexpr int kLandingAttempts = 5;
constexpr int kMinimumLandingDistance = 50;
constexpr int kMaximumLandingDistance = 200;

#pragma pack(push, 1)
struct FlyingAnimationArguments
{
    ScriptObjectReference object;
    int animation;
    Point32 destination;
    int height;
    unsigned char execute;
};
#pragma pack(pop)

void RotateQuarterTurn(int& x, int& y)
{
    int previousX = x;
    x = -y;
    y = previousX;
}

enum ScriptValueType
{
    ScriptVoid = 0,
    ScriptInt = 1,
    ScriptPoint = 6,
    ScriptBool = 7,
    ScriptUnit = 0x15,
    ScriptFlying = 0x2e,
    ScriptPointReference = 0x106
};

enum
{
    SpatialCellSize = 256,
    SpatialRowWidth = 128,
    CircleIntersects = 1,
    CircleContains = 2,
    BirdSearchRadius = 2048,
    TrainingObjectMask = 0x400000,
    AttackAction = 2,
    ShipAttackCycleDuration = 10000,
    ScriptFinished = 0,
    ScriptWaiting = 1,
    ScriptWaitingForAnimation = 3
};

Rect32 MakeCellBounds(int column, unsigned int row)
{
    CRect rectangle(column * SpatialCellSize, row * SpatialCellSize,
                    (column + 1) * SpatialCellSize, row * SpatialCellSize + SpatialCellSize);
    return Rect32(rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
}

template<class Visit>
static void VisitCircleObjects(World* world, Circle& area, unsigned int mask, Visit visit)
{
    Rect32 bounds;
    area.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    int left = bounds.left / SpatialCellSize;
    int right = bounds.right / SpatialCellSize;
    unsigned int bottom = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds = MakeCellBounds(left, row);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowWidth + column];
            if (cell.objectFlags & mask)
            {
                int relation = area.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            area.ClassifyPoint(&candidate->position) != CircleContains)
                        {
                            continue;
                        }
                        if ((candidate->dwFlags & mask) && !visit(candidate))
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

void RestoreAttackArguments(ScriptStack& stack, const ScriptObjectReference& unit,
                                   const ScriptObjectReference& target, int pending, unsigned char firstCall)
{
    stack.Push(unit);
    stack.Push(target);
    stack.Push(pending);
    stack.Push(firstCall);
}

void DiscardAttackArguments(ScriptStack& stack)
{
    stack.Pop<unsigned char>();
    stack.Pop<int>();
    stack.Pop<ScriptObjectReference>();
    stack.Pop<ScriptObjectReference>();
}

CVXScriptObj* ResolveAttackTarget(ScriptStack& stack, const ScriptObjectReference& reference)
{
    unsigned char firstCall = stack.Pop<unsigned char>();
    int pending = stack.Pop<int>();
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    stack.Push(reference);
    stack.Push(pending);
    stack.Push(firstCall);
    return target;
}

constexpr unsigned int kTrainingFlag = 0x10000000;
constexpr unsigned int kScriptMovementFlag = 0x10000;
constexpr unsigned short kNoObjectHandle = 0xffff;
constexpr unsigned int kNoWalkingTime = 0xffffffff;
constexpr int kIdleAction = 0;
constexpr int kAttackAction = 2;
constexpr int kMoveAction = 3;
constexpr int kFirstResetAction = 4;
constexpr int kSecondResetAction = 5;
constexpr int kFacingAnimation = 19;
constexpr int kHolderWait = 100;
constexpr int kUnplacedWait = 500;
constexpr unsigned int kRetryBucketShift = 11;
constexpr unsigned int kMaximumRetryBucket = 10;

bool IsUnplaced(const Point32& position)
{
    return position.x == g_invalidPosition.x && position.y == g_invalidPosition.y;
}

void ClearAttackTarget(CVXUnit& unit)
{
    if (unit.foeHandle != kNoObjectHandle)
    {
        unit.foeHandle = kNoObjectHandle;
        unit.attacks = 0;
    }
}

int ResetUnitAction(ScriptStack& stack, int action)
{
    ScriptStack suspendedStack = stack;
    unsigned char active = stack.Pop<unsigned char>();
    unsigned int delay = stack.Pop<unsigned int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!active)
        return 0;
    if (IsUnplaced(unit->position))
    {
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    unit->SetAction(action);
    ClearAttackTarget(*unit);
    return 3;
}

struct GotoParameters
{
    unsigned char force;
    int moving;
    int timeout;
    unsigned char useFacingAnimation;
    int delay;
    int range;
    Point32 destination;
    ScriptStack destinationSlot;
    ScriptStack movingSlot;
};

CVXUnit* PopGotoParameters(ScriptStack& stack, GotoParameters& parameters)
{
    parameters.force = stack.Pop<unsigned char>();
    parameters.moving = stack.Pop<int>();
    parameters.movingSlot = stack;
    parameters.timeout = stack.Pop<int>();
    parameters.useFacingAnimation = stack.Pop<unsigned char>();
    parameters.delay = stack.Pop<int>();
    parameters.range = stack.Pop<int>();
    parameters.destination.y = stack.Pop<int>();
    parameters.destination.x = stack.Pop<int>();
    parameters.destinationSlot = stack;
    return stack.PopObject<CVXUnit>();
}

void SetGotoMoving(GotoParameters& parameters, int moving)
{
    parameters.moving = moving;
    ScriptStack slot = parameters.movingSlot;
    slot.Push(moving);
}

void ClampGotoDestination(GotoParameters& parameters)
{
    const Rect32& bounds = g_world->bounds;
    Point32& destination = parameters.destination;
    if (destination.x < bounds.left || destination.x > bounds.right ||
        destination.y < bounds.top || destination.y > bounds.bottom)
    {
        if (destination.x < bounds.left)
            destination.x = bounds.left;
        if (destination.x > bounds.right)
            destination.x = bounds.right;
        if (destination.y < bounds.top)
            destination.y = bounds.top;
        if (destination.y > bounds.bottom)
            destination.y = bounds.bottom;
        ScriptStack slot = parameters.destinationSlot;
        slot.Push(destination.x);
        slot.Push(destination.y);
    }
}

int RunUnitGoto(ScriptStack& stack, bool enterDestination, const char* invalidObjectMessage)
{
    ScriptStack suspendedStack = stack;
    GotoParameters parameters;
    CVXUnit* unit = PopGotoParameters(stack, parameters);
    if (!unit)
    {
        ReportScriptError(invalidObjectMessage);
        stack.Push(true);
        return 0;
    }

    ClampGotoDestination(parameters);
    bool exitedHolder = false;
    if (unit->holderId != kNoObjectHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder->GetShip())
        {
            *g_scriptYieldDelay = kHolderWait;
            stack = suspendedStack;
            return 1;
        }
        int delay = unit->ExitHolder(parameters.destination.x, parameters.destination.y);
        if (delay)
        {
            *g_scriptYieldDelay = delay;
            stack = suspendedStack;
            return 1;
        }
        exitedHolder = true;
    }
    if (IsUnplaced(unit->position))
    {
        *g_scriptYieldDelay = kUnplacedWait;
        stack = suspendedStack;
        return 1;
    }

    if (!parameters.force && !exitedHolder && unit->path)
    {
        bool finished = false;
        if (parameters.moving && static_cast<CVXPathRetry*>(unit->path)->HasReachedDestination())
        {
            unit->SetPath(nullptr);
            finished = true;
        }
        unit->unitFlags &= ~kScriptMovementFlag;
        stack.Push(finished);
        return 0;
    }

    ClearAttackTarget(*unit);
    SetGotoMoving(parameters, 1);
    if (IsUnplaced(parameters.destination))
    {
        SetGotoMoving(parameters, 0);
    }
    else
    {
        bool retry = false;
        unsigned int now = unit->threadManager->currentTime;
        if (unit->lastWalkingTime != kNoWalkingTime)
        {
            unsigned int elapsed = now - unit->lastWalkingTime;
            unsigned int bucket = (elapsed & ~((1u << kRetryBucketShift) - 1)) <
                                  (kMaximumRetryBucket << kRetryBucketShift)
                                ? elapsed >> kRetryBucketShift : kMaximumRetryBucket;
            retry = g_game->randomGenerators[0].NextInt(0, bucket * 2) != 0;
        }
        if (!unit->path)
            unit->SetPath(new CVXPathRetry(unit));

        CVXPathRetry* path = static_cast<CVXPathRetry*>(unit->path);
        if (!path->UpdatePathToPoint(retry, parameters.destination.x, parameters.destination.y,
                                     parameters.range, 0, 0, enterDestination ? 0 : 1))
        {
            if (static_cast<CVXPathRetry*>(unit->path)->HasReachedDestination())
            {
                unit->lastWalkingTime = kNoWalkingTime;
                unsigned int animationTimes[4];
                unit->GetAnimationTimes(animationTimes);
                if (animationTimes[0] != kNoWalkingTime)
                {
                    unsigned int currentTime = unit->threadManager->currentTime;
                    if (animationTimes[3] > currentTime)
                    {
                        *g_scriptYieldDelay = animationTimes[3] - currentTime;
                        stack = suspendedStack;
                        return 1;
                    }
                }
                unit->SetPath(nullptr);
                stack.Push(true);
                return 0;
            }
            if (unit->lastWalkingTime == kNoWalkingTime)
                unit->lastWalkingTime = unit->threadManager->currentTime;
            if (parameters.timeout >= 0)
            {
                unsigned int elapsed = unit->lastWalkingTime == kNoWalkingTime ? 0 :
                                       unit->threadManager->currentTime - unit->lastWalkingTime;
                if (elapsed >= static_cast<unsigned int>(parameters.timeout))
                {
                    stack = suspendedStack;
                    return 2;
                }
            }
            SetGotoMoving(parameters, 0);
        }
        else
        {
            unit->lastWalkingTime = kNoWalkingTime;
        }
    }

    int animationDelay = 0;
    if (parameters.moving)
    {
        unit->action = kMoveAction;
        if (unit->IsAnimationFinished())
            unit->ScheduleAnimationThread(1);
    }
    else
    {
        bool animationStarted = false;
        if (parameters.useFacingAnimation && unit->GetDefinitionData()->animations[kFacingAnimation])
        {
            unit->action = kIdleAction;
            unit->StartAnimation(kFacingAnimation, g_invalidPosition, parameters.destination, 0, 0);
            animationDelay = unit->GetDefinitionData()->animations[kFacingAnimation]->totalDuration;
            animationStarted = true;
        }
        if (!animationStarted && unit->IsAnimationFinished() && unit->GetAnimationState())
        {
            unit->action = kIdleAction;
            unit->SetAnimationState(0, 1);
        }
    }
    int delay = parameters.delay;
    if (animationDelay > delay)
        delay = animationDelay;
    *g_scriptYieldDelay = delay;
    unit->unitFlags |= kScriptMovementFlag;
    stack = suspendedStack;
    return 1;
}

constexpr unsigned int kMovementWaitingFlag = 0x10000;
constexpr unsigned int kUnitObjectFlag = 0x400000;
constexpr unsigned int kTargetPlayerFilterFlag = 0x200000;
constexpr unsigned int kNoRetryTime = 0xffffffff;
constexpr unsigned int kShipExitPollDelay = 100;
constexpr unsigned int kPositionPollDelay = 500;
constexpr int kMovementTimedOut = 2;
constexpr int kWalkingAction = 3;
constexpr int kApproachAnimation = 19;
constexpr unsigned int kRetryBucketDuration = 2048;
constexpr unsigned int kTargetPenaltyInterval = 1024;
constexpr int kMaximumTargetPenalty = 6;
constexpr int kSpatialCellSize = 256;
constexpr int kSpatialRowSize = 128;
constexpr int kCircleOverlaps = 1;
constexpr int kCircleContains = 2;

int FinishObjectMovement(ScriptStack output, ScriptStack& outputEnd, bool arrived)
{
    output.Push<unsigned char>(arrived);
    outputEnd = output;
    return 0;
}

void ClearAttackTargetByPointer(CVXUnit* unit)
{
    if (unit->foeHandle != kNoObjectHandle)
    {
        unit->foeHandle = kNoObjectHandle;
        unit->attacks = 0;
    }
}

const unsigned int kHeroObject = 0x01000000;

enum
{
    InvalidObjectHandle = 0xffff,
    UnitObjectFlag = 0x400000,
    BuildingObjectFlag = 0x800000,
    SpatialGridWidth = 128,
    TargetPenaltyInterval = 1024,
    MaximumTargetPenalty = 6
};

const int kUnitTypesPerRace = 6;
const unsigned short kScriptStringValue = 0x0b;
const int kTargetCoordinateFromStack = -1;
const unsigned int kAnimationWaitFlag = 0x10000;
const int kMovementAction = 3;
const int kShipExitRetryDelay = 100;
const int kSpatialRowLength = 128;
const int kMaximumUnitLevel = 1000;
const int kPathUnavailableOnShip = 1000000;

enum CircleClassification
{
    kCircleBoundaryIntersection = 1,
    kInsideCircle = 2
};

int GetInherentUnitLevel(int experience)
{
    int level = 1;
    if (experience > 0)
    {
        for (int index = 0; index < kMaximumUnitLevel - 1; ++index)
        {
            if (kPositiveLevelExperienceThresholds[index] > experience)
                break;
            ++level;
        }
    }
    else if (experience < 0 && g_experienceThresholds[0] > experience)
    {
        --level;
    }
    return level;
}

constexpr unsigned int kPartyFlag = 1u << 19;
constexpr unsigned int kFoodAvailableFlag = 1u << 29;
constexpr unsigned int kFreedomFlag = 1u << 12;
constexpr unsigned int kFeedsFlag = 1u << 17;
constexpr int kShipPathCost = 1000000;
constexpr int kMaximumExplorationRange = 3000;
constexpr int kMinimumExplorationRange = 512;
constexpr int kExplorationSampleSpacing = 300;
constexpr int kExplorationSampleCount = 100;
constexpr int kUnspecifiedExplorationRange = 800000;

bool IsImpassable(const World& world, const Point32& point)
{
    unsigned int x = point.x;
    unsigned int y = point.y;
    unsigned int word = world.coverageGrid.words[(y >> 4) * world.coverageGrid.wordsPerRow + (x >> 9)];
    return ((word >> ((x >> 4) & 31)) & 1) != 0;
}

bool IsWater(const TerrainView& terrain, const Point32& point)
{
    unsigned int x = point.x;
    unsigned int y = point.y;
    const PackedGrid64x8& grid = terrain.terrainGrid;
    unsigned int word = grid.data[(y >> 6) * grid.rowStrideWords + (x >> 8)];
    unsigned int terrainType = (word >> (((x >> 6) & 3) * 8)) & 255;
    constexpr unsigned int kFirstWaterTerrain = 12;
    constexpr unsigned int kSecondWaterTerrain = 13;
    return terrainType == kFirstWaterTerrain || terrainType == kSecondWaterTerrain;
}

enum UnitScriptFlags
{
    FeedingEnabled = 0x20000u,
    Commanded = 0x80000u,
    Entering = 0x100000u
};

const int NoPathRemainingLength = 900000000;
const int PlayerCount = 16;

void SetUnitScriptFlag(CVXUnit* unit, unsigned int flag, bool enabled)
{
    unit->unitFlags &= ~flag;
    if (enabled)
        unit->unitFlags |= flag;
}

constexpr unsigned short kCarryWaterAnimation = 16;
constexpr unsigned short kCarryGoodsAnimation = 16;
constexpr unsigned short kWaterVillagerCarryGoodsAnimation = 17;
constexpr unsigned int kSpatialGridWidth = 128;
constexpr int kCircleIntersectsRectangle = 1;
constexpr int kCircleContainsRectangle = 2;
constexpr int kCircleContainsPoint = 2;
constexpr int kSpawnSpacing = 55;

bool IsWaterVillager(const char* name)
{
    return strcmp(name, g_goodsWaterVillagerClassName) == 0 ||
           strcmp(name, g_resourceWaterVillagerClassName) == 0;
}

void FindCurseTargetInCells(World& world, Circle& circle, const Rect32& bounds,
                                 CurseTargetSelection& search)
{
    const unsigned int flags = search.masks.spatialMask;
    const int left = bounds.left / kSpatialCellSize;
    const int right = bounds.right / kSpatialCellSize;
    const unsigned int top = bounds.top / kSpatialCellSize;
    const unsigned int bottom = bounds.bottom / kSpatialCellSize;

    for (unsigned int y = top; y <= bottom; ++y)
    {
        Rect32 cellBounds(
            static_cast<int>(static_cast<unsigned int>(left) * kSpatialCellSize),
            static_cast<int>(y * kSpatialCellSize),
            static_cast<int>((static_cast<unsigned int>(left) + 1) * kSpatialCellSize),
            static_cast<int>((y + 1) * kSpatialCellSize));
        for (int x = left; x <= right; ++x, cellBounds.Offset(kSpatialCellSize, 0))
        {
            SpatialObjectCell& cell = world.cells[y * kSpatialGridWidth + static_cast<unsigned int>(x)];
            if (!(cell.objectFlags & flags))
            {
                continue;
            }

            const int relation = circle.ClassifyRectangle(&cellBounds);
            if (relation != kCircleIntersectsRectangle && relation != kCircleContainsRectangle)
            {
                continue;
            }

            for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
            {
                if (relation == kCircleIntersectsRectangle &&
                    circle.ClassifyPoint(&candidate->position) != kCircleContainsPoint)
                {
                    continue;
                }
                if ((candidate->dwFlags & flags) && search.masks.MatchesPlayerMask(candidate) &&
                    !search.ConsiderTarget(static_cast<CVXUnit*>(candidate)))
                {
                    return;
                }
            }
        }
    }
}

enum : unsigned int
{
    NoAI = 0x00040000u,
    NoSelection = 0x00800000u,
    ShowOnMinimap = 0x04000000u,
    Cursed = 0x08000000u
};

const int SpatialCellsPerRow = 128;

enum CarryAnimation : unsigned short
{
    CarryNothing = 0,
    CarryWater = 16,
    CarryGoods = 17
};

enum
{
    ScriptInteger = 1,
    ScriptPosition = 6,
    ScriptBoolean = 7,
    ScriptText = 11,
    ScriptObject = 20,
    ScriptHero = 24,
    ScriptSettlement = 27,
    ScriptSacrifice = 39,
    ScriptShip = 45
};

enum UnitSpecialFlag
{
    SpecDefensiveStand = 1,
    SpecRage = 2,
    SpecSpreadDamage = 4,
    SpecCombatSkill = 8,
    SpecFullArmor = 16,
    SpecDeathBlow = 32,
    SpecCharge = 64,
    SpecTrampleDamage = 128,
    SpecSpikeDamage = 256,
    SpecSplashDamage = 512,
    SpecVampireBlow = 1024,
    SpecPenetrating = 2048,
    SpecFreedom = 4096,
    SpecBleeding = 8192,
    SpecMask = 65535,
    UnitFlagNoAI = 262144,
};

template<class Callback>
static unsigned int ScriptCallbackAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

const int UnitMovementLatentParameter = 4;
const int AnimationStatCount = 28;

stl::vector<ScriptClassDefinition*> CollectNamedClasses(const CVXSCRegistry& registry)
{
    stl::vector<ScriptClassDefinition*> classes;
    for (const auto& entry : registry.classes)
    {
        if (entry.first == entry.second->className.c_str())
        {
            classes.push_back(entry.second);
        }
    }
    stl::sort(classes.begin(), classes.end(),
        [](const ScriptClassDefinition* left, const ScriptClassDefinition* right)
        {
            return left->className < right->className;
        });
    return classes;
}

struct HeroStatAdjustment
{
    int statIndex;
    int total;
    int durationOverride;
};

const HeroStatAdjustment HeroStatAdjustments[] =
{
    {0, 695, 0},
    {4, 892, 375},
    {8, 14234, 0},
    {12, 1361, 0},
    {17, 406, 0},
    {18, 380, 0},
    {19, 1716, 705}
};

enum
{
    kScriptVoid = 0,
    kScriptInt = 1,
    kScriptUnit = 0x15,
    kSquadPlayerMask = 15,
    kSquadIndexMask = 4095,
    kSquadIndexShift = 4,
    kAffiliationMatch = 1,
    kRelationRequiringClassificationRefinement = 4,
    kRegionIdMask = 0xffff,
    kClassificationPresenceMask = 0xffff
};

int WrappedMidpoint(int first, int second)
{
    return static_cast<int>(static_cast<unsigned int>(first) + static_cast<unsigned int>(second)) / 2;
}

void PlaceSpawnedUnit(CVXUnit* unit, int playerIndex, Point32 position)
{
    unit->SetPlayer(playerIndex);
    unit->SetPosition(&position, 1, 1);
    RegisterUnitWithAI(unit);
}

enum
{
    kMapObjectIsUnit = 0x400000,
    kSpawnTop = 1700
};

void PlaceSpawnedUnit(CVXMapObj* object, int player, int x, int y)
{
    CVXUnit* unit = object && (object->dwFlags & kMapObjectIsUnit) ? static_cast<CVXUnit*>(object) : 0;
    unit->SetPlayer(player);
    Point32 position(x, y);
    unit->SetPosition(&position, 1, 1);
    RegisterUnitWithAI(unit);
}

const unsigned int kDiplomacyFriendly = 1;
const unsigned int kOwnerHidden = 0x200000;
const unsigned short kSquadAIInactive = 1;
const unsigned int kTeleportMinimumDistance = 2000;

stl::string MakeTargetSearchPreference()
{
    CVXSPath destinationProbe;
    destinationProbe.IsDestinationFound();
    return stl::string(kEmptyTextLiteral);
}

unsigned int PointDistance(const Point32& first, const Point32& second)
{
    unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return IntegerSquareRoot(dx * dx + dy * dy);
}

enum
{
    SpatialRowCellCount = 128,
    SquadSelectionMask = 6,
    EnemyRelationMask = 4,
    MinimumPositionScore = 4,
    PackedSquadPlayerMask = 15,
    PackedSquadIndexShift = 4,
    PackedSquadIndexMask = 0xfff,
    ProtectionBalanceNumerator = 2,
    ProtectionBalanceDenominator = 3,
    MinimumParticipationPercent = 10,
    PercentScale = 100
};

struct ScopedSquadList
{
    SquadList list;

    ScopedSquadList()
    {
        list.squads = nullptr;
    }

    ~ScopedSquadList()
    {
        delete list.squads;
    }
};

template<class Visitor>
static void VisitCircle(Circle& circle, Visitor& visitor, unsigned int mask, bool offsetBounds)
{
    World* world = g_world;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    int left = bounds.left / SpatialCellSize;
    int right = bounds.right / SpatialCellSize;
    unsigned int bottom = bounds.bottom / SpatialCellSize;
    unsigned int top = bounds.top / SpatialCellSize;
    for (unsigned int row = top; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * SpatialCellSize, row * SpatialCellSize,
            (left + 1) * SpatialCellSize, row * SpatialCellSize + SpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowCellCount + column];
            if (cell.objectFlags & mask)
            {
                int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            circle.ClassifyPoint(&object->position) != CircleContains)
                            continue;
                        if ((object->dwFlags & mask) && !visitor.VisitObject(object))
                            return;
                    }
                }
            }
            if (offsetBounds)
                cellBounds.Offset(SpatialCellSize, 0);
            else
            {
                cellBounds.left += SpatialCellSize;
                cellBounds.right += SpatialCellSize;
            }
        }
    }
}

int DistanceBetweenTargets(CVXUnit* candidate, CVXUnit* unit)
{
    Point32 candidateStorage;
    Point32 candidatePosition = *candidate->GetTargetPosition(&candidateStorage);
    Point32 unitStorage;
    Point32* unitPosition = unit->GetTargetPosition(&unitStorage);
    unsigned int dx = unitPosition->x - candidatePosition.x;
    unsigned int dy = unitPosition->y - candidatePosition.y;
    return IntegerSquareRoot(dx * dx + dy * dy);
}

enum
{
    PartlyInsideCircle = 1,
    InsideCircle = 2
};

enum
{
    CandidateSquadSelection = 6,
    EnemyRelation = 4
};

enum
{
    PackedPlayerMask = 0xf,
    PackedSquadShift = 4,
    PackedSquadMask = 0xfff
};

const unsigned short InvalidHandle = 0xffff;
const int MinPositionScore = 4;
const int MinForceSharePercent = 10;

ArmySquad* GetSquadByPackedId(unsigned int packedId)
{
    return GetPlayerSquad(packedId & PackedPlayerMask, (packedId >> PackedSquadShift) & PackedSquadMask);
}

int GetTargetDistance(CVXUnit* from, CVXUnit* to)
{
    Point32 storage;
    Point32 fromPosition = *from->GetTargetPosition(&storage);
    Point32 toPosition = *to->GetTargetPosition(&storage);
    int dx = toPosition.x - fromPosition.x;
    int dy = toPosition.y - fromPosition.y;
    return IntegerSquareRoot(dx * dx + dy * dy);
}

// Returns false when the visitor asked to stop.
bool VisitCell(const SpatialObjectCell& cell, const Rect32& cellBounds, Circle& circle,
                      ProtectionPositionVisitor& visitor)
{
    if (!(cell.objectFlags & visitor.GetObjectMask()))
        return true;

    int cellRelation = circle.ClassifyRectangle(&cellBounds);
    if (cellRelation != PartlyInsideCircle && cellRelation != InsideCircle)
        return true;

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (cellRelation == PartlyInsideCircle && circle.ClassifyPoint(&object->position) != InsideCircle)
            continue;
        if ((object->dwFlags & visitor.GetObjectMask()) && !visitor.VisitObject(object))
            return false;
    }
    return true;
}

void VisitObjectsInCircle(Circle& circle, ProtectionPositionVisitor& visitor)
{
    Rect32 area;
    circle.GetBoundingRectangle(&area);
    area.Intersect(&g_world->bounds);

    int left = area.left / SpatialCellSize;
    int right = area.right / SpatialCellSize;
    unsigned int top = area.top / SpatialCellSize;
    unsigned int bottom = area.bottom / SpatialCellSize;
    for (unsigned int row = top; row <= bottom; ++row)
    {
        const SpatialObjectCell* rowCells = g_world->cells + row * SpatialCellsPerRow;
        Rect32 cellBounds(left * SpatialCellSize, row * SpatialCellSize,
                          (left + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            if (!VisitCell(rowCells[column], cellBounds, circle, visitor))
                return;
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

ProtectionPositionVisitor SurveySurroundings(CVXUnit* center, int range, int player)
{
    Point32 storage;
    Point32 position = *center->GetTargetPosition(&storage);
    Circle circle = {{position.x, position.y}, range, range * range};
    ProtectionPositionVisitor surroundings(player);
    VisitObjectsInCircle(circle, surroundings);
    return surroundings;
}

// Both sides must be present in force, and at most two thirds of the friendly units may still be available.
bool NeedsProtection(const ProtectionPositionVisitor& surroundings)
{
    int friendlyCount = surroundings.GetFriendlyUnitCount();
    int enemyCount = surroundings.enemyUnitCount;
    if (surroundings.GetAvailableUnitCount() * 3 > friendlyCount * 2)
        return false;

    int minForce = (enemyCount + friendlyCount) * MinForceSharePercent / 100;
    return friendlyCount >= minForce && enemyCount >= minForce;
}

// Returns the handle of the squad leader or sacrifice at the best position; a good enough squad goes first.
unsigned short FindBestProtectionTarget(CVXUnit* unit, const stl::deque<unsigned int>& squadIds, int range,
                                               int minRange, int maxRange, int minEvaluation)
{
    ArmySquad* bestSquad = nullptr;
    CVXSacrifice* bestSacrifice = nullptr;
    int bestSquadScore = minEvaluation - 1;
    int bestSacrificeScore = minEvaluation - 1;
    for (unsigned int squadId : squadIds)
    {
        ArmySquad* squad = GetSquadByPackedId(squadId);
        if (!squad || !squad->GetLeader())
            continue;

        int distance = GetTargetDistance(squad->GetLeader(), unit);
        if (distance < minRange || distance > maxRange)
            continue;

        ProtectionPositionVisitor surroundings =
            SurveySurroundings(squad->GetLeader(), range, unit->player->playerIndex);
        int evaluation = surroundings.enemyUnitCount * surroundings.GetFriendlyUnitCount();
        if (!NeedsProtection(surroundings) || evaluation < minEvaluation)
            continue;

        int score = evaluation + maxRange - distance;
        if (surroundings.ownedSacrifice)
        {
            if (score > bestSacrificeScore)
            {
                bestSacrificeScore = score;
                bestSacrifice = surroundings.ownedSacrifice;
            }
        }
        else if (score > bestSquadScore)
        {
            bestSquadScore = score;
            bestSquad = squad;
        }
    }

    if (bestSquad && bestSquadScore >= MinPositionScore)
        return bestSquad->GetLeader()->Handle;
    if (bestSacrifice && bestSacrificeScore >= MinPositionScore)
        return bestSacrifice->Handle;
    return InvalidHandle;
}
}

int Script_Flying_PlayAnim(ScriptStack& stack)
{
    FlyingAnimationArguments* arguments = stack.PopStorage<FlyingAnimationArguments>();
    stack.Push(arguments->object);
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::PlayAnim' called for an uninitialized or invalid object.");
        return 0;
    }
    if (arguments->height < kTerrainFlightHeight || arguments->height > kMaximumFlightHeight)
    {
        ReportScriptError("Invalid Z value specified in function 'Flying::PlayAnim' (must be between -1 and 1024)");
        return 0;
    }
    int animation = arguments->animation;
    if (animation < 0 || animation > flying->GetDefinitionData()->animationCount ||
        !flying->GetDefinitionData()->animations[animation])
    {
        ReportScriptError("Invalid animation specified in function 'Flying::PlayAnim'!");
        return 0;
    }
    Point32& destination = arguments->destination;
    const Rect32& bounds = g_world->bounds;
    if (destination.x < bounds.left) destination.x = bounds.left;
    if (destination.x > bounds.right) destination.x = bounds.right;
    if (destination.y < bounds.top) destination.y = bounds.top;
    if (destination.y > bounds.bottom) destination.y = bounds.bottom;
    if (!arguments->execute)
        return 0;

    flying->z = flying->GetZ();
    int height = arguments->height;
    if (height == kTerrainFlightHeight)
        height = g_world->SampleHeight(&destination);
    flying->animationTargetZ = height;
    flying->action = 0;
    flying->targetZFromTerrain = arguments->height == kTerrainFlightHeight;
    flying->StopAnimation();
    Point32 position = flying->position;
    int terrainHeight = g_world->SampleHeight(&position);
    bool airborne = flying->z != terrainHeight || arguments->height != kTerrainFlightHeight;
    flying->SetUnitFlags(kAirborneUnitFlag, airborne);
    if (flying->visibleObject)
        static_cast<CVXVisibleObj*>(flying->visibleObject)->flightEnabled = flying->GetUnitFlags(kAirborneUnitFlag) != 0;
    flying->StartAnimation(animation, destination, destination, 0, 0);
    EntityResource* definition = flying->GetDefinitionData();
    *g_scriptYieldDelay = definition->animations[animation]->totalDuration;
    stack.Push(*arguments);
    return 1;
}

int Script_Flying_IsInAir(ScriptStack& stack)
{
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::IsInAir' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push(flying->GetUnitFlags(kAirborneUnitFlag) != 0);
    return 0;
}

int Script_Flying_IsLanding(ScriptStack& stack)
{
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::IsLanding' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push(flying->GetUnitFlags(kAirborneUnitFlag) != 0 && flying->targetZFromTerrain != 0);
    return 0;
}

int Script_Flying_z(ScriptStack& stack)
{
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::z' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    stack.Push(flying->GetZ());
    return 0;
}

int Script_Flying_PickFlyingPoint(ScriptStack& stack)
{
    int radius = stack.Pop<int>();
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::PickFlyingPoint' called for an uninitialized or invalid object.");
        stack.Push(Point32(0, 0));
        return 0;
    }

    CVXObjsInSightQuery* query = GetOrCreateObjsInSightQuery(flying, stl::string(flying->definition->className.c_str()), -1, 0);
    ScriptObjectList* objects = query->GetResults();
    int directionX = radius;
    int directionY = 0;
    bool found = false;
    for (unsigned short handle : objects->objectIds)
    {
        CVXFlyingUnit* candidate = static_cast<CVXFlyingUnit*>(ResolveHandle(handle));
        if (candidate && !candidate->IsAnimationFinished() && candidate->GetUnitFlags(kAirborneUnitFlag))
        {
            directionX = candidate->direction.x;
            directionY = candidate->direction.y;
            found = true;
            break;
        }
    }
    if (!found)
    {
        int bestScore = kInitialFlyingPointScore;
        double distance = radius;
        for (int angle = 0; angle < kFullCircleDegrees; angle += kFlightSampleAngleStep)
        {
            double radians = angle * kFlyingSampleRadiansPerDegree;
            int x = static_cast<int>(cos(radians) * distance);
            int y = static_cast<int>(sin(radians) * distance);
            int score = ScoreFlyingDestination(flying, x, y);
            if (score < bestScore)
            {
                bestScore = score;
                directionX = x;
                directionY = y;
                if (score < kGoodFlyingPointScore)
                    break;
            }
        }
    }
    int length = IntegerSquareRoot(static_cast<unsigned int>(directionX) * directionX +
                                   static_cast<unsigned int>(directionY) * directionY);
    int x = length ? directionX * radius / length : 0;
    int y = length ? directionY * radius / length : radius;
    int upper = radius / 5;
    int lower = radius / -5;
    int jitterY = g_game->randomGenerators[0].NextInt(lower, upper);
    int jitterX = g_game->randomGenerators[0].NextInt(lower, upper);
    stack.Push(Point32(x + jitterX + flying->position.x, y + jitterY + flying->position.y));
    return 0;
}

int Script_Flying_AdjustFlyDir(ScriptStack& stack)
{
    Point32* point = stack.PopObject<Point32>();
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::PickFlyingPoint' called for an uninitialized or invalid object.");
        return 0;
    }

    int left = g_world->bounds.left + kFlightBoundaryMargin;
    int top = g_world->bounds.top + kFlightBoundaryMargin;
    int right = g_world->bounds.right - kFlightBoundaryMargin;
    int bottom = g_world->bounds.bottom - kFlightBoundaryMargin;
    if (flying->position.x >= left && flying->position.x <= right &&
        flying->position.y >= top && flying->position.y <= bottom)
        return 0;

    int turns = 0;
    if (flying->position.x > right) turns = 3;
    else if (flying->position.x < left) turns = 1;
    else if (flying->position.y > bottom) turns = 2;

    int directionX = flying->direction.x;
    int directionY = flying->direction.y;
    int x = point->x;
    int y = point->y;
    for (int turn = 0; turn < turns; ++turn)
    {
        RotateQuarterTurn(directionX, directionY);
        RotateQuarterTurn(x, y);
    }
    if (y > 0)
        return 0;

    if (directionX > 0)
    {
        double sine = sin(kNegativeVectorRotationRadians);
        double cosine = cos(kNegativeVectorRotationRadians);
        int rotatedX = static_cast<int>(directionX * cosine + directionY * sine);
        int rotatedY = static_cast<int>(directionY * cosine - directionX * sine);
        if (rotatedY > 0 || rotatedX > x)
        {
            x = rotatedX;
            y = rotatedY;
        }
    }
    else
    {
        double sine = sin(kPositiveVectorRotationRadians);
        double cosine = cos(kPositiveVectorRotationRadians);
        int rotatedX = static_cast<int>(cosine * directionX + sine * directionY);
        int rotatedY = static_cast<int>(cosine * directionY - sine * directionX);
        if (rotatedY > 0 || rotatedX < x)
        {
            x = rotatedX;
            y = rotatedY;
        }
    }
    for (int turn = 0; turn < (4 - turns) % 4; ++turn)
        RotateQuarterTurn(x, y);
    point->x = x;
    point->y = y;
    return 0;
}

int Script_Flying_PickLandingPoint(ScriptStack& stack)
{
    int distance = stack.Pop<int>();
    CVXFlyingUnit* flying = stack.PopObject<CVXFlyingUnit>();
    if (!flying)
    {
        ReportScriptError("The function 'Flying::PickLandingPoint' called for an uninitialized or invalid object.");
        stack.Push(Point32(0, 0));
        return 0;
    }

    int aheadCount = 0;
    bool eligibleFound = false;
    CVXObjsInSightQuery* query = GetOrCreateObjsInSightQuery(flying, stl::string(flying->definition->className.c_str()), -1, 0);
    ScriptObjectList* objects = query->GetResults();
    for (auto iterator = objects->objectIds.begin(); iterator != objects->objectIds.end(); ++iterator)
    {
        CVXFlyingUnit* other = static_cast<CVXFlyingUnit*>(ResolveHandle(*iterator));
        if (!other)
            continue;
        int dx = other->position.x - flying->position.x;
        int dy = other->position.y - flying->position.y;
        Point32 direction = flying->direction;
        int relativeLength = GetVectorLength(dx, dy);
        int directionLength = GetVectorLength(flying->direction.x, flying->direction.y);
        int denominator = relativeLength * directionLength;
        if (!denominator)
            denominator = 1;
        if ((dy * direction.y + dx * direction.x) * 100 / denominator > kForwardCosineThreshold)
            ++aheadCount;

        if (!other->GetUnitFlags(kAirborneUnitFlag) ||
            (other->GetUnitFlags(kAirborneUnitFlag) && other->targetZFromTerrain))
        {
            eligibleFound = true;
            for (int attempt = 0; attempt < kLandingAttempts; ++attempt)
            {
                int x = other->position.x;
                int y = other->position.y;
                int jitterY = g_game->randomGenerators[0].NextInt(-kLandingJitter, kLandingJitter);
                int jitterX = g_game->randomGenerators[0].NextInt(-kLandingJitter, kLandingJitter);
                x += jitterX;
                y += jitterY;
                if (!IsValidLandingPoint(other, x, y))
                    continue;

                Point32 heading = flying->direction;
                Point32 origin = flying->position;
                Point32 candidate(x, y);
                Point32 delta;
                candidate.Subtract(&delta, &origin);
                int length = IntegerSquareRoot(delta.y * delta.y + delta.x * delta.x);
                length = length * 100 / 100;
                if (length >= kMinimumLandingDistance && length <= kMaximumLandingDistance &&
                    GetVectorCosinePercent(delta.x, delta.y, heading.x, heading.y) > kForwardCosineThreshold)
                {
                    stack.Push(Point32(x, y));
                    return 0;
                }
            }
        }
    }
    if ((eligibleFound || aheadCount) && g_game->randomGenerators[0].NextInt(0, 5))
    {
        stack.Push(Point32(-1, -1));
        return 0;
    }

    int stepX = flying->direction.x;
    int stepY = flying->direction.y;
    int length = IntegerSquareRoot(stepY * stepY + stepX * stepX);
    if (length)
    {
        stepX = stepX * distance / length;
        stepY = stepY * distance / length;
    }
    else
    {
        stepX = 0;
        stepY = distance;
    }
    int upper = distance / 5;
    int lower = distance / -5;
    int jitterY = g_game->randomGenerators[0].NextInt(lower, upper);
    int jitterX = g_game->randomGenerators[0].NextInt(lower, upper);
    stepX += jitterX;
    stepY += jitterY;
    if (IsValidLandingPoint(flying, flying->position.x + stepX, flying->position.y + stepY))
        stack.Push(Point32(flying->position.x + stepX, flying->position.y + stepY));
    else
        stack.Push(Point32(-1, -1));
    return 0;
}

int Script_Flying_FindNearBird(ScriptStack& stack)
{
    CVXMapObj* source = stack.PopObject<CVXMapObj>();
    if (!source)
    {
        ReportScriptError("The function 'Flying::GetNearestBird' called for an uninitialized or invalid object.");
        stack.Push(Point32(0, 0));
        return 0;
    }
    NearbyBirdSearch search;
    search.objectMask = ~0u;
    search.source = source;
    search.selected = nullptr;
    search.searchArea.center.x = source->position.x;
    search.searchArea.center.y = source->position.y;
    search.searchArea.radius = BirdSearchRadius;
    search.searchArea.radiusSquared = BirdSearchRadius * BirdSearchRadius;
    VisitCircleObjects(g_world, search.searchArea, search.objectMask, [&search](CVXMapObj* candidate)
    {
        return search.SelectMatchingBird(candidate);
    });
    stack.PushHandle(search.selected ? search.selected->Handle : 0xffff);
    return 0;
}

int Script_Unit_GetAnimDuration(ScriptStack& stack)
{
    int animationIndex = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    EntityResource* resource = unit->GetSelectionClass()->GetEntityResource();
    stack.Push(resource->animations[animationIndex]->totalDuration);
    return 0;
}

int Script_Unit_dir(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    stack.Push(unit->direction);
    return 0;
}

int RegisterFlyingAndGeometryScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterLatentFunction(Script_Flying_PlayAnim, "Flying::PlayAnim",
                                 0, ScriptVoid, 4, ScriptFlying, ScriptInt, ScriptPoint, ScriptInt);
    registry->RegisterFunction(Script_Flying_IsInAir, "Flying::IsInAir", ScriptBool, 1, ScriptFlying);
    registry->RegisterFunction(Script_Flying_IsLanding, "Flying::IsLanding", ScriptBool, 1, ScriptFlying);
    registry->RegisterFunction(Script_Flying_z, "Flying::z", ScriptInt, 1, ScriptFlying);
    registry->RegisterFunction(Script_Flying_PickFlyingPoint, "Flying::PickFlyingPoint",
                               ScriptPoint, 2, ScriptFlying, ScriptInt);
    registry->RegisterFunction(Script_Flying_PickLandingPoint, "Flying::PickLandingPoint",
                               ScriptPoint, 2, ScriptFlying, ScriptInt);
    registry->RegisterFunction(Script_Flying_FindNearBird, "Flying::FindNearBird", ScriptFlying, 1, ScriptFlying);
    registry->RegisterFunction(Script_Flying_AdjustFlyDir, "Flying::AdjustFlyDir",
                               ScriptVoid, 2, ScriptFlying, ScriptPointReference);
    registry->RegisterFunction(Script_GetTerrainHeight, "GetTerrainHeight", ScriptInt, 1, ScriptPoint);
    registry->RegisterFunction(Script_GetVecByDir, "GetVecByDir", ScriptPoint, 2, ScriptPoint, ScriptInt);
    registry->RegisterFunction(Script_GetAngleByDir, "GetAngleByDir", ScriptInt, 1, ScriptPoint);
    registry->RegisterFunction(Script_GetDirByAngle, "GetDirByAngle", ScriptPoint, 1, ScriptInt);
    registry->RegisterFunction(Script_MapSize, "MapSize", ScriptInt, 0);
    registry->RegisterFunction(Script_Unit_GetAnimDuration, "Unit::GetAnimDuration", ScriptInt, 2, ScriptUnit, ScriptInt);
    registry->RegisterFunction(Script_Unit_dir, "Unit::dir", ScriptPoint, 1, ScriptUnit);
    registry->RegisterFunction(Script_OnLeft, "OnLeft", ScriptBool, 2, ScriptPoint, ScriptPoint);
    return 0;
}

int Script_Unit_Attack(ScriptStack& stack)
{
    unsigned char firstCall = stack.Pop<unsigned char>();
    int* pending = stack.PopStorage<int>();
    ScriptObjectReference targetReference = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference unitReference = stack.Pop<ScriptObjectReference>();
    stack.Push(unitReference);
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    RestoreAttackArguments(stack, unitReference, targetReference, *pending, firstCall);
    if (!firstCall && !*pending)
    {
        unit->action = 0;
        DiscardAttackArguments(stack);
        stack.Push(true);
        return ScriptFinished;
    }
    if (firstCall)
    {
        *pending = 0;
    }
    if (!unit)
    {
        ReportScriptError("The function 'Unit::Attack' called for an uninitialized or invalid object.");
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    if (unit->foeHandle != targetReference.handle)
    {
        unit->foeHandle = targetReference.handle;
        unit->attacks = 0;
    }
    CVXScriptObj* target = ResolveAttackTarget(stack, targetReference);
    if (!unit->CanAttackTargetInRange(target))
    {
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    CObject* object = unit;
    CVXShip* ship = object ? static_cast<CVXShip*>(object->CastTo(g_cvxShipClassName)) : nullptr;
    if (!ship)
    {
        DiscardAttackArguments(stack);
        unit->SetAction(AttackAction);
        return ScriptWaitingForAnimation;
    }
    if (ship->RefreshCachedAttackMetric())
    {
        ship->attackCycleStart = g_game->commandTime;
        ship->attackCycleIndex = 0;
    }
    int interval = ShipAttackCycleDuration / ship->attacksPerCycle;
    unsigned int due = static_cast<unsigned int>(ship->attackCycleIndex) * interval + ship->attackCycleStart;
    if (g_game->commandTime < due)
    {
        *pending = 1;
        *g_scriptYieldDelay = due - g_game->commandTime;
        return ScriptWaiting;
    }
    unit->SetAction(AttackAction);
    unit->TryAttackTarget(target);
    int delay = g_game->randomGenerators[0].NextInt(static_cast<unsigned int>(interval) / 3, interval);
    ++ship->attackCycleIndex;
    if (ship->attackCycleIndex >= ship->attacksPerCycle)
    {
        ship->attackCycleIndex = 0;
        ship->attackCycleStart = g_game->commandTime + delay;
    }
    *g_scriptYieldDelay = delay;
    return ScriptWaiting;
}

int Script_Unit_AttackEveryone(ScriptStack& stack)
{
    unsigned char active = stack.Pop<unsigned char>();
    int* pending = stack.PopStorage<int>();
    ScriptObjectReference targetReference = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference unitReference = stack.Pop<ScriptObjectReference>();
    stack.Push(unitReference);
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    RestoreAttackArguments(stack, unitReference, targetReference, *pending, active);
    if (!active)
    {
        unit->action = 0;
        DiscardAttackArguments(stack);
        stack.Push(true);
        return ScriptFinished;
    }
    *pending = 0;
    if (!unit)
    {
        ReportScriptError("The function 'Unit::AttackEveryone' called for an uninitialized or invalid object.");
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    if (unit->foeHandle != targetReference.handle)
    {
        unit->foeHandle = targetReference.handle;
        unit->attacks = 0;
    }
    CVXScriptObj* target = ResolveAttackTarget(stack, targetReference);
    if (!unit->IsInAttackRange(target) || !CanAttackEveryoneTarget(unit, target))
    {
        DiscardAttackArguments(stack);
        stack.Push(false);
        return ScriptFinished;
    }
    CObject* object = unit;
    CVXScriptObj* ship = object ? static_cast<CVXScriptObj*>(object->CastTo(g_cvxShipClassName)) : nullptr;
    if (!ship)
    {
        DiscardAttackArguments(stack);
        unit->SetAction(AttackAction);
        return ScriptWaitingForAnimation;
    }
    unit->SetAction(AttackAction);
    unit->TryAttackTarget(target);
    CVXHolder* holder = static_cast<CVXHolder*>(ship->ResolveContainingObject());
    unsigned int count = holder->containedUnits.objectIds.size();
    unsigned int scaled = count * (g_shipEmptyAttackTime - g_shipFullAttackTime);
    *g_scriptYieldDelay = g_shipEmptyAttackTime - scaled / ship->definition->maxTransportUnits;
    return ScriptWaiting;
}

int Script_Unit_BestTrainingTarget(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetBestTrainigTarget' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        stack.PushNullObject();
        return 0;
    }
    TrainingTargetSearch search;
    search.masks.Initialize(unit->player->playerIndex, TrainingObjectMask);
    search.source = unit;
    Point32 position;
    unit->GetPosition(&position);
    World* world = g_world;
    search.sourcePosition = position;
    search.nearestDistance = 0x7fffffff;
    search.bestScore = 0x7fffffff;
    search.selectedTarget = nullptr;
    search.hasSelectedTarget = 0;
    search.selectedDistance = 0;
    Circle range;
    range.center.x = unit->position.x;
    range.center.y = unit->position.y;
    range.radius = unit->sight;
    range.radiusSquared = static_cast<unsigned int>(range.radius) * static_cast<unsigned int>(range.radius);
    VisitCircleObjects(world, range, search.masks.spatialMask, [&search](CVXMapObj* candidate)
    {
        return !search.masks.MatchesPlayerMask(candidate) ||
               search.VisitCandidate(static_cast<CVXScriptObj*>(candidate));
    });
    unsigned short handle = 0xffff;
    if (search.selectedTarget)
    {
        if (search.selectedTarget->AsUnit())
        {
            CVXUnit* trainingUnit = search.selectedTarget->AsUnit();
            trainingUnit->AdjustDanger(1);
        }
        handle = search.selectedTarget->Handle;
    }
    ScriptObjectReference reference;
    stack.Push(*reference.Initialize(handle, 0));
    return 0;
}

int Script_TrainAttack(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    stack.Pop<unsigned int>();
    ScriptStack resultSlot = stack;
    resultSlot.Push(0u);
    ScriptStack targetSlot = stack;
    stack.Pop<ScriptObjectReference>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (IsUnplaced(unit->position))
    {
        stack.Push(false);
        return 0;
    }
    CVXUnit* target = targetSlot.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'TrainAttack' called for an uninitialized or invalid object.");
        stack = suspendedStack;
        stack.Push(false);
        return 0;
    }
    if (!target)
    {
        ReportScriptError("Parameter #\"Target\" in function 'TrainAttack' is uninitialized or invalid object.");
        stack = suspendedStack;
        stack.Push(false);
        return 0;
    }
    if (unit->health <= 1)
    {
        stack.Push(false);
        return 0;
    }
    unit->SetAction(kAttackAction);
    return 3;
}

int Script_Unit_StartTraining(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::StartTraining' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->dwFlags |= kTrainingFlag;
    if (unit->spatialCell)
        unit->spatialCell->objectFlags |= kTrainingFlag;
    return 0;
}

int Script_Unit_StopTraining(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::StopTraining' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->dwFlags &= ~kTrainingFlag;
    if (unit->spatialCell)
        RecalculateSpatialCellFlags(unit->spatialCell);
    return 0;
}

int Script_Unit_IsTraining(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (unit)
        stack.Push((unit->dwFlags & kTrainingFlag) != 0);
    else
        ReportScriptError("The function 'Unit::StopTraining' called for an uninitialized or invalid object.");
    return 0;
}

int Script_YieldIfUnplacedOtherwiseResetAction(ScriptStack& stack)
{
    return ResetUnitAction(stack, kFirstResetAction);
}

int Script_ResetActionUnlessUnplaced(ScriptStack& stack)
{
    return ResetUnitAction(stack, kSecondResetAction);
}

int Script_Unit_Goto(ScriptStack& stack)
{
    return RunUnitGoto(stack, false, "The function 'Unit::Goto' called for an uninitialized or invalid object.");
}

int Script_Unit_GotoEnter(ScriptStack& stack)
{
    return RunUnitGoto(stack, true, "The function 'Unit::GotoEnter' called for an uninitialized or invalid object.");
}

int UpdateScriptUnitMovementToObject(
    CVXUnit* unit, CVXMapObj* target, int minimumDelay, int nearRange, int farRange,
    int useAction, int timeout, int* active, int forceUpdate, ScriptStack output, ScriptStack& outputEnd, unsigned char* cleanupRecord)
{
    unsigned int animationTimes[5];
    animationTimes[4] = 0;
    bool exitedHolder = false;
    if (unit->holderId != kNoObjectHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder->GetShip())
        {
            *g_scriptYieldDelay = kShipExitPollDelay;
            return 1;
        }
        if (!target)
        {
            if (forceUpdate)
            {
                *active = 0;
                *g_scriptYieldDelay = minimumDelay;
                return 1;
            }
            unit->unitFlags &= ~kMovementWaitingFlag;
            return FinishObjectMovement(output, outputEnd, false);
        }
        int exitDelay = unit->ExitHolder(target->position.x, target->position.y);
        if (exitDelay)
        {
            *g_scriptYieldDelay = exitDelay;
            return 1;
        }
        exitedHolder = true;
    }
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        *g_scriptYieldDelay = kPositionPollDelay;
        return 1;
    }
    if (!forceUpdate && !exitedHolder && unit->path)
    {
        bool arrived = false;
        if (*active && static_cast<CVXPathRetry*>(unit->path)->HasReachedDestination())
        {
            arrived = true;
            unit->SetPath(nullptr);
        }
        unit->unitFlags &= ~kMovementWaitingFlag;
        return FinishObjectMovement(output, outputEnd, arrived);
    }
    CVXUnit* targetUnit = target && (target->dwFlags & kUnitObjectFlag)
        ? static_cast<CVXUnit*>(target) : nullptr;
    *active = 1;
    if (target == unit)
        return FinishObjectMovement(output, outputEnd, true);
    bool targetAllowed = target && (!targetUnit || (targetUnit->holderId == kNoObjectHandle &&
        (!(targetUnit->dwFlags & kTargetPlayerFilterFlag) ||
         (unit->player->visibilityMask & targetUnit->dwFlags & 0xffff))));
    if (targetAllowed)
    {
        bool retry = false;
        if (static_cast<unsigned int>(unit->lastWalkingTime) != kNoRetryTime)
        {
            unsigned int elapsed = unit->threadManager->currentTime - unit->lastWalkingTime;
            unsigned int bucket = (elapsed & ~(kRetryBucketDuration - 1)) <
                kMaximumRetryBucket * kRetryBucketDuration
                ? elapsed / kRetryBucketDuration : kMaximumRetryBucket;
            retry = g_game->randomGenerators[0].NextInt(0, bucket * 2) != 0;
        }
        if (!unit->path)
            unit->SetPath(new CVXPathRetry(unit));
        CVXPathRetry* path = static_cast<CVXPathRetry*>(unit->path);
        int pathUpdated;
        if (targetUnit)
        {
            pathUpdated = path->UpdatePathToObject(retry, targetUnit, nearRange, farRange, nullptr, 1);
        }
        else
        {
            int combinedStepLength = unit->definition->stepLength + target->definition->stepLength;
            pathUpdated = path->UpdatePathToPoint(retry, target->position.x, target->position.y,
                nearRange + combinedStepLength, farRange + combinedStepLength, nullptr, 1);
        }
        if (pathUpdated)
        {
            unit->lastWalkingTime = kNoRetryTime;
        }
        else
        {
            if (path->HasReachedDestination())
            {
                unit->lastWalkingTime = kNoRetryTime;
                unit->GetAnimationTimes(animationTimes);
                if (animationTimes[0] != kNoRetryTime)
                {
                    unsigned int now = unit->threadManager->currentTime;
                    if (animationTimes[3] > now)
                    {
                        *g_scriptYieldDelay = animationTimes[3] - now;
                        return 1;
                    }
                }
                unit->SetPath(nullptr);
                return FinishObjectMovement(output, outputEnd, true);
            }
            if (static_cast<unsigned int>(unit->lastWalkingTime) == kNoRetryTime)
                unit->lastWalkingTime = unit->threadManager->currentTime;
            if (timeout >= 0)
            {
                unsigned int elapsed = static_cast<unsigned int>(unit->lastWalkingTime) == kNoRetryTime
                    ? 0 : unit->threadManager->currentTime - unit->lastWalkingTime;
                if (elapsed >= static_cast<unsigned int>(timeout))
                    return kMovementTimedOut;
            }
            *active = 0;
        }
    }
    else
    {
        *active = 0;
    }
    int delay = 0;
    if (*active)
    {
        unit->action = kWalkingAction;
        if (unit->IsAnimationFinished())
            unit->ScheduleAnimationThread(1);
    }
    else if (useAction && unit->GetDefinitionData()->animations[kApproachAnimation])
    {
        unit->action = kIdleAction;
        Point32 facing = target ? target->position : g_invalidPosition;
        unit->StartAnimation(kApproachAnimation, g_invalidPosition, facing, 0, 0);
        delay = unit->GetDefinitionData()->animations[kApproachAnimation]->totalDuration;
    }
    else if (unit->IsAnimationFinished() && unit->GetAnimationState())
    {
        unit->action = kIdleAction;
        unit->SetAnimationState(0, 1);
    }
    *g_scriptYieldDelay = stl::max(delay, minimumDelay);
    unit->unitFlags |= kMovementWaitingFlag;
    return 1;
}

int Script_Unit_GotoAttack(ScriptStack& stack)
{
    unsigned char* cleanupRecord = g_scriptVM->lastCleanupRecord;
    ScriptStack arguments = stack;
    int forceUpdate = arguments.Pop<signed char>();
    int* active = arguments.PopStorage<int>();
    int timeout = arguments.Pop<int>();
    int useAction = arguments.Pop<signed char>();
    int minimumDelay = arguments.Pop<int>();
    CVXMapObj* target = arguments.PopObject<CVXMapObj>();
    CVXUnit* unit = arguments.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GotoAttack' called for an uninitialized or invalid object.");
        stack = arguments;
        stack.Push<unsigned char>(0);
        return 0;
    }
    unsigned short targetHandle = target ? target->Handle : kNoObjectHandle;
    if (unit->foeHandle != targetHandle)
    {
        unit->foeHandle = targetHandle;
        unit->attacks = 0;
    }
    return UpdateScriptUnitMovementToObject(unit, target, minimumDelay, unit->range, unit->minrange,
        useAction, timeout, active, forceUpdate, arguments, stack, cleanupRecord);
}

int Script_Unit_GotoObj(ScriptStack& stack)
{
    unsigned char* cleanupRecord = g_scriptVM->lastCleanupRecord;
    ScriptStack arguments = stack;
    int forceUpdate = arguments.Pop<signed char>();
    int* active = arguments.PopStorage<int>();
    int timeout = arguments.Pop<int>();
    int useAction = arguments.Pop<signed char>();
    int minimumDelay = arguments.Pop<int>();
    int nearRange = arguments.Pop<int>();
    CVXMapObj* target = arguments.PopObject<CVXMapObj>();
    CVXUnit* unit = arguments.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GotoObj' called for an uninitialized or invalid object.");
        stack = arguments;
        stack.Push<unsigned char>(0);
        return 0;
    }
    ClearAttackTargetByPointer(unit);
    return UpdateScriptUnitMovementToObject(unit, target, minimumDelay, nearRange, 0,
        useAction, timeout, active, forceUpdate, arguments, stack, cleanupRecord);
}

int Script_Unit_Stop(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool requestStop = arguments.Pop<unsigned char>() != 0;
    unsigned int delay = arguments.Pop<unsigned int>();
    CVXUnit* unit = arguments.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::Stop' called for an uninitialized or invalid object.");
        stack = arguments;
        stack.Push<unsigned char>(0);
        return 0;
    }
    if (requestStop)
    {
        ClearAttackTargetByPointer(unit);
        if (unit->path && unit->holderId == kNoObjectHandle &&
            (unit->position.x != g_invalidPosition.x || unit->position.y != g_invalidPosition.y))
        {
            unit->path->Cancel();
            unit->action = kWalkingAction;
            if (unit->IsAnimationFinished())
                unit->ScheduleAnimationThread(1);
            *g_scriptYieldDelay = delay;
            unit->unitFlags |= kMovementWaitingFlag;
            return 1;
        }
        unit->SetPath(nullptr);
        if (unit->IsAnimationFinished())
        {
            unit->action = kIdleAction;
            if (unit->carryAnimation == 0 && unit->GetAnimationState())
                unit->SetAnimationState(0, 0);
        }
        stack = arguments;
        stack.Push<unsigned char>(1);
        return 0;
    }
    bool stopped = true;
    if (unit->path)
    {
        Point32 nextPosition;
        unsigned int nextDuration;
        if (unit->path->GetNextStep(&nextPosition, &nextDuration))
            stopped = false;
    }
    if (stopped)
        unit->SetPath(nullptr);
    unit->unitFlags &= ~kMovementWaitingFlag;
    stack = arguments;
    stack.Push<unsigned char>(stopped);
    return 0;
}

int Script_Unit_HasPath(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    bool hasPath = false;
    if (!unit)
        ReportScriptError("The function 'Unit::HasPath' called for an uninitialized or invalid object.");
    else if (unit->holderId == kNoObjectHandle)
        hasPath = (unit->dwFlags & kHeroObject) ? static_cast<CVXHero*>(unit)->HasPath() != 0 : unit->path != nullptr;
    stack.Push(hasPath);
    return 0;
}

int Script_Unit_TimeWithoutWalking(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    unsigned int elapsed = 0;
    if (!unit)
        ReportScriptError("The function 'Unit::TimeWithoutWalking' called for an uninitialized or invalid object.");
    else if (unit->lastWalkingTime != 0xffffffffu)
        elapsed = unit->threadManager->currentTime - unit->lastWalkingTime;
    stack.Push(elapsed);
    return 0;
}

int Script_Unit_dest(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::dest' called for an uninitialized or invalid object.");
        stack.Push(-1);
        stack.Push(-1);
        return 0;
    }
    Point32 position;
    Point32* destination = unit->path ? unit->path->GetPosition(&position) : unit->GetTargetPosition(&position);
    stack.Push(static_cast<int>(static_cast<short>(destination->x)));
    stack.Push(static_cast<int>(static_cast<short>(destination->y)));
    return 0;
}

int Script_Unit_InHolder(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
        ReportScriptError("The function 'Unit::InHolder' called for an uninitialized or invalid object.");
    stack.Push(unit && unit->holderId != kNoObjectHandle);
    return 0;
}

int Script_Unit_GetHolderSett(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    unsigned short settlementHandle = kNoObjectHandle;
    if (!unit)
        ReportScriptError("The function 'Unit::GetHolderSett' called for an uninitialized or invalid object.");
    else
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder && ResolveHandle(holder->settlementId))
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
            settlementHandle = settlement->Handle;
        }
    }
    stack.PushHandle(settlementHandle);
    return 0;
}

int Script_Unit_InShip(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
    stack.Push(holder && holder->GetShip() != nullptr);
    return 0;
}

int Script_Unit_GetShip(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
    CVXShip* ship = holder ? holder->GetShip() : nullptr;
    stack.PushHandle(ship ? ship->Handle : InvalidObjectHandle);
    return 0;
}

int Script_Unit_ExitHolder(ScriptStack& stack)
{
    Point32 destination = stack.Pop<Point32>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (unit && unit->holderId != InvalidObjectHandle)
    {
        unit->ExitHolder(destination.x, destination.y);
    }
    return 0;
}

int Script_Unit_EnterHolder(ScriptStack& stack)
{
    CVXScriptObj* destination = stack.PopObject<CVXScriptObj>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!destination || !unit || unit->holderId != InvalidObjectHandle)
    {
        return 0;
    }

    CVXHolder* holder = nullptr;
    if (destination->dwFlags & BuildingObjectFlag)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(destination);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (!settlement)
        {
            return 0;
        }
        holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    }
    else
    {
        holder = static_cast<CVXHolder*>(destination->ResolveContainingObject());
        if (!holder && (destination->dwFlags & UnitObjectFlag))
        {
            holder = static_cast<CVXHolder*>(ResolveHandle(static_cast<CVXUnit*>(destination)->holderId));
        }
    }

    if (holder)
    {
        unit->EnterHolder(static_cast<unsigned short>(holder->Handle), 1);
    }
    return 0;
}

int Script_Unit_InRange(ScriptStack& stack)
{
    CVXMapObj* target = stack.PopObject<CVXMapObj>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    bool inRange = false;
    if (!unit)
    {
        ReportScriptError("The function 'Unit::InRange' called for an uninitialized or invalid object.");
    }
    else if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Unit::InRange' is uninitialized or invalid object.");
    }
    else if (unit->holderId == InvalidObjectHandle)
    {
        inRange = unit->IsInAttackRange(target);
    }
    stack.Push(inRange);
    return 0;
}

int Script_Unit_hero(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (unit)
    {
        stack.PushHandle(unit->attachedHeroId);
    }
    else
    {
        ReportScriptError("The function 'Unit::hero' called for an uninitialized or invalid object.");
        stack.PushNullObject();
    }
    return 0;
}

int Script_Unit_AttachTo(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    bool attached = false;
    if (!unit)
    {
        ReportScriptError("The function 'Unit::AttachTo' called for an uninitialized or invalid object.");
    }
    else if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::AttachTo' called for a dead object");
    }
    else if (!hero)
    {
        ReportScriptError("Parameter #1 in function 'Unit::AttachTo' is uninitialized or invalid object.");
    }
    else if (hero->IsDead())
    {
        ReportScriptError("Parameter #1 refers to dead object in function \"Unit::AttachTo\"");
    }
    else
    {
        attached = unit->AttachHero(hero) != 0;
    }
    stack.Push(attached);
    return 0;
}

int Script_Unit_DetachFrom(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::DetachFrom' called for an uninitialized or invalid object.");
        return 0;
    }
    if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::DetachFrom' called for a dead object");
        return 0;
    }
    if (!hero)
    {
        ReportScriptError("Parameter #1 in function 'Unit::DetachFrom' is uninitialized or invalid object.");
        return 0;
    }
    if (hero->IsDead())
    {
        ReportScriptError("Parameter #1 refers to dead object in function \"Unit::DetachFrom\"");
        return 0;
    }
    if (static_cast<unsigned short>(hero->Handle) != unit->attachedHeroId)
    {
        ReportScriptError("Unit::DetachFrom: Trying to detach unit from wrong hero!");
        return 0;
    }
    unit->DetachHero();
    return 0;
}

int Script_Unit_BestTargetInSquadSight(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXMapObj* target = nullptr;
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetBestTargetInSquadSight' called for an uninitialized or invalid object.");
    }
    else if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::GetBestTargetInSquadSight' called for a dead object");
    }
    else
    {
        target = FindBestTargetInSquadSight(unit, stl::string(kEmptyTextLiteral));
    }
    stack.PushHandle(target ? target->Handle : InvalidObjectHandle);
    return 0;
}

int Script_Unit_BestTargetInSquadSight_2(ScriptStack& stack)
{
    ScriptString* preference = stack.PopString();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXMapObj* target = nullptr;
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetBestTargetInSquadSight' called for an uninitialized or invalid object.");
    }
    else if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::GetBestTargetInSquadSight' called for a dead object");
    }
    else
    {
        target = FindBestTargetInSquadSight(unit, stl::string(preference->text));
    }
    stack.PushHandle(target ? target->Handle : InvalidObjectHandle);
    ReleaseScriptString(preference);
    return 0;
}

int Script_Unit_SelectBestTargetInCircle(ScriptStack& stack, int x, int y, int radius, int filterByLimits)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::BestTargetForPos' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }
    if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::BestTargetForPos' called for a dead object");
        stack.PushNullObject();
        return 0;
    }
    if (x == -1)
    {
        x = unit->position.x;
        y = unit->position.y;
    }
    if (radius <= 0 || unit->GetSelectionClass()->IsDerivedFromName("Ranged"))
        radius = unit->sight;
    if (unit->holderId != kNoObjectHandle)
    {
        stack.PushNullObject();
        return 0;
    }
    BestTargetSearchContext search(unit, filterByLimits, stl::string(""));
    World* world = g_world;
    Circle circle;
    circle.center.x = x;
    circle.center.y = y;
    circle.radius = radius;
    circle.radiusSquared = static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius);
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    unsigned int mask = search.queryMasks.spatialMask;
    int left = bounds.left / kSpatialCellSize;
    int right = bounds.right / kSpatialCellSize;
    unsigned int bottom = bounds.bottom / kSpatialCellSize;
    bool stopped = false;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= bottom && !stopped; ++row)
    {
        Rect32 cellBounds(left * kSpatialCellSize, row * kSpatialCellSize,
            (left + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowSize + column];
            if (cell.objectFlags & mask)
            {
                int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == kCircleOverlaps || relation == kCircleContains)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (relation == kCircleOverlaps && circle.ClassifyPoint(&candidate->position) != kCircleContains)
                            continue;
                        if ((candidate->dwFlags & mask) && search.queryMasks.MatchesPlayerMask(candidate) &&
                            !search.ConsiderTarget(candidate))
                        {
                            stopped = true;
                            break;
                        }
                    }
                }
            }
            if (stopped)
                break;
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
    if (!search.bestTarget)
    {
        ScriptObjectReference reference;
        reference.Initialize(kNoObjectHandle, 0);
        stack.Push(reference);
        return 0;
    }
    if (search.hasUnitTarget)
    {
        CVXUnit* target = (search.bestTarget->dwFlags & kUnitObjectFlag)
            ? static_cast<CVXUnit*>(search.bestTarget) : nullptr;
        unsigned int elapsed = target->threadManager->currentTime - target->targetSelectionPenaltyUpdateTime;
        if (elapsed > kTargetPenaltyInterval)
        {
            int remaining = static_cast<unsigned int>(target->targetSelectionPenalty) -
                elapsed / kTargetPenaltyInterval;
            target->targetSelectionPenalty = remaining < 0 ? 0 : remaining;
            target->targetSelectionPenaltyUpdateTime += elapsed;
        }
        int penalty = static_cast<unsigned int>(target->targetSelectionPenalty) + 1;
        target->targetSelectionPenalty = stl::max(0, stl::min(penalty, kMaximumTargetPenalty));
    }
    stack.PushHandle(search.bestTarget->Handle);
    return 0;
}

int Script_Unit_BestTargetForPos(ScriptStack& stack)
{
    return Script_Unit_SelectBestTargetInCircle(stack, kTargetCoordinateFromStack, kTargetCoordinateFromStack, 0, 1);
}

int Script_Unit_BestTargetInRange(ScriptStack& stack)
{
    int radius = stack.Pop<int>();
    Point32 center = stack.Pop<Point32>();
    return Script_Unit_SelectBestTargetInCircle(stack, center.x, center.y, radius, 0);
}

int Script_Unit_IsEnemyInSquadSight(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    const char* error = nullptr;
    if (!unit)
        error = "The function 'Unit::IsEnemyInSquadSight' called for an uninitialized object";
    else if (unit->IsDead())
        error = "The function 'Unit::IsEnemyInSquadSight' called for a dead object";
    if (error)
    {
        ReportScriptError(error);
        stack.PushNullObject();
        return 0;
    }
    ArmySquad* squad = GetUnitSquad(unit);
    stack.Push<bool>(squad && squad->enemies.objectIds.size() != 0);
    return 0;
}

int Script_Unit_EnemiesInSight(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (IsNullOrDead(unit) || unit->holderId != kNoObjectHandle)
    {
        stack.Push<bool>(false);
        return 0;
    }

    EnemySightSearchContext query;
    query.masks.Initialize(unit->player->playerIndex, unit->player->enemyMask);
    query.source = unit;
    query.foundEnemy = false;

    Circle sight;
    sight.center.x = unit->position.x;
    sight.center.y = unit->position.y;
    sight.radius = unit->sight;
    sight.radiusSquared = static_cast<unsigned int>(sight.radius) * static_cast<unsigned int>(sight.radius);
    World* world = g_world;
    Rect32 bounds;
    sight.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    unsigned int mask = query.masks.spatialMask;
    int firstX = bounds.left / kSpatialCellSize;
    unsigned int firstY = bounds.top / kSpatialCellSize;
    int lastX = bounds.right / kSpatialCellSize;
    unsigned int lastY = bounds.bottom / kSpatialCellSize;

    for (unsigned int y = firstY; y <= lastY; ++y)
    {
        Rect32 tile(firstX * kSpatialCellSize, y * kSpatialCellSize,
                    (firstX + 1) * kSpatialCellSize, (y + 1) * kSpatialCellSize);
        for (int x = firstX; x <= lastX; ++x)
        {
            SpatialObjectCell& cell = world->cells[y * kSpatialRowLength + x];
            if (cell.objectFlags & mask)
            {
                int relation = sight.ClassifyRectangle(&tile);
                if (relation == kCircleBoundaryIntersection || relation == kInsideCircle)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (relation == kCircleBoundaryIntersection &&
                            sight.ClassifyPoint(&candidate->position) != kInsideCircle)
                            continue;
                        if ((candidate->dwFlags & mask) && query.masks.MatchesPlayerMask(candidate) &&
                            !query.Visit(candidate))
                        {
                            stack.Push<bool>(query.foundEnemy);
                            return 0;
                        }
                    }
                }
            }
            tile.Offset(kSpatialCellSize, 0);
        }
    }
    stack.Push<bool>(query.foundEnemy);
    return 0;
}

int Script_Unit_experience(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::experience' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
    }
    else if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::experience' called for a dead object");
        stack.Push<int>(0);
    }
    else
    {
        stack.Push<int>(unit->experience);
    }
    return 0;
}

int Script_Unit_SetExperience(ScriptStack& stack)
{
    int experience = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetExperience' called for an uninitialized or invalid object.");
        return 0;
    }
    if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::SetExperience' called for a dead object");
        return 0;
    }
    unit->AddExperience(experience, 1);
    return 0;
}

int Script_Unit_SetLevel(ScriptStack& stack)
{
    int requestedLevel = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetLevel' called for an uninitialized or invalid object.");
        return 0;
    }
    if (unit->IsDead())
    {
        ReportScriptError("The function 'Unit::SetLevel' called for a dead object");
        return 0;
    }
    requestedLevel = stl::max(1, stl::min(requestedLevel, kMaximumUnitLevel));
    if (requestedLevel != GetInherentUnitLevel(unit->experience))
        unit->AddExperience(g_experienceThresholds[requestedLevel - 1], 1);
    return 0;
}

int Script_Unit_level(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::level' called for an uninitialized or invalid object.");
        stack.Push<int>(1);
        return 0;
    }
    stack.Push<unsigned int>(unit->GetLevel());
    return 0;
}

int Script_Unit_inherentlevel(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::inhlevel' called for an uninitialized or invalid object.");
        stack.Push<int>(1);
        return 0;
    }
    stack.Push<int>(GetInherentUnitLevel(unit->experience));
    return 0;
}

int Script_Unit_FormAcceptMove(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<bool>();
    CVXUnit* unit = arguments.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::FormAcceptMove' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!unit->formation || !unit->formation->pathResetOption || unit->attachedHeroId == kNoObjectHandle)
        return 2;

    if (unit->holderId != kNoObjectHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder->GetShip())
        {
            *g_scriptYieldDelay = kShipExitRetryDelay;
            return 1;
        }
        int delay = unit->ExitHolder(unit->formation->exitPosition.x, unit->formation->exitPosition.y);
        if (delay)
        {
            *g_scriptYieldDelay = delay;
            return 1;
        }
    }
    if (unit->foeHandle != kNoObjectHandle)
    {
        unit->foeHandle = kNoObjectHandle;
        unit->attacks = 0;
    }
    if (!unit->path)
        unit->SetPath(new CVXPathRetry(unit));
    static_cast<CVXPathRetry*>(unit->path)->ResetPath(unit->formation->pathResetOption);
    unit->action = kMovementAction;
    if (unit->IsAnimationFinished())
        unit->ScheduleAnimationThread(1);
    stack = arguments;
    return 0;
}

int Script_ForceAnimationWaitWithPathCleanup(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool enabled = arguments.Pop<bool>();
    int delay = arguments.Pop<int>();
    CVXUnit* unit = arguments.PopObject<CVXUnit>();
    if (enabled)
    {
        if (unit->foeHandle != kNoObjectHandle)
        {
            unit->foeHandle = kNoObjectHandle;
            unit->attacks = 0;
        }
        unit->action = kMovementAction;
        if (unit->IsAnimationFinished())
            unit->ScheduleAnimationThread(1);
        unit->unitFlags |= kAnimationWaitFlag;
        *g_scriptYieldDelay = delay;
        return 1;
    }
    if (unit->path && static_cast<CVXPathRetry*>(unit->path)->HasReachedDestination())
        unit->SetPath(nullptr);
    unit->unitFlags &= ~kAnimationWaitFlag;
    stack = arguments;
    return 0;
}

int Script_Unit_PathTo(ScriptStack& stack)
{
    stack.Pop<int>();
    int radius = stack.Pop<int>();
    Point32 target = stack.Pop<Point32>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::PathTo' called for an uninitialized or invalid object.");
        stack.Push<int>(-1);
        return 0;
    }
    if (ResolveHandle(unit->holderId))
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder->GetShip())
        {
            ReportScriptError("The functin 'Unit::PathTo' called for an unit that is on a ship");
            stack.Push<int>(kPathUnavailableOnShip);
            return 0;
        }
    }
    CVXSPath query;
    query.stepsize = 10;
    g_pathDestinationCandidates.ResetAroundPoint(target.x, target.y, radius, nullptr);
    AddPathDestinationCircle(&g_pathDestinationCandidates, target.x, target.y, radius);
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
        Point32 approachPoint;
        building->GetApproachPoint(&approachPoint, unit->definition->usesWaterApproach, target.x, target.y);
    }
    int stepLength = unit->definition->stepLength;
    bool found = g_referencePathfinder->FindPath(unit->position.x, unit->position.y,
                                               stepLength, stepLength, nullptr, &query) != 0;
    stack.Push<int>(found ? query.pathleft >> 16 : -1);
    return 0;
}

int Script_Unit_PathTo_2(ScriptStack& stack)
{
    stack.Pop<int>();
    int distance = stack.Pop<int>();
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::PathTo' called for an uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Unit::PathTo' is uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    if (ResolveHandle(unit->holderId))
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder->GetShip())
        {
            ReportScriptError("The functin 'Unit::PathTo' called for an unit that is on a ship");
            stack.Push(kShipPathCost);
            return 0;
        }
    }

    CVXSPath query;
    query.stepsize = 10;
    Point32 destination;
    target->GetTargetPosition(&destination);
    distance += target->definition->stepLength + unit->definition->stepLength;
    g_pathDestinationCandidates.ResetAroundPoint(destination.x, destination.y, distance, nullptr);
    AddPathDestinationCircle(&g_pathDestinationCandidates, destination.x, destination.y, distance);
    Point32 start = unit->position;
    if (start.x == g_invalidPosition.x && start.y == g_invalidPosition.y)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
        Point32 approach;
        start = *building->GetApproachPoint(&approach, unit->definition->usesWaterApproach,
                                            destination.x, destination.y);
    }
    int radius = unit->definition->stepLength;
    unsigned int success = g_referencePathfinder->FindPath(start.x, start.y, radius, radius, nullptr, &query);
    stack.Push(success ? query.pathleft >> 16 : -1);
    return 0;
}

int Script_Unit_GetParty(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetParty' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push((unit->dwFlags & kPartyFlag) != 0);
    return 0;
}

int Script_Unit_SetParty(ScriptStack& stack)
{
    bool enabled = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetParty' called for an uninitialized or invalid object.");
        return 0;
    }
    if (enabled)
        g_game->AddPartyUnit(unit);
    else
        g_game->RemovePartyUnit(unit);
    return 0;
}

int Script_Unit_GetSacrifice(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    unsigned short sacrifice;
    if (unit)
    {
        unsigned short handle;
        sacrifice = *unit->GetSacrificeHandle(&handle);
    }
    else
    {
        ReportScriptError("The function 'Unit::GetSacrifice' called for an uninitialized or invalid object.");
        sacrifice = 0xffff;
    }
    stack.PushHandle(sacrifice);
    return 0;
}

int Script_Unit__OnImpassable(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::OnImpassable' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push(IsImpassable(*g_world, unit->position));
    return 0;
}

int Script_max_train_1_level(ScriptStack& stack)
{
    stack.Push(g_maxTrain1Level);
    return 0;
}

int Script_Unit_SetSpeedFactor(ScriptStack& stack)
{
    int speedFactor = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetSpeedFactor' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->speedFactor = speedFactor;
    return 0;
}

int Script_Unit_SetUser(ScriptStack& stack)
{
    int user = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetUser' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->user = user;
    return 0;
}

int Script_Unit_SetFood(ScriptStack& stack)
{
    int food = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetFood' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->food = food;
    if (food < 1)
    {
        unit->dwFlags &= ~kFoodAvailableFlag;
        if (unit->spatialCell)
            RecalculateSpatialCellFlags(unit->spatialCell);
    }
    else
    {
        unit->dwFlags |= kFoodAvailableFlag;
        if (unit->spatialCell)
            unit->spatialCell->objectFlags |= kFoodAvailableFlag;
    }
    return 0;
}

int Script_Unit_HasFreedom(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::HasFreedom' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push((unit->unitFlags & kFreedomFlag) != 0);
    return 0;
}

int Script_Unit_SetFreedom(ScriptStack& stack)
{
    bool freedom = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetFreedom' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->unitFlags &= ~kFreedomFlag;
    if (freedom)
        unit->unitFlags |= kFreedomFlag;
    return 0;
}

int Script_Unit_GetFlags(ScriptStack& stack)
{
    unsigned int mask = stack.Pop<unsigned int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetFlags' called for an uninitialized or invalid object.");
        return 0;
    }
    stack.Push((unit->unitFlags & mask) != 0);
    return 0;
}

int Script_Unit_GetUnexploredPoint(ScriptStack& stack)
{
    int range = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetUnexploredPoint' called for an uninitialized or invalid object.");
        stack.Push(Point32{-1, -1});
        return 0;
    }
    if (range < unit->sight || range > kUnspecifiedExplorationRange)
        range = stl::min(stl::max(unit->sight * 4, kMinimumExplorationRange), kMaximumExplorationRange);
    else if (range >= kMaximumExplorationRange)
        range = kMaximumExplorationRange;

    unsigned int explorationId = unit->player->playerIndex;
    int halfRange = range / 2;
    Point32 candidates[kExplorationSampleCount];
    int count = 0;
    World* world = g_world;
    for (int dx = -halfRange; dx < halfRange && count < kExplorationSampleCount; dx += kExplorationSampleSpacing)
    {
        for (int dy = -halfRange; dy < halfRange && count < kExplorationSampleCount; dy += kExplorationSampleSpacing)
        {
            Point32 point{unit->position.x + dx, unit->position.y + dy};
            if (point.x < world->bounds.left)
                point.x = world->bounds.left;
            if (point.x > world->bounds.right)
                point.x = world->bounds.right;
            if (point.y < world->bounds.top)
                point.y = world->bounds.top;
            if (point.y > world->bounds.bottom)
                point.y = world->bounds.bottom;
            bool explored = world->explorationMap->IsPointExplored(&point, explorationId);
            world = g_world;
            if (explored || IsImpassable(*world, point))
                continue;
            bool water = IsWater(*world->terrainView, point);
            if (unit->definition->usesWaterApproach ? water : !water)
                candidates[count++] = point;
        }
    }
    Point32 destination{-1, -1};
    if (count)
        destination = candidates[g_game->randomGenerators[0].NextInt(0, count - 1)];
    stack.Push(destination);
    return 0;
}

int Script_Unit_feeds(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::feeds' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push((unit->unitFlags & kFeedsFlag) != 0);
    return 0;
}

int Script_Unit_SetFeeding(ScriptStack& stack)
{
    bool feeding = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetFeeding' called for an uninitialized or invalid object.");
        return 0;
    }
    SetUnitScriptFlag(unit, FeedingEnabled, feeding);
    return 0;
}

int Script_Unit_TimeWithoutAttack(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::TimeWOAttack' called for an uninitialized or invalid object.");
        return 0;
    }
    stack.Push<unsigned int>(g_game->commandTime - unit->lastAttackTime);
    return 0;
}

int Script_Unit_SetLastAttackTime(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::setLastAttackTime' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->lastAttackTime = g_game->commandTime;
    return 0;
}

int Script_Unit_PathLeft(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::PathLeft' called for an uninitialized or invalid object.");
        return 0;
    }
    stack.Push<int>(unit->path ? unit->path->GetRemainingLength() : NoPathRemainingLength);
    return 0;
}

int Script_Unit_GetShipToBoard(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    stack.PushHandle(unit->shiptoboard);
    return 0;
}

int Script_Unit_SameHolderAs(ScriptStack& stack)
{
    CVXUnit* firstUnit = stack.PopObject<CVXUnit>();
    CVXUnit* secondUnit = stack.PopObject<CVXUnit>();
    stack.Push<bool>(firstUnit->holderId == secondUnit->holderId);
    return 0;
}

int Script_SetExperienceModifier(ScriptStack& stack)
{
    int modifier = stack.Pop<int>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    if (playerIndex < PlayerCount)
    {
        PlayerState* player = &g_game->players[playerIndex];
        if (player)
            player->experienceModifier = modifier;
    }
    return 0;
}

int Script_GetExperienceModifier(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    int modifier = 0;
    if (playerIndex < PlayerCount)
    {
        PlayerState* player = &g_game->players[playerIndex];
        if (player)
            modifier = player->experienceModifier;
    }
    stack.Push<int>(modifier);
    return 0;
}

int Script_Unit_SetCommanded(ScriptStack& stack)
{
    bool commanded = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetCommanded' called for an uninitialized or invalid object.");
        return 0;
    }
    SetUnitScriptFlag(unit, Commanded, commanded);
    return 0;
}

int Script_Unit_GetCommanded(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetCommanded' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>((unit->unitFlags & Commanded) != 0);
    return 0;
}

int Script_Unit_SetEntering(ScriptStack& stack)
{
    bool entering = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetEntering' called for an uninitialized or invalid object.");
        return 0;
    }
    SetUnitScriptFlag(unit, Entering, entering);
    return 0;
}

int Script_Unit_GetEntering(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetEntering' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>((unit->unitFlags & Entering) != 0);
    return 0;
}

int Script_Unit_SetWalkAnim(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (unit)
    {
        unit->carryAnimation = 0;
        return 0;
    }
    ReportScriptError("The function 'Unit::SetWalkAnim' called for an uninitialized or invalid object.");
    stack.Push<unsigned char>(0);
    return 0;
}

int Script_Unit_SetWalkAnim_2(ScriptStack& stack)
{
    const unsigned int animation = stack.Pop<unsigned int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetWalkAnim' called for an uninitialized or invalid object.");
        stack.Push<unsigned char>(0);
        return 0;
    }
    unit->carryAnimation = static_cast<unsigned short>(animation - 1);
    return 0;
}

int Script_Unit_SetCarryWaterAnim(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetCarryWaterAnim' called for an uninitialized or invalid object.");
        stack.Push<unsigned char>(0);
        return 0;
    }
    if (IsWaterVillager(unit->definition->className.c_str()))
    {
        unit->carryAnimation = kCarryWaterAnimation;
    }
    return 0;
}

int Script_Unit_SetCarryGoodsAnim(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetCarryGoodsAnim' called for an uninitialized or invalid object.");
        stack.Push<unsigned char>(0);
        return 0;
    }

    const char* name = unit->definition->className.c_str();
    if (IsWaterVillager(name))
    {
        unit->carryAnimation = kWaterVillagerCarryGoodsAnimation;
    }
    else if (strcmp(name, g_goodsVillagerClassName) == 0 ||
             strcmp(name, g_resourceVillagerClassName) == 0)
    {
        unit->carryAnimation = kCarryGoodsAnimation;
    }
    return 0;
}

int Script_Unit_DoCarryNothing(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::DoCarryNothing' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(unit->carryAnimation == CarryNothing);
    return 0;
}

int Script_Unit_Disappear(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::Disappear' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    unit->action = 0;
    unit->SetPath(nullptr);
    if (unit->visibleObject)
    {
        static_cast<CVXVisibleEntity*>(unit->visibleObject)->InvalidateView();
    }
    unit->StopAnimation();
    unit->SetPosition(&g_invalidPosition, 1, 1);
    return 0;
}

int Script_Unit_IsRanged(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::IsRanged' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(reinterpret_cast<ScriptClassDefinition*>(unit->definition)->IsDerivedFromName("Ranged") != 0);
    return 0;
}

int Script_Unit_SetNoselectFlag(ScriptStack& stack)
{
    bool noSelection = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetNoselectFlag' called for an uninitialized or invalid object.");
        return 0;
    }

    if (noSelection && !(unit->unitFlags & NoSelection))
    {
        CVXUnit::UnregisterFromAI(unit);
    }
    unit->unitFlags &= ~NoSelection;
    if (noSelection)
    {
        unit->unitFlags |= NoSelection;
    }
    return 0;
}

int Script_Unit_SetMinimapFlag(ScriptStack& stack)
{
    bool enabled = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetMinimapFlag' called for an uninitialized or invalid object.");
        return 0;
    }

    unit->unitFlags &= ~ShowOnMinimap;
    if (enabled)
    {
        unit->unitFlags |= ShowOnMinimap;
    }
    return 0;
}

int Script_Unit_SetNoAIFlag(ScriptStack& stack)
{
    bool noAI = stack.Pop<unsigned char>() != 0;
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::SetNoAIFlag' called for an uninitialized or invalid object.");
        return 0;
    }

    unit->unitFlags &= ~NoAI;
    if (noAI)
    {
        unit->unitFlags |= NoAI;
    }
    return 0;
}

int Script_Unit_PathDestFound(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXPath* path = unit->path;
    if (path && path->IsDestinationFound())
    {
        Point32 position;
        stack.Push(*path->GetPosition(&position));
        return 0;
    }

    Point32 destination = {-1, -1};
    stack.Push(destination);
    return 0;
}

int Script_Unit_ForceIdle(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::ForceIdle' called for an uninitialized or invalid object.");
        return 0;
    }

    unit->forceIdleRequested = 1;
    return 0;
}

int Script_Unit_Talk(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::Talk' called for an uninitialized or invalid object.");
        return 0;
    }

    PlayUnitTalkSound(unit);
    return 0;
}

int Script_Unit_IsCursed(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::IsCursed' called for an uninitialized or invalid object.");
        return 0;
    }

    stack.Push<bool>((unit->unitFlags & Cursed) != 0);
    return 0;
}

int Script_Unit_GetBestCurseTarget(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::GetBestCurseTarget' called for an uninitialized or invalid object.");
        return 0;
    }

    CurseTargetSelection search;
    search.masks.Initialize(unit->player->playerIndex, unit->player->enemyMask);
    search.source = unit;
    search.bestTarget = nullptr;
    search.bestScore = 0;

    Point32 targetPosition;
    const Point32* position = unit->GetTargetPosition(&targetPosition);
    Circle circle;
    circle.center.x = position->x;
    circle.center.y = position->y;
    circle.radius = unit->sight;
    circle.radiusSquared = static_cast<int>(
        static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius));

    World* world = g_world;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    FindCurseTargetInCells(*world, circle, bounds, search);

    stack.PushHandle(search.bestTarget ? search.bestTarget->Handle : 0xffff);
    return 0;
}

int Script_Unit_speed(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'scUnitSpeed' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push<int>(unit->definition->movementSpeed);
    return 0;
}

int Script_Unit_speed_factor(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'scUnitSpeedFactor' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(unit->speedFactor);
    return 0;
}

int Script_Unit_user(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'scUnitUser' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(unit->user);
    return 0;
}

int Script_Unit_food(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'scUnitFood' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(unit->food);
    return 0;
}

int Script_Unit_maxfood(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'scUnitMaxFood' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(unit->definition->foodRequired);
    return 0;
}

int RegisterUnitScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_speed), 
        "Unit::speed", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_speed_factor), 
        "Unit::speed_factor", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_user), 
        "Unit::user", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_food), 
        "Unit::food", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_maxfood), 
        "Unit::maxfood", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_experience), 
        "Unit::experience", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_level), 
        "Unit::level", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_inherentlevel), 
        "Unit::inherentlevel", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetSpeedFactor), 
        "Unit::SetSpeedFactor", 
        ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetUser), 
        "Unit::SetUser", ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetFood), 
        "Unit::SetFood", ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_feeds), 
        "Unit::feeds", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetFeeding), "Unit::SetFeeding", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_Goto), "Unit::Goto", 
        UnitMovementLatentParameter, ScriptBoolean, 6, ScriptUnit, ScriptPosition, ScriptInteger, ScriptInteger, ScriptBoolean, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GotoEnter), "Unit::GotoEnter", 
        UnitMovementLatentParameter, ScriptBoolean, 6, ScriptUnit, ScriptPosition, ScriptInteger, ScriptInteger, ScriptBoolean, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GotoObj), "Unit::Goto", 
        UnitMovementLatentParameter, ScriptBoolean, 6, ScriptUnit, ScriptObject, ScriptInteger, ScriptInteger, ScriptBoolean, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GotoAttack), "Unit::GotoAttack", 
        UnitMovementLatentParameter, ScriptBoolean, 5, ScriptUnit, ScriptObject, ScriptInteger, ScriptBoolean, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_Stop), "Unit::Stop", 
        0, ScriptBoolean, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_HasPath), 
        "Unit::HasPath", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_dest), 
        "Unit::dest", ScriptPosition, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_TimeWithoutWalking), 
        "Unit::TimeWithoutWalking", 
        ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_InHolder), 
        "Unit::InHolder", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetHolderSett), 
        "Unit::GetHolderSett", ScriptSettlement, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_InShip), 
        "Unit::InShip", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetShip), 
        "Unit::GetShip", ScriptShip, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_ExitHolder), "Unit::ExitHolder", 
        ScriptVoid, 2, ScriptUnit, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_EnterHolder), "Unit::EnterHolder", 
        ScriptVoid, 2, ScriptUnit, ScriptObject);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_TrainAttack), "Unit::TrainAttack", 
        UnitMovementLatentParameter, ScriptBoolean, 2, ScriptUnit, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_BestTrainingTarget), 
        "Unit::BestTrainingTarget", 
        ScriptObject, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_StartTraining), 
        "Unit::StartTraining", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_StopTraining), 
        "Unit::StopTraining", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_IsTraining), 
        "Unit::IsTraining", ScriptBoolean, 1, ScriptUnit);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_Attack), "Unit::Attack", 
        UnitMovementLatentParameter, ScriptBoolean, 2, ScriptUnit, ScriptObject);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_AttackEveryone), 
        "Unit::AttackEveryone", 
        UnitMovementLatentParameter, ScriptBoolean, 2, ScriptUnit, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_TimeWithoutAttack), 
        "Unit::TimeWithoutAttack", 
        ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetLastAttackTime), 
        "Unit::SetLastAttackTime", 
        ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_BestTargetInSquadSight), 
        "Unit::BestTargetInSquadSight", 
        ScriptObject, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_BestTargetInSquadSight_2), 
        "Unit::BestTargetInSquadSight", 
        ScriptObject, 2, ScriptUnit, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_BestTargetForPos), 
        "Unit::BestTargetForPos", 
        ScriptObject, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_BestTargetInRange), 
        "Unit::BestTargetInRange", 
        ScriptObject, 3, ScriptUnit, ScriptPosition, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_IsEnemyInSquadSight), 
        "Unit::IsEnemyInSquadSight", 
        ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_EnemiesInSight), 
        "Unit::EnemiesInSight", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_InRange), 
        "Unit::InRange", ScriptBoolean, 2, ScriptUnit, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_hero), 
        "Unit::hero", ScriptHero, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_AttachTo), 
        "Unit::AttachTo", ScriptBoolean, 2, ScriptUnit, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_DetachFrom), 
        "Unit::DetachFrom", ScriptVoid, 2, ScriptUnit, ScriptHero);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_YieldIfUnplacedOtherwiseResetAction), 
        "Unit::Idle", 
        0, ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_ResetActionUnlessUnplaced), 
        "Unit::Taunt", 
        0, ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetExperience), "Unit::SetExperience", 
        ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetLevel), 
        "Unit::SetLevel", ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Unit_FormAcceptMove), 
        "Unit::FormAcceptMove", 
        0, ScriptVoid, 1, ScriptUnit);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_ForceAnimationWaitWithPathCleanup), 
        "Unit::FormKeepMoving", 
        0, ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_PathTo), "Unit::PathTo", 
        ScriptInteger, 4, ScriptUnit, ScriptPosition, ScriptInteger, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_PathTo_2), "Unit::PathTo", 
        ScriptInteger, 4, ScriptUnit, ScriptObject, ScriptInteger, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetParty), 
        "Unit::SetParty", ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetParty), 
        "Unit::GetParty", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetSacrifice), 
        "Unit::GetSacrifice", ScriptSacrifice, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit__OnImpassable), 
        "Unit::_OnImpassable", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_max_train_1_level), 
        "max_train_1_level", ScriptInteger, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetUnexploredPoint), 
        "Unit::GetUnexploredPoint", 
        ScriptPosition, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_HasFreedom), 
        "Unit::HasFreedom", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetFlags), "Unit::GetFlags", 
        ScriptBoolean, 2, ScriptUnit, ScriptInteger);
    registry->RegisterConstant("spec_defensive_stand", SpecDefensiveStand);
    registry->RegisterConstant("spec_rage", SpecRage);
    registry->RegisterConstant("spec_spread_damage", SpecSpreadDamage);
    registry->RegisterConstant("spec_combat_skill", SpecCombatSkill);
    registry->RegisterConstant("spec_full_armor", SpecFullArmor);
    registry->RegisterConstant("spec_death_blow", SpecDeathBlow);
    registry->RegisterConstant("spec_charge", SpecCharge);
    registry->RegisterConstant("spec_trample_damage", SpecTrampleDamage);
    registry->RegisterConstant("spec_spike_damage", SpecSpikeDamage);
    registry->RegisterConstant("spec_splash_damage", SpecSplashDamage);
    registry->RegisterConstant("spec_vampire_blow", SpecVampireBlow);
    registry->RegisterConstant("spec_penetrating", SpecPenetrating);
    registry->RegisterConstant("spec_freedom", SpecFreedom);
    registry->RegisterConstant("spec_bleeding", SpecBleeding);
    registry->RegisterConstant("spec_mask", SpecMask);
    registry->RegisterConstant("UNITFLAG_NOAI", UnitFlagNoAI);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_PathLeft), 
        "Unit::PathLeft", ScriptInteger, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetShipToBoard), 
        "Unit::GetShipToBoard", ScriptShip, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SameHolderAs), "Unit::SameHolderAs", 
        ScriptBoolean, 2, ScriptUnit, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_SetExperienceModifier), 
        "SetExperienceModifier", 
        ScriptVoid, 2, ScriptInteger, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetExperienceModifier), 
        "GetExperienceModifier", 
        ScriptInteger, 1, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetCommanded), "Unit::SetCommanded", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetCommanded), 
        "Unit::GetCommanded", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetEntering), "Unit::SetEntering", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetEntering), 
        "Unit::GetEntering", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetWalkAnim_2), "Unit::SetWalkAnim", 
        ScriptVoid, 2, ScriptUnit, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetWalkAnim), 
        "Unit::SetWalkAnim", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetCarryWaterAnim), 
        "Unit::SetCarryWaterAnim", 
        ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetCarryGoodsAnim), 
        "Unit::SetCarryGoodsAnim", 
        ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_DoCarryNothing), 
        "Unit::DoCarryNothing", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_Disappear), 
        "Unit::Disappear", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_IsRanged), 
        "Unit::IsRanged", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetNoselectFlag), 
        "Unit::SetNoselectFlag", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetMinimapFlag), 
        "Unit::SetMinimapFlag", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_SetNoAIFlag), "Unit::SetNoAIFlag", 
        ScriptVoid, 2, ScriptUnit, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_PathDestFound), 
        "Unit::PathDestFound", ScriptPosition, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_ForceIdle), 
        "Unit::ForceIdle", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_Talk), 
        "Unit::Talk", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_IsCursed), 
        "Unit::IsCursed", ScriptBoolean, 1, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Unit_GetBestCurseTarget), 
        "Unit::GetBestCurseTarget", 
        ScriptUnit, 1, ScriptUnit);
    return 0;
}

int Script_HeroStats(ScriptStack& stack)
{
    HeroStatsAccumulator stats = {};
    FILE* output = fopen("HeroEntities.txt", "wt");
    stats.output = output;

    {
        stl::vector<ScriptClassDefinition*> classes = CollectNamedClasses(*g_objectClassRegistry);
        for (ScriptClassDefinition* definition : classes)
        {
            stats.AccumulateHeroClassStats(definition->className.c_str(), definition);
        }
    }

    if (g_game)
    {
        for (int index = 0; index < AnimationStatCount; ++index)
        {
            const HeroStatTotals& totals = stats.statTotals[index];
            if (totals.frames)
            {
                PrintConsoleFormatted(g_game->console,
                    "animation: %d   frames: %0.2f  def_duration: %0.2f  duration: %0.2f  act_time: %0.2f",
                    index,
                    static_cast<double>(totals.frames) / stats.heroClassCount,
                    static_cast<double>(totals.defaultDuration) / stats.heroClassCount,
                    static_cast<double>(totals.duration) / stats.heroClassCount,
                    static_cast<double>(totals.actionTime) / stats.heroClassCount);
            }
        }
    }

    fclose(output);
    return 0;
}

int Script_EqualHeroes(ScriptStack& stack)
{
    stl::vector<ScriptClassDefinition*> classes = CollectNamedClasses(*g_objectClassRegistry);
    for (ScriptClassDefinition* definition : classes)
    {
        if (!definition->IsDerivedFromName("Hero") || !definition->GetEntityResource())
        {
            continue;
        }
        if (!definition->GetEntityResource()->animationCount)
        {
            continue;
        }

        EntityResource* resource = definition->GetEntityResource();
        for (const HeroStatAdjustment& adjustment : HeroStatAdjustments)
        {
            RescaleHeroStatDistribution(resource, adjustment.statIndex, adjustment.total, adjustment.durationOverride);
        }
    }
    return 0;
}

int Script_Unit_AddBonus(ScriptStack& stack)
{
    int maxHealth = stack.Pop<int>();
    int rangedDefense = stack.Pop<int>();
    int meleeDefense = stack.Pop<int>();
    int maxAttack = stack.Pop<int>();
    int minAttack = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::AddBonus' called for an uninitialized or invalid object.");
        return 0;
    }
    UnitBonusStatRecord bonus;
    bonus.minAttack = minAttack;
    bonus.maxAttack = maxAttack;
    bonus.maxHealth = maxHealth;
    bonus.meleeDefense = meleeDefense;
    bonus.rangedDefense = rangedDefense;
    g_unitBonuses->AddBonus(unit->Handle, &bonus);
    unit->RecalculateStats();
    return 0;
}

int Script_Unit_RemoveBonus(ScriptStack& stack)
{
    int maxHealth = stack.Pop<int>();
    int rangedDefense = stack.Pop<int>();
    int meleeDefense = stack.Pop<int>();
    int maxAttack = stack.Pop<int>();
    int minAttack = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("The function 'Unit::RemoveBonus' called for an uninitialized or invalid object.");
        return 0;
    }
    UnitBonusStatRecord bonus;
    bonus.minAttack = minAttack;
    bonus.maxAttack = maxAttack;
    bonus.maxHealth = maxHealth;
    bonus.meleeDefense = meleeDefense;
    bonus.rangedDefense = rangedDefense;
    g_unitBonuses->RemoveBonus(unit->Handle, &bonus);
    unit->RecalculateStats();
    return 0;
}

int RegisterUnitBonusScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(&Script_Unit_AddBonus),
        "Unit::AddBonus", kScriptVoid, 6, kScriptUnit, kScriptInt, kScriptInt, kScriptInt, kScriptInt, kScriptInt);
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(&Script_Unit_RemoveBonus),
        "Unit::RemoveBonus", kScriptVoid, 6, kScriptUnit, kScriptInt, kScriptInt, kScriptInt, kScriptInt, kScriptInt);
    return 0;
}

int Script_Place_2(ScriptStack& stack)
{
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    ScriptString* className = stack.PopString();
    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName(className->text, &created);
    if (!created)
    {
        PrintConsoleFormatted(g_game->console, "Could not create object!");
        ReleaseScriptString(className);
        return 0;
    }
    CObject* createdBase = created;
    if (!createdBase)
    {
        ReleaseScriptString(className);
        return 0;
    }
    CVXScriptObj* object = static_cast<CVXScriptObj*>(createdBase->CastTo(g_scriptObjClassName));
    if (object && static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition))->GetEntityResource())
    {
        object->SetPlayer(0);
        Point32 position = {x, y};
        object->SetPosition(&position, 1, 1);
        CObject* objectBase = object;
        if (objectBase && objectBase->CastTo(g_unitClassName) && object->position.x >= 0)
        {
            CObject* unitBase = object;
            RegisterUnitWithAI(unitBase ? static_cast<CVXUnit*>(unitBase->CastTo(g_unitClassName)) : nullptr);
        }
    }
    ReleaseScriptString(className);
    return 0;
}

int Script_Spawn(ScriptStack& stack)
{
    int ourSide = stack.Pop<int>();
    int enemySide = stack.Pop<int>();
    CVXMapObj* object;

    int x = 2500;
    for (int column = 0; column < ourSide; ++column, x += kSpawnSpacing)
    {
        int y = kSpawnTop;
        for (int row = 0; row < ourSide; ++row, y += kSpawnSpacing)
        {
            g_objectClassRegistry->CreateObjectByName("GAxeman", &object);
            PlaceSpawnedUnit(object, 0, x, y);
        }
    }

    x = 3500;
    for (int column = 0; column < enemySide; ++column, x += kSpawnSpacing)
    {
        int y = kSpawnTop;
        for (int row = 0; row < enemySide; ++row, y += kSpawnSpacing)
        {
            g_objectClassRegistry->CreateObjectByName("GAxeman", &object);
            PlaceSpawnedUnit(object, 1, x, y);
        }
    }

    Point32 viewCenter(3000, kSpawnTop);
    int height = g_world->SampleHeight(&viewCenter);
    // The view looks down at an angle: depth is shortened to 181/256 and height lifts the point.
    viewCenter.y = (viewCenter.y * 181 >> 8) - height;
    g_mapView->CenterOn(viewCenter.x, viewCenter.y, 0);
    return 0;
}

int Script_DumpStats(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
        return 0;
    CObject* objectBase = object;
    if (!objectBase)
        return 0;
    CVXUnit* unit = static_cast<CVXUnit*>(objectBase->CastTo(g_unitClassName));
    if (!unit)
        return 0;
    PrintConsoleFormatted(g_game->console, "Max health = %d", unit->maxhealth);
    PrintConsoleFormatted(g_game->console, "Attack = (%d-%d)", unit->minattack, unit->maxattack);
    PrintConsoleFormatted(g_game->console, "DefenseSlash %d", unit->defensemelee);
    PrintConsoleFormatted(g_game->console, "DefensePierce %d", unit->defenserange);
    PrintConsoleFormatted(g_game->console, "Experience = %d", unit->experience);
    int level = GetLevelFromExperience(unit->experience);
    PrintConsoleFormatted(g_game->console, "Level = %d", level);
    PrintConsoleFormatted(g_game->console, kEmptyTextLiteral);
    return 0;
}

int Script_ChangeFormation(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    g_userInput->GetSelection();
    ObjectSelection* selection = g_userInput->GetSelection();
    CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(selection->objectIds.front()));
    if (hero)
        hero->formObject->SetShapeClass(name->text);
    ReleaseScriptString(name);
    return 0;
}

int Script_Unit_GetAnimState(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    int state = unit->IsAnimationFinished() ? unit->GetAnimationState() : unit->GetAnimationIndex();
    stack.Push(state);
    return 0;
}

int Script_ESG(ScriptStack& stack)
{
    int targetPlayer = static_cast<int>(static_cast<unsigned int>(stack.Pop<int>()) - 1);
    int referencePlayer = static_cast<int>(static_cast<unsigned int>(stack.Pop<int>()) - 1);
    Point32 center;
    UnprojectTerrainPoint(&center, WrappedMidpoint(g_mapView->viewport.right, g_mapView->viewport.left),
        WrappedMidpoint(g_mapView->viewport.bottom, g_mapView->viewport.top));
    unsigned int regionId = g_globalAI->GetGaikaAtPosition(center.x, center.y);
    GaikaRegion* region = g_globalAI->GetGaika(regionId);
    EnemySquadCounter counter = {static_cast<unsigned int>(referencePlayer), 0};
    int regionIndex = g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
    if (region->squads)
    {
        for (auto squadId = region->squads->begin(); squadId != region->squads->end(); ++squadId)
        {
            unsigned int owner = *squadId & kSquadPlayerMask;
            ArmySquad* squad = GetPlayerSquad(owner, (*squadId >> kSquadIndexShift) & kSquadIndexMask);
            unsigned int relation = targetPlayer < 0 ? kAffiliationMatch : GetPlayerRelationMask(targetPlayer, owner);
            if (!(relation & kAffiliationMatch))
                continue;
            unsigned int classification = EvaluateSquadAffiliationMatch(squad, static_cast<short>(regionIndex), 0);
            if (targetPlayer >= 0 && relation == kRelationRequiringClassificationRefinement)
                RefineSquadRegionClassification(&classification, squad, regionIndex, targetPlayer);
            if (!(classification & kClassificationPresenceMask))
                continue;
            int player = targetPlayer < 0 ? static_cast<int>(owner) : targetPlayer;
            if (counter.CountEnemySquad(*squadId, regionIndex, classification, player, relation))
                break;
        }
    }
    unsigned int finalRegionId = g_globalAI->GetGaikaAtPosition(center.x, center.y) & kRegionIdMask;
    PrintConsoleFormatted(g_game->console, "Enemy squads in GAIKA %d = %d", finalRegionId, counter.count);
    return 0;
}

int Script_GS(ScriptStack& stack)
{
    unsigned int playerIndex = static_cast<unsigned int>(stack.Pop<int>()) - 1;
    Point32 position;
    UnprojectTerrainPoint(&position, WrappedMidpoint(g_mapView->viewport.right, g_mapView->viewport.left),
        WrappedMidpoint(g_mapView->viewport.bottom, g_mapView->viewport.top));
    unsigned int regionId = g_globalAI->GetGaikaAtPosition(position.x, position.y);
    unsigned int strategy = static_cast<CVXAI*>(static_cast<void*>(g_game->players[playerIndex].ai))->GetGaikaStrategy(regionId);
    const char* name = GetAIStateConstantName(strategy);
    PrintConsoleFormatted(g_game->console, "GAIKA %d is running %s", regionId & kRegionIdMask, name);
    return 0;
}

int Script_RandomPathCast(ScriptStack& stack)
{
    unsigned int range = static_cast<unsigned int>(g_world->bounds.right)
        - static_cast<unsigned int>(g_world->bounds.left) + 1;
    unsigned int targetY = static_cast<unsigned int>(rand()) % range;
    unsigned int targetX = static_cast<unsigned int>(rand()) % range;
    unsigned int startY = static_cast<unsigned int>(rand()) % range;
    unsigned int startX = static_cast<unsigned int>(rand()) % range;
    CVXSPath path;
    g_pathDestinationCandidates.ResetAroundPoint(startX, startY, 0, nullptr);
    g_pathDestinationCandidates.AddPoint(startX, startY);
    g_referencePathfinder->FindPath(targetX, targetY, 0, 0, nullptr, &path);
    return 0;
}

int Script_UType(ScriptStack& stack)
{
    int race = stack.Pop<int>();
    int type = stack.Pop<int>();
    const char* name = kEmptyTextLiteral;
    if (type >= 0 && type < kUnitTypesPerRace)
        name = g_unitTypeNames[type + race * kUnitTypesPerRace];
    stack.Push(CreateScriptString(name));
    stack.PushCleanupRecord(kScriptStringValue);
    return 0;
}

int Script_UTech(ScriptStack& stack)
{
    int race = stack.Pop<int>();
    int type = stack.Pop<int>();
    const char* name = kEmptyTextLiteral;
    if (type >= 0 && type < kUnitTypesPerRace)
        name = g_unitTechnologyNames[type + race * kUnitTypesPerRace];
    stack.Push(CreateScriptString(name));
    stack.PushCleanupRecord(kScriptStringValue);
    return 0;
}

int Script_UTrainCmd(ScriptStack& stack)
{
    int race = stack.Pop<int>();
    int type = stack.Pop<int>();
    const char* name = kEmptyTextLiteral;
    if (type >= 0 && type < kUnitTypesPerRace)
        name = g_unitTrainingCommandNames[type + race * kUnitTypesPerRace];
    stack.Push(CreateScriptString(name));
    stack.PushCleanupRecord(kScriptStringValue);
    return 0;
}

int Script_UEnabled(ScriptStack& stack)
{
    unsigned int bit = stack.Pop<unsigned int>();
    unsigned int mask = stack.Pop<unsigned int>();
    stack.Push((mask & (1u << (bit & 31u))) != 0);
    return 0;
}

int Script_CheckUEnabled(ScriptStack& stack)
{
    int race = stack.Pop<int>();
    int type = stack.Pop<int>();
    int maximum = stack.Pop<int>();
    unsigned int playerIndex = stack.Pop<unsigned int>() - 1u;
    unsigned int* mask = stack.PopObject<unsigned int>();
    bool enabled = false;
    if (type >= 0 && type < kUnitTypesPerRace && static_cast<int>(playerIndex) < 16)
    {
        PlayerState* player = &g_game->players[playerIndex];
        if (player)
        {
            if (maximum < 0)
                enabled = true;
            else if (maximum > 0)
                enabled = player->army->GetProperty(g_unitTypeNames[race * kUnitTypesPerRace + type]) < maximum;
            unsigned int bit = 1u << type;
            if (enabled)
                *mask |= bit;
            else
                *mask &= ~bit;
        }
    }
    stack.Push(enabled);
    return 0;
}

int Script_Unit_BestTargetInGAIKA(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    unsigned int area = GetObjectGaika(unit);
    CVXMapObj* target = nullptr;
    if (g_globalAI)
    {
        GaikaRegion* searchArea = g_globalAI->GetGaika(area);
        if (searchArea)
        {
            BestTargetSearchOwner owner;
            owner.search = new BestTargetSearchContext(unit, 0, MakeTargetSearchPreference());
            unsigned short status;
            searchArea->ConsiderMatchingSquadTargets(&status, &owner.search, 6, unit->player->playerIndex, 4, 0);
            if (!owner.search->bestTarget)
            {
                unsigned int ownArea = GetObjectGaika(unit);
                for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
                {
                    CVXSettlement* settlement = g_world->settlements[index];
                    if (!settlement)
                        continue;
                    CVXUnit* candidate = static_cast<CVXUnit*>(ResolveHandle(settlement->centralBuildingId));
                    if (reinterpret_cast<ScriptClassDefinition*>(candidate->definition)->IsDerivedFromName("Catapult")
                        && !(candidate->player->diplomacyFlags[unit->player->playerIndex] & kDiplomacyFriendly))
                    {
                        Point32 position;
                        Point32* candidatePosition = candidate->GetPosition(&position);
                        if (static_cast<unsigned short>(GetGaikaRegionAtPoint(candidatePosition->x, candidatePosition->y))
                            == static_cast<unsigned short>(ownArea))
                        {
                            target = candidate;
                            break;
                        }
                    }
                }
            }
            if (!target)
                target = owner.search->bestTarget;
        }
    }
    if (target)
        stack.PushHandle(target->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Unit_AI(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    bool enabled = false;
    if (unit && unit->player && unit->player->ai)
    {
        unsigned int squadId = unit->squadId;
        ArmySquad* squad = GetPlayerSquad(squadId & 15u, (squadId >> 4) & 4095u);
        enabled = (squad->flags & kSquadAIInactive) == 0;
    }
    stack.Push(enabled);
    return 0;
}

int Script_Obj_HasItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    bool hasItem = false;
    if (object)
        hasItem = static_cast<int>(object->FindInventoryItemByName(name->text)) >= 0;
    ReleaseScriptString(name);
    stack.Push(hasItem);
    return 0;
}

int Script_Obj_UseItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    CVXItem* item = nullptr;
    if (object)
    {
        unsigned int index = object->FindInventoryItemByName(name->text);
        item = object->GetItem(index);
    }
    ReleaseScriptString(name);
    bool used = false;
    if (item && item->HasFlag(0))
    {
        used = item->Use() == nullptr;
        if (used && item->owner && (item->owner->dwFlags & kOwnerHidden))
            item->owner->SetVisible(1);
    }
    stack.Push(used);
    return 0;
}

int Script_FindTeleport(ScriptStack& stack)
{
    Point32 destination = stack.Pop<Point32>();
    Point32 source = stack.Pop<Point32>();
    int playerIndex = stack.Pop<int>() - 1;
    unsigned int sourceRegion = ReadGaikaRegionCodeAtPosition(source.x, source.y);
    unsigned int destinationRegion = ReadGaikaRegionCodeAtPosition(destination.x, destination.y);
    unsigned int directDistance = PointDistance(source, destination);
    CVXTeleport* best = nullptr;

    if (directDistance >= kTeleportMinimumDistance || sourceRegion != destinationRegion)
    {
        unsigned int bestDistance = sourceRegion == destinationRegion ? directDistance * 2u / 3u : ~0u;
        for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
        {
            CVXSettlement* settlement = g_world->settlements[index];
            if (!settlement)
                continue;

            CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(settlement->centralBuildingId));
            if (!object)
                continue;

            CVXTeleport* teleport = static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName));
            if (!teleport)
                continue;

            unsigned int location = GetObjectGaika(teleport);
            if (!static_cast<unsigned short>(location)
                || ReadGaikaRegionCodeById(location & 0xffffu) != sourceRegion)
                continue;

            PlayerState* player = g_game->GetPlayerByIndex(playerIndex);
            if (player && player->ai)
            {
                CVXAI* knowledge = player->ai;
                unsigned short recordIndex = knowledge->GetRecordIndex(static_cast<unsigned short>(location));
                if (recordIndex)
                {
                    LAIKA* record = &knowledge->laikas[recordIndex];
                    if (record && !record->IsExplored())
                        continue;
                }
            }

            unsigned short destinationHandle;
            unsigned short* linkedHandle = teleport->GetDestinationHandle(&destinationHandle);
            CVXMapObj* exit = static_cast<CVXMapObj*>(ResolveHandle(*linkedHandle));
            if (!exit || ReadGaikaRegionCodeAtObjectPosition(exit) != destinationRegion)
                continue;

            unsigned int entryDistance = PointDistance(source, teleport->position);
            unsigned int distance = PointDistance(destination, exit->position) + entryDistance;
            if (distance < bestDistance)
            {
                best = teleport;
                bestDistance = distance;
            }
        }
    }

    if (best)
        stack.PushHandle(best->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Unit_BestMDPos(ScriptStack& stack)
{
    bool protectFriendly = stack.Pop<bool>();
    int minimumEvaluation = stack.Pop<int>();
    int maximumRange = stack.Pop<int>();
    int minimumRange = stack.Pop<int>();
    int damageRange = stack.Pop<int>();
    ScriptObjectReference reference = stack.Pop<ScriptObjectReference>();
    stack.Push(reference);
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    ArmySquad* squad = unit ? GetUnitSquad(unit) : nullptr;
    if (!squad || !squad->gaikaIn)
    {
        Point32 position = {-1, -1};
        stack.Push(position);
        return 0;
    }

    ScopedSquadList candidates;
    int player = unit->player->playerIndex;
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(squad->gaikaIn) : nullptr;
    candidates.list.Clear();
    stl::deque<unsigned int>** output = &candidates.list.squads;
    region->CollectMatchingSquads(&reference.handle, &output, SquadSelectionMask, player, EnemyRelationMask, 0);

    ArmySquad* bestSquad = nullptr;
    int bestScore = minimumEvaluation - 1;
    if (candidates.list.squads)
    {
        for (unsigned int identifier : *candidates.list.squads)
        {
            ArmySquad* candidate = GetPlayerSquad(identifier & PackedSquadPlayerMask,
                (identifier >> PackedSquadIndexShift) & PackedSquadIndexMask);
            if (!candidate || !candidate->GetLeader())
                continue;
            CVXUnit* leader = candidate->GetLeader();
            int distance = DistanceBetweenTargets(leader, unit);
            if (distance < minimumRange || distance > maximumRange)
                continue;

            AreaUnitRelationCounter evaluation;
            evaluation.playerId = unit->player->playerIndex;
            evaluation.objectMask = ~0u;
            evaluation.enemyUnitCount = 0;
            evaluation.alliedUnitCount = 0;
            evaluation.ownedUnitCount = 0;
            leader = candidate->GetLeader();
            Point32 storage;
            Point32* position = leader->GetTargetPosition(&storage);
            Circle circle;
            circle.center.x = position->x;
            circle.center.y = position->y;
            circle.radiusSquared = static_cast<unsigned int>(damageRange) * damageRange;
            circle.radius = damageRange;
            VisitCircle(circle, evaluation, evaluation.objectMask, false);

            int score = evaluation.enemyUnitCount;
            if (protectFriendly)
                score -= evaluation.alliedUnitCount + evaluation.ownedUnitCount;
            if (score < minimumEvaluation)
                continue;
            score += maximumRange - distance;
            if (score > bestScore)
            {
                bestSquad = candidate;
                bestScore = score;
            }
        }
    }

    Point32 position = {-1, -1};
    if (bestSquad && bestScore >= MinimumPositionScore)
    {
        CVXUnit* leader = bestSquad->GetLeader();
        Point32 storage;
        position = *leader->GetTargetPosition(&storage);
    }
    stack.Push(position);
    return 0;
}

int Script_Unit_BestProtPos(ScriptStack& stack)
{
    int minEvaluation = stack.Pop<int>();
    int maxRange = stack.Pop<int>();
    int minRange = stack.Pop<int>();
    int range = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    ArmySquad* squad = unit ? GetUnitSquad(unit) : nullptr;
    if (!squad || !squad->gaikaIn)
    {
        stack.PushNullObject();
        return 0;
    }

    int player = unit->player->playerIndex;
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(squad->gaikaIn) : nullptr;
    SquadList candidates = {nullptr};
    candidates.Clear();
    stl::deque<unsigned int>** output = &candidates;
    unsigned short status;
    region->CollectMatchingSquads(&status, &output, CandidateSquadSelection, player, EnemyRelation, 0);

    unsigned short target = InvalidHandle;
    if (candidates.squads)
        target = FindBestProtectionTarget(unit, *candidates.squads, range, minRange, maxRange, minEvaluation);
    stack.PushHandle(target);
    delete candidates.squads;
    return 0;
}

int Script_GetClassHealt(ScriptStack& stack)
{
    ScriptString* argument = stack.PopString();
    int health = 0;
    {
        stl::string name(argument->text);
        auto entry = g_objectClassRegistry->classes.find(name);
        if (entry != g_objectClassRegistry->classes.end() && entry->second)
            health = entry->second->health;
    }
    ReleaseScriptString(argument);
    stack.Push(health);
    return 0;
}

int Script_GetTrainGold(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    int gold = 0;
    CommandDefinition* command = g_commandCatalog->FindCommandByName(name->text);
    if (command)
        gold = command->goldCost;
    ReleaseScriptString(name);
    stack.Push(gold);
    return 0;
}
