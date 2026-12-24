#include "world/ObjectFeedback.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/ObjectPlacementTool.h"
#include "engine/ScriptArguments.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainPassability.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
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

enum ConvFeedbackThreadId : unsigned int
{
    StartFeedbackAnimationThread = 18,
    UpdateFeedbackFollowingThread = 19,
    UpdateConvFeedbackFollowingThread = 22,
    DestroyConvFeedbackThread = 23,
    MapAnimationThread = 27,
    InvalidThreadId = 0x12345678
};

constexpr unsigned short InvalidFeedbackTarget = 0xffff;
const unsigned short kInvalidFeedbackHandle = 0xffffu;
const unsigned int kUnitObjectFlag = 0x400000u;
const unsigned int kFeedbackUnitFlag = 0x1000000u;
const unsigned int kCurseUnitFlag = 0x8000000u;
const unsigned int kDefaultFeedbackAnimationThread = 18;
const unsigned int kFollowingFeedbackThread = 19;
const int kNoFeedbackDeadline = -1;
const int kDefaultFeedbackAnimation = 0;
const unsigned int kMapProjectionNumerator = 181;
const unsigned int kMapProjectionShift = 8;
const unsigned int kInitialFeedbackSetting = 2;
const int kNoPlacementPlayer = -1;

bool HasInvalidFeedbackPosition(const CVXMapObj* object)
{
    return object->position.x == g_invalidPosition.x && object->position.y == g_invalidPosition.y;
}

CVXUnit* GetFeedbackUnit(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & kUnitObjectFlag))
        return nullptr;
    return static_cast<CVXUnit*>(object);
}

int AddFeedbackCoordinate(int coordinate, int displacement)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) + static_cast<unsigned int>(displacement));
}

int SubtractFeedbackCoordinate(int coordinate, int displacement)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) - static_cast<unsigned int>(displacement));
}

const unsigned short InvalidObjectHandle = 0xffffu;

ScriptClassDefinition* FindFeedbackDefinition()
{
    auto* registry = g_objectClassRegistry;
    const char* end = g_feedbackClassName;
    while (*end)
    {
        ++end;
    }
    stl::map<stl::string, ScriptClassDefinition*>::iterator found;
    {
        stl::string name(g_feedbackClassName, end);
        found = registry->classes.find(name);
    }
    return found == registry->classes.end()
        ? nullptr
        : static_cast<ScriptClassDefinition*>(static_cast<void*>(found->second));
}

constexpr unsigned int UnitObjectFlag = 0x00400000u;
constexpr unsigned int BuildingObjectFlag = 0x00800000u;
constexpr unsigned int FeedbackUnitFlag = 0x01000000u;
constexpr unsigned int CurseUnitFlag = 0x08000000u;
constexpr unsigned int FollowingThreadId = 19;
constexpr unsigned int FollowingUpdateInterval = 100;
constexpr unsigned int ShallowWaterTerrain = 12;
constexpr unsigned int DeepWaterTerrain = 13;
constexpr int TowerPlacementSeparation = 700;
constexpr int BuildingPlacementSeparation = 500;
constexpr int PlacementSearchPadding = 512;
constexpr unsigned int SpatialCellShift = 4;
constexpr unsigned int SpatialWordShift = 9;
constexpr unsigned int WordBitMask = 31;
constexpr int ProjectionScale = 181;
constexpr int ProjectionShift = 8;

bool IsOutsideBounds(const Point32& position, const Rect32& bounds)
{
    return position.x < bounds.left || position.x > bounds.right ||
           position.y < bounds.top || position.y > bounds.bottom;
}

bool IsPlacementBlocked(const Point32& position)
{
    const unsigned int x = static_cast<unsigned int>(position.x);
    const unsigned int y = static_cast<unsigned int>(position.y);
    const SpatialBitGrid& grid = g_world->coverageGrid;
    const unsigned int word = grid.words[(y >> SpatialCellShift) * grid.wordsPerRow + (x >> SpatialWordShift)];
    return ((word >> ((x >> SpatialCellShift) & WordBitMask)) & 1u) != 0;
}

