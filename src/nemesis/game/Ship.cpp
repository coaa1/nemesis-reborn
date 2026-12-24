#include "game/Ship.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Command.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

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

constexpr unsigned short InvalidObjectHandle = 0xffff;
constexpr int UnboardingGridRadius = 192;
constexpr int UnboardingGridStep = 16;
constexpr int UnboardingGridSide = 25;
constexpr unsigned int WaterTerrain = 13;
constexpr unsigned int AnimationThread = 0x1b;
constexpr unsigned int FoodSupplyThread = 0x1f;
constexpr unsigned int ShipRepairThread = 0x35;
constexpr unsigned int EnemySearchThread = 0x3f;
constexpr unsigned int DamageMagicThread = 0x173;
constexpr unsigned int InvalidThread = 0x12345678;
constexpr unsigned int AttackMetricPerUnit = 20;
constexpr unsigned int BaseAttackMetric = 3;
const int ObjectCommandSignature = 2;
constexpr unsigned int kShipRepairThread = 53;
constexpr int kShipAttackAnimation = 12;
constexpr unsigned int kHeroObjectFlag = 0x01000000;
typedef stl::deque<unsigned short>::iterator HandleIterator;

HandleIterator FindHandle(HandleIterator first, HandleIterator last, unsigned short handle)
{
    for (int remaining = last - first; remaining > 0; --remaining, ++first)
    {
        if (*first == handle)
            return first;
    }
    return last;
}

bool HasBoardingCommand(CVXUnit* unit)
{
    if (unit->GetCommandCount() == 0)
    {
        return false;
    }
    if (unit->GetCommand(0)->method == "boardship")
    {
        return true;
    }
    if (unit->GetCommand(0)->method == "boardshiphero")
    {
        return true;
    }
    return unit->GetCommand(0)->method == "boardshipcommon";
}

// The library search over handle queues: four handles per round, then the remainder.
stl::deque<unsigned short>::iterator FindHandleUnrolled(stl::deque<unsigned short>::iterator first,
    stl::deque<unsigned short>::iterator last, unsigned short handle)
{
    for (int rounds = (last - first) >> 2; rounds > 0; --rounds)
    {
        if (*first == handle)
            return first;
        ++first;
        if (*first == handle)
            return first;
        ++first;
        if (*first == handle)
            return first;
        ++first;
        if (*first == handle)
            return first;
        ++first;
    }
    switch (last - first)
    {
    case 3:
        if (*first == handle)
            return first;
        ++first;
    case 2:
        if (*first == handle)
            return first;
        ++first;
    case 1:
        if (*first == handle)
            return first;
        ++first;
    default:
        return last;
    }
}

constexpr unsigned int kFixedVariationAnimation = 16;
constexpr unsigned int kUninitializedShipAttackTime = ~0u;
constexpr int kPersistLoadingMode = 1;
}

void* CreateShip()
{
    return new CVXShip;
}

void* CVXShip::ResolveContainingObject()
{
    return ResolveHandle(holderId);
}

void CVXShip::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case ShipRepairThread:
        ProcessRepairThread(thread);
        return;
    case InvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case FoodSupplyThread:
        FindFoodSupply(thread);
        return;
    case DamageMagicThread:
        ClearDamageMagic(thread);
        return;
    case EnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case AnimationThread:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
    }
}

const char* CVXShip::GetClassName()
{
    return g_cvxShipClassName;
}

void* CVXShip::CastTo(const char* className)
{
    if (className == g_cvxShipClassName)
        return this;
    return CVXUnit::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 140 of 223 trials agree. First difference: memory at 0x7633e4: original leaves 0x1002a300, rebuilt leaves 0x0000a300). The game runs the original machine code for this function.
