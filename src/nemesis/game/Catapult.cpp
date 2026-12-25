#include "game/Catapult.h"

#include "base/DirectionLookupCache.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/ObjectPlacementTool.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/Item.h"
#include "game/Projectile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/Pathfinder.h"
#include "world/RandomMapGenerator.h"
#include "world/SmartPathfinderBuilder.h"
#include "world/TerrainPassability.h"
#include "world/UnitPathDestination.h"

#include "stl/string.h"

namespace
{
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

constexpr unsigned short kInvalidObjectId = 0xffff;
constexpr unsigned int kCatapultObjectFlag = 0x02000000;
constexpr unsigned int kAnimationThreadId = 27;
constexpr unsigned int kHealthRestoreThreadId = 58;
constexpr unsigned int kTowerCreationThreadId = 61;
constexpr unsigned int kEnemySearchThreadId = 63;
constexpr unsigned int kInvalidThreadId = 0x12345678;
constexpr int kIdleAction = 0;
constexpr int kAttackAction = 2;
constexpr int kRotateAction = 7;
constexpr int kAttackAnimationStart = 4;
constexpr int kTowerPointKind = 7;
constexpr int kEscapeRandomMaximum = 1000;
constexpr int kTowerPointCapacity = 64;
constexpr unsigned int kSettlementThreadToRemove = 4;
constexpr unsigned int kUnspecifiedSettlementValue = static_cast<unsigned int>(-1);

int ClampProjectedCoordinate(int coordinate, int maximum)
{
    if (coordinate < 0)
    {
        return 0;
    }
    return coordinate > maximum ? maximum : coordinate;
}

bool GetCatapultTowerDestination(Point32 position, Point32 offset, Point32* destination)
{
    position.ClampToRect(&g_world->bounds);
    Point32 projectedPosition;
    ProjectWorldPosition(&projectedPosition, position.x, position.y);
    int projectedX = static_cast<int>(
        static_cast<unsigned int>(offset.x) + static_cast<unsigned int>(projectedPosition.x));
    int projectedY = static_cast<int>(
        static_cast<unsigned int>(offset.y) + static_cast<unsigned int>(projectedPosition.y));
    MapView* mapView = g_mapView;
    projectedX = ClampProjectedCoordinate(projectedX, mapView->projectedMapBounds.right);
    projectedY = ClampProjectedCoordinate(projectedY, mapView->projectedMapBounds.bottom);
    UnprojectTerrainPoint(destination, projectedX, projectedY);
    const Rect32& bounds = g_world->bounds;
    return destination->x >= bounds.left && destination->x <= bounds.right &&
        destination->y >= bounds.top && destination->y <= bounds.bottom;
}

void CreateCatapultTower(CVXCatapult* catapult, CVXSettlement* settlement, Point32 destination)
{
    auto found = g_objectClassRegistry->classes.find(stl::string("CatapultTower"));
    ScriptClassDefinition* towerDefinition = found == g_objectClassRegistry->classes.end()
        ? nullptr : found->second;
    CVXBuilding* tower = new CVXBuilding(
        static_cast<ScriptClassDefinition*>(static_cast<void*>(towerDefinition)));
    tower->Initialize();
    tower->SetPlayer(catapult->player->playerIndex);
    tower->SetPosition(&destination, 1, 1);
    settlement->AddBuilding(tower->Handle);
    catapult->HasTowers = 1;
}

const unsigned int kFoodSearchDelay = 500;
constexpr unsigned int kScriptObjectFlag = 0x00800000;
constexpr unsigned int kFallbackTargetFlag = 0x00400000;
constexpr unsigned int kCatapultConstructionFlag = 0x02000000;
constexpr unsigned int kCreateTowersThread = 61;
constexpr int kLaunchPointKind = 3;
constexpr int kLaunchPointCapacity = 64;
constexpr int kRotateClockwiseAnimation = 17;
constexpr int kRotateCounterclockwiseAnimation = 18;
constexpr int kVulnerableBuildingState = 3;
constexpr int kCriticalHealthDivisor = 20;
constexpr int kDeathAnimationState = 1;

unsigned int PackCatapultDirection(short x, short y)
{
    return static_cast<unsigned short>(x) | (static_cast<unsigned int>(static_cast<unsigned short>(y)) << 16);
}

ScriptClassDefinition* GetCatapultCandidateClass(CVXMapObj* object)
{
    return static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition));
}
}