void InitializePlacementSearch(SettlementPlacementSearch& search, CVXBuilding* building, int separation)
{
    ObjectPlayerQueryMasks masks;
    masks.Initialize(0, BuildingObjectFlag);
    search.objectMask = masks.spatialMask;
    search.playerMask = masks.playerMask;
    search.firstBuilding = nullptr;
    search.selectedBuilding = nullptr;
    search.sourceBuilding = building;
    search.maximumSeparation = separation;
}

constexpr unsigned int ObjectFeedbackUpdateThreadId = 1;
constexpr unsigned int FeedbackUpdateInterval = 200;
constexpr unsigned int MaximumFeedbackPhase = 4;
constexpr unsigned int PlaceableDrawingArgument = 1;
constexpr unsigned int BlockedDrawingArgument = 2;
constexpr unsigned int PlacementDrawingValue = 8;
constexpr unsigned int PlayerDrawingArgument = 0;
constexpr unsigned int FeedbackCreationOption = 0;

Logger* GetFeedbackLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ClearFeedbackDrawingArguments(CVXVisible& visible)
{
    visible.drawingArguments = TaggedArgumentList{};
    visible.drawingArgumentFlags = 0;
}

unsigned int GetFeedbackPlayerValue(CVXMapObj* object)
{
    CObject* base = object;
    if (!base)
    {
        return 0;
    }
    CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
    return scriptObject ? scriptObject->player->playerIndex + 1 : 0;
}

void SetFeedbackDrawingArguments(CVXObjectFeedback& feedback, CVXMapObj* object)
{
    CVXVisible* visible = object->visibleObject;
    if (!visible)
    {
        return;
    }

    ClearFeedbackDrawingArguments(*visible);
    const bool canPlace = feedback.CanPlaceObject(object) != 0;
    visible->drawingArguments.Append(canPlace ? PlaceableDrawingArgument : BlockedDrawingArgument,
                                     PlacementDrawingValue);
    const unsigned int playerValue = GetFeedbackPlayerValue(object);
    visible->drawingArguments.Append(PlayerDrawingArgument, playerValue);
}

void ClearObjectFeedback(CVXMapObj* object)
{
    CVXVisible* visible = object->visibleObject;
    if (!visible)
    {
        return;
    }
    ClearFeedbackDrawingArguments(*visible);
    const unsigned int playerValue = GetFeedbackPlayerValue(object);
    object->visibleObject->drawingArguments.Append(PlayerDrawingArgument, playerValue);
    static_cast<CVXVisibleEntity*>(object->visibleObject)->InvalidateView();
}

constexpr unsigned int placementArgumentValue = 8;
constexpr unsigned int validPlacementArgument = 1;
constexpr unsigned int invalidPlacementArgument = 2;
constexpr unsigned int playerArgument = 0;
}

void* CreateCVXFeedback()
{
    return new CVXFeedback;
}

void CVXFeedback::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case StartFeedbackAnimationThread:
        StartDefaultAnimation(thread);
        return;
    case UpdateFeedbackFollowingThread:
        UpdateFollowing(thread);
        return;
    case MapAnimationThread:
        ProcessAnimationThread(thread);
        return;
    case InvalidThreadId:
        if (!GetLogger()->reportInvalidThread)
            return;
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

void* CreateConvFeedback()
{
    return new CVXConvFeedback;
}

void CVXConvFeedback::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case UpdateConvFeedbackFollowingThread:
        UpdateFollowingUnit(thread);
        return;
    case DestroyConvFeedbackThread:
        DestroyFeedback(thread);
        return;
    case MapAnimationThread:
        ProcessAnimationThread(thread);
        return;
    case InvalidThreadId:
        if (!GetLogger()->reportInvalidThread)
            return;
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

const char* CVXConvFeedback::GetClassName()
{
    return g_convFeedbackClassName;
}

void* CVXConvFeedback::CastTo(const char* className)
{
    if (className == g_convFeedbackClassName)
        return this;

    return CVXMapObj::CastTo(className);
}