CVXShip::CVXShip(void* context)
    : CVXUnit(context), holderId(InvalidObjectHandle), unitstoboard(), aiTransport()
{
    transportSearchPosition.firstValue = static_cast<unsigned int>(-1);
    transportSearchPosition.secondValue = static_cast<unsigned int>(-1);
    bBuildAnimation = 0;
    bFixVariation = 0;
    lFixVariation = -1;
    BuildFrame = 0;
    bShieldUnitCancel = 0;
    ScriptClassDefinition* shipDefinition = static_cast<ScriptClassDefinition*>(context);
    CVXHolder* holder = new CVXHolder(InvalidObjectHandle, shipDefinition->maxTransportUnits);
    holder->LoadGameplayParameters();
    holder->SetShip(Handle);
    holderId = holder->Handle;
    attackCycleIndex = 0;
    attackCycleStart = 0;
    attacksPerCycle = 0;
    int setting = Handle;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ShipRepairInterval", &setting);
    g_shipRepairInterval = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ShipEmptyAttackTime", &setting);
    g_shipEmptyAttackTime = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ShipFullAttackTime", &setting);
    g_shipFullAttackTime = setting;
}

CVXMapObj* CVXShip::Clone(CVXMapObj** result)
{
    *result = new CVXShip(definition);
    (*result)->Initialize();
    return CopyShipState(result);
}

CVXMapObj* CVXShip::CopyShipState(CVXMapObj** target)
{
    CVXUnit::CopyTo(*target);
    CObject* object = *target;
    CVXShip* destination = static_cast<CVXShip*>(object ? object->CastTo(g_cvxShipClassName) : nullptr);
    destination->bBuildAnimation = bBuildAnimation;
    destination->bFixVariation = bFixVariation;
    destination->lFixVariation = lFixVariation;
    destination->bShieldUnitCancel = bShieldUnitCancel;
    destination->unitstoboard.objectIds = unitstoboard.objectIds;
    destination->aiTransport = aiTransport;
    destination->transportSearchPosition = transportSearchPosition;
    destination->BuildFrame = BuildFrame;
    destination->attacksPerCycle = attacksPerCycle;
    destination->attackCycleStart = attackCycleStart;
    destination->attackCycleIndex = attackCycleIndex;
    return *target;
}

void CVXShip::Initialize()
{
    CVXUnit::Initialize();
    if (g_editorMode == 0)
    {
        ScheduleThread(kShipRepairThread, 0);
    }
}

CVXShip::~CVXShip()
{
    delete static_cast<CVXHolder*>(ResolveHandle(holderId));
}

void CVXShip::ProcessAttack()
{
    const Point32 invalidPosition = g_invalidPosition;
    int animation = ChooseAnimationIndexFromPopulatedRun(GetDefinitionData(), kShipAttackAnimation);
    StartAnimation(animation, invalidPosition, invalidPosition, 0, 0);
}

void CVXShip::OnAttack()
{
    ++attacks;
    lastAttackTime = g_game->commandTime;
}

int CVXShip::CanExecuteCommand(int command)
{
    if (bBuildAnimation)
    {
        return 0;
    }
    return CVXScriptObj::CanExecuteCommand(command);
}

void CVXShip::QueueUnitForBoarding(CVXUnit* unit)
{
    stl::deque<unsigned short>& waiting = unitstoboard.objectIds;
    if (FindHandle(waiting.begin(), waiting.end(), unit->Handle) != waiting.end())
        return;

    const HandleIterator lastAboard =
        static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end();
    const HandleIterator firstAboard =
        static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.begin();
    const HandleIterator aboard = FindHandle(firstAboard, lastAboard, unit->Handle);
    if (aboard != static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end())
        return;

    waiting.push_back(unit->Handle);

    const bool alreadyBoarding = GetCommandCount() && GetCommand(0)->method == kBoardUnitCommandName;
    if (!alreadyBoarding)
    {
        CVXCmd* boardCommand =
            DispatchCommandBySignatureType(this, kBoardUnitCommandName, ObjectCommandSignature, InvalidObjectHandle);
        ClearCommands(false);
        AddCommand(boardCommand, false);
        RemoveCommand(0);
    }

    unit->shiptoboard = Handle;
}

void CVXShip::CancelUnitBoarding(CVXUnit* unit)
{
    if (bShieldUnitCancel)
        return;

    stl::deque<unsigned short>& waiting = unitstoboard.objectIds;
    const HandleIterator pending = FindHandle(waiting.begin(), waiting.end(), unit->Handle);
    if (pending == waiting.end())
        return;

    const HandleIterator lastAboard =
        static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end();
    const HandleIterator firstAboard =
        static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.begin();
    const HandleIterator aboard = FindHandle(firstAboard, lastAboard, unit->Handle);
    if (aboard != static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end())
        return;

    waiting.erase(pending);
    unit->shiptoboard = InvalidObjectHandle;
}

