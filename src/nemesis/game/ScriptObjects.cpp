#include "game/ScriptObjects.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Barrack.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/Druid.h"
#include "game/FlyingUnit.h"
#include "game/Ghost.h"
#include "game/Item.h"
#include "game/ItemHolder.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/Sacrifice.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/SimulationCommand.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "game/Wagon.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "ui/GameConsole.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ScriptInterface.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum
{
    kNoAnimation = -1,
    kNoAnimationAction = 0,
    kQueuedAnimationAction = 6,
    kAnimationThreadDelay = 1,
    kAnimationEntryMarker = 0x0101,
    kAnimationEntryHeaderSentinel = 0xffff,
    kSignatureMarkerByte = 1
};

const unsigned short kBankEntryMarker = 0x0101;
const unsigned short kBankEntryHeaderSentinel = 0xffff;

void InitializeEntryMarkers(unsigned char* signature, unsigned short& header, EntryMarkerRecord* entries)
{
    signature[0] = 1;
    signature[1] = 1;
    header = kBankEntryHeaderSentinel;
    for (int index = 0; index < 16; ++index)
        entries[index].marker = kBankEntryMarker;
}

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

Logger* GetQueryCommandLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kScriptHandleBitCount = 16;

unsigned int ReferenceToken(const ScriptObjectReference& reference)
{
    return reference.handle | (reference.offset << kScriptHandleBitCount);
}

enum ScriptObjectKindFlag
{
    UnitKindFlag = 1u << 22,
    BuildingKindFlag = 1u << 23,
    HeroKindFlag = 1u << 24
};

unsigned int ScriptSquaredDistance(const Point32& first, const Point32& second)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return dx * dx + dy * dy;
}

enum RaceId
{
    GaulRace = 0,
    RomeRace = 1,
    CarthageRace = 2,
    IberiaRace = 3
};

const unsigned short ScriptStringValueType = 11;

const char* SelectRaceName(unsigned int race)
{
    switch (race)
    {
    case GaulRace: return "Gaul";
    case RomeRace: return "Rome";
    case CarthageRace: return "Carthage";
    case IberiaRace: return "Iberia";
    default: return kEmptyTextLiteral;
    }
}

void PushScriptText(ScriptStack& stack, const char* text)
{
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(ScriptStringValueType);
}

int PushObjectAsClass(ScriptStack& stack, const char* className)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    CObject* polymorphicObject = object;
    CHandleObject* converted = polymorphicObject
        ? static_cast<CHandleObject*>(polymorphicObject->CastTo(className)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

enum Race
{
    RaceGaul,
    RaceRome,
    RaceCarthage,
    RaceIberia
};

const char* SelectRacePrefix(unsigned int race)
{
    switch (race)
    {
    case RaceGaul:
        return "G";
    case RaceRome:
        return "R";
    case RaceCarthage:
        return "C";
    case RaceIberia:
        return "I";
    default:
        return kEmptyTextLiteral;
    }
}

const char* SelectRaceLowercasePrefix(unsigned int race)
{
    switch (race)
    {
    case RaceGaul:
        return "g";
    case RaceRome:
        return "r";
    case RaceCarthage:
        return "c";
    case RaceIberia:
        return "i";
    default:
        return kEmptyTextLiteral;
    }
}

enum
{
    InvalidObjectHandle = 0xffff
};

CVXScriptObj* GetPlacedScriptObject(CVXMapObj* object)
{
    CObject* base = object;
    return base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
}

void RegisterPlacedUnit(CVXScriptObj* object)
{
    CObject* base = object;
    if (base && base->CastTo(g_unitClassName) && object->position.x >= 0)
    {
        base = object;
        CVXUnit* unit = base ? static_cast<CVXUnit*>(base->CastTo(g_unitClassName)) : nullptr;
        RegisterUnitWithAI(unit);
    }
}

void LogPlacementFailure(const char* className)
{
    if (GetQueryCommandLogger()->reportInvalidThread)
    {
        LogFormatted(GetQueryCommandLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetQueryCommandLogger(), "Coulnd't instantiate class %s", className);
    }
}

enum
{
    RaceRoman = 1,
    RaceCarthaginian = 2,
    RaceIberian = 3
};

const char* GetRacePrefix(int race)
{
    switch (race)
    {
    case RaceGaul:
        return "G";
    case RaceRoman:
        return "R";
    case RaceCarthaginian:
        return "C";
    case RaceIberian:
        return "I";
    default:
        return kEmptyTextLiteral;
    }
}

const char* GetLowercaseRacePrefix(int race)
{
    switch (race)
    {
    case RaceGaul:
        return "g";
    case RaceRoman:
        return "r";
    case RaceCarthaginian:
        return "c";
    case RaceIberian:
        return "i";
    default:
        return kEmptyTextLiteral;
    }
}

const unsigned int kBuildingFlag = 1u << 23;
const unsigned int kAttackRangeExcludedFlag = 1u << 21;
const int kMinimumSight = 100;
const int kMaximumSight = 1024;
const unsigned int kPlayerCount = 16;
const unsigned short kNullObjectHandle = 0xffff;

ScriptClassDefinition* GetScriptClass(CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

enum ScriptObjectFlags : unsigned int
{
    HiddenFromUnconditionalVisibility = 0x00200000,
    Messenger = 0x04000000,
    PlayerVisibilityMask = 0x0000ffff
};

bool IsPlacementPositionValid(const Point32& position, const Rect32& bounds)
{
    return (position.x >= bounds.left && position.x <= bounds.right &&
            position.y >= bounds.top && position.y <= bounds.bottom) ||
           (position.x == -1 && position.y == -1);
}

unsigned short PlaceUnitInNamedHolder(int player, const char* settlementName, const char* className)
{
    const unsigned short invalidHandle = 0xffff;
    if (player < 1 || player > 16)
    {
        ReportScriptError("Function \"PlaceInHolder\": Player number should be between 1 and 16");
        return invalidHandle;
    }

    CVXSettlement* holder = nullptr;
    for (CVXSettlement* candidate : g_world->settlements)
    {
        if (candidate && candidate->name == settlementName)
        {
            holder = candidate;
            break;
        }
    }
    if (!holder)
    {
        ReportScriptError(
            "Could not find settlement named '%s' in function 'PlaceInHolder'. Check the spelling.", settlementName);
        return invalidHandle;
    }

    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName(className, &created);
    if (!created)
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'PlaceInHolder'. Check the spelling.", className);
        return invalidHandle;
    }

    CVXScriptObj* object = static_cast<CVXScriptObj*>(created->CastTo(g_scriptObjClassName));
    if (!object)
    {
        ReportScriptError(
            "Function PlaceInHolder could not create a map object (%s), and returned empty value", className);
        delete created;
        return invalidHandle;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
    if (!unit)
    {
        ReportScriptError(
            "Function PlaceInHolder could not create a non-unit object (%s), and returned empty value", className);
        delete object;
        return invalidHandle;
    }

    unit->SetPlayer(player - 1);
    unit->EnterHolder(holder->unitHolderId, 1);
    RegisterUnitWithAI(unit);
    return unit->Handle;
}

// Objects placed by scripts keep this distance from the edges of the map.
const int PlacementMargin = 48;

CVXScriptObj* ToScriptObject(CObject* object)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName)) : 0;
}

CVXUnit* ToUnit(CObject* object)
{
    return object ? static_cast<CVXUnit*>(object->CastTo(g_unitClassName)) : 0;
}

void RegisterIfPlacedUnit(CVXScriptObj* object)
{
    if (ToUnit(object) && object->position.x >= 0)
        RegisterUnitWithAI(ToUnit(object));
}

int Clamp(int value, int lowest, int highest)
{
    if (value < lowest)
        value = lowest;
    return value > highest ? highest : value;
}

void PlaceScriptObject(CVXScriptObj* object, int playerIndex, int x, int y)
{
    object->SetPlayer(playerIndex);
    Point32 position = {x, y};
    object->SetPosition(&position, 1, 1);
    RegisterPlacedUnit(object);
}

static_assert(sizeof(ScriptObjectReference) == 6, "Script object references must occupy six bytes.");

void RegisterPlacedUnitDirectly(CVXScriptObj* object)
{
    CObject* base = object;
    if (base && base->CastTo(g_unitClassName) && object->position.x >= 0)
    {
        base = object;
        RegisterUnitWithAI(base ? static_cast<CVXUnit*>(base->CastTo(g_unitClassName)) : nullptr);
    }
}

void PlaceScriptObjectWithDirectRegistration(CVXScriptObj* object, int playerIndex, int x, int y)
{
    object->SetPlayer(playerIndex);
    Point32 position = {x, y};
    object->SetPosition(&position, 1, 1);
    RegisterPlacedUnitDirectly(object);
}

CVXGroupQuery* FindOrCreatePlacementGroup(const char* name)
{
    CVXGroupQuery* group;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(name)))
    {
        group = new CVXGroupQuery;
        group->Initialize();
        g_groupQueryNameRegistry->RegisterName(group, stl::string(name));
    }
    return group;
}

void LogPlacementFailureCreatingLogger(const char* className)
{
    if (!g_logger)
        g_logger = new Logger;
    if (g_logger->reportInvalidThread)
    {
        if (!g_logger)
            g_logger = new Logger;
        LogFormatted(g_logger, "\r\n ");
        if (!g_logger)
            g_logger = new Logger;
        LogFormattedWithContinuationPrefix(g_logger, "Coulnd't instantiate class %s", className);
    }
}

constexpr int kInvalidObjectDamageType = 3;
constexpr int kPlacementMargin = 32;
constexpr unsigned int kUnitObjectFlag = 0x00400000u;
constexpr unsigned int kBlindObjectFlag = 0x40000000u;
constexpr unsigned int kProjectionScale = 181;
constexpr unsigned int kProjectionShift = 8;