CVXConvFeedback::~CVXConvFeedback()
{
    RefreshVisibleObject();
}

void CVXConvFeedback::FollowUnit(CVXMapObj* unit)
{
    following_unit = unit->Handle;
    if (unit->position.x == g_invalidPosition.x && unit->position.y == g_invalidPosition.y)
    {
        RefreshVisibleObject();
        delete this;
        return;
    }

    int verticalOffset = unit->definition->stepLength;
    Point32 interpolatedPosition;
    Point32* unitPosition = unit->GetInterpolatedPosition(&interpolatedPosition);
    Point32 feedbackPosition = {unitPosition->x, unitPosition->y - verticalOffset};
    SetPosition(&feedbackPosition, 1, 1);
    ScheduleThread(UpdateConvFeedbackFollowingThread, 0);
}

void CVXConvFeedback::UpdateFollowingUnit(ThreadRecord* thread)
{
    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(following_unit));
    if (!target)
    {
        following_unit = InvalidFeedbackTarget;
        return;
    }

    if (target->position.x == g_invalidPosition.x && target->position.y == g_invalidPosition.y)
    {
        RefreshVisibleObject();
        delete this;
        return;
    }

    int verticalOffset = target->definition->stepLength;
    Point32 interpolatedPosition;
    Point32* targetPosition = target->GetInterpolatedPosition(&interpolatedPosition);
    Point32 feedbackPosition = {targetPosition->x, targetPosition->y - verticalOffset};
    SetPosition(&feedbackPosition, 1, 1);

    if (target->visibleObject && visibleObject)
    {
        bool targetHidden = target->visibleObject->secondaryHiddenState != 0 || target->visibleObject->hidden != 0;
        visibleObject->SetHiddenState(targetHidden);
    }
    ScheduleThread(UpdateConvFeedbackFollowingThread, g_convFeedbackUpdateInterval);
}

__declspec(noinline) void CVXConvFeedback::DestroyFeedback(ThreadRecord* thread)
{
    delete this;
}

void CVXConvFeedback::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "ConvFeedback");
    stream->SerializeUShort(&following_unit, "following_unit");
    CVXMapObj::Persist(stream);
}

const char* CVXFeedback::GetClassName()
{
    return kFeedbackRuntimeClassName;
}

void* CVXFeedback::CastTo(const char* className)
{
    if (className == kFeedbackRuntimeClassName)
        return this;

    return CVXMapObj::CastTo(className);
}

CVXFeedback::CVXFeedback(ScriptClassDefinition* objectDefinition)
    : CVXMapObj(objectDefinition, 1, 0, g_game->threadManagers[1]),
      following_unit(kInvalidFeedbackHandle), Offset{0, 0}, time_end(kNoFeedbackDeadline), isCurse(0)
{
}

CVXFeedback::CVXFeedback(Point32* newPosition)
    : CVXMapObj(FindFeedbackDefinition(), 1, 0, g_game->threadManagers[1]),
      following_unit(InvalidObjectHandle), Offset(0, 0)
{
    SetPosition(newPosition, 1, 1);
    time_end = -1;
}

void CVXFeedback::Initialize()
{
    CVXMapObj::Initialize();
    ScheduleThread(kDefaultFeedbackAnimationThread, 0);
}

void CVXFeedback::FollowObject(CVXMapObj* target)
{
    following_unit = target->Handle;
    if (HasInvalidFeedbackPosition(target))
    {
        RefreshVisibleObject();
        delete this;
        return;
    }

    if (CVXUnit* unit = GetFeedbackUnit(target))
    {
        unit->SetUnitFlags(kFeedbackUnitFlag, 1);
        if (isCurse)
            GetFeedbackUnit(target)->SetUnitFlags(kCurseUnitFlag, 1);
    }

    const int verticalOffset = target->definition->stepLength;
    Point32 targetPosition;
    const Point32* interpolatedPosition = target->GetInterpolatedPosition(&targetPosition);
    Point32 destination{interpolatedPosition->x, SubtractFeedbackCoordinate(interpolatedPosition->y, verticalOffset)};
    SetPosition(&destination, 1, 1);
    ScheduleThread(kFollowingFeedbackThread, 0);
}