void CVXShip::CancelBoarding()
{
    auto cursor = unitstoboard.objectIds.begin();
    bShieldUnitCancel = 1;
    for (; cursor != unitstoboard.objectIds.end(); ++cursor)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*cursor));
        if (unit && HasBoardingCommand(unit))
        {
            unit->RemoveCommand(0);
        }
    }

    auto member = static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.begin();
    while (member != static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end())
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit && (unit->dwFlags & kHeroObjectFlag))
        {
            static_cast<CVXHero*>(unit)->CancelArmyBoard();
        }
        ++member;
    }
    bShieldUnitCancel = 0;
    unitstoboard.objectIds.clear();
}

int CVXShip::BoardUnit(CVXUnit* unit)
{
    unsigned short unitHandle = unit->Handle;
    auto last = static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end();
    auto first = static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.begin();
    const auto contained = FindHandleUnrolled(first, last, unitHandle);
    if (contained != static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds.end())
    {
        return 0;
    }
    Point32 targetPosition;
    unit->GetTargetPosition(&targetPosition);
    if (!unit->EnterHolder(holderId, 0))
    {
        return 0;
    }
    unitHandle = unit->Handle;
    auto& pending = unitstoboard.objectIds;
    const auto found = FindHandleUnrolled(pending.begin(), pending.end(), unitHandle);
    if (found != pending.end())
    {
        pending.erase(found);
    }
    unit->SetPath(nullptr);
    return 1;
}

void CVXShip::ClearCommands(bool includeCurrent)
{
    auto& units = static_cast<CVXHolder*>(ResolveContainingObject())->containedUnits.objectIds;
    for (auto cursor = units.begin(); cursor != units.end(); ++cursor)
    {
        static_cast<CVXScriptObj*>(ResolveHandle(*cursor))->ClearCommands(true);
    }
    CVXScriptObj::ClearCommands(includeCurrent);
}

void CVXShip::PrepareAiTransport(const char* signal, unsigned int firstSearchValue, unsigned int secondSearchValue)
{
    aiTransport = signal;
    transportSearchPosition = {firstSearchValue, secondSearchValue};
}

stl::string* CVXShip::GetAiTransportSignal()
{
    return &aiTransport;
}

TransportSearchState CVXShip::GetTransportSearchPosition()
{
    return transportSearchPosition;
}

void CVXShip::UpdateVisibleObject()
{
    CVXUnit::UpdateVisibleObject();
    if (!visibleObject || !bFixVariation)
    {
        return;
    }

    static_cast<CVXVisibleEntity*>(visibleObject)->animationVariant = lFixVariation;
    const Point32 animationPosition = position;
    SetVisibleMovingAnimation(kFixedVariationAnimation, threadManager->currentTime,
                              animationPosition.x, animationPosition.y,
                              animationPosition.x, animationPosition.y, 0);
    static_cast<CVXVisibleEntity*>(visibleObject)->SetAnimationFrame(BuildFrame);
}

bool CVXShip::RefreshCachedAttackMetric()
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveContainingObject());
    unsigned int metric = holder->containedUnits.objectIds.size() * AttackMetricPerUnit
        / definition->maxTransportUnits + BaseAttackMetric;
    if (metric == static_cast<unsigned int>(attacksPerCycle))
        return false;
    attacksPerCycle = metric;
    return true;
}