bool ClampPosition(Point32& position, const Rect32& bounds)
{
    bool changed = false;
    if (position.x < bounds.left)
    {
        position.x = bounds.left;
        changed = true;
    }
    if (position.x > bounds.right)
    {
        position.x = bounds.right;
        changed = true;
    }
    if (position.y < bounds.top)
    {
        position.y = bounds.top;
        changed = true;
    }
    if (position.y > bounds.bottom)
    {
        position.y = bounds.bottom;
        changed = true;
    }
    return changed;
}

void ConstrainScriptPosition(Point32& position)
{
    Rect32 bounds = g_mapView->projectedMapBounds;
    bounds.left += kPlacementMargin;
    bounds.top += kPlacementMargin;
    bounds.right -= kPlacementMargin;
    bounds.bottom -= kPlacementMargin;
    Rect32 terrainBounds;
    g_mapView->UnprojectTerrainBounds(&terrainBounds, bounds.left, bounds.top, bounds.right, bounds.bottom);
    if (!ClampPosition(position, terrainBounds))
        return;

    Point32 projected = position;
    int height = g_world->SampleHeight(&projected);
    position.x = projected.x;
    position.y = (static_cast<int>(static_cast<unsigned int>(projected.y) * kProjectionScale)
                  >> kProjectionShift) - height;
    ClampPosition(position, bounds);
    Point32 unprojected;
    position = *UnprojectTerrainPoint(&unprojected, position.x, position.y);
}

enum
{
    ShipConstructionAnimation = 16,
    ShipConstructionUpdateDelay = 50
};

const unsigned int ShipConstructionSpatialFlag = 0x02000000;

#pragma pack(push, 1)
struct ShipConstructionState
{
    ScriptObjectReference ship;
    Point32 displacement;
    int startTime;
    Point32 origin;
    unsigned char resetMarker;
    bool firstRun;
};
#pragma pack(pop)

AnimationConfig* GetShipConstructionAnimation(EntityResource* resource)
{
    return resource->animations[ShipConstructionAnimation];
}

const unsigned int kInactiveProgressEnd = 0x0fffffffu;

enum
{
    kScriptStringCleanupType = 11
};

void RemoveInvalidStoreBinObjects()
{
    stl::deque<unsigned short>& handles = g_scriptObjectStoreBin.objectIds;
    for (stl::deque<unsigned short>::iterator position = handles.begin(); position != handles.end();)
    {
        CVXScriptObj* storedObject = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (!storedObject || storedObject->IsDead())
            position = handles.erase(position);
        else
            ++position;
    }
}

// The library search over handle queues: four handles per round, then the remainder.
stl::deque<unsigned short>::iterator FindHandle(stl::deque<unsigned short>::iterator first,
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

enum ScriptObjectBindingType
{
    ScriptVoid = 0,
    ScriptInt = 1,
    ScriptPoint = 6,
    ScriptBool = 7,
    ScriptStringValue = 11,
    ScriptObj = 20,
    ScriptUnit = 21,
    ScriptBuilding = 22,
    ScriptObjList = 23,
    ScriptHero = 24,
    ScriptTower = 25,
    ScriptWagon = 26,
    ScriptSettlement = 27,
    ScriptItemHolder = 28,
    ScriptItem = 30,
    ScriptQuery = 32,
    ScriptBarrack = 33,
    ScriptNamedObj = 34,
    ScriptDruid = 35,
    ScriptGhost = 37,
    ScriptCatapult = 38,
    ScriptSacrifice = 39,
    ScriptTeleport = 44,
    ScriptShip = 45,
    ScriptFlying = 46,
    ScriptReferenceFlag = 256,
    ScriptObjReference = ScriptObj | ScriptReferenceFlag,
    ScriptItemReference = ScriptItem | ScriptReferenceFlag
};

enum ScriptTypeRegistrationAttributes
{
    ObjectReferenceAttributes = 6,
    QueryReferenceAttributes = 10,
    ObjectListReferenceAttributes = 14
};

enum ScriptRaceConstant
{
    ScriptGaul = 0,
    ScriptRome = 1,
    ScriptCarthage = 2,
    ScriptIberia = 3
};

const unsigned int kObjectValidityCallbackKey = 7;
const unsigned int kObjectValidityCallbackFlags = 10;
const int kProgressLatentParameter = 0;
const int kPlayAnimationLatentParameter = 0;

template<class Callback>
static unsigned int ScriptCallbackAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

const unsigned char* ScriptSignatureText(const char* text)
{
    return reinterpret_cast<const unsigned char*>(text);
}
}

int Script_Obj_PlayAnim(ScriptStack& stack)
{
    stack.Pop<unsigned char>();
    ScriptStack facingSlot = stack;
    Point32 facing = stack.Pop<Point32>();
    stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::PlayAnim' called for an uninitialized or invalid object.");
        return 0;
    }
    if (facing.x == object->position.x && facing.y == object->position.y)
    {
        facingSlot.Pop<Point32>();
        facingSlot.Push(g_invalidPosition);
    }
    object->action = kQueuedAnimationAction;
    if (object->IsAnimationFinished())
        object->ScheduleAnimationThread(kAnimationThreadDelay);
    return 3;
}

int Script_Obj_GetAnimTime(ScriptStack& stack)
{
    int animationIndex = stack.Pop<int>();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    int duration = 0;
    if (!object)
    {
        ReportScriptError("The function 'Obj::GetAnimTime' called for an uninitialized or invalid object.");
        stack.Push(duration);
        return 0;
    }
    EntityResource* definition = object->GetDefinitionData();
    if (definition)
    {
        AnimationConfig* animation = definition->animations[animationIndex - 1];
        if (animation)
            duration = animation->totalDuration;
    }
    stack.Push(duration);
    return 0;
}

int Script_Obj_StartAnim(ScriptStack& stack)
{
    Point32 facing = stack.Pop<Point32>();
    int animation = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::StartAnim' called for an uninitialized or invalid object.");
        return 0;
    }
    if (facing.x == object->position.x && facing.y == object->position.y)
        facing = g_invalidPosition;
    object->action = kNoAnimationAction;
    if (object->IsAnimationFinished())
        object->OnAnimationFinished();
    object->StartAnimation(static_cast<int>(static_cast<unsigned int>(animation) - 1),
                           g_invalidPosition, facing, 0, 0);
    return 0;
}

int Script_Obj_StartDelayedAnim(ScriptStack& stack)
{
    int delay = stack.Pop<int>();
    Point32 facing = stack.Pop<Point32>();
    int animation = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::StartDelayedAnim' called for an uninitialized or invalid object.");
        return 0;
    }
    if (facing.x == object->position.x && facing.y == object->position.y)
        facing = g_invalidPosition;
    object->action = kNoAnimationAction;
    if (object->IsAnimationFinished())
        object->OnAnimationFinished();
    object->StartAnimation(animation - 1, g_invalidPosition, facing, delay, 0);
    return 0;
}

int Script_Obj_TimeToActionMoment(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    unsigned int remaining = 0;
    if (!object)
    {
        ReportScriptError("The function 'Obj::TimeToActionMoment' called for an uninitialized or invalid object.");
    }
    else
    {
        unsigned int times[4];
        object->GetAnimationTimes(times);
        if (times[0] == static_cast<unsigned int>(kNoAnimation))
        {
            ReportScriptError("Function called with no animation playing");
        }
        else
        {
            unsigned int now = object->threadManager->currentTime;
            if (times[2] > now)
                remaining = times[2] - now;
        }
    }
    stack.Push(remaining);
    return 0;
}

int Script_Obj_TimeToAnimFinish(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    unsigned int remaining = 0;
    if (!object)
    {
        ReportScriptError("The function 'Obj::TimeToAnimFinish' called for an uninitialized or invalid object.");
    }
    else
    {
        unsigned int times[4];
        object->GetAnimationTimes(times);
        if (times[0] == static_cast<unsigned int>(kNoAnimation))
        {
            ReportScriptError("Function called with no animation playing");
        }
        else
        {
            unsigned int now = object->threadManager->currentTime;
            if (times[3] > now)
                remaining = times[3] - now;
        }
    }
    stack.Push(remaining);
    return 0;
}

int Script_Obj_GetAnim(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    unsigned int animation = 0;
    if (!object)
        ReportScriptError("The function 'Obj::GetAnim' called for an uninitialized or invalid object.");
    else if (object->TargetAnim >= 0)
        animation = static_cast<unsigned int>(object->TargetAnim) + 1;
    stack.Push(animation);
    return 0;
}

void InitializeEntryMarkerBankA()
{
    InitializeEntryMarkers(g_commandObjectOnlySignature, g_entryMarkerBankAHeaderSentinel, g_entryMarkerBankAEntries);
}

void InitializeEntryMarkerBankB()
{
    InitializeEntryMarkers(g_commandObjectPointSignature, g_entryMarkerBankBHeaderSentinel, g_entryMarkerBankBEntries);
}

void InitializeEntryMarkerBankC()
{
    InitializeEntryMarkers(g_commandObjectTargetSignature, g_entryMarkerBankCHeaderSentinel, g_entryMarkerBankCEntries);
}

void InitializeEntryMarkerBankD()
{
    InitializeEntryMarkers(g_commandObjectItemTargetSignature, g_entryMarkerBankDHeaderSentinel, g_entryMarkerBankDEntries);
}

void InitializeEntryMarkerBankE()
{
    InitializeEntryMarkers(g_commandObjectItemPointSignature, g_entryMarkerBankEHeaderSentinel, g_entryMarkerBankEEntries);
}