void CVXFeedback::SetOffset(int x, int y)
{
    Offset.x = x;
    Offset.y = y;
    UpdateVisibleObject();
}

void CVXFeedback::UpdateFollowing(ThreadRecord* thread)
{
    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(following_unit));
    if (!target)
    {
        following_unit = InvalidObjectHandle;
        return;
    }

    bool remove = target->position.x == g_invalidPosition.x && target->position.y == kInvalidPositionY;
    if (!remove && (target->dwFlags & UnitObjectFlag) && isCurse)
    {
        remove = static_cast<CVXUnit*>(target)->GetUnitFlags(CurseUnitFlag) == 0;
    }

    if (remove)
    {
        if (visibleObject)
        {
            visibleObject->SetHiddenState(1);
        }

        target = static_cast<CVXMapObj*>(ResolveHandle(following_unit));
        if (target && (target->dwFlags & UnitObjectFlag))
        {
            CVXUnit* unit = static_cast<CVXUnit*>(target);
            unit->SetUnitFlags(FeedbackUnitFlag, 0);
            if (isCurse)
            {
                unit->SetUnitFlags(CurseUnitFlag, 0);
            }
        }

        delete this;
        return;
    }

    int verticalOffset = target->definition->stepLength;
    Point32 interpolatedPosition;
    Point32* targetPosition = target->GetInterpolatedPosition(&interpolatedPosition);
    Point32 adjustedPosition(targetPosition->x, targetPosition->y - verticalOffset);
    SetPosition(&adjustedPosition, 1, 1);

    verticalOffset = target->definition->stepLength;
    targetPosition = target->GetInterpolatedPosition(&interpolatedPosition);
    SetVisiblePosition(targetPosition->x, targetPosition->y - verticalOffset);
    CVXVisibleEntity* targetVisible = target->visibleObject;
    if (targetVisible && visibleObject)
    {
        visibleObject->SetHiddenState(targetVisible->secondaryHiddenState != 0 || targetVisible->hidden != 0);
    }
    ScheduleThread(FollowingThreadId, FollowingUpdateInterval);
}

int CVXFeedback::StartDefaultAnimation(ThreadRecord* thread)
{
    return StartAnimation(kDefaultFeedbackAnimation, g_invalidPosition, g_invalidPosition, 0, 0);
}

void CVXFeedback::OnAnimationFinished()
{
    if (time_end != kNoFeedbackDeadline && static_cast<unsigned int>(time_end) > g_game->commandTime)
    {
        StartAnimation(kDefaultFeedbackAnimation, g_invalidPosition, g_invalidPosition, 0, 0);
        return;
    }

    ClearThreads();
    if (visibleObject)
        visibleObject->SetHiddenState(1);

    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(following_unit));
    if (CVXUnit* unit = GetFeedbackUnit(target))
    {
        unit->SetUnitFlags(kFeedbackUnitFlag, 0);
        if (isCurse)
            unit->SetUnitFlags(kCurseUnitFlag, 0);
    }
    delete this;
}

void CVXFeedback::SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible)
{
    CVXMapObj::SetPosition(newPosition, refreshVisible, 0);
    if (!visibleObject)
    {
        Rect32 bounds;
        bounds.left = position.x;
        bounds.top = position.y;
        Point32 samplePosition{bounds.left, bounds.top};
        const unsigned int terrainHeight = g_world->SampleHeight(&samplePosition);
        bounds.left = samplePosition.x;
        const int projectedY = static_cast<int>(static_cast<unsigned int>(samplePosition.y) * kMapProjectionNumerator)
                               >> kMapProjectionShift;
        bounds.top = static_cast<int>(static_cast<unsigned int>(projectedY) - terrainHeight);
        MapView* view = g_mapView;
        bool shouldCreate = true;
        if (bounds.left < view->viewport.left || bounds.left > view->viewport.right ||
            bounds.top < view->viewport.top || bounds.top > view->viewport.bottom)
        {
            GetMapObjectMovementBounds(this, &bounds);
            bounds.left = AddFeedbackCoordinate(bounds.left, Offset.x);
            bounds.right = AddFeedbackCoordinate(bounds.right, Offset.x);
            bounds.top = AddFeedbackCoordinate(bounds.top, Offset.y);
            bounds.bottom = AddFeedbackCoordinate(bounds.bottom, Offset.y);
            view = g_mapView;
            shouldCreate = bounds.left <= view->viewport.right && bounds.right >= view->viewport.left &&
                           bounds.top <= view->viewport.bottom && bounds.bottom >= view->viewport.top;
        }
        if (shouldCreate)
            CreateVisibleObject();
    }
    if (updateVisible)
        UpdateVisibleObject();
}