void* CreateCatapult()
{
    return new CVXCatapult;
}

int CVXCatapult::IsDead()
{
    return health == 0;
}

void CVXCatapult::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kTowerCreationThreadId:
        CreateTowers(thread);
        return;
    case kInvalidThreadId:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case kHealthRestoreThreadId:
        RestoreDefaultHealth(context);
        return;
    case kEnemySearchThreadId:
        SearchForEnemyUnit(thread);
        return;
    case kAnimationThreadId:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

void* CVXCatapult::CastTo(const char* className)
{
    if (className == g_cvxCatapultClassName)
        return this;
    return CVXBuilding::CastTo(className);
}

CVXCatapult::CVXCatapult(ScriptClassDefinition* definition)
    : CVXBuilding(definition), currentTargetId(kInvalidObjectId)
{
    int fireRate;
    g_gameplayConfiguration->ReadInteger("GamePlay", "CatapultBaseFireRate", &fireRate);
    g_catapultBaseFireRate = fireRate;
    g_gameplayConfiguration->ReadInteger("GamePlay", "CatapultAddFireRate", &fireRate);
    g_catapultAddFireRate = fireRate;

    dwFlags |= kCatapultObjectFlag;
    built = 0;
    buildAnimationFrame = 0;
    if (spatialCell)
        spatialCell->objectFlags |= kCatapultObjectFlag;
    Attack = g_invalidPosition.x;
    attackTargetY = g_invalidPosition.y;
    rotationTarget = g_invalidPosition;
    auxiliaryState = 0;
    HasTowers = 0;
    RotateFirstRun = 1;
    AttackFirstRun = 1;
}

CVXCatapult::~CVXCatapult()
{
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    int settlementNumber = settlement->settlementNumber;
    settlement->RemoveBuilding(Handle);
    g_world->DestroySettlement(settlementNumber);
}

void CVXCatapult::CreateTowers(ThreadRecord* thread)
{
    if (g_editorMode)
    {
        return;
    }

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    if (!settlement)
    {
        return;
    }

    EntityResource* resource = GetSelectionClass()->GetEntityResource();
    if (!resource)
    {
        return;
    }

    Point32 offsets[kTowerPointCapacity];
    int count = resource->GetPointsByKind(kTowerPointKind, offsets, kTowerPointCapacity);
    if (count <= 0)
    {
        return;
    }

    for (const Point32* offset = offsets; count != 0; ++offset, --count)
    {
        Point32 destination;
        if (!GetCatapultTowerDestination(position, *offset, &destination))
        {
            continue;
        }

        CreateCatapultTower(this, settlement, destination);
    }
}

void CVXCatapult::OnAnimationFinished()
{
    if (action == kAttackAction)
    {
        if (HasTowers)
            action = kIdleAction;
        else if (!AttackFirstRun)
        {
            ResumeScript(0);
            action = kIdleAction;
        }
        else
        {
            EntityResource* animationDefinition = GetDefinitionData();
            int animation = ChooseAnimationIndexFromPopulatedRun(animationDefinition, kAttackAnimationStart);
            StartAnimation(animation, position, g_invalidPosition, 0, 0);
            AttackFirstRun = 0;
        }
    }
    else if (action == kRotateAction)
    {
        UpdateRotation();
    }
    CVXScriptObj::OnAnimationFinished();
}

void CVXCatapult::PlayAnimationSound()
{
    if (action == kAttackAction)
        FireProjectile();
    CVXMapObj::PlayAnimationSound();
}

// Compiler gap: not proven equal to the original (different: 2 of 269 trials agree. First difference: return value: original 0x22001001, rebuilt 0x40b0c001). The game runs the original machine code for this function.
bool CVXCatapult::HasFoodSearchDelayElapsed()
{
    return static_cast<unsigned int>(threadManager->currentTime) - static_cast<unsigned int>(auxiliaryState) >=
           kFoodSearchDelay;
}