void InitializeEntryMarkerBankF()
{
    InitializeEntryMarkers(g_commandObjectListPointSignature, g_entryMarkerBankFHeaderSentinel, g_entryMarkerBankFEntries);
}

int Script_Obj_AddCommand(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    unsigned int insertAfterCurrent = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::AddCommand called for invalid object");
    }
    else if (g_editorMode == 0)
    {
        CVXCmd* command = DispatchCommandBySignatureType(object, commandName->text, NoCommandTarget);
        if (!command)
        {
            ReportScriptError("AddCommand: This object does not have a '%s' command! Command not added.\n",
                              commandName->text);
        }
        else
        {
            object->AddCommand(command, insertAfterCurrent);
        }
    }
    ReleaseScriptString(commandName);
    return 0;
}

int Script_Obj_SetCommand(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::SetCommand called for invalid object");
    }
    else if (!g_editorMode)
    {
        object->ClearCommands(false);
        CVXCmd* command = DispatchCommandBySignatureType(object, name->text, NoCommandTarget);
        if (!command)
        {
            ReportScriptError("SetCommand: This object does not have a '%s' command! Command not added.\n",
                              name->text);
            ReleaseScriptString(name);
            return 0;
        }
        object->AddCommand(command, 0);
        object->RemoveCommand(0);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_AddCommand_2(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    ScriptString* name = stack.PopString();
    unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::AddCommand called for invalid object");
    }
    else if (!g_editorMode)
    {
        CVXCmd* command = DispatchCommandBySignatureType(object, name->text, PositionCommandTarget,
                                                        position.x, position.y);
        if (!command)
        {
            ReportScriptError("AddCommand: This object does not have a '%s' command! Command not added.\n",
                              name->text);
            ReleaseScriptString(name);
            return 0;
        }
        object->AddCommand(command, insertAfterCurrent);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_SetCommand_2(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::SetCommand called for invalid object");
    }
    else if (!g_editorMode)
    {
        object->ClearCommands(false);
        CVXCmd* command = DispatchCommandBySignatureType(object, name->text, PositionCommandTarget,
                                                        position.x, position.y);
        if (!command)
        {
            ReportScriptError("AddCommand: This object does not have a '%s' command! Command not added.\n",
                              name->text);
            ReleaseScriptString(name);
            return 0;
        }
        object->AddCommand(command, 0);
        object->RemoveCommand(0);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_AddCommand_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* name = stack.PopString();
    unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::AddCommand called for invalid object");
    }
    else
    {
        ResolveHandle(ReferenceToken(target));
        if (!g_editorMode)
        {
            CVXCmd* command = DispatchCommandBySignatureType(object, name->text, ObjectCommandTarget, target);
            if (!command)
            {
                ReportScriptError("AddCommand: This object does not have a '%s' command! Command not added.\n",
                                  name->text);
            }
            else
            {
                object->AddCommand(command, insertAfterCurrent);
            }
        }
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_SetCommand_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("ObjSetCommand called for invalid object");
    }
    else
    {
        ResolveHandle(ReferenceToken(target));
        if (!g_editorMode)
        {
            object->ClearCommands(false);
            CVXCmd* command = DispatchCommandBySignatureType(object, name->text, ObjectCommandTarget, target);
            if (!command)
            {
                ReportScriptError("SetCommand: This object does not have a '%s' command! Command not added.\n",
                                  name->text);
                ReleaseScriptString(name);
                return 0;
            }
            object->AddCommand(command, 0);
            object->RemoveCommand(0);
        }
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_ExecDefaultCmd(ScriptStack& stack)
{
    unsigned char scriptFlag = stack.Pop<unsigned char>();
    unsigned int queueFlags = stack.Pop<unsigned char>();
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    Point32 position = stack.Pop<Point32>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::ExecDefaultCmd' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::ExecDefaultCmd' called for a dead object");
        return 0;
    }
    unsigned short targetId = target ? static_cast<unsigned short>(target->Handle) : 0xffff;
    ScriptObjectList selection;
    selection.objectIds.push_back(object->Handle);
    ExecuteObjectListDefaultCommand(&selection, &position, &targetId, &queueFlags, &scriptFlag,
                                    object->player->playerIndex);
    return 0;
}

int Script_Obj_ExecCmd(ScriptStack& stack)
{
    unsigned int queueFlags = stack.Pop<unsigned char>();
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    Point32 position = stack.Pop<Point32>();
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::ExecCmd' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::ExecCmd' called for a dead object");
        return 0;
    }
    CommandDefinition* command = g_commandCatalog->FindCommandByName(name->text);
    if (!command)
    {
        ReportScriptError("Invalid command '%s' for script function 'ExecCmd'", name->text);
        ReleaseScriptString(name);
        return 0;
    }
    ScriptObjectList selection;
    selection.objectIds.push_back(object->Handle);
    g_commandObjectCenterX = object->position.x;
    g_commandObjectCenterY = object->position.y;
    unsigned char scriptFlag = 0;
    ExecuteObjectListCommand(&selection, command, &position, &target.handle, &queueFlags, &scriptFlag,
                             object->player->playerIndex);
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_ClearCommands(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::ClearCommands' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::ClearCommands' called for a dead object");
        return 0;
    }
    if (!g_editorMode)
    {
        object->ClearCommands(false);
    }
    return 0;
}

int Script_Obj_CmdCount(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::CmdCount' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::CmdCount' called for a dead object");
        return 0;
    }
    stack.Push<unsigned int>(object->commands.size());
    return 0;
}

int Script_Obj_CmdCount_2(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    int count = 0;
    if (!object)
    {
        ReportScriptError("The function 'Obj::CmdCount' called for an uninitialized or invalid object.");
    }
    else
    {
        for (auto command = object->commands.rbegin(); command != object->commands.rend(); ++command)
        {
            if (!*command || !(*command)->command)
                continue;

            const char* name = (*command)->command->name.data();
            if (name && strcmp(name, commandName->text) == 0)
                ++count;
        }
    }
    ReleaseScriptString(commandName);
    stack.Push(count);
    return 0;
}

int Script_Obj_KillCommand(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::KillCommand' called for an uninitialized or invalid object.");
    }
    else if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::KillCommand' called for a dead object");
    }
    else if (g_editorMode == 0)
    {
        object->RemoveCommand(0);
    }
    return 0;
}

int Script_Obj_DistTo(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::DistTo' called for an uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    const unsigned int distance = IntegerSquareRoot(ScriptSquaredDistance(object->position, target));
    stack.Push(distance - static_cast<unsigned int>(object->definition->stepLength));
    return 0;
}