void CVXFeedback::UpdateVisibleObject()
{
    CVXMapObj::UpdateVisibleObject();
    if (!visibleObject)
        return;

    EntityResource* objectDefinition = GetDefinitionData();
    for (int layer = 0; layer < objectDefinition->layerCount; ++layer)
        static_cast<CVXVisibleEntity*>(visibleObject)->SetLayerOffset(layer, Offset.x, Offset.y);
}

void CVXFeedback::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Feedback");
    CVXMapObj::Persist(stream);
    stream->SerializeUShort(&following_unit, "following_unit");
    stream->SerializeIntPair(&Offset.x, "Offset");
    stream->SerializeInt(&time_end, "time_end");
}

const char* CVXObjectFeedback::GetClassName()
{
    return g_cvxObjectFeedbackClassName;
}

void* CVXObjectFeedback::CastTo(const char* className)
{
    if (className == g_cvxObjectFeedbackClassName)
        return this;
    return CVXThreadable::CastTo(className);
}

CVXObjectFeedback::CVXObjectFeedback()
    : CVXThreadable(g_game->threadManagers[0], 0, 1),
      feedbackObjects(), feedbackPhase(0), feedbackSetting(kInitialFeedbackSetting),
      placementPlayer(kNoPlacementPlayer), feedbackStatus(0)
{
    g_feedbackObjectList = &feedbackObjects;
}

void CVXObjectFeedback::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == ObjectFeedbackUpdateThreadId)
    {
        UpdateFeedback(thread);
        return;
    }

    if (GetFeedbackLogger()->reportInvalidThread)
    {
        LogFormatted(GetFeedbackLogger(), "\r\n ");
        Logger* logger = GetFeedbackLogger();
        LogFormattedWithContinuationPrefix(logger, "Invalid thread ID: %d", thread->id);
    }
}

CVXObjectFeedback::~CVXObjectFeedback()
{
    for (CVXMapObj* object : feedbackObjects)
    {
        object->RefreshVisibleObject();
        delete object;
    }
    feedbackObjects.clear();
    g_feedbackObjectList = nullptr;
}

void CVXObjectFeedback::AddFeedbackObject(CVXMapObj* object)
{
    SetFeedbackDrawingArguments(*this, object);
    feedbackObjects.push_back(object);
}

CVXMapObj* CVXObjectFeedback::CreateFeedbackObject(
    Point32* position, ScriptClassDefinition* definition, int playerIndex)
{
    CVXMapObj* object = CreateAndPlaceEditorObject(position, definition, playerIndex, FeedbackCreationOption);
    if (!object)
    {
        return nullptr;
    }

    feedbackObjects.push_back(object);
    SetFeedbackDrawingArguments(*this, object);
    return object;
}

bool CVXObjectFeedback::CanPlaceAllObjects()
{
    for (CVXMapObj* object : feedbackObjects)
    {
        if (!CanPlaceObject(object))
        {
            return false;
        }
    }
    return true;
}

void CVXObjectFeedback::RemoveObject(CVXMapObj* object, int destroy)
{
    const auto entry = stl::find(feedbackObjects.begin(), feedbackObjects.end(), object);
    if (entry == feedbackObjects.end())
    {
        return;
    }
    feedbackObjects.erase(entry);
    ClearObjectFeedback(object);
    if (destroy)
    {
        delete object;
    }
}