void CVXCatapult::UpdateRotation()
{
    Point16 rotationDirection;
    rotationDirection.x = static_cast<short>(direction.x);
    rotationDirection.y = static_cast<short>(-static_cast<short>(direction.y));
    EntityResource* resource = GetDefinitionData();
    if (!resource)
        return;
    if (HasTowers)
    {
        action = kIdleAction;
        return;
    }

    unsigned int directionCount = resource->variationCount;
    int halfCount = static_cast<int>(directionCount) / 2;
    unsigned int current = (g_directionLookupCache.GetVectorDirection(
        directionCount, PackCatapultDirection(rotationDirection.x, rotationDirection.y)) + halfCount) % directionCount;
    rotationDirection.x = static_cast<short>(static_cast<unsigned int>(rotationTarget.x) - position.x);
    rotationDirection.y = static_cast<short>(static_cast<unsigned int>(position.y) - rotationTarget.y);
    unsigned int target = (g_directionLookupCache.GetVectorDirection(
        directionCount, PackCatapultDirection(rotationDirection.x, rotationDirection.y)) + halfCount) % directionCount;
    int turn;
    unsigned int next = StepCircularIndexTowardTarget(current, target, directionCount, &turn);
    if (next == current)
    {
        if (RotateFirstRun)
        {
            rotationTarget = g_invalidPosition;
        }
        else
        {
            ResumeScript(0);
            action = kIdleAction;
        }
        return;
    }

    if (!RotateFirstRun)
    {
        GetEightWayDirectionOffset(directionCount, next, &rotationDirection);
        rotationDirection.y = static_cast<short>(-rotationDirection.y);
        SetDirection(rotationDirection.x, rotationDirection.y);
        if (next == target && turn >= 0)
        {
            ResumeScript(0);
            action = kIdleAction;
            return;
        }
    }
    else
    {
        RotateFirstRun = 0;
        if (turn < 0)
        {
            GetEightWayDirectionOffset(directionCount, next, &rotationDirection);
            rotationDirection.y = static_cast<short>(-rotationDirection.y);
            SetDirection(rotationDirection.x, rotationDirection.y);
        }
        PlaySoundIfVisible("CatapultRotate");
    }

    StartAnimation(turn > 0 ? kRotateClockwiseAnimation : kRotateCounterclockwiseAnimation,
        g_invalidPosition, g_invalidPosition, 0, 0);
}

void CVXCatapult::FireProjectile()
{
    Point32 launchOffsets[kLaunchPointCapacity];
    GetDefinitionData()->GetPointsByKind(kLaunchPointKind, launchOffsets, kLaunchPointCapacity);
    unsigned int directionCount = GetDefinitionData()->variationCount;
    short targetX = static_cast<short>(static_cast<unsigned int>(Attack) - position.x);
    short targetY = static_cast<short>(static_cast<unsigned int>(position.y) - attackTargetY);
    unsigned int heading = g_directionLookupCache.GetVectorDirection(
        directionCount, PackCatapultDirection(targetX, targetY));
    unsigned int launchIndex = (static_cast<int>(directionCount) / 2 + heading) % directionCount;
    int launchX = static_cast<int>(static_cast<unsigned int>(position.x) + launchOffsets[launchIndex].x);
    int launchY = static_cast<int>(static_cast<unsigned int>(position.y) + launchOffsets[launchIndex].y);
    CVXCatapultShot* shot = new CVXCatapultShot(
        launchX, launchY, definition->projectileLaunchHeight, Attack, attackTargetY, definition);
    shot->Initialize();
}

void CVXCatapult::Destroy()
{
    if (!g_deferredObjectDestruction)
    {
        Point32 previousPosition = position;
        SetPosition(&g_invalidPosition, 1, 1);
        RebuildTerrainBlockingForObject(GetDefinitionData(), previousPosition.x, previousPosition.y);
    }
    CVXScriptObj::Destroy();
}