int Script_Obj_DistTo_2(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Obj::DistTo' is uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    if (!object)
    {
        ReportScriptError("The function 'Obj::DistTo' called for an uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    const unsigned int distance = IntegerSquareRoot(ScriptSquaredDistance(object->position, target->position));
    stack.Push(distance - static_cast<unsigned int>(object->definition->stepLength)
                        - static_cast<unsigned int>(target->definition->stepLength));
    return 0;
}

int Script_Obj_IsEnemy(ScriptStack& stack)
{
    CVXScriptObj* other = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!other)
    {
        ReportScriptError("Parameter #1 in function 'Obj::IsEnemy' is uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    if (!object)
    {
        ReportScriptError("The function 'Obj::IsEnemy' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push((object->player->diplomacyFlags[other->player->playerIndex] & 1u) == 0);
    return 0;
}

int Script_Obj_radius(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::radius' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    stack.Push(object->definition->stepLength);
    return 0;
}

int Script_Obj_AsUnit(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object && (object->dwFlags & UnitKindFlag) != 0)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsBuilding(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object && (object->dwFlags & BuildingKindFlag) != 0)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsHero(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object && (object->dwFlags & HeroKindFlag) != 0)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsDruid(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXScriptObj>();
    CVXDruid* converted = object ? static_cast<CVXDruid*>(object->CastTo(g_cvxDruidClassName)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsGhost(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXScriptObj>();
    CVXGhost* converted = object ? static_cast<CVXGhost*>(object->CastTo(g_cvxGhostClassName)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsCatapult(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXScriptObj>();
    CVXCatapult* converted = object ? static_cast<CVXCatapult*>(object->CastTo(g_cvxCatapultClassName)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsWagon(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXScriptObj>();
    CVXWagon* converted = object ? static_cast<CVXWagon*>(object->CastTo(g_cvxWagonClassName)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsItemHolder(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXScriptObj>();
    CVXItemHolder* converted = object ? static_cast<CVXItemHolder*>(object->CastTo(g_cvxItemHolderClassName)) : nullptr;
    if (converted)
        stack.PushHandle(converted->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Obj_AsBarrack(ScriptStack& stack)
{
    return PushObjectAsClass(stack, g_cvxBarrackClassName);
}

int Script_Obj_AsSacrifice(ScriptStack& stack)
{
    return PushObjectAsClass(stack, g_cvxSacrificeClassName);
}

int Script_Obj_AsShip(ScriptStack& stack)
{
    return PushObjectAsClass(stack, g_cvxShipClassName);
}

int Script_Obj_AsFlying(ScriptStack& stack)
{
    return PushObjectAsClass(stack, g_cvxFlyingUnitClassName);
}

int Script_GetClassRace(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    int race = -1;
    const auto found = g_objectClassRegistry->classes.find(stl::string(name->text));
    if (found == g_objectClassRegistry->classes.end() || !found->second)
        ReportScriptError("GetClassRace called for invalid class with name: %s", name->text);
    else
        race = found->second->extensionWord;
    stack.Push(race);
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_raceStr(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::raceStr' called for an uninitialized or invalid object.");
        PushScriptText(stack, kEmptyTextLiteral);
        return 0;
    }
    PushScriptText(stack, SelectRaceName(object->definition->extensionWord));
    return 0;
}

int Script_Obj_raceStrPref(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::raceStr' called for an uninitialized or invalid object.");
        PushScriptText(stack, kEmptyTextLiteral);
        return 0;
    }
    PushScriptText(stack, SelectRacePrefix(object->definition->extensionWord));
    return 0;
}

int Script_Obj_raceStrPrefLow(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::raceStr' called for an uninitialized or invalid object.");
        PushScriptText(stack, kEmptyTextLiteral);
        return 0;
    }
    PushScriptText(stack, SelectRaceLowercasePrefix(object->definition->extensionWord));
    return 0;
}

int Script_GetRaceStr(ScriptStack& stack)
{
    unsigned int race = stack.Pop<unsigned int>();
    PushScriptText(stack, SelectRaceName(race));
    return 0;
}

int Script_GetRaceStrPref(ScriptStack& stack, ...)
{
    PushScriptText(stack, GetRacePrefix(stack.Pop<int>()));
    return 0;
}

int Script_GetRaceStrPrefLow(ScriptStack& stack, ...)
{
    PushScriptText(stack, GetLowercaseRacePrefix(stack.Pop<int>()));
    return 0;
}

int TestScriptObjectReference(ScriptStack& stack)
{
    return stack.PopObject<CVXMapObj>() != nullptr;
}

int Script_Obj_IsAlive(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    stack.Push<bool>(object && object->IsDead() == 0);
    return 0;
}

int Script_Obj_IsDead(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    stack.Push<bool>(!object || object->IsDead() != 0);
    return 0;
}

int Script_Obj_IsValidCaptureTarget(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    bool valid = false;
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Obj::IsValidCaptureTarget' is uninitialized or invalid object.");
    }
    else if (!object)
    {
        ReportScriptError("The function 'Obj::IsValidCaptureTarget' called for an uninitialized or invalid object.");
    }
    else if (GetScriptClass(object)->IsDerivedFromName("Military"))
    {
        CVXBuilding* building = (target->dwFlags & kBuildingFlag) ? static_cast<CVXBuilding*>(target) : nullptr;
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (settlement->canBeCaptured)
        {
            ScriptClassDefinition* definition = GetScriptClass(target);
            int isBuilding = definition->IsDerivedFromName("Building");
            if (!definition->IsDerivedFromName("Tower") &&
                !definition->IsDerivedFromName("Wall") &&
                !definition->IsDerivedFromName("Gate") &&
                !definition->IsDerivedFromName("Catapult"))
            {
                valid = isBuilding != 0;
            }
        }
    }
    stack.Push(valid);
    return 0;
}

int Script_Obj_IsValidTarget(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!target)
    {
        stack.Push(false);
        return 0;
    }
    if (!object)
    {
        ReportScriptError("The function 'Unit::IsValidTarget' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push(object->CanAttackTarget(target) != 0);
    return 0;
}

int Script_Obj_CanAttack(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* attacker = stack.PopObject<CVXScriptObj>();
    bool canAttack = false;
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Unit::CanAttack' is uninitialized or invalid object.");
    }
    else if (target->IsDead())
    {
        ReportScriptError("Parameter #1 refers to dead object in function \"Unit::CanAttack\"");
    }
    else if (!attacker)
    {
        ReportScriptError("The function 'Unit::CanAttack' called for an uninitialized or invalid object.");
    }
    else if (attacker->IsDead())
    {
        ReportScriptError("The function 'Unit::CanAttack' called for a dead object");
    }
    else if (attacker->CanAttackTarget(target) && !(target->dwFlags & kAttackRangeExcludedFlag))
    {
        unsigned int dx = static_cast<unsigned int>(attacker->position.x) - target->position.x;
        unsigned int dy = static_cast<unsigned int>(attacker->position.y) - target->position.y;
        unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
        int gap = static_cast<int>(distance - attacker->definition->stepLength - target->definition->stepLength);
        canAttack = attacker->minrange <= gap && gap <= attacker->range;
    }
    stack.Push(canAttack);
    return 0;
}

int Script_Obj_Clear(ScriptStack& stack)
{
    ScriptObjectReference* reference = stack.PopObject<ScriptObjectReference>();
    reference->handle = kNullObjectHandle;
    reference->offset = 0;
    return 0;
}

int Script_Equal(ScriptStack& stack)
{
    ScriptObjectReference right = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference left = stack.Pop<ScriptObjectReference>();
    stack.Push(left.handle == right.handle && left.offset == right.offset);
    return 0;
}

int Script_NotEqual(ScriptStack& stack)
{
    ScriptObjectReference right = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference left = stack.Pop<ScriptObjectReference>();
    stack.Push(left.handle != right.handle || left.offset != right.offset);
    return 0;
}

int Script_Obj_Erase(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Erase' called for an uninitialized or invalid object.");
        return 0;
    }
    object->Destroy();
    return 0;
}

int Script_Obj_player(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::GetPlayer' called for an uninitialized or invalid object.");
        stack.Push(-1);
        return 0;
    }
    stack.Push(object->player->playerIndex + 1);
    return 0;
}

int Script_Obj_SetPlayer(ScriptStack& stack)
{
    int player = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetPlayer' called for an uninitialized or invalid object.");
        return 0;
    }
    unsigned int playerIndex = static_cast<unsigned int>(player) - 1;
    if (playerIndex < kPlayerCount)
    {
        object->SetPlayer(static_cast<int>(playerIndex));
    }
    else
    {
        ReportScriptError("Invalid player for function 'Obj::SetPlayer'. The value should be between 1 and 16!");
    }
    return 0;
}

int Script_Obj_SetSight(ScriptStack& stack)
{
    int sight = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetSight' called for an uninitialized or invalid object.");
        return 0;
    }
    if (sight < kMinimumSight)
    {
        ReportScriptError("Obj::SetSight: Sight must no smaller than 100");
        return 0;
    }
    if (sight > kMaximumSight)
    {
        ReportScriptError("Obj::SetSight: Sight must no greater than 1024");
        return 0;
    }
    if (object->sight < sight &&
        (object->position.x != g_invalidPosition.x || object->position.y != kInvalidPositionY))
    {
        g_world->explorationMap->ExploreCircle(
            object->position.x, object->position.y, sight, object->player->explorationMask);
    }
    object->sight = sight;
    return 0;
}

int Script_Obj_Damage(ScriptStack& stack)
{
    int damage = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Damage' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    if (damage < 0)
    {
        ReportScriptError("Negative damage in function 'Obj::Damage'");
        stack.Push(false);
        return 0;
    }
    CObject* classObject = object;
    if (classObject)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(classObject->CastTo(g_buildingClassName));
        if (building)
        {
            DistributeBuildingFireSmoke(building, damage);
        }
    }
    stack.Push(object->ApplyDamage(damage) != 0);
    return 0;
}

int Script_Obj_Heal(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Heal' called for an uninitialized or invalid object.");
        return 0;
    }
    if (amount < 0)
    {
        ReportScriptError("Negative heal in function 'Obj::Heal'");
        return 0;
    }
    int health = static_cast<int>(static_cast<unsigned int>(object->health) + static_cast<unsigned int>(amount));
    if (object->maxhealth < health)
    {
        health = object->maxhealth;
    }
    object->SetHealth(health);
    return 0;
}

int Script_Obj_CmdDisable(ScriptStack& stack)
{
    ScriptString* command = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::DisableCmd' called for an uninitialized or invalid object.");
    }
    else
    {
        int commandId = g_commandCatalog->GetCommandIndex(command->text);
        if (commandId >= 0)
        {
            object->DisableCommand(commandId);
        }
    }
    ReleaseScriptString(command);
    return 0;
}

int Script_Obj_CmdEnable(ScriptStack& stack)
{
    ScriptString* command = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::EnableCmd' called for an uninitialized or invalid object.");
    }
    else
    {
        int commandId = g_commandCatalog->GetCommandIndex(command->text);
        if (commandId >= 0)
        {
            object->EnableCommand(commandId);
        }
    }
    ReleaseScriptString(command);
    return 0;
}

int Script_Obj_SetMessengerStatus(ScriptStack& stack)
{
    const unsigned char enabled = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetMessengerStatus' called for an uninitialized or invalid object.");
        return 0;
    }
    if (enabled)
    {
        object->dwFlags |= Messenger;
        if (object->spatialCell)
            object->spatialCell->objectFlags |= Messenger;
    }
    else
    {
        object->dwFlags &= ~Messenger;
        if (object->spatialCell)
            RecalculateSpatialCellFlags(object->spatialCell);
    }
    return 0;
}

int Script_Obj_SetVisible(ScriptStack& stack)
{
    const unsigned char visible = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object)
        object->SetVisible(visible);
    else
        ReportScriptError("The function 'Obj::SetVisible' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Obj_IsVisible(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::IsVisible' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>((object->dwFlags & HiddenFromUnconditionalVisibility) == 0);
    return 0;
}

int Script_Obj_CanSee(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXScriptObj* observer = stack.PopObject<CVXScriptObj>();
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Obj::CanSee' is uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    const unsigned int flags = target->dwFlags;
    const bool canSee = !(flags & HiddenFromUnconditionalVisibility) ||
        (observer->player->visibilityMask & flags & PlayerVisibilityMask) != 0;
    stack.Push(canSee);
    return 0;
}

int Script_Obj_PlaySound(ScriptStack& stack)
{
    ScriptString* sound = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object)
        object->PlaySoundIfVisible(sound->text);
    else
        ReportScriptError("The function 'Obj::PlaySound(str)' called for an uninitialized or invalid object.");
    ReleaseScriptString(sound);
    return 0;
}

int Script_Obj_pr(ScriptStack& stack)
{
    ScriptString* text = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
        ReportScriptError("The function 'Obj::pr(str)' called for an uninitialized or invalid object.");
    else if (object->debugGeneration == g_debugGeneration)
        PrintConsoleFormatted(g_game->console, "%s", text->text);
    ReleaseScriptString(text);
    return 0;
}

int Script_Obj_pr_2(ScriptStack& stack)
{
    const int value = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::pr(int)' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->debugGeneration == g_debugGeneration)
        PrintConsoleFormatted(g_game->console, "%d", value);
    return 0;
}

int Script_Obj_pr_3(ScriptStack& stack)
{
    const ScriptObjectReference value = stack.Pop<ScriptObjectReference>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::pr(handle)' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->debugGeneration == g_debugGeneration)
    {
        const unsigned int lookupKey = value.handle | (value.offset << 16);
        PrintConsoleFormatted(g_game->console, "(h:%d,o:%d)", lookupKey, value.offset);
    }
    return 0;
}

int Script_Obj_SetDebug(ScriptStack& stack)
{
    const unsigned char enabled = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object)
        object->SetDebug(enabled);
    else
        ReportScriptError("The function 'Obj::SetDebug' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Obj_GetDebug(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::GetDebug' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>(object->debugGeneration == g_debugGeneration);
    return 0;
}

int Script_ClearDebug(ScriptStack& stack)
{
    ++g_debugGeneration;
    return 0;
}

int Script_Place(ScriptStack& stack)
{
    const int player = stack.Pop<int>();
    Point32 position = stack.Pop<Point32>();
    ScriptString* className = stack.PopString();
    if (player < 1 || player > 16)
    {
        ReportScriptError("Function \"Place\": Player number should be between 1 and 16");
        stack.PushNullObject();
        ReleaseScriptString(className);
        return 0;
    }
    if (!IsPlacementPositionValid(position, g_world->bounds))
    {
        ReportScriptError("Function Place used with invalid position");
        stack.PushNullObject();
        ReleaseScriptString(className);
        return 0;
    }
    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName(className->text, &created);
    if (!created)
    {
        ReportScriptError("Could not find class named '%s' in function 'Place'. Check the spelling.", className->text);
        stack.PushNullObject();
        ReleaseScriptString(className);
        return 0;
    }
    CVXScriptObj* object = static_cast<CVXScriptObj*>(created->CastTo(g_scriptObjClassName));
    if (!object)
    {
        created->SetPosition(&position, 1, 1);
        stack.PushNullObject();
        ReleaseScriptString(className);
        return 0;
    }
    object->SetPlayer(player - 1);
    object->SetPosition(&position, 1, 1);
    stack.PushHandle(object->Handle);
    if (object->CastTo(g_unitClassName) && object->position.x >= 0)
        RegisterUnitWithAI(static_cast<CVXUnit*>(object->CastTo(g_unitClassName)));
    ReleaseScriptString(className);
    return 0;
}

int Script_PlaceInHolder(ScriptStack& stack)
{
    const int player = stack.Pop<int>();
    ScriptString* settlementName = stack.PopString();
    ScriptString* className = stack.PopString();
    stack.PushHandle(PlaceUnitInNamedHolder(player, settlementName->text, className->text));
    ReleaseScriptString(className);
    ReleaseScriptString(settlementName);
    return 0;
}

int Script_PlaceEx(ScriptStack& stack)
{
    int player = stack.Pop<int>();
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    ScriptString* className = stack.PopString();

    CVXMapObj* object;
    g_objectClassRegistry->CreateObjectByName(className->text, &object);
    if (!object)
    {
        PrintConsoleFormatted(g_game->console, "PlaceEx cannot create object '%s'!", className->text);
        stack.PushNullObject();
        ReleaseScriptString(className);
        return 0;
    }

    CVXScriptObj* scriptObject = ToScriptObject(object);
    const Rect32& bounds = g_world->bounds;
    Point32 position;
    position.x = Clamp(x, bounds.left + PlacementMargin, bounds.right - PlacementMargin);
    position.y = Clamp(y, bounds.top + PlacementMargin, bounds.bottom - PlacementMargin);
    if (scriptObject)
    {
        scriptObject->SetPlayer(player - 1);
        scriptObject->SetPosition(&position, 1, 1);
        stack.PushHandle(scriptObject->Handle);
        RegisterIfPlacedUnit(scriptObject);
    }
    else
    {
        PrintConsoleFormatted(g_game->console, "MapObj created (%s)", className->text);
        object->SetPosition(&position, 1, 1);
        stack.PushNullObject();
    }
    ReleaseScriptString(className);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 86 of 253 trials agree. First difference: original makes 4 calls, rebuilt 3; the original also calls 10026600). The game runs the original machine code for this function.
int Script_PlaceBlockEx(ScriptStack& stack)
{
    int deltaY = stack.Pop<int>();
    int deltaX = stack.Pop<int>();
    int rows = stack.Pop<int>();
    int columns = stack.Pop<int>();
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    int player = stack.Pop<int>();
    ScriptString* className = stack.PopString();
    CVXMapObj* object;
    for (int column = 0; column < columns; ++column, x += deltaX)
    {
        int currentY = y;
        for (int row = 0; row < rows; ++row, currentY += deltaY)
        {
            const char* error = g_objectClassRegistry->CreateObjectByName(className->text, &object);
            if (error || !object || !object->GetSelectionClass()->GetEntityResource())
            {
                LogPlacementFailure(className->text);
                delete object;
                ReleaseScriptString(className);
                return 0;
            }
            CVXScriptObj* scriptObject = GetPlacedScriptObject(object);
            if (scriptObject)
            {
                PlaceScriptObject(scriptObject, player - 1, x, currentY);
            }
        }
    }
    ReleaseScriptString(className);
    return 0;
}

int Script_PlaceBlockEx_2(ScriptStack& stack)
{
    ScriptString* groupName = stack.PopString();
    int deltaY = stack.Pop<int>();
    int deltaX = stack.Pop<int>();
    int rows = stack.Pop<int>();
    int columns = stack.Pop<int>();
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    int player = stack.Pop<int>();
    ScriptString* className = stack.PopString();
    CVXGroupQuery* group = FindOrCreatePlacementGroup(groupName->text);
    ReleaseScriptString(groupName);
    for (int column = 0; column < columns; ++column, x += deltaX)
    {
        int currentY = y;
        for (int row = 0; row < rows; ++row, currentY += deltaY)
        {
            CVXMapObj* object = nullptr;
            const char* error = g_objectClassRegistry->CreateObjectByName(className->text, &object);
            if (error || !object || !object->definition->GetEntityResource())
            {
                LogPlacementFailureCreatingLogger(className->text);
                delete object;
                ReleaseScriptString(className);
                return 0;
            }
            CVXScriptObj* scriptObject = GetPlacedScriptObject(object);
            if (scriptObject)
            {
                PlaceScriptObjectWithDirectRegistration(scriptObject, player - 1, x, currentY);
                group->AddObject(scriptObject);
            }
        }
    }
    ReleaseScriptString(className);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 72 of 269 trials agree. First difference: original makes 5 calls, rebuilt 1; the original also calls 1002e100). The game runs the original machine code for this function.
void CreateAndPlaceObject(unsigned short* resultId, int playerIndex, int x, int y, const char* className)
{
    CVXMapObj* object;
    g_objectClassRegistry->CreateObjectByName(className, &object);
    if (object)
    {
        CVXScriptObj* scriptObject = GetPlacedScriptObject(object);
        Point32 position = {x, y};
        if (scriptObject)
        {
            scriptObject->SetPlayer(playerIndex);
            scriptObject->SetPosition(&position, 1, 1);
            RegisterPlacedUnit(scriptObject);
            *resultId = scriptObject->Handle;
            return;
        }
        object->SetPosition(&position, 1, 1);
    }
    *resultId = InvalidObjectHandle;
}

int Script_Summon(ScriptStack& stack)
{
    unsigned int player = stack.Pop<unsigned int>();
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    ScriptString* className = stack.PopString();
    CVXCmdSummonObject* command = new CVXCmdSummonObject;
    command->Submit(g_game->currentPlayer);
    command->playerIndex = player - 1;
    command->position.x = x;
    command->position.y = y;
    command->className = className->text;
    g_game->EnqueueLocalCommand(command);
    ReleaseScriptString(className);
    return 0;
}

int Script_Obj_class(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    const char* className = kEmptyTextLiteral;
    if (object)
    {
        className = object->definition->className.c_str();
    }
    else
    {
        ReportScriptError("The function 'Obj::class' called for an uninitialized or invalid object.");
    }
    stack.Push(CreateScriptString(className));
    stack.PushCleanupRecord(ScriptStringValueType);
    return 0;
}

int Script_Obj_command(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* command = kEmptyTextLiteral;
    if (object)
    {
        command = object->method.c_str();
    }
    else
    {
        ReportScriptError("The function 'Obj::command' called for an uninitialized or invalid object.");
    }
    stack.Push(CreateScriptString(command));
    stack.PushCleanupRecord(ScriptStringValueType);
    return 0;
}

int Script_Obj_command_2(ScriptStack& stack)
{
    unsigned int index = stack.Pop<unsigned int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* text = kEmptyTextLiteral;
    if (!object)
    {
        ReportScriptError("The function 'Obj::command' called for an uninitialized or invalid object.");
    }
    else if (index < object->commands.size())
    {
        text = object->commands[index]->method.c_str();
    }
    PushScriptText(stack, text);
    return 0;
}

int Script_Obj_damage_type(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::damage_type' called for an uninitialized or invalid object.");
        stack.Push(kInvalidObjectDamageType);
        return 0;
    }
    stack.Push(object->definition->attackMode);
    return 0;
}

int Script_Obj_IsInGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::IsInGroup' called for an uninitialized or invalid object.");
        stack.Push(false);
        ReleaseScriptString(name);
        return 0;
    }

    CVXGroupQuery* group;
    bool contains = false;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(name->text, name->text + strlen(name->text))) == 0)
        contains = group->ContainsResultObject(object) != 0;
    stack.Push(contains);
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_AddToGroup(ScriptStack& stack)
{
    ScriptString* groupName = stack.PopString();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::AddToGroup(by name)' called for an uninitialized or invalid object.");
        ReleaseScriptString(groupName);
        return 0;
    }

    CVXGroupQuery* group = nullptr;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(groupName->text)))
    {
        group = new CVXGroupQuery();
        group->Initialize();
        g_groupQueryNameRegistry->RegisterName(group, stl::string(groupName->text));
    }
    group->AddObject(object);
    ReleaseScriptString(groupName);
    return 0;
}