void CollectShipUnboardingPositions(int centerX, int centerY, stl::vector<Point32>* output)
{
    World* world = g_world;
    unsigned int y = static_cast<unsigned int>(centerY) - UnboardingGridRadius;
    for (int row = 0; row < UnboardingGridSide; ++row, y += UnboardingGridStep)
    {
        unsigned int x = static_cast<unsigned int>(centerX) - UnboardingGridRadius;
        for (int column = 0; column < UnboardingGridSide; ++column, x += UnboardingGridStep)
        {
            Point32 point = {static_cast<int>(x), static_cast<int>(y)};
            if (point.x < world->bounds.left || point.x > world->bounds.right
                || point.y < world->bounds.top || point.y > world->bounds.bottom)
                continue;
            unsigned int blocked = world->coverageGrid.words[
                (y >> 4) * world->coverageGrid.wordsPerRow + (x >> 9)];
            if ((blocked >> ((x >> 4) & 31)) & 1)
                continue;
            const PackedGrid64x8& terrain = world->terrainView->terrainGrid;
            unsigned int tile = terrain.data[
                ((y + 32) >> 6) * terrain.rowStrideWords + ((x + 32) >> 8)];
            unsigned int shift = (((x + 32) >> 6) & 3) * 8;
            if (static_cast<unsigned char>(tile >> shift) == WaterTerrain)
                continue;
            output->push_back(point);
            world = g_world;
        }
    }
}

Point32* TakeRandomPoint(Point32* result, stl::vector<Point32>* points)
{
    int index = g_game->randomGenerators[0].NextInt(0, static_cast<int>(points->size()) - 1);
    Point32 selected = (*points)[index];
    for (int position = index; position < static_cast<int>(points->size()) - 1; ++position)
        (*points)[position] = (*points)[position + 1];
    points->resize(points->size() - 1);
    *result = selected;
    return result;
}

void UnboardAllShipUnits(CVXShip* ship)
{
    stl::vector<Point32> positions;
    CVXHolder* holder = static_cast<CVXHolder*>(ship->ResolveContainingObject());
    CollectShipUnboardingPositions(ship->position.x, ship->position.y, &positions);
    while (!holder->containedUnits.objectIds.empty())
    {
        if (positions.empty())
            break;
        unsigned short unitHandle = holder->containedUnits.objectIds.front();
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(unitHandle));
        CVXHolder* currentHolder = static_cast<CVXHolder*>(ship->ResolveContainingObject());
        if (unit->holderId == static_cast<unsigned short>(currentHolder->Handle))
        {
            Point32 position;
            TakeRandomPoint(&position, &positions);
            unit->ExitHolder(position.x, position.y);
        }
    }
}

void CVXShip::ProcessRepairThread(ThreadRecord* thread)
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveContainingObject());
    const int repairAmount = static_cast<int>(holder->CalculateRepairRate());
    if (repairAmount != 0)
    {
        const int missingHealth = static_cast<int>(
            static_cast<unsigned int>(maxhealth) - static_cast<unsigned int>(health));
        const int increment = missingHealth < repairAmount ? missingHealth : repairAmount;
        if (!IsDead())
        {
            SetHealth(static_cast<int>(static_cast<unsigned int>(health) + static_cast<unsigned int>(increment)));
        }
    }

    RescheduleThread(thread, g_shipRepairInterval);
    SetFeedingEnabled(0);
}

void CVXShip::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Ship");
    CVXUnit::Persist(stream);
    stream->SerializeUnsignedInt(&bBuildAnimation, "bBuildAnimation");
    stream->SerializeUnsignedInt(&bFixVariation, "bFixVariation");
    stream->SerializeLong(&lFixVariation, "lFixVariation");
    stream->SerializeUnsignedInt(&bShieldUnitCancel, "bShieldUnitCancel");

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveContainingObject());
    CVXPersistent* storedHolder = stream->SerializeObject(holder, "boardHolder", 0);
    holderId = static_cast<CVXHolder*>(storedHolder)->Handle;

    stream->SerializeLong(&BuildFrame, "BuildFrame");
    stream->SerializeIntPair(reinterpret_cast<const int*>(&transportSearchPosition), "aitrans");
    stream->SerializeString(&aiTransport, "aitranssig");
    stream->SerializeObjectReference(&unitstoboard, "unitstoboard");

    if (stream->loading == kPersistLoadingMode && g_shipEmptyAttackTime == kUninitializedShipAttackTime)
    {
        int value;
        g_gameplayConfiguration->ReadInteger("GamePlay", "ShipRepairInterval", &value);
        g_shipRepairInterval = value;
        g_gameplayConfiguration->ReadInteger("GamePlay", "ShipEmptyAttackTime", &value);
        g_shipEmptyAttackTime = value;
        g_gameplayConfiguration->ReadInteger("GamePlay", "ShipFullAttackTime", &value);
        g_shipFullAttackTime = value;
    }
}