void CVXCatapult::OnDeath()
{
    HandleScriptObjectDeath(this);
    built = 1;
    if (visibleObject)
        visibleObject->animationActive = 1;
    ClearSpatialQueryFlags(kCatapultConstructionFlag);
    buildAnimationFrame = -1;
    StopAnimation();
    SetAnimationState(kDeathAnimationState, 0);
    g_userInput->RebuildAvailableActions();
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    // Death callbacks can change the holder's contents.
    ScriptObjectList containedUnits = holder->containedUnits;
    for (unsigned short unitId : containedUnits.objectIds)
    {
        static_cast<CVXScriptObj*>(ResolveHandle(unitId))->OnDeath();
    }
    CVXScriptObj::OnDeath();
}

int CVXCatapult::CanExecuteCommand(int command)
{
    if (buildAnimationFrame >= 0)
        return false;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    if (holder->units <= 0)
        return false;

    // The command for the mode the catapult is already in is not offered.
    const bool autofire = method == "autofire";
    if (command == g_commandCatalog->GetCommandIndex(autofire ? "autofire" : "stop"))
        return false;

    return CVXBuilding::CanExecuteCommand(command);
}

void CVXCatapult::UpdateVisibleObject()
{
    CVXBuilding::UpdateVisibleObject();
    if ((dwFlags & kCatapultConstructionFlag) && visibleObject)
    {
        SetVisibleMovingAnimation(0, threadManager->currentTime,
            position.x, position.y, position.x, position.y, 0);
        visibleObject->SetAnimationFrame(buildAnimationFrame);
    }
}

void CVXCatapult::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Catapult");
    CVXBuilding::Persist(stream);
    stream->SerializeUnsignedInt(&built, "Built");
    stream->SerializeLong(&buildAnimationFrame, "BuildFrame");
    stream->SerializeIntPair(&Attack, "Attack");
    stream->SerializeIntPair(&rotationTarget.x, "Rotate");
    stream->SerializeUnsignedInt(&RotateFirstRun, "RotateFirstRun");
    stream->SerializeUnsignedInt(&AttackFirstRun, "AttackFirstRun");
    stream->SerializeUnsignedInt(&HasTowers, "HasTowers");
    stream->SerializeHandle(&currentTargetId, "target");
}

ScriptClassDefinition* FindCatapultTypeDefinition(int type)
{
    const int catapultTypeCount = 4;
    if (type < 0 || type >= catapultTypeCount)
        return nullptr;

    CVXSCRegistry* registry = g_objectClassRegistry;
    const auto found = registry->classes.find(stl::string(g_catapultTypeNames[type]));
    return found != registry->classes.end() ? found->second : nullptr;
}

CVXCatapult* PlaceCatapult(unsigned int x, unsigned int y, unsigned int playerIndex,
                          unsigned int definitionId)
{
    CVXMapObj* object;
    g_objectClassRegistry->CreateObject(reinterpret_cast<ScriptClassDefinition*>(definitionId), &object);
    CObject* createdObject = object;
    CVXCatapult* catapult = createdObject
        ? static_cast<CVXCatapult*>(createdObject->CastTo(g_cvxCatapultClassName)) : nullptr;

    catapult->SetPlayer(playerIndex);
    int buildSight = static_cast<int>(definitionId);
    g_gameplayConfiguration->ReadInteger("GamePlay", "CatapultBuildSight", &buildSight);
    Point32 position(x, y);
    catapult->sight = buildSight;
    catapult->SetPosition(&position, 1, 1);
    catapult->sight = catapult->definition->sightRadius;

    int settlementIndex = FindFirstEmptyTerrainObjectSlot();
    CVXSettlement* settlement = g_world->GetOrCreateSettlementFromString(
        settlementIndex, playerIndex, catapult->GetSelectionClass(),
        kUnspecifiedSettlementValue, kUnspecifiedSettlementValue, kUnspecifiedSettlementValue,
        kUnspecifiedSettlementValue, kUnspecifiedSettlementValue, kUnspecifiedSettlementValue,
        kUnspecifiedSettlementValue, kUnspecifiedSettlementValue, stl::string(kEmptyTextLiteral));
    catapult->RegisterWithSettlement(settlement->settlementNumber);
    settlement->deletebuildings = 1;
    settlement->DeleteThread(kSettlementThreadToRemove);

    CObject* pathfinder = g_referencePathfinder;
    if (pathfinder && pathfinder->CastTo(g_smartPathfinderClassName))
    {
        MarkAttachedPathsCrossingRectangle(ApplyObjectOccupancyToTerrain(catapult));
    }

    catapult->SetHealth(1);
    return catapult;
}