int Script_Obj_RemoveFromGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::RemoveFromGroup(by name)' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        return 0;
    }

    CVXGroupQuery* group;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(name->text, name->text + strlen(name->text))) == 0)
        group->RemoveObject(object);
    else
        ReportScriptError("The group %s is empty. Check the spelling!", name->text);
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_SetName(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object)
        object->SetName(name->text);
    else
        ReportScriptError("The function 'Obj::SetName' called for an uninitialized or invalid object.");
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_SetPos(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetPos' called for an uninitialized or invalid object.");
        return 0;
    }

    ConstrainScriptPosition(position);
    object->StopAnimation();
    object->SetPosition(&position, 1, 1);
    object->action = 0;
    if (object->dwFlags & kUnitObjectFlag)
        static_cast<CVXUnit*>(object)->SetPath(nullptr);
    ScriptExecutionState* state = object->GetScriptThreadState(0);
    if (static_cast<void*>(g_scriptVM) != static_cast<void*>(state->context))
        object->ClearCommands(true);
    return 0;
}

int Script_Obj_SetPosSimple(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetPosSimple' called for an uninitialized or invalid object.");
        return 0;
    }
    ConstrainScriptPosition(position);
    object->SetPosition(&position, 1, 1);
    return 0;
}

int Script_Obj_SetBlind(ScriptStack& stack)
{
    bool blind = stack.Pop<unsigned char>() != 0;
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Unit::SetBlind' called for an uninitialized or invalid object.");
        return 0;
    }
    if (blind)
    {
        object->dwFlags |= kBlindObjectFlag;
        if (object->spatialCell)
            object->spatialCell->objectFlags |= kBlindObjectFlag;
    }
    else
    {
        object->dwFlags &= ~kBlindObjectFlag;
        if (object->spatialCell)
            RecalculateSpatialCellFlags(object->spatialCell);
    }
    return 0;
}