void CVXObjectFeedback::StartFeedbackUpdates()
{
    InitializeThreads();
    ScheduleThread(ObjectFeedbackUpdateThreadId, FeedbackUpdateInterval);
}

void CVXObjectFeedback::UpdateFeedback(ThreadRecord* thread)
{
    for (CVXMapObj* object : feedbackObjects)
    {
        SetFeedbackDrawingArguments(*this, object);
    }

    if (feedbackPhaseIncreasing)
    {
        ++feedbackPhase;
        if (feedbackPhase > MaximumFeedbackPhase)
        {
            --feedbackPhase;
            feedbackPhaseIncreasing = 0;
        }
    }
    else if (feedbackPhase == 0)
    {
        feedbackPhaseIncreasing = 1;
    }
    else
    {
        --feedbackPhase;
    }
    RescheduleThread(thread, FeedbackUpdateInterval);
}

int CVXObjectFeedback::CanPlaceObject(CVXMapObj* object)
{
    placementMessage = g_placeObjectMessage;
    if (!object->GetEntityResource())
    {
        placementMessage = g_missingEntityMessage;
        return 0;
    }

    if (object->position.x == -1 && object->position.y == -1)
    {
        return 0;
    }
    if (IsOutsideBounds(object->position, g_world->bounds))
    {
        placementMessage = g_outsideMapMessage;
        return 0;
    }

    const bool overridePlacement = g_keyboardInput->IsKeyDown(VK_SHIFT) != 0;
    ScriptClassDefinition* definition = object->GetSelectionClass();
    if (!overridePlacement)
    {
        const PackedGridCellReference cell =
            g_world->terrainView->terrainGrid.GetCellLocation(object->position.x, object->position.y);
        const unsigned int terrain = (*cell.word >> (cell.bitOffset & WordBitMask)) & 0xffu;
        if (definition->usesWaterApproach != 0 && !definition->IsDerivedFromName(g_settlementShipyardClassName))
        {
            if (terrain != DeepWaterTerrain)
            {
                placementMessage = g_deepWaterRequiredMessage;
                return 0;
            }
        }
        else
        {
            if (definition->IsDerivedFromName("Building") &&
                (terrain == DeepWaterTerrain || terrain == ShallowWaterTerrain) &&
                !definition->IsDerivedFromName(g_settlementShipyardClassName))
            {
                placementMessage = g_buildingOnWaterMessage;
                return 0;
            }

            if ((definition->IsDerivedFromName(g_unitBaseClassName) ||
                 (definition->IsDerivedFromName("Animal") && !definition->IsDerivedFromName("Eagle"))) &&
                terrain == DeepWaterTerrain)
            {
                placementMessage = g_unitOnDeepWaterMessage;
                return 0;
            }
        }
    }

    if (object->dwFlags & UnitObjectFlag)
    {
        if (object->position.x == -1 || object->position.y == -1 ||
            (IsPlacementBlocked(object->position) && !overridePlacement))
        {
            placementMessage = g_objectBlockedMessage;
            return 0;
        }
        return 1;
    }

    if (!(object->dwFlags & BuildingObjectFlag))
    {
        return 1;
    }

    CVXBuilding* building = static_cast<CVXBuilding*>(object);
    if (!overridePlacement)
    {
        EntityResource* entity = object->GetEntityResource();
        if (!definition->IsDerivedFromName(g_settlementShipyardClassName) &&
            entity->passFile && !CanPlaceResourceFootprint(entity, object->position.x, object->position.y))
        {
            placementMessage = g_buildingBlockedMessage;
            return 0;
        }

        if (!definition->IsDerivedFromName(g_settlementShipyardClassName))
        {
            for (const EntityPoint& point : entity->points)
            {
                Point32 origin = object->position;
                const int height = g_world->SampleHeight(&origin);
                const int projectedX = point.position.x + origin.x;
                const int projectedY = point.position.y +
                    ((origin.y * ProjectionScale >> ProjectionShift) - height);
                Point32 projectedPosition(projectedX, projectedY);
                if (IsOutsideBounds(projectedPosition, g_mapView->projectedMapBounds))
                {
                    placementMessage = g_buildingPointBlockedMessage;
                    return 0;
                }

                Point32 worldPosition;
                UnprojectTerrainPoint(&worldPosition, projectedX, projectedY);
                if (point.kind > 0 && point.kind <= 2 &&
                    (IsOutsideBounds(worldPosition, g_world->bounds) || IsPlacementBlocked(worldPosition)))
                {
                    placementMessage = g_buildingPointBlockedMessage;
                    return 0;
                }
            }
        }
    }

    const int separation = definition->IsDerivedFromName("Tower")
        ? TowerPlacementSeparation : BuildingPlacementSeparation;
    SettlementPlacementSearch search;
    if (definition->requiresGroupedDeletion)
    {
        InitializePlacementSearch(search, building, separation);
        Point32 center = object->position;
        Circle area;
        Circle* initializedArea = area.Initialize(&center, definition->stepLength + separation + PlacementSearchPadding);
        g_world->FindSettlementPlacementCandidates(initializedArea, &search);
        CVXBuilding* nearby = search.firstBuilding;
        if (!nearby)
        {
            return 1;
        }
        if (ResolveHandle(building->settlementId))
        {
            void* settlement = ResolveHandle(building->settlementId);
            if (settlement == ResolveHandle(nearby->settlementId))
            {
                return 1;
            }
        }
        placementMessage = g_settlementTooNearMessage;
        return 0;
    }

    InitializePlacementSearch(search, building, separation);
    Circle area;
    area.center.x = object->position.x;
    area.center.y = object->position.y;
    area.radius = definition->stepLength + separation + PlacementSearchPadding;
    area.radiusSquared = area.radius * area.radius;
    g_world->FindSettlementPlacementCandidates(&area, &search);
    CVXBuilding* candidate = search.selectedBuilding;
    if (!candidate)
    {
        placementMessage = g_settlementTooFarMessage;
        return 0;
    }

    feedbackStatus = static_cast<CVXSettlement*>(ResolveHandle(candidate->settlementId));
    const int owner = candidate->player->playerIndex;
    if (building->player->playerIndex != owner)
    {
        placementPlayer = owner;
        building->SetPlayer(owner);
    }
    return 1;
}