bool CatapultTargetSearch::ConsiderTarget(CVXMapObj* candidate)
{
    if (!candidate)
        return true;
    CVXScriptObj* target = static_cast<CVXScriptObj*>(candidate);
    if ((candidate->dwFlags & kScriptObjectFlag) && catapult->CanAttackTarget(target))
    {
        int distance = catapult->GetSeparationDistance(candidate);
        if (distance > catapult->sight || distance < catapult->minrange || distance > catapult->range)
            return true;
        if (GetCatapultCandidateClass(candidate)->IsDerivedFromName("Wall"))
            return true;
        CVXBuilding* building = static_cast<CVXBuilding*>(candidate);
        if (building->buildingState == kVulnerableBuildingState &&
            building->health < building->maxhealth / kCriticalHealthDivisor)
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
            if (ResolveHandle(settlement->centralBuildingId) != candidate)
                return true;
            CVXHolder* holder = static_cast<CVXHolder*>(building->ResolveContainingObject());
            if (holder->units <= 0)
                return true;
        }
        if (!bestTarget || candidate->definition->catapultTargetPriority > bestTarget->definition->catapultTargetPriority)
            bestTarget = candidate;
    }
    else if ((candidate->dwFlags & kFallbackTargetFlag) && catapult->CanAttackTarget(target))
    {
        int distance = catapult->GetSeparationDistance(candidate);
        if (distance <= catapult->sight && distance >= catapult->minrange && distance <= catapult->range &&
            (!fallbackTarget ||
                candidate->definition->catapultTargetPriority > fallbackTarget->definition->catapultTargetPriority))
        {
            fallbackTarget = candidate;
        }
    }
    return true;
}

void GenerateRandomEscapeDirection(Point32* direction)
{
    direction->x = g_game->randomGenerators[0].NextInt(0, kEscapeRandomMaximum);
    direction->y = g_game->randomGenerators[0].NextInt(0, kEscapeRandomMaximum);
    unsigned int negativeX = 0u - static_cast<unsigned int>(direction->x);
    unsigned int negativeY = 0u - static_cast<unsigned int>(direction->y);
    int divisor = static_cast<int>(IntegerSquareRoot(IntegerSquareRoot(
        negativeX * negativeX + negativeY * negativeY)));
    direction->x /= divisor;
    direction->y /= divisor;
}

bool CatapultEscapeSearch::ConsiderThreat(CVXMapObj* candidate)
{
    if (!candidate || !(candidate->dwFlags & kScriptObjectFlag))
        return true;
    CVXScriptObj* threat = static_cast<CVXScriptObj*>(candidate);
    if (!(threat->player->enemyMask & catapult->player->playerMask))
        return true;
    ScriptClassDefinition* candidateClass = GetCatapultCandidateClass(candidate);
    if (!candidateClass->IsDerivedFromName("Tower") && !candidateClass->IsDerivedFromName("Outpost"))
        return true;
    unsigned int deltaX = static_cast<unsigned int>(candidate->position.x) - referencePosition.x;
    unsigned int deltaY = static_cast<unsigned int>(candidate->position.y) - referencePosition.y;
    int distanceSquared = static_cast<int>(deltaX * deltaX + deltaY * deltaY);
    if (!closestThreat || distanceSquared < closestDistanceSquared)
    {
        closestThreat = candidate;
        closestDistanceSquared = distanceSquared;
    }
    return true;
}

void CVXCatapult::DieIfSettlementLinkedStateIsZero(unsigned short unitId)
{
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    if (holder->units == 0)
        OnDeath();
}

int CVXCatapult::ApplyDamage(int amount)
{
    return CVXScriptObj::ApplyDamage(amount);
}

void CVXCatapult::Initialize()
{
    CVXBuilding::Initialize();
    if (!g_editorMode)
        ScheduleThread(kCreateTowersThread, 0);
}