int Script_Obj_Face(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Face' called for an uninitialized or invalid object.");
        return 0;
    }

    object->StopAnimation();
    object->FacePoint(point);
    ScriptExecutionState* state = object->GetScriptThreadState(0);
    if (static_cast<void*>(g_scriptVM) != state->context)
    {
        object->ClearCommands(true);
    }
    return 0;
}

int Script_Obj_ProgressWithDuration(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool enabled = arguments.Pop<unsigned char>() != 0;
    const unsigned int duration = arguments.Pop<unsigned int>();
    CVXScriptObj* object = arguments.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Progress' called for an uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }

    if (enabled)
    {
        object->progressstarttime = g_game->commandTime;
        *g_scriptYieldDelay = duration;
        object->progressfinishtime = *g_scriptYieldDelay + object->progressstarttime;
        return 1;
    }

    object->progressfinishtime = kInactiveProgressEnd;
    object->progressstarttime = g_game->commandTime;
    stack = arguments;
    return 0;
}

int Script_Obj_Progress(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool enabled = arguments.Pop<unsigned char>() != 0;
    CVXScriptObj* object = arguments.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Progress' called for an uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::Progress' called for a dead object");
        return 0;
    }

    if (enabled)
    {
        if (object->commands[0]->command)
        {
            *g_scriptYieldDelay = object->commands[0]->command->option;
        }
        if (*g_scriptYieldDelay)
        {
            object->progressstarttime = g_game->commandTime;
            object->progressfinishtime = *g_scriptYieldDelay + object->progressstarttime;
            return 1;
        }
    }
    else
    {
        object->progressfinishtime = kInactiveProgressEnd;
        object->progressstarttime = g_game->commandTime;
    }
    stack = arguments;
    return 0;
}

int Script_Obj_GetDir(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::GetDir' called for an uninitialized or invalid object.");
        stack.Push(Point32{0, 1});
        return 0;
    }

    stack.Push(object->direction);
    return 0;
}

int Script_Obj_cmddelay(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::cmddelay' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    const CommandDefinition* command = object->commands[0]->command;
    stack.Push<int>(command ? static_cast<int>(command->option) : 0);
    return 0;
}

int Script_Obj_name(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* text = kEmptyTextLiteral;
    if (!object)
    {
        ReportScriptError("The function 'Obj::name' called for an uninitialized or invalid object.");
    }
    else
    {
        void* namedQuery = ResolveHandle(object->name);
        if (namedQuery)
        {
            GroupQueryNameRegistry& registry = *g_namedObjectQueryRegistry;
            stl::multimap<stl::string, CVXGroupQuery*>& queries =
                registry.registryMode ? registry.queries : registry.secondaryQueries;
            stl::multimap<stl::string, CVXGroupQuery*>::iterator position = queries.begin();
            for (; position != queries.end(); ++position)
            {
                if (position->second == namedQuery)
                    break;
            }
            const char* name = position == queries.end() ? g_fallbackNameStringBegin.c_str() : position->first.c_str();
            if (name)
                text = name;
        }
    }
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(kScriptStringCleanupType);
    return 0;
}

int Script_Obj_IsWaterUnit(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("Obj::IsWaterUnit called for invalid object");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(object->definition->usesWaterApproach != 0);
    return 0;
}

int Script_Obj_RemoveFromAllGroups(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::RemoveFromAllGroups' called for an uninitialized or invalid object.");
        return 0;
    }

    stl::list<CVXGroupQuery*> groups;
    GroupQueryNameRegistry* registry = g_groupQueryNameRegistry;
    const auto& queries = registry->registryMode ? registry->queries : registry->secondaryQueries;
    for (const auto& entry : queries)
    {
        groups.push_back(entry.second);
    }
    groups.sort();
    groups.unique();
    for (CVXGroupQuery* group : groups)
    {
        group->RemoveObject(object);
    }
    return 0;
}

int Script_Obj_SetCmdEnable(ScriptStack& stack)
{
    unsigned char enabled = stack.Pop<unsigned char>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::SetCmdEnable' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::SetCmdEnable' called for a dead object");
        return 0;
    }

    object->cmdenabled = enabled;
    return 0;
}

int Script_Obj_GetCmdEnable(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::GetCmdEnable' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::GetCmdEnable' called for a dead object");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(object->cmdenabled != 0);
    return 0;
}

int Script_Obj_IsHeirOf(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::IsHeirOf' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    const bool isHeir = object->definition->IsDerivedFromName(name->text) != 0;
    ReleaseScriptString(name);
    stack.Push(isHeir);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 103 of 142 trials agree. First difference: memory at 0x10: original leaves 0x00000000, rebuilt leaves 0x00000017). The game runs the original machine code for this function.
int Script_Obj_AddToStoreBin(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    stl::deque<unsigned short>& handles = g_scriptObjectStoreBin_8c6b30;
    for (auto position = handles.begin(); position != handles.end();)
    {
        CVXScriptObj* stored = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (stored && !stored->IsDead())
            ++position;
        else
            position = handles.erase(position);
    }

    unsigned short handle = object->Handle;
    if (stl::find(handles.begin(), handles.end(), handle) == handles.end())
    {
        unsigned short newHandle = object->Handle;
        handles.push_back(newHandle);
    }
    return 0;
}

int Script_Obj_RemoveFromStoreBin(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    stl::deque<unsigned short>& handles = g_scriptObjectStoreBin.objectIds;
    const unsigned short handle = object->Handle;
    stl::deque<unsigned short>::iterator entry = FindHandle(handles.begin(), handles.end(), handle);
    if (entry != handles.end())
        handles.erase(entry, entry + 1);
    RemoveInvalidStoreBinObjects();
    return 0;
}

int Script_Obj_IsInState(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    stack.Push<bool>(object->IsAnimationFinished() != 0);
    return 0;
}

int Script_Obj_posRH(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        stack.Push(Point32(0, 0));
        return 0;
    }
    Point32 position;
    stack.Push(*object->GetTargetPosition(&position));
    return 0;
}

int Script_Obj_ClipDestToMap(ScriptStack& stack)
{
    Point32 destination = stack.Pop<Point32>();
    stack.PopObject<CVXMapObj>();
    const Rect32& bounds = g_world->bounds;
    if (destination.x < bounds.left)
        destination.x = bounds.left;
    if (destination.x > bounds.right)
        destination.x = bounds.right;
    if (destination.y < bounds.top)
        destination.y = bounds.top;
    if (destination.y > bounds.bottom)
        destination.y = bounds.bottom;
    stack.Push(destination);
    return 0;
}

int Script_Obj_race(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'scObjRace' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(static_cast<int>(object->definition->extensionWord));
    return 0;
}

int Script_Obj_health(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjHealth' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->health);
    return 0;
}

int Script_Obj_maxhealth(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjMaxHealth' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->maxhealth);
    return 0;
}

int Script_Obj_defense_slash(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjMeleeDefense' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->defensemelee);
    return 0;
}