void CVXObjectFeedback::InvokeScriptMethodOnListedObjects(int argument)
{
    for (CVXMapObj* object : feedbackObjects)
    {
        CObject* base = object;
        if (!base)
        {
            continue;
        }
        CVXScriptObj* script = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
        if (script)
        {
            script->SetPlayer(argument);
        }
    }
}

void CVXObjectFeedback::UpdateObjectPlacement(CVXMapObj* object, Point32* position)
{
    const int gridSize = object->definition->placementGridSize;
    position->x = (position->x / gridSize) * gridSize;
    position->y = (position->y / gridSize) * gridSize;
    object->SetPosition(position, 1, 1);
    if (!object->visibleObject)
    {
        return;
    }

    CVXVisible* visible = object->visibleObject;
    TaggedArgumentList& arguments = visible->drawingArguments;
    arguments = TaggedArgumentList{};
    visible->drawingArgumentFlags = 0;
    const bool canPlace = CanPlaceObject(object) != 0;
    arguments.Append(canPlace ? validPlacementArgument : invalidPlacementArgument, placementArgumentValue);

    CObject* base = object;
    if (base)
    {
        CVXScriptObj* script = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
        if (script)
        {
            arguments.Append(playerArgument, script->player->playerIndex + 1);
            return;
        }
    }
    arguments.Append(playerArgument, 0);
}

int ContainsFeedbackObject(CVXMapObj* object)
{
    if (!g_feedbackObjectList)
        return 0;

    return stl::find(g_feedbackObjectList->begin(), g_feedbackObjectList->end(), object)
        != g_feedbackObjectList->end();
}