int Script_Obj_defense_pierce(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjRangeDefense' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->defenserange);
    return 0;
}

int Script_Obj_sight(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjSight' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->sight);
    return 0;
}

int Script_Obj_pos(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjPos' called for an uninitialized or invalid object.");
        stack.Push(Point32(0, 0));
        return 0;
    }
    stack.Push(object->position);
    return 0;
}

int Script_Obj_minattack(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjMinAttack' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->minattack);
    return 0;
}

int Script_Obj_maxattack(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjMaxAttack' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push(object->maxattack);
    return 0;
}

int Script_Obj_range(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjRange' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push<int>(object->range);
    return 0;
}

int Script_Obj_min_range(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'scScriptObjMinRange' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push<int>(object->minrange);
    return 0;
}

int RegisterScriptObjectTypesAndFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterType("Obj", ScriptObj, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Unit", ScriptUnit, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Building", ScriptBuilding, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Hero", ScriptHero, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Tower", ScriptTower, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Wagon", ScriptWagon, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("ItemHolder", ScriptItemHolder, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Item", ScriptItem, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Barrack", ScriptBarrack, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Settlement", ScriptSettlement, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Sacrifice", ScriptSacrifice, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Druid", ScriptDruid, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Ghost", ScriptGhost, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Catapult", ScriptCatapult, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Teleport", ScriptTeleport, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Ship", ScriptShip, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Flying", ScriptFlying, ObjectReferenceAttributes,
        ScriptCallbackAddress(ScriptVM_PushNullObjectReference), ScriptCallbackAddress(ScriptVM_PushObjectReference),
        ScriptCallbackAddress(ScriptVM_PopObjectReference), ScriptCallbackAddress(TestScriptObjectReference), 0);
    registry->RegisterType("Query", ScriptQuery, QueryReferenceAttributes,
        ScriptCallbackAddress(Script_PushNullQuery), ScriptCallbackAddress(Script_PushQuery),
        ScriptCallbackAddress(Script_PopQuery), 0, ScriptCallbackAddress(Script_NothingToDo));
    registry->RegisterType("NamedObj", ScriptNamedObj, QueryReferenceAttributes,
        ScriptCallbackAddress(Script_PushNullQuery), ScriptCallbackAddress(Script_PushQuery),
        ScriptCallbackAddress(Script_PopQuery), 0, ScriptCallbackAddress(Script_NothingToDo));
    registry->RegisterType("ObjList", ScriptObjList, ObjectListReferenceAttributes,
        ScriptCallbackAddress(Script_ObjList_Construct), ScriptCallbackAddress(Script_ObjList_CopyReference),
        ScriptCallbackAddress(Script_ObjList_Discard), ScriptCallbackAddress(Script_ObjList_IsNotEmpty),
        ScriptCallbackAddress(SerializeScriptObjListReference));

    registry->SetTypeRelatedTypeIndex(ScriptNamedObj, ScriptQuery);
    registry->SetTypeRelatedTypeIndex(ScriptSacrifice, ScriptObj);
    registry->SetTypeRelatedTypeIndex(ScriptUnit, ScriptObj);
    registry->SetTypeRelatedTypeIndex(ScriptBuilding, ScriptObj);
    registry->SetTypeRelatedTypeIndex(ScriptTower, ScriptBuilding);
    registry->SetTypeRelatedTypeIndex(ScriptBarrack, ScriptBuilding);
    registry->SetTypeRelatedTypeIndex(ScriptDruid, ScriptUnit);
    registry->SetTypeRelatedTypeIndex(ScriptGhost, ScriptUnit);
    registry->SetTypeRelatedTypeIndex(ScriptHero, ScriptUnit);
    registry->SetTypeRelatedTypeIndex(ScriptWagon, ScriptUnit);
    registry->SetTypeRelatedTypeIndex(ScriptCatapult, ScriptBuilding);
    registry->SetTypeRelatedTypeIndex(ScriptItemHolder, ScriptObj);
    registry->SetTypeRelatedTypeIndex(ScriptTeleport, ScriptBuilding);
    registry->SetTypeRelatedTypeIndex(ScriptShip, ScriptUnit);
    registry->SetTypeRelatedTypeIndex(ScriptFlying, ScriptUnit);

    RegisterScriptFunction(registry, ScriptCallbackAddress(ScriptVM_AssignObjectReference), kAssignmentOperatorText,
        ScriptVoid, 2, ScriptObjReference, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(ScriptVM_AssignObjectReference), kAssignmentOperatorText,
        ScriptVoid, 2, ScriptItemReference, ScriptItem);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Equal), "==",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NotEqual), "!=",
        ScriptBool, 2, ScriptObj, ScriptObj);
    registry->RegisterTypeCallback(ScriptObj, kObjectValidityCallbackKey,
        ScriptCallbackAddress(Script_Item_IsValid), kObjectValidityCallbackFlags);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Clear), "Obj::Clear",
        ScriptVoid, 1, ScriptObjReference);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsUnit), "Obj::AsUnit",
        ScriptUnit, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsBuilding), "Obj::AsBuilding",
        ScriptBuilding, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsHero), "Obj::AsHero",
        ScriptHero, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsDruid), "Obj::AsDruid",
        ScriptDruid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsGhost), "Obj::AsGhost",
        ScriptGhost, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsBuilding), "Obj::AsTower",
        ScriptTower, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsWagon), "Obj::AsWagon",
        ScriptWagon, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsCatapult), "Obj::AsCatapult",
        ScriptCatapult, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsItemHolder), "Obj::AsItemHolder",
        ScriptItemHolder, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsBarrack), "Obj::AsBarrack",
        ScriptBarrack, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsSacrifice), "Obj::AsSacrifice",
        ScriptSacrifice, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsShip), "Obj::AsShip",
        ScriptShip, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AsFlying), "Obj::AsFlying",
        ScriptFlying, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetClassRace), "GetClassRace",
        ScriptInt, 1, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_race), "Obj::race",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_raceStr), "Obj::raceStr",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_raceStrPref), "Obj::raceStrPref",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_raceStrPrefLow), "Obj::raceStrPrefLow",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetRaceStr), "GetRaceStr",
        ScriptStringValue, 1, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetRaceStrPref), "GetRaceStrPref",
        ScriptStringValue, 1, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetRaceStrPrefLow), "GetRaceStrPrefLow",
        ScriptStringValue, 1, ScriptInt);

    registry->RegisterConstant("Gaul", ScriptGaul);
    registry->RegisterConstant("Rome", ScriptRome);
    registry->RegisterConstant("Carthage", ScriptCarthage);
    registry->RegisterConstant("Iberia", ScriptIberia);

    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_defense_slash), "Obj::defense_slash",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_defense_pierce), "Obj::defense_pierce",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_health), "Obj::health",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_maxhealth), "Obj::maxhealth",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_sight), "Obj::sight",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_pos), "Obj::pos",
        ScriptPoint, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_posRH), "Obj::posRH",
        ScriptPoint, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_minattack), "Obj::minattack",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_maxattack), "Obj::maxattack",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_damage_type), "Obj::damage_type",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_range), "Obj::range",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_min_range), "Obj::min_range",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_radius), "Obj::radius",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_name), "Obj::name",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsHeirOf), "Obj::IsHeirOf",
        ScriptBool, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetSight), "Obj::SetSight",
        ScriptVoid, 2, ScriptObj, ScriptInt);

    g_scriptCompilerDiagnostics->ParseParameterSignature(g_commandObjectOnlySignature, "void, Obj obj");
    g_scriptCompilerDiagnostics->ParseParameterSignature(
        g_commandObjectPointSignature, "void, Obj obj, point pt");
    g_scriptCompilerDiagnostics->ParseParameterSignature(
        g_commandObjectTargetSignature, "void, Obj obj, Obj obj");
    g_scriptCompilerDiagnostics->ParseParameterSignature(
        g_commandObjectItemPointSignature, "void, Obj obj, Item item, point pt");
    g_scriptCompilerDiagnostics->ParseParameterSignature(
        g_commandObjectItemTargetSignature, "void, Obj obj, Item item, Obj obj");
    g_scriptCompilerDiagnostics->ParseParameterSignature(
        g_commandObjectListPointSignature, "void, Obj obj, ObjList ol, point pt");

    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CmdCount), "Obj::CmdCount",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CmdCount_2), "Obj::CmdCount",
        ScriptInt, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ClearCommands), "Obj::ClearCommands",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_KillCommand), "Obj::KillCommand",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddCommand), "Obj::AddCommand",
        ScriptVoid, 3, ScriptObj, ScriptBool, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddCommand_2), "Obj::AddCommand",
        ScriptVoid, 4, ScriptObj, ScriptBool, ScriptStringValue, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddCommand_3), "Obj::AddCommand",
        ScriptVoid, 4, ScriptObj, ScriptBool, ScriptStringValue, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetCommand), "Obj::SetCommand",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetCommand_2), "Obj::SetCommand",
        ScriptVoid, 3, ScriptObj, ScriptStringValue, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetCommand_3), "Obj::SetCommand",
        ScriptVoid, 3, ScriptObj, ScriptStringValue, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ExecDefaultCmd), "Obj::ExecDefaultCmd",
        ScriptVoid, 5, ScriptObj, ScriptPoint, ScriptObj, ScriptBool, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ExecCmd), "Obj::ExecCmd",
        ScriptVoid, 5, ScriptObj, ScriptStringValue, ScriptPoint, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CmdDisable), "Obj::CmdDisable",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CmdEnable), "Obj::CmdEnable",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Item_IsValid), "Obj::IsValid",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Item_IsValid), "Item::IsValid",
        ScriptBool, 1, ScriptItem);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_DistTo), "Obj::DistTo",
        ScriptInt, 2, ScriptObj, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_DistTo_2), "Obj::DistTo",
        ScriptInt, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsEnemy), "Obj::IsEnemy",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsAlive), "Obj::IsAlive",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsDead), "Obj::IsDead",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsValidTarget), "Obj::IsValidTarget",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsValidCaptureTarget),
        "Obj::IsValidCaptureTarget",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetVisible), "Obj::SetVisible",
        ScriptVoid, 2, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsVisible), "Obj::IsVisible",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetMessengerStatus), "Obj::SetMessengerStatus",
        ScriptVoid, 2, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CanSee), "Obj::CanSee",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_CanAttack), "Obj::CanAttack",
        ScriptBool, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Erase), "Obj::Erase",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_player), "Obj::player",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetPlayer), "Obj::SetPlayer",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Damage), "Obj::Damage",
        ScriptBool, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Heal), "Obj::Heal",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetPos), "Obj::SetPos",
        ScriptVoid, 2, ScriptObj, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetPosSimple), "Obj::SetPosSimple",
        ScriptVoid, 2, ScriptObj, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetBlind), "Obj::SetBlind",
        ScriptVoid, 2, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Face), "Obj::Face",
        ScriptVoid, 2, ScriptObj, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetDir), "Obj::GetDir",
        ScriptPoint, 1, ScriptObj);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Progress), "Obj::Progress",
        kProgressLatentParameter, ScriptVoid, 1, ScriptObj);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ProgressWithDuration), "Obj::Progress",
        kProgressLatentParameter, ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_cmddelay), "Obj::cmddelay",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsInGroup), "Obj::IsInGroup",
        ScriptBool, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddToGroup), "Obj::AddToGroup",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveFromGroup), "Obj::RemoveFromGroup",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveFromAllGroups), "Obj::RemoveFromAllGroups",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetName), "Obj::SetName",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Select), "Obj::Select",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Deselect), "Obj::Deselect",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_Deselect_2), "Obj::Deselect",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ClearSelection), "ClearSelection",
        ScriptVoid, 1, ScriptInt);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Obj_PlayAnim), "Obj::PlayAnim",
        kPlayAnimationLatentParameter, ScriptVoid, 3, ScriptObj, ScriptInt, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetAnimTime), "Obj::GetAnimTime",
        ScriptInt, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_StartAnim), "Obj::StartAnim",
        ScriptVoid, 3, ScriptObj, ScriptInt, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_StartDelayedAnim), "Obj::StartDelayedAnim",
        ScriptVoid, 4, ScriptObj, ScriptInt, ScriptPoint, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_TimeToActionMoment), "Obj::TimeToActionMoment",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_TimeToAnimFinish), "Obj::TimeToAnimFinish",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetAnim), "Obj::GetAnim",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddItem), "Obj::AddItem",
        ScriptBool, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GiveItem), "Obj::GiveItem",
        ScriptBool, 3, ScriptObj, ScriptItem, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_OpenItemHolder), "Obj::OpenItemHolder",
        ScriptBool, 2, ScriptObj, ScriptItemHolder);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_PutItem), "Obj::PutItem",
        ScriptBool, 3, ScriptObj, ScriptItem, ScriptItemHolder);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_DropItem), "Obj::DropItem",
        ScriptBool, 3, ScriptObj, ScriptItem, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_FindItem), "Obj::FindItem",
        ScriptItem, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveItem_2), "Obj::RemoveItem",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveItem), "Obj::RemoveItem",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveAllItems), "Obj::RemoveAllItems",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ExchangeItem), "Obj::ExchangeItem",
        ScriptBool, 3, ScriptObj, ScriptItem, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetItem), "Obj::GetItem",
        ScriptItem, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveItemsOfType), "Obj::RemoveItemsOfType",
        ScriptInt, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetItemIndex), "Obj::GetItemIndex",
        ScriptInt, 2, ScriptObj, ScriptItem);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_item_count), "Obj::item_count",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_max_items), "Obj::max_items",
        ScriptInt, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_ClipDestToMap), "Obj::ClipDestToMap",
        ScriptPoint, 2, ScriptObj, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_pr), "Obj::pr",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_pr_2), "Obj::pr",
        ScriptVoid, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_pr_3), "Obj::pr",
        ScriptVoid, 2, ScriptObj, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetDebug), "Obj::GetDebug",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetDebug), "Obj::SetDebug",
        ScriptVoid, 2, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_class), "Obj::class",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_command), "Obj::command",
        ScriptStringValue, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_command_2), "Obj::command",
        ScriptStringValue, 2, ScriptObj, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_cmdparam), "cmdparam",
        ScriptStringValue, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_rollover), "rollover",
        ScriptStringValue, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetSelection), "_GetSelection",
        ScriptObjList, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ClearDebug), "ClearDebug",
        ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Place), "Place",
        ScriptObj, 3, ScriptStringValue, ScriptPoint, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_PlaceInHolder), "PlaceInHolder",
        ScriptObj, 3, ScriptStringValue, ScriptStringValue, ScriptInt);

    registry->RegisterFunctionFromSignature(ScriptCallbackAddress(Script_PlaceEx), "_PlaceEx",
        ScriptSignatureText("Obj, str cls, int x, int y, int player"));
    registry->RegisterFunctionFromSignature(ScriptCallbackAddress(Script_PlaceBlockEx), "_PlaceBlockEx",
        ScriptSignatureText("void, str cls, int player, int x, int y, int nx, int ny, int deltax, int deltay"));
    registry->RegisterFunctionFromSignature(ScriptCallbackAddress(Script_PlaceBlockEx_2), "_PlaceBlockEx",
        ScriptSignatureText(
            "void, str cls, int player, int x, int y, int nx, int ny, int deltax, int deltay, str group"));
    registry->RegisterFunctionFromSignature(ScriptCallbackAddress(Script_Summon), "_Summon",
        ScriptSignatureText("void, str cls, int x, int y, int player"));

    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsWaterUnit), "Obj::IsWaterUnit",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_SetCmdEnable), "Obj::SetCmdEnable",
        ScriptVoid, 2, ScriptObj, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_GetCmdEnable), "Obj::GetCmdEnable",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_AddToStoreBin), "Obj::AddToStoreBin",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_RemoveFromStoreBin), "Obj::RemoveFromStoreBin",
        ScriptVoid, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_IsInState), "Obj::IsInState",
        ScriptBool, 1, ScriptObj);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Obj_PlaySound), "Obj::PlaySound",
        ScriptVoid, 2, ScriptObj, ScriptStringValue);
    return 0;
}

int Script_Ship_AnimateConstruction(ScriptStack& stack)
{
    ShipConstructionState* construction = stack.PopStorage<ShipConstructionState>();
    stack.Push(construction->ship);
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (construction->firstRun)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->CVXUnit::holderId));
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
        Point32 origin;
        construction->origin = *building->GetApproachPoint(&origin, 1, -1, -1);
        settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
        ship->lFixVariation = building->definition->shipConstructionVariation;
        ship->BuildFrame = 1;
        construction->startTime = -1;
        construction->resetMarker = 0;
        ship->bBuildAnimation = 1;
    }

    if (ship->CVXUnit::holderId != InvalidObjectHandle)
    {
        int delay = ship->ExitHolder(construction->origin.x, construction->origin.y);
        if (delay)
        {
            *g_scriptYieldDelay = delay;
            stack.Push(*construction);
            return 1;
        }
    }

    if (construction->startTime == -1)
    {
        construction->startTime = g_game->commandTime;
        ship->SetAction(0);
        ship->SetDirection(construction->displacement.x, construction->displacement.y);
        ship->IsAnimationFinished();
        ship->bFixVariation = 1;
        ship->dwFlags |= ShipConstructionSpatialFlag;
        if (ship->spatialCell)
            ship->spatialCell->objectFlags |= ShipConstructionSpatialFlag;
    }

    int elapsed = g_game->commandTime - construction->startTime;
    int buildTime = reinterpret_cast<int>(&construction->startTime);
    g_gameplayConfiguration->ReadInteger("GamePlay", "ShipBuildAnimTime", &buildTime);
    if (elapsed < buildTime)
    {
        double factor = cos(static_cast<double>(buildTime - elapsed) * kShipConstructionCosineAngle / buildTime);
        factor *= factor;
        Point32 position(
            static_cast<int>(construction->displacement.x * factor) + construction->origin.x,
            static_cast<int>(construction->displacement.y * factor) + construction->origin.y);
        ship->SetPosition(&position, 1, 1);
    }

    EntityResource* resource = ship->GetSelectionClass()->GetEntityResource();
    if (elapsed < resource->animations[ShipConstructionAnimation]->totalDuration + buildTime)
    {
        if (elapsed >= buildTime)
        {
            int duration = GetShipConstructionAnimation(ship->GetDefinitionData())->totalDuration;
            int frames = GetShipConstructionAnimation(ship->GetDefinitionData())->maxFrameIndex;
            ship->BuildFrame = (frames - 2) * (elapsed - buildTime) / duration + 1;
            ship->RefreshVisibleObject();
        }
        *g_scriptYieldDelay = ShipConstructionUpdateDelay;
        stack.Push(*construction);
        return 1;
    }

    ship->bBuildAnimation = 0;
    ship->dwFlags &= ~ShipConstructionSpatialFlag;
    if (ship->spatialCell)
        RecalculateSpatialCellFlags(ship->spatialCell);
    ship->bFixVariation = 0;
    if (ship->visibleObject)
        ship->visibleObject->animationActive = 1;
    ship->SetAnimationState(1, 0);
    ship->SetDirection(construction->displacement.x, construction->displacement.y);
    ship->BuildFrame = 0;
    RegisterUnitWithAI(ship);
    return 0;
}
