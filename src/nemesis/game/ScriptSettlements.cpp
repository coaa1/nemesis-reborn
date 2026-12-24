#include "game/ScriptSettlements.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/ArmySquad.h"
#include "game/Barrack.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/CatapultSpotCache.h"
#include "game/CommandRegistry.h"
#include "game/GaikaManager.h"
#include "game/Gate.h"
#include "game/GlobalAI.h"
#include "game/Item.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionText.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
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
    ScriptObjectListValueType = 0x17,
    HolderUnitsReferenceOffset = 0x1e,
    UnitObjectFlag = 0x400000
};

void ReleaseObjectList(ScriptObjectList* list)
{
    if (list && --list->referenceCount == 0 && list->owned == 0)
    {
        delete list;
    }
}

int GetCommandAffordCount(CVXSettlement* settlement, CommandDefinition* command, const char* commandName)
{
    char path[256];
    sprintf(path, "/%s/Settlement%d/Reserve%d", g_game->name.c_str(),
        settlement->settlementNumber, settlement->player->playerIndex);
    int useReserve = 1;
    if (g_environment->GetInt(path))
    {
        sprintf(path, "/%s/Settlement%d/ReserveFor%d", g_game->name.c_str(),
            settlement->settlementNumber, settlement->player->playerIndex);
        const stl::string& reservedFor = g_environment->GetString(path);
        unsigned int length = 0;
        while (commandName[length])
            ++length;
        bool matches = reservedFor.length() == length;
        for (unsigned int index = 0; matches && index < length; ++index)
            matches = reservedFor.at(index) == commandName[index];
        if (matches)
            useReserve = 0;
    }
    return GetSettlementMaxAffordCount(settlement, command->populationCost,
        command->goldCost, command->foodCost, useReserve);
}

ScriptObjectList* GetObjectList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        struct ReferenceStorage
        {
            ScriptObjectReference reference;
            unsigned char end;
        };
        ReferenceStorage storage = {{reference.resourceId, reference.offset}, 0};
        ScriptStack resolver = {&storage.end};
        reference.cachedObject = resolver.PopObject<ScriptObjectList>();
    }
    return reference.cachedObject;
}

void ReleaseObjectList(ScriptObjListReference& reference)
{
    ScriptObjectList* list = GetObjectList(reference);
    if (list && --list->referenceCount == 0 && !list->owned)
        delete list;
}

const unsigned int kUnsignedPercentScale = 100;
constexpr unsigned short kInvalidObjectHandle = 0xffff;
constexpr int kLoyaltyScale = 10;
constexpr int kMaximumLoyalty = 100;

enum SettlementPointKind : unsigned char
{
    EnterExitPoint = 12,
    WaterSourcePoint = 13,
    GoodsSourcePoint = 14,
    FixSitePoint = 15
};

enum ScriptCleanupType
{
    ScriptStringCleanup = 11,
    ScriptObjectListCleanup = 23
};

const unsigned short InvalidScriptObjectId = 0xffff;
const unsigned short ScriptStringValueType = 11;

void PushString(ScriptStack& stack, const char* text)
{
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(ScriptStringValueType);
}

enum
{
    SettlementEnterExitPointMask = 0x0c,
    SettlementInvalidPointCoordinate = -1,
    SettlementEnterExitSearchDistanceLimit = 10000000,
    SettlementObjectListValueType = 0x17,
    SettlementLoyaltyScale = 10
};

bool SettlementBuildingClassMatches(const char* actual, const char* expected)
{
    while (*actual == *expected)
    {
        if (*actual == '\0')
        {
            return true;
        }
        ++actual;
        ++expected;
    }
    return false;
}

enum SettlementScriptType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPoint = 6,
    ScriptBoolean = 7,
    ScriptStringValue = 11,
    ScriptUnit = 21,
    ScriptBuilding = 22,
    ScriptObjectCollection = 23,
    ScriptSettlement = 27,
    ScriptSettlementReference = 0x11b
};

enum TransportResource
{
    GoldResource = 0,
    FoodResource = 1
};

enum TransportMode
{
    LandTransport = 0,
    BoatTransport = 1
};

const unsigned int kSupplyAllowedDiplomacyFlag = 1;

void SendSettlementTransport(ScriptStack& stack, int useBoat)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SendMule' called for an uninitialized or invalid object.");
        return;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    CVXWarehouse* destination = static_cast<CVXWarehouse*>(ResolveHandle(warehouse->supplyTarget.warehouseHandle));
    if (destination)
    {
        CVXSettlement* destinationSettlement =
            static_cast<CVXSettlement*>(ResolveHandle(destination->settlement_handle));
        if (settlement->player->diplomacyFlags[destinationSettlement->player->playerIndex] &
            kSupplyAllowedDiplomacyFlag)
        {
            CVXWarehouse* targetOwner = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            CVXWarehouse* source = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            source->SendResourceTransport(&targetOwner->supplyTarget, useBoat);
            return;
        }
    }

    warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    warehouse->supplyTarget.warehouseHandle = kInvalidObjectHandle;
}

void CreateSettlementTransport(
    ScriptStack& stack, int resourceType, int useBoat, const char* invalidObjectMessage)
{
    int amount = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(invalidObjectMessage);
        stack.PushNullObject();
        return;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    CVXUnit* transport = warehouse->CreateResourceTransport(amount, resourceType, useBoat);
    stack.PushHandle(transport ? transport->Handle : kInvalidObjectHandle);
}

template<class... ArgumentTypes>
static void RegisterSettlementBinding(ScriptBindingRegistry* registry, int (*callback)(ScriptStack&),
    const char* name, unsigned int returnType, ArgumentTypes... argumentTypes)
{
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(callback), name, returnType,
        sizeof...(ArgumentTypes), argumentTypes...);
}

enum
{
    ScriptWagon = 0x1a,
    ScriptShip = 0x2d
};

const unsigned short InvalidObjectHandle = 0xffff;
const int BrokenBuildingState = 3;

unsigned int GetNativeScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

ScriptClassDefinition* FindTowerClass()
{
    if (!g_towerClass)
    {
        const auto entry = g_objectClassRegistry->classes.find(stl::string("Tower"));
        g_towerClass = entry == g_objectClassRegistry->classes.end() ? nullptr : entry->second;
    }
    return g_towerClass;
}

ScriptClassDefinition* FindTowerClassForCount()
{
    if (!g_towerClass)
    {
        stl::map<stl::string, ScriptClassDefinition*>& classes = g_objectClassRegistry->classes;
        stl::map<stl::string, ScriptClassDefinition*>::iterator entry = classes.find(kTowerClassName);
        g_towerClass = entry == classes.end() ? 0 : entry->second;
    }
    return g_towerClass;
}

enum
{
    kBrokenBuildingState = 3,
    kGateStateSuppressingOpenCommand = 1,
    kTowerDefenceScore = 300,
    kSupportedTowerDefenceScore = 1000,
    kGateDefenceScore = 4000,
    kGateHealthDistanceDivisor = 5,
    kInitialGateScore = 0x7fffffff,
    kVeryBrokenHealthDivisor = 20,
    kAllianceFlag = 1
};

bool IsTowerForSettlementDefence(CVXMapObj* object)
{
    if (!object)
    {
        return false;
    }

    if (!g_towerClass)
    {
        const auto tower = g_objectClassRegistry->classes.find("Tower");
        g_towerClass = tower == g_objectClassRegistry->classes.end() ? nullptr : tower->second;
    }

    ScriptClassDefinition* objectClass = static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition));
    return g_towerClass && objectClass->IsDerivedFrom(g_towerClass);
}

const unsigned int EndOfResearchTokens = static_cast<unsigned int>(-1);

int PushResearchAnswer(ScriptStack& stack, ScriptString* research, bool researched)
{
    ReleaseScriptString(research);
    stack.Push<bool>(researched);
    return 0;
}

const unsigned int RuinMinimumLevelPathCapacity = 256;
const unsigned int AlliedDiplomacyFlag = 1;
const unsigned int FirstIndependentPlayer = 14;
const unsigned int SecondIndependentPlayer = 15;

enum SettlementRelation
{
    InvalidSettlementRelation = 0,
    OwnSettlementRelation = 1,
    AlliedSettlementRelation = 2,
    EnemySettlementRelation = 4
};

bool IsSettlementWithinDistance(CVXSettlement* settlement, Point32 center, unsigned int distance)
{
    Point32 position;
    const Point32* location = settlement->GetPosition(&position);
    const unsigned int deltaX = static_cast<unsigned int>(location->x) - static_cast<unsigned int>(center.x);
    const unsigned int deltaY = static_cast<unsigned int>(location->y) - static_cast<unsigned int>(center.y);
    return IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY) < distance;
}

// One "scope variable value" triple of a command's requirement list.
struct ResearchRequirement
{
    stl::string scope;
    stl::string variable;
    stl::string value;
};

const int kSettlementPathCapacity = 256;
const int kPercentScale = 100;
const int SettlementKeyCapacity = 256;

// Settlement variables are kept per map, settlement and owning player.
void FormatSettlementKey(char* key, const char* format, CVXSettlement* settlement)
{
    sprintf(key, format, g_game->name.c_str(), settlement->settlementNumber, settlement->player->playerIndex);
}

bool IsReservedForPurpose(CVXSettlement* settlement, const char* purpose)
{
    char key[SettlementKeyCapacity];
    FormatSettlementKey(key, "/%s/Settlement%d/Reserve%d", settlement);
    if (!g_environment->GetInt(key))
        return false;

    FormatSettlementKey(key, "/%s/Settlement%d/ReserveFor%d", settlement);
    return g_environment->GetString(key) == purpose;
}

// A command may spend the reserve only when the reserve was made for it.
int GetCommandAffordCount(CVXSettlement* settlement, const char* commandName)
{
    CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName);
    if (!command)
    {
        ReportScriptError("No such command %s", commandName);
        return 0;
    }

    int keepReserve = IsReservedForPurpose(settlement, commandName) ? 0 : 1;
    return GetSettlementMaxAffordCount(settlement, command->populationCost, command->goldCost, command->foodCost,
        keepReserve);
}

const unsigned int kEndOfText = 0xffffffff;
const int kVariablePathCapacity = 260;

stl::string GetPlayerVariable(int playerId, const stl::string& variableName)
{
    char path[kVariablePathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), playerId, variableName.c_str());
    return g_environment->GetString(path);
}

stl::string GetSettlementVariable(int settlementNumber, const stl::string& variableName)
{
    char path[kVariablePathCapacity];
    sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlementNumber, variableName.c_str());
    return g_environment->GetString(path);
}

CVXBuilding* FindIdleUpgradeResearchBuilding(CVXSettlement* settlement, const CommandDefinition* research)
{
    for (auto buildingId = settlement->areaObjectIds.begin(); buildingId != settlement->areaObjectIds.end(); ++buildingId)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(*buildingId));
        if (building->method == "idle" && BuildingSupportsResearch(building, research))
        {
            return building;
        }
    }
    return 0;
}

const unsigned short NoResearchTarget = 0xffff;
const unsigned int QueueResearch = 1;

int WrappedSum(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

// Every settlement keeps separate budget records for each player that has owned it.
const char RESERVE_PERCENT_KEY[] = "/%s/Settlement%d/Reserve%d";

const char RESERVED_TECHNOLOGY_KEY[] = "/%s/Settlement%d/ReserveFor%d";
const char ARMY_SPENDING_KEY[] = "/%s/Settlement%d/GoldSpentOnArmy%d";
const char TECHNOLOGY_SPENDING_KEY[] = "/%s/Settlement%d/GoldSpentOnTech%d";

void FormatBudgetKey(char* key, const char* keyFormat, const CVXSettlement* settlement)
{
    sprintf(key, keyFormat, g_game->name.c_str(), settlement->settlementNumber, settlement->player->playerIndex);
}

int GetBudgetValue(const CVXSettlement* settlement, const char* keyFormat)
{
    char key[MAX_PATH];
    FormatBudgetKey(key, keyFormat, settlement);
    return g_environment->GetInt(key);
}

bool IsTechnologyReserved(const CVXSettlement* settlement, const char* technologyName)
{
    char key[MAX_PATH];
    FormatBudgetKey(key, RESERVED_TECHNOLOGY_KEY, settlement);
    stl::string reservedTechnology = g_environment->GetString(key);
    return reservedTechnology == technologyName;
}

// The part of the army spending that is set aside for a technology the settlement is saving for.
int GetReservedGold(CVXSettlement* settlement)
{
    int reservePercent = GetBudgetValue(settlement, RESERVE_PERCENT_KEY);
    if (reservePercent <= 0)
        return 0;

    int armySpending = GetBudgetValue(settlement, ARMY_SPENDING_KEY);
    int reservationValue = GetSettlementReservationValue(settlement);
    return (armySpending - reservationValue) * reservePercent / 100;
}

enum
{
    DefaultSettlementPlayerFilter = 1
};

enum
{
    ObjectListScriptValueType = 0x17
};

enum
{
    SquadPlayerMask = 15,
    SquadIndexShift = 4,
    FirstBarrackUpgradeTime = 60000,
    SecondBarrackUpgradeTime = 300000,
    ThirdBarrackUpgradeTime = 600000
};

const unsigned short InvalidTargetId = 0xffff;
}

int Script_Settlement_AddUnit(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'settlement::addunit' is uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::addunit' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    stack.Push(unit->EnterHolder(settlement->unitHolderId, 0) != 0);
    return 0;
}

int Script_Settlement_ForceAddUnit(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'settlement::forceaddunit' is uninitialized or invalid object.");
        return 0;
    }
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::forceaddunit' called for an uninitialized or invalid object.");
        return 0;
    }
    unit->EnterHolder(settlement->unitHolderId, 1);
    return 0;
}

int Script_Settlement_CanBeCaptured(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'settlement::CanBeCaptured' is uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::CanBeCaptured' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    stack.Push(settlement->CanBeCapturedBy(unit) != 0);
    return 0;
}

int Script_Settlement_IsFull(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::isfull' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    stack.Push(holder->units == holder->maxunits);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 192 of 225 trials agree. First difference: call #1 to 005161b0: stack argument 1 is 0x10010014 in the original, 0x14 in the rebuilt). The game runs the original machine code for this function.
int Script_Settlement_AddUnits(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference units = stack.Pop<ScriptObjListReference>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::addunits' called for an uninitialized or invalid object.");
        stack.Push(0);
        ReleaseObjectList(units);
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    if (!GetObjectList(units))
    {
        ReportScriptError("Parameter #1 in function 'settlement::addunits' is uninitialized or invalid object.");
        stack.Push(0);
        ReleaseObjectList(units);
        return 0;
    }

    int addedCount = 0;
    ScriptObjectList* list = static_cast<ScriptObjectList*>(units.Resolve());
    for (stl::deque<unsigned short>::iterator unitId = list->objectIds.begin();
        unitId != GetObjectList(units)->objectIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (unit && (unit->dwFlags & UnitObjectFlag) && unit->EnterHolder(holder->Handle, 0))
            ++addedCount;
    }
    stack.Push(addedCount);
    ReleaseObjectList(units);
    return 0;
}

int Script_Settlement_Units(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    ScriptObjListReference reference;
    if (settlement)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        ++holder->containedUnits.referenceCount;
        reference.resourceId = holder->Handle;
        reference.offset = HolderUnitsReferenceOffset;
        reference.cachedObject = &holder->containedUnits;
    }
    else
    {
        ReportScriptError("The function 'settlement::getunits' called for an uninitialized or invalid object.");
        ScriptObjectList* list = new ScriptObjectList();
        ++list->referenceCount;
        reference.resourceId = 0xffff;
        reference.offset = 0;
        reference.cachedObject = list;
    }
    stack.Push(reference);
    stack.PushCleanupRecord(ScriptObjectListValueType);
    return 0;
}

int Script_Settlement_UnitsCount(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::UnitsCount' called for an uninitialized or invalid object.");
        stack.Push(0u);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    stack.Push(static_cast<unsigned int>(holder->containedUnits.objectIds.size()));
    return 0;
}

int Script_Settlement_max_units(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::maxcount' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    stack.Push(holder->maxunits);
    return 0;
}

int Script_Settlement_health(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::health' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    stack.Push(holder->health);
    return 0;
}

int Script_Settlement_max_health(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::maxhealth' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    stack.Push(holder->maxhealth);
    return 0;
}

int Script_Settlement_gold(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::gold' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    stack.Push(warehouse->resourceValues[0]);
    return 0;
}

int Script_Settlement_max_gold(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::maxgold' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    stack.Push(warehouse->resourceLimits[0]);
    return 0;
}

int Script_Settlement_food(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::food' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    stack.Push<int>(warehouse->cur_food);
    return 0;
}

int Script_Settlement_max_food(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::maxfood' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    stack.Push<int>(warehouse->max_food);
    return 0;
}

int Script_Settlement_SetFood(ScriptStack& stack)
{
    int food = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::SetFood' called for an uninitialized or invalid object.");
        return 0;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    warehouse->cur_food = food;
    return 0;
}

int Script_Settlement_SetGold(ScriptStack& stack)
{
    int gold = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'settlement::SetGold' called for an uninitialized or invalid object.");
        return 0;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    warehouse->cur_gold = gold;
    return 0;
}

int Script_Settlement_SetPopulation(ScriptStack& stack)
{
    int requestedPopulation = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SetPopulation' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->population = stl::min(requestedPopulation, settlement->maxPopulation);
    return 0;
}

int Script_Settlement_AddToPopulation(ScriptStack& stack)
{
    unsigned int amount = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::AddToPopulation' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->population = static_cast<int>(static_cast<unsigned int>(settlement->population) + amount);
    return 0;
}

int Script_Settlement_AddToMaxPopulation(ScriptStack& stack)
{
    unsigned int amount = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::AddToMaxPopulation' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->maxPopulation = static_cast<int>(static_cast<unsigned int>(settlement->maxPopulation) + amount);
    return 0;
}

int Script_Equal_2(ScriptStack& stack)
{
    CVXSettlement* right = stack.PopObject<CVXSettlement>();
    CVXSettlement* left = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(left == right);
    return 0;
}

int Script_GetSettlement(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
            continue;

        unsigned int length = strlen(name->text);
        if (settlement->name.size() != length)
            continue;

        unsigned int character = 0;
        while (character < length && settlement->name[character] == name->text[character])
            ++character;

        if (character != length)
            continue;

        stack.PushHandle(settlement->Handle);
        ReleaseScriptString(name);
        return 0;
    }

    ReportScriptError("Could not find settlement named '%s' in function 'GetSettlement'. Check the spelling.", name->text);
    stack.PushNullObject();
    ReleaseScriptString(name);
    return 0;
}

int Script_Settlement_player(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::player' called for an uninitialized or invalid object.");
        stack.Push<int>(-1);
        return 0;
    }

    stack.Push<unsigned int>(settlement->player->playerIndex + 1);
    return 0;
}

int Script_Settlement_SetPlayer(ScriptStack& stack)
{
    unsigned int playerNumber = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SetPlayer' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->SetPlayer(static_cast<int>(playerNumber - 1));
    return 0;
}

int Script_Settlement_loan(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::GetLoan' called for an uninitialized or invalid object.");
        return 0;
    }

    int numerator = static_cast<int>(static_cast<unsigned int>(settlement->loanDebt) * kUnsignedPercentScale);
    int denominator = static_cast<int>(static_cast<unsigned int>(g_loanInterestPercent) + kUnsignedPercentScale);
    stack.Push<int>(numerator / denominator);
    return 0;
}

int Script_Settlement_SetLoan(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::RepayLoan' called for an uninitialized or invalid object.");
        return 0;
    }

    int interest = static_cast<int>(
        static_cast<unsigned int>(g_loanInterestPercent) * static_cast<unsigned int>(amount));
    settlement->loanDebt = static_cast<int>(
        static_cast<unsigned int>(interest / static_cast<int>(kUnsignedPercentScale)) + static_cast<unsigned int>(amount));
    g_userInput->RebuildAvailableActions();
    return 0;
}

int Script_Settlement_GetCentralBuilding(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::GetCentralBuilding' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    stack.PushHandle(settlement->centralBuildingId);
    return 0;
}

int Script_Settlement_FoodProduction(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::FoodProduction' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }

    stack.Push(settlement->foodProduction);
    return 0;
}

int Script_Settlement_GoldProduction(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::GoldProduction' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }

    stack.Push(settlement->goldProduction);
    return 0;
}

int Script_Settlement_SetFoodProduction(ScriptStack& stack)
{
    const int production = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SetFoodProduction' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->foodProduction = production;
    return 0;
}

int Script_Settlement_SetGoldProduction(ScriptStack& stack)
{
    const int production = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SetGoldProduction' called for an uninitialized or invalid object.");
        return 0;
    }

    settlement->goldProduction = production;
    return 0;
}

int Script_Settlement_Buildings(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    ScriptObjListReference buildings;
    ScriptObjectList* list;
    if (settlement)
    {
        buildings.resourceId = settlement->Handle;
        buildings.offset = FIELD_OFFSET(CVXSettlement, buildings);
        list = &settlement->buildings;
    }
    else
    {
        ReportScriptError("The function 'settlement::Buildings' called for an uninitialized or invalid object.");
        list = new ScriptObjectList;
        buildings.resourceId = InvalidScriptObjectId;
        buildings.offset = 0;
    }
    ++list->referenceCount;
    buildings.cachedObject = list;
    stack.Push(buildings);
    stack.PushCleanupRecord(ScriptObjectListCleanup);
    return 0;
}

int Script_Settlement_Find(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (settlement)
    {
        for (unsigned short buildingId : settlement->areaObjectIds)
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(buildingId));
            if (CompareStrings(reinterpret_cast<const unsigned char*>(building->definition->className.c_str()),
                               reinterpret_cast<const unsigned char*>(className->text)) == 0)
            {
                stack.PushHandle(building->Handle);
                return 0;
            }
        }
    }

    stack.PushNullObject();
    return 0;
}

int Script_Settlement_FirstBldClass(ScriptStack& stack)
{
    const CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (settlement)
    {
        PushString(stack, settlement->firstBuildingClass.c_str());
    }
    else
    {
        ReportScriptError("The function 'Settlement::FirstBldClass' called for an uninitialized or invalid object.");
        PushString(stack, kEmptyTextLiteral);
    }
    return 0;
}

int Script_Settlement_name(ScriptStack& stack)
{
    const CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    const char* name = kEmptyTextLiteral;
    if (settlement)
        name = settlement->name.c_str();
    else
        ReportScriptError("The function 'Settlement::GetName' called for an uninitialized or invalid object.");

    PushString(stack, name);
    return 0;
}

int Script_Settlement_SetLoyalty(ScriptStack& stack)
{
    const int loyalty = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::SetLoyalty' called for an uninitialized or invalid object.");
        return 0;
    }

    if (loyalty < 0 || loyalty > kMaximumLoyalty)
    {
        ReportScriptError("Settlement::SetLoyalty: Loyalty must be between 0 and 100");
        return 0;
    }

    settlement->loyaltyTenths = loyalty * kLoyaltyScale;
    return 0;
}

int Script_Settlement_DecreaseLoyalty(ScriptStack& stack)
{
    const int decrease = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::DecreaseLoyalty' called for an uninitialized or invalid object.");
        return 0;
    }

    if (decrease < 0)
    {
        ReportScriptError("Settlement::DecreaseLoyalty: Decrease amount must be positive");
        return 0;
    }

    settlement->loyalty -= static_cast<unsigned int>(decrease) * kLoyaltyScale;
    return 0;
}

int Script_Settlement_GetEnterExit(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = GetRandomSettlementBuildingWithPointKind(settlement, EnterExitPoint);
    stack.PushHandle(building ? building->Handle : kInvalidObjectHandle);
    return 0;
}

int Script_Settlement_GetWaterSource(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = GetRandomSettlementBuildingWithPointKind(settlement, WaterSourcePoint);
    stack.PushHandle(building ? building->Handle : kInvalidObjectHandle);
    return 0;
}

int Script_Settlement_GetGoodsSource(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = GetRandomSettlementBuildingWithPointKind(settlement, GoodsSourcePoint);
    stack.PushHandle(building ? building->Handle : kInvalidObjectHandle);
    return 0;
}

int Script_Settlement_GetFixSite(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = GetRandomSettlementBuildingWithPointKind(settlement, FixSitePoint);
    stack.PushHandle(building ? building->Handle : kInvalidObjectHandle);
    return 0;
}

int Script_Settlement_FindNearEnterExit(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int bestDistance = SettlementEnterExitSearchDistanceLimit;
    Point32 best = {SettlementInvalidPointCoordinate, SettlementInvalidPointCoordinate};

    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        EntityResource* definition = object->GetDefinitionData();
        if (!(definition->pointTypeMask & SettlementEnterExitPointMask))
        {
            continue;
        }

        for (int index = 0; index < definition->pointCount; ++index)
        {
            if (!(definition->points[index].kind & SettlementEnterExitPointMask))
            {
                continue;
            }

            Point32 candidate;
            GetObjectInteractionPoint(&candidate, object, index);
            if (candidate.x == SettlementInvalidPointCoordinate)
            {
                continue;
            }

            unsigned int dx = static_cast<unsigned int>(target.x) - static_cast<unsigned int>(candidate.x);
            unsigned int dy = static_cast<unsigned int>(target.y) - static_cast<unsigned int>(candidate.y);
            int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            if (distance < bestDistance)
            {
                best = candidate;
                bestDistance = distance;
            }
        }
    }

    stack.Push(best);
    return 0;
}

int Script_Settlement_IsCity(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    bool isCity = SettlementBuildingClassMatches(centralBuilding->definition->className.c_str(), g_gTownhallClassName);
    if (!isCity)
    {
        centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        isCity = SettlementBuildingClassMatches(centralBuilding->definition->className.c_str(), g_rTownhallClassName);
    }
    stack.Push(isCity);
    return 0;
}

int Script_Settlement_PopulationDied(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push(settlement->populationDied);
    return 0;
}

int Script_Settlement_MostDamagedBuilding(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* mostDamaged = nullptr;
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::MostDamagedBuilding' called for an uninitialized or invalid object.");
    }
    else
    {
        int greatestDamage = 0;
        for (int index = 0; index < static_cast<int>(settlement->areaObjectIds.size()); ++index)
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->areaObjectIds[index]));
            if (building && static_cast<int>(building->damageTaken) > greatestDamage &&
                (building->GetDefinitionData()->pointTypeMask & SettlementEnterExitPointMask))
            {
                mostDamaged = building;
                greatestDamage = static_cast<int>(building->damageTaken);
            }
        }
    }

    if (mostDamaged)
    {
        stack.PushHandle(mostDamaged->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Settlement_ClearDamageTaken(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    for (int index = 0; index < static_cast<int>(settlement->areaObjectIds.size()); ++index)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->areaObjectIds[index]));
        building->damageTaken = 0;
    }
    return 0;
}

int Script_Settlement_GoldConverted(ScriptStack& stack)
{
    unsigned int amount = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::GoldConverted' called for an uninitialized or invalid object.");
        return 0;
    }

    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(settlement->player->playerIndex);
    statistics->outpostGold += amount;
    return 0;
}

int Script_Settlement_GoldSpent(ScriptStack& stack)
{
    unsigned int amount = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::GoldSpent' called for an uninitialized or invalid object.");
        return 0;
    }

    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(settlement->player->playerIndex);
    statistics->goldUsed += amount;
    return 0;
}

int Script_Settlement_ObjectsAround(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    ScriptObjectList* objects = new ScriptObjectList();
    if (settlement && className)
    {
        auto found = g_objectClassRegistry->classes.find(stl::string(className->text));
        ScriptClassDefinition* filter = found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
        settlement->CollectObjects(true, true, filter, objects);
    }

    ++objects->referenceCount;
    stack.PushNullObject();
    stack.Push(objects);
    stack.PushCleanupRecord(SettlementObjectListValueType);
    return 0;
}

int Script_Settlement_population(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'scSPopulation' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push(settlement->population);
    return 0;
}

int Script_Settlement_max_population(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'scSMaxPopulation' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push(settlement->maxPopulation);
    return 0;
}

int Script_Settlement_loyalty(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'scSLoyalty' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push(settlement->loyaltyTenths / SettlementLoyaltyScale);
    return 0;
}

int RegisterSettlementScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterSettlementBinding(registry, Script_Equal_2, "==",
        ScriptBoolean, ScriptSettlement, ScriptSettlement);
    RegisterSettlementBinding(registry, ScriptVM_AssignObjectReference, "=",
        ScriptVoid, ScriptSettlementReference, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_GetSettlement, "GetSettlement",
        ScriptSettlement, ScriptStringValue);
    RegisterSettlementBinding(registry, Script_Settlement_population, "Settlement::population",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_max_population, "Settlement::max_population",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_name, "Settlement::name",
        ScriptStringValue, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_ForceAddUnit, "Settlement::ForceAddUnit",
        ScriptVoid, ScriptSettlement, ScriptUnit);
    RegisterSettlementBinding(registry, Script_Settlement_AddUnit, "Settlement::AddUnit",
        ScriptBoolean, ScriptSettlement, ScriptUnit);
    RegisterSettlementBinding(registry, Script_Settlement_IsFull, "Settlement::IsFull",
        ScriptBoolean, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_AddUnits, "Settlement::AddUnits",
        ScriptInteger, ScriptSettlement, ScriptObjectCollection);
    RegisterSettlementBinding(registry, Script_Settlement_Units, "Settlement::Units",
        ScriptObjectCollection, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_UnitsCount, "Settlement::UnitsCount",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_max_units, "Settlement::max_units",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_health, "Settlement::health",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_max_health, "Settlement::max_health",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_loyalty, "Settlement::loyalty",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_SetLoyalty, "Settlement::SetLoyalty",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_DecreaseLoyalty, "Settlement::DecreaseLoyalty",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_gold, "Settlement::gold",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_max_gold, "Settlement::max_gold",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_food, "Settlement::food",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_max_food, "Settlement::max_food",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_SetGold, "Settlement::SetGold",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_SetFood, "Settlement::SetFood",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_SetPopulation, "Settlement::SetPopulation",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_AddToPopulation, "Settlement::AddToPopulation",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_AddToMaxPopulation, "Settlement::AddToMaxPopulation",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_player, "Settlement::player",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_SetPlayer, "Settlement::SetPlayer",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Item_IsValid, "Settlement::IsValid",
        ScriptBoolean, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_loan, "Settlement::loan",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_SetLoan, "Settlement::SetLoan",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_GetCentralBuilding, "Settlement::GetCentralBuilding",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_FoodProduction, "Settlement::FoodProduction",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_GoldProduction, "Settlement::GoldProduction",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_SetFoodProduction, "Settlement::SetFoodProduction",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_SetGoldProduction, "Settlement::SetGoldProduction",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_Buildings, "Settlement::Buildings",
        ScriptObjectCollection, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_Find, "Settlement::Find",
        ScriptBuilding, ScriptSettlement, ScriptStringValue);
    RegisterSettlementBinding(registry, Script_Settlement_FirstBldClass, "Settlement::FirstBldClass",
        ScriptStringValue, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_CanBeCaptured, "Settlement::CanBeCaptured",
        ScriptBoolean, ScriptSettlement, ScriptUnit);
    RegisterSettlementBinding(registry, Script_Settlement_ObjectsAround, "Settlement::ObjectsAround",
        ScriptObjectCollection, ScriptSettlement, ScriptStringValue);
    RegisterSettlementBinding(registry, Script_Building_GetEnterExit, "Building::GetEnterExit",
        ScriptPoint, ScriptBuilding);
    RegisterSettlementBinding(registry, Script_Building_GetWaterSource, "Building::GetWaterSource",
        ScriptPoint, ScriptBuilding);
    RegisterSettlementBinding(registry, Script_Building_GetGoodsSource, "Building::GetGoodsSource",
        ScriptPoint, ScriptBuilding);
    RegisterSettlementBinding(registry, Script_Building_GetFixSite, "Building::GetFixSite",
        ScriptPoint, ScriptBuilding);
    RegisterSettlementBinding(registry, Script_Settlement_GetEnterExit, "Settlement::GetEnterExit",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_GetWaterSource, "Settlement::GetWaterSource",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_GetGoodsSource, "Settlement::GetGoodsSource",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_GetFixSite, "Settlement::GetFixSite",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_MostDamagedBuilding, "Settlement::MostDamagedBuilding",
        ScriptBuilding, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_ClearDamageTaken, "Settlement::ClearDamageTaken",
        ScriptVoid, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_FindNearEnterExit, "Settlement::FindNearEnterExit",
        ScriptPoint, ScriptSettlement, ScriptPoint);
    RegisterSettlementBinding(registry, Script_Settlement_IsCity, "Settlement::IsCity",
        ScriptBoolean, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_PopulationDied, "Settlement::PopulationDied",
        ScriptInteger, ScriptSettlement);
    RegisterSettlementBinding(registry, Script_Settlement_GoldConverted, "Settlement::GoldConverted",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    RegisterSettlementBinding(registry, Script_Settlement_GoldSpent, "Settlement::GoldSpent",
        ScriptVoid, ScriptSettlement, ScriptInteger);
    return 0;
}

int Script_Settlement_SendMule(ScriptStack& stack)
{
    SendSettlementTransport(stack, LandTransport);
    return 0;
}

int Script_Settlement_SendBoat(ScriptStack& stack)
{
    SendSettlementTransport(stack, BoatTransport);
    return 0;
}

int Script_Settlement_CreateMuleFood(ScriptStack& stack)
{
    CreateSettlementTransport(stack, FoodResource, LandTransport,
        "The function 'Settlement::CreateMuleFood' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Settlement_CreateBoatFood(ScriptStack& stack)
{
    CreateSettlementTransport(stack, FoodResource, BoatTransport,
        "The function 'Settlement::CreateBoatFood' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Settlement_CreateMuleGold(ScriptStack& stack)
{
    CreateSettlementTransport(stack, GoldResource, LandTransport,
        "The function 'Settlement::CreateMuleGold' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Settlement_CreateBoatGold(ScriptStack& stack)
{
    CreateSettlementTransport(stack, GoldResource, BoatTransport,
        "The function 'Settlement::CreateBoatGold' called for an uninitialized or invalid object.");
    return 0;
}

int Script_Settlement_CreateShip(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::CreateShip' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    CVXMapObj* createdObject;
    g_objectClassRegistry->CreateObjectByName("ShipL", &createdObject);
    CVXUnit* ship = static_cast<CVXUnit*>(createdObject);
    unsigned int savedTrackingState = g_aiUnitTrackingEnabled;
    g_aiUnitTrackingEnabled = 0;
    ship->SetPlayer(settlement->player->playerIndex);
    CVXBuilding* centralBuilding = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
    Point32 position;
    centralBuilding->GetSpawnPoint(&position, 1, -1, -1);
    ship->SetPosition(&position, 1, 1);
    ship->EnterHolder(settlement->unitHolderId, 1);
    g_aiUnitTrackingEnabled = savedTrackingState;
    stack.PushHandle(ship->Handle);
    return 0;
}

int Script_Settlement_StartSupplyFood(ScriptStack& stack)
{
    CVXSettlement* target = stack.PopObject<CVXSettlement>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::StartSupplyFood' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::StartSupplyFood' is uninitialized or invalid object.");
        return 0;
    }

    unsigned short targetWarehouseHandle = static_cast<CVXWarehouse*>(ResolveHandle(target->warehouseId))->Handle;
    static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId))->supplyTarget.warehouseHandle =
        targetWarehouseHandle;
    static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId))->supplyTarget.resourceType = FoodResource;
    g_userInput->RebuildAvailableActions();
    return 0;
}

int Script_Settlement_StopSupply(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::StopSupply' called for an uninitialized or invalid object.");
        return 0;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    warehouse->supplyTarget.warehouseHandle = InvalidObjectHandle;
    g_userInput->RebuildAvailableActions();
    return 0;
}

int Script_Settlement_UnloadWagon(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::UnloadWagon' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!wagon)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::UnloadWagon' is uninitialized or invalid object.");
        return 0;
    }

    const int amount = wagon->cargoAmount;
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    const int resourceType = wagon->cargoType;
    const int quantity = static_cast<int>(static_cast<unsigned int>(warehouse->resourceValues[resourceType]) +
                                          static_cast<unsigned int>(amount));
    warehouse->resourceValues[resourceType] = stl::min(warehouse->resourceLimits[resourceType], quantity);
    wagon->SetAmount(0);
    return 0;
}

int Script_Settlement_supplied(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    unsigned short suppliedSettlement = InvalidObjectHandle;
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::supplied' called for an uninitialized or invalid object.");
    }
    else
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        CVXWarehouse* suppliedWarehouse =
            static_cast<CVXWarehouse*>(ResolveHandle(warehouse->supplyTarget.warehouseHandle));
        if (suppliedWarehouse)
        {
            CVXSettlement* destination =
                static_cast<CVXSettlement*>(ResolveHandle(suppliedWarehouse->settlement_handle));
            suppliedSettlement = destination->Handle;
        }
    }

    stack.PushHandle(suppliedSettlement);
    return 0;
}

int RegisterSettlementSupplyScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_CreateMuleFood),
                           "Settlement::CreateMuleFood", ScriptWagon, 2, ScriptSettlement, ScriptInteger);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_CreateMuleGold),
                           "Settlement::CreateMuleGold", ScriptWagon, 2, ScriptSettlement, ScriptInteger);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_CreateBoatFood),
                           "Settlement::CreateBoatFood", ScriptWagon, 2, ScriptSettlement, ScriptInteger);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_CreateBoatGold),
                           "Settlement::CreateBoatGold", ScriptWagon, 2, ScriptSettlement, ScriptInteger);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_CreateShip),
                           "Settlement::CreateShip", ScriptShip, 1, ScriptSettlement);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_SendMule),
                           "Settlement::SendMule", ScriptVoid, 1, ScriptSettlement);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_SendBoat),
                           "Settlement::SendBoat", ScriptVoid, 1, ScriptSettlement);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_StartSupplyFood),
                           "Settlement::StartSupplyFood", ScriptVoid, 2, ScriptSettlement, ScriptSettlement);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_StopSupply),
                           "Settlement::StopSupply", ScriptVoid, 1, ScriptSettlement);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_UnloadWagon),
                           "Settlement::UnloadWagon", ScriptVoid, 2, ScriptSettlement, ScriptWagon);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Settlement_supplied),
                           "Settlement::supplied", ScriptSettlement, 1, ScriptSettlement);
    return 0;
}

int Script_Settlement_UnitsInHolderEval(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(
            "The function 'Settlement::UnitsInHolderEval' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    unsigned int total = 0;
    for (auto unitId = holder->containedUnits.objectIds.begin();
         unitId != holder->containedUnits.objectIds.end(); ++unitId)
    {
        const unsigned short handle = *unitId;
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(handle));
        if (unit)
            total += static_cast<unsigned short>(CalculateUnitStrength(unit));
    }
    stack.Push(total);
    return 0;
}

int Script_Settlement_BestBarrack(ScriptStack& stack)
{
    unsigned int bestQueue = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBarrack* bestBarrack = nullptr;
    if (settlement)
    {
        for (auto objectId = settlement->areaObjectIds.begin();
             objectId != settlement->areaObjectIds.end(); ++objectId)
        {
            const unsigned short handle = *objectId;
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
            if (!IsBarracks(object) || !object)
                continue;

            CObject* runtimeObject = object;
            if (!runtimeObject)
                continue;
            CVXBarrack* barrack = static_cast<CVXBarrack*>(runtimeObject->CastTo(g_cvxBarrackClassName));
            if (!barrack || barrack->buildingState == BrokenBuildingState)
                continue;

            const unsigned int queue = barrack->GetCommandCount();
            if (queue < bestQueue)
            {
                bestQueue = queue;
                bestBarrack = barrack;
            }
        }
    }

    stack.PushHandle(bestBarrack ? bestBarrack->Handle : InvalidObjectHandle);
    return 0;
}

int Script_Building_IsBarrack(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    stack.Push<bool>(IsBarracks(building) != 0);
    return 0;
}

int Script_SetToIdx(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<int>(settlement ? settlement->settlementNumber : -1);
    return 0;
}

int Script_IdxToSet(ScriptStack& stack)
{
    const int index = stack.Pop<int>();
    unsigned short handle = InvalidObjectHandle;
    if (index >= 0 && index < static_cast<int>(g_world->settlements.size()))
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (settlement)
            handle = settlement->Handle;
    }
    stack.PushHandle(handle);
    return 0;
}

int Script_MaxSetIdx(ScriptStack& stack)
{
    stack.Push<int>(static_cast<int>(g_world->settlements.size()));
    return 0;
}

int Script_Settlement_NumTowers(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::NumTowers' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }

    int towerCount = 0;
    stl::deque<unsigned short>& buildingIds = settlement->buildings.objectIds;
    for (stl::deque<unsigned short>::iterator buildingId = buildingIds.begin(); buildingId != buildingIds.end();
         ++buildingId)
    {
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(*buildingId));
        if (!building)
            continue;
        ScriptClassDefinition* towerClass = FindTowerClassForCount();
        if (towerClass && building->GetSelectionClass()->IsDerivedFrom(towerClass))
            ++towerCount;
    }
    stack.Push(towerCount);
    return 0;
}

int Script_Settlement_NumTowersBroken(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::NumTowersBroken' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    int count = 0;
    for (auto objectId = settlement->areaObjectIds.begin();
         objectId != settlement->areaObjectIds.end(); ++objectId)
    {
        const unsigned short handle = *objectId;
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(handle));
        if (!building)
            continue;
        ScriptClassDefinition* towerClass = FindTowerClass();
        if (towerClass && building->definition->IsDerivedFrom(towerClass) &&
            building->buildingState == BrokenBuildingState)
            ++count;
    }
    stack.Push(count);
    return 0;
}

int Script_Settlement_NumGates(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int count = 0;
    for (auto objectId = settlement->areaObjectIds.begin();
         objectId != settlement->areaObjectIds.end(); ++objectId)
    {
        const unsigned short handle = *objectId;
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        CObject* runtimeObject = object;
        if (runtimeObject && runtimeObject->CastTo(kGateRuntimeClassName))
            ++count;
    }
    stack.Push(count);
    return 0;
}

int Script_Settlement_NumGatesBroken(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int brokenCount = 0;
    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        CObject* runtimeObject = object;
        if (runtimeObject && runtimeObject->CastTo(kGateRuntimeClassName) && 
            static_cast<CVXBuilding*>(object)->buildingState == kBrokenBuildingState)
        {
            ++brokenCount;
        }
    }

    stack.Push(brokenCount);
    return 0;
}

int Script_Settlement_EvalDefences(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        stack.Push(0);
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
    bool hasDefences = holder->containedUnits.objectIds.size() != 0;
    bool hasTower = false;
    bool hasGate = false;
    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        CObject* runtimeObject = object;
        if (!hasDefences && IsBarracks(object))
        {
            hasDefences = true;
        }

        if (!hasTower && IsTowerForSettlementDefence(object))
        {
            hasTower = true;
        }

        if (runtimeObject && runtimeObject->CastTo(kGateRuntimeClassName))
        {
            hasGate = true;
        }
    }

    int score = hasTower ? (hasDefences ? kSupportedTowerDefenceScore : kTowerDefenceScore) : 0;
    if (hasGate)
    {
        score += kGateDefenceScore;
    }

    stack.Push(score);
    return 0;
}

int Script_Settlement_FindCatapultSpot(ScriptStack& stack)
{
    int catapultType = stack.Pop<int>();
    Point32 target = stack.Pop<Point32>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    ScriptClassDefinition* definition = FindCatapultTypeDefinition(catapultType);
    stack.Push(FindSettlementCatapultSpot(settlement, target.x, target.y, nullptr, definition));
    return 0;
}

int Script_Settlement_BestGate(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int bestScore = kInitialGateScore;
    CVXGate* bestGate = nullptr;
    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        CObject* runtimeObject = object;
        if (!runtimeObject || !runtimeObject->CastTo(kGateRuntimeClassName))
        {
            continue;
        }

        CVXGate* gate = static_cast<CVXGate*>(object);
        unsigned int deltaX = static_cast<unsigned int>(gate->position.x) - static_cast<unsigned int>(target.x);
        unsigned int deltaY = static_cast<unsigned int>(gate->position.y) - static_cast<unsigned int>(target.y);
        unsigned int distance = IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
        int score = static_cast<int>(distance + static_cast<unsigned int>(gate->health / kGateHealthDistanceDivisor));
        if (score < bestScore)
        {
            bestScore = score;
            bestGate = gate;
        }
    }

    if (bestGate)
    {
        stack.PushHandle(bestGate->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Settlement_IdleAllGates(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        CObject* runtimeObject = object;
        if (!runtimeObject)
        {
            continue;
        }

        CVXGate* gate = static_cast<CVXGate*>(runtimeObject->CastTo(kGateRuntimeClassName));
        if (gate && gate->method != "idle")
        {
            gate->ClearCommands(true);
        }
    }
    return 0;
}

int Script_Settlement_OpenAllGates(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        CObject* runtimeObject = object;
        if (!runtimeObject)
        {
            continue;
        }

        CVXGate* gate = static_cast<CVXGate*>(runtimeObject->CastTo(kGateRuntimeClassName));
        if (!gate || gate->IsOpened() || gate->state == kGateStateSuppressingOpenCommand)
        {
            continue;
        }

        CommandDefinition* command = g_commandCatalog->FindCommandByName("opengate");
        if (!command)
        {
            ReportScriptError("No such command: opengate");
            return 0;
        }

        gate->ClearCommands(true);
        Point32 position;
        unsigned short targetId = 0xffff;
        unsigned int queueFlags = 1;
        unsigned char scriptFlag = 0;
        ExecuteObjectCommand(gate->Handle, command, &position, &targetId, &queueFlags, &scriptFlag,
                             settlement->player->playerIndex);
    }
    return 0;
}

int Script_Building_IsVeryBroken(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    stack.Push<bool>(building->health < building->maxhealth / kVeryBrokenHealthDivisor);
    return 0;
}

int Script_Settlement_CanBeCaptured_2(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(settlement->canBeCaptured != 0);
    return 0;
}

int Script_Settlement_IsStronghold(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(settlement && IsSettlementStronghold(settlement));
    return 0;
}

int Script_Settlement_IsVillage(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(settlement && IsSettlementVillage(settlement));
    return 0;
}

int Script_Settlement_IsOutpost(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(settlement && IsSettlementOutpost(settlement));
    return 0;
}

int Script_Settlement_IsShipyard(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push<bool>(settlement && IsSettlementShipyard(settlement));
    return 0;
}

int Script_Settlement_IsAlly(ScriptStack& stack)
{
    int playerId = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    bool isAlly = settlement &&
        (g_game->players[playerId - 1].diplomacyFlags[settlement->player->playerIndex] & kAllianceFlag) != 0;
    stack.Push(isAlly);
    return 0;
}

int Script_Settlement_IsEnemy(ScriptStack& stack)
{
    const int playerIndex = stack.Pop<int>() - 1;
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    const bool enemy = settlement
        && (g_game->players[playerIndex].diplomacyFlags[settlement->player->playerIndex]
            & AlliedDiplomacyFlag) == 0;
    stack.Push(enemy);
    return 0;
}

int Script_Settlement_IsOwn(ScriptStack& stack)
{
    const unsigned int playerId = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stack.Push(settlement && settlement->player->playerIndex == playerId - 1);
    return 0;
}

int Script_Settlement_IsIndependent(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        stack.Push(false);
        return 0;
    }

    const unsigned int ownerIndex = settlement->player->playerIndex;
    stack.Push(ownerIndex == FirstIndependentPlayer || ownerIndex == SecondIndependentPlayer);
    return 0;
}

int Script_Settlement_GetRel(ScriptStack& stack)
{
    const int playerIndex = stack.Pop<int>() - 1;
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        stack.Push<int>(InvalidSettlementRelation);
        return 0;
    }

    const unsigned int ownerIndex = settlement->player->playerIndex;
    if (ownerIndex == static_cast<unsigned int>(playerIndex))
    {
        stack.Push<int>(OwnSettlementRelation);
        return 0;
    }

    const bool allied = (g_game->players[playerIndex].diplomacyFlags[ownerIndex] & AlliedDiplomacyFlag) != 0;
    stack.Push<int>(allied ? AlliedSettlementRelation : EnemySettlementRelation);
    return 0;
}

int Script_Settlement_MaxPopulation(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::MaxPopulation' is uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    stack.Push(settlement->maxPopulation);
    return 0;
}

int Script_Settlement_SupplyCount(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement || !IsSettlementStronghold(settlement))
    {
        stack.Push<unsigned int>(0);
        ReleaseScriptString(className);
        return 0;
    }

    unsigned int count = 0;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* candidate = g_world->settlements[index];
        if (!candidate || candidate->player != settlement->player)
        {
            continue;
        }

        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(candidate->centralBuildingId));
        if (centralBuilding->definition->IsDerivedFromName(className->text)
            && FindNearestSupplySettlement(candidate) == settlement)
        {
            ++count;
        }
    }

    stack.Push(count);
    ReleaseScriptString(className);
    return 0;
}

int Script_Settlement_BestToSupply(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::BestToSupply' is uninitialized or invalid object.");
        return 0;
    }
    CVXSettlement* best = FindNearestSupplySettlement(settlement);
    if (best)
    {
        stack.PushHandle(best->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_SettlementCount_2(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    const unsigned int distance = stack.Pop<unsigned int>();
    const Point32 center = stack.Pop<Point32>();
    unsigned int count = 0;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement || !IsSettlementWithinDistance(settlement, center, distance))
        {
            continue;
        }
        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (centralBuilding->definition->IsDerivedFromName(className->text))
        {
            ++count;
        }
    }
    stack.Push(count);
    ReleaseScriptString(className);
    return 0;
}

int Script_FindRuins(ScriptStack& stack)
{
    const int level = stack.Pop<int>();
    const unsigned int distance = stack.Pop<unsigned int>();
    const Point32 center = stack.Pop<Point32>();
    CVXScriptObj* found = nullptr;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement || !IsSettlementWithinDistance(settlement, center, distance))
        {
            continue;
        }
        CVXScriptObj* building = static_cast<CVXScriptObj*>(ResolveHandle(settlement->centralBuildingId));
        if (!building->definition->IsDerivedFromName("BaseRuins"))
        {
            continue;
        }
        building = static_cast<CVXScriptObj*>(ResolveHandle(settlement->centralBuildingId));
        char path[RuinMinimumLevelPathCapacity];
        sprintf(path, "/%s/Settlement%d/Bld%d/minlevel",
            g_game->name.c_str(), settlement->settlementNumber, static_cast<unsigned int>(building->Handle));
        if (g_environment->GetInt(path) > level || !building->GetItemCount())
        {
            continue;
        }
        const unsigned int buildingRegion = ReadGaikaRegionCodeAtObjectPosition(building);
        const unsigned int centerRegion = ReadGaikaRegionCodeAtPosition(center.x, center.y);
        if (centerRegion == buildingRegion && g_game->randomGenerators[0].NextInt(0, 1) == 1)
        {
            found = building;
        }
    }
    if (found)
    {
        stack.PushHandle(found->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Settlement_FindBuilding(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("The function 'Settlement::FindBuilding' called for an uninitialized or invalid object.");
        ReleaseScriptString(className);
        stack.PushNullObject();
        return 0;
    }
    for (unsigned short handle : settlement->areaObjectIds)
    {
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (building->definition->IsDerivedFromName(className->text))
        {
            ReleaseScriptString(className);
            stack.PushHandle(building->Handle);
            return 0;
        }
    }
    ReleaseScriptString(className);
    stack.PushNullObject();
    return 0;
}

int Script_IsResearched(ScriptStack& stack)
{
    ScriptString* research = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'IsResearched' is uninitialized or invalid object.");
        return PushResearchAnswer(stack, research, false);
    }

    CommandDefinition* upgrade = g_commandCatalog->FindCommandByName(research->text);
    if (!upgrade)
    {
        ReportScriptError("No such upgrade %s", research->text);
        return PushResearchAnswer(stack, research, false);
    }

    stl::string source = upgrade->requirements;
    unsigned int position = 0;
    for (;;)
    {
        ResearchRequirement requirement = {
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position)};
        if (requirement.scope == "NamePlr")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(),
                settlement->player->playerIndex + 1, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researched");
        }

        if (requirement.scope == "NameSet")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(),
                settlement->settlementNumber, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researched");
        }

        if (position == EndOfResearchTokens)
            return PushResearchAnswer(stack, research, false);
    }
}

int Script_IsResearched_2(ScriptStack& stack)
{
    ScriptString* research = stack.PopString();
    int player = stack.Pop<int>();
    CommandDefinition* upgrade = g_commandCatalog->FindCommandByName(research->text);
    if (!upgrade)
    {
        ReportScriptError("No such upgrade %s", research->text);
        return PushResearchAnswer(stack, research, false);
    }

    stl::string source = upgrade->requirements;
    unsigned int position = 0;
    for (;;)
    {
        ResearchRequirement requirement = {
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position)};
        if (requirement.scope == "NamePlr")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researched");
        }

        if (requirement.scope == "NameSet")
        {
            ReportScriptError("%s is not player upgrade", research->text);
            return PushResearchAnswer(stack, research, false);
        }

        if (position == EndOfResearchTokens)
            return PushResearchAnswer(stack, research, false);
    }
}

int Script_IsResearching(ScriptStack& stack)
{
    ScriptString* research = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'IsResearching' is uninitialized or invalid object.");
        return PushResearchAnswer(stack, research, false);
    }

    CommandDefinition* upgrade = g_commandCatalog->FindCommandByName(research->text);
    if (!upgrade)
    {
        ReportScriptError("No such upgrade %s", research->text);
        return PushResearchAnswer(stack, research, false);
    }

    stl::string source = upgrade->requirements;
    unsigned int position = 0;
    for (;;)
    {
        ResearchRequirement requirement = {
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position)};
        if (requirement.scope == "NamePlr")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(),
                settlement->player->playerIndex + 1, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researching");
        }

        if (requirement.scope == "NameSet")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(),
                settlement->settlementNumber, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researching");
        }

        if (position == EndOfResearchTokens)
            return PushResearchAnswer(stack, research, false);
    }
}

int Script_IsResearching_2(ScriptStack& stack)
{
    ScriptString* research = stack.PopString();
    int player = stack.Pop<int>();
    CommandDefinition* upgrade = g_commandCatalog->FindCommandByName(research->text);
    if (!upgrade)
    {
        ReportScriptError("No such upgrade %s", research->text);
        return PushResearchAnswer(stack, research, false);
    }

    stl::string source = upgrade->requirements;
    unsigned int position = 0;
    for (;;)
    {
        ResearchRequirement requirement = {
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position),
            ReadNextDelimitedToken(&source, &position)};
        if (requirement.scope == "NamePlr")
        {
            char path[MAX_PATH];
            sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, requirement.variable.c_str());
            requirement.value = g_environment->GetString(path);
            return PushResearchAnswer(stack, research, requirement.value == "researching");
        }

        if (requirement.scope == "NameSet")
        {
            ReportScriptError("%s is not player upgrade", research->text);
            return PushResearchAnswer(stack, research, false);
        }

        if (position == EndOfResearchTokens)
            return PushResearchAnswer(stack, research, false);
    }
}

int Script_GetCmdCost(ScriptStack& stack)
{
    int* food = stack.PopObject<int>();
    int* gold = stack.PopObject<int>();
    ScriptString* commandName = stack.PopString();
    CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
    bool found = command != 0;
    if (found)
    {
        *food = command->foodCost;
        *gold = command->goldCost;
    }
    ReleaseScriptString(commandName);
    stack.Push(found);
    return 0;
}

int Script_Settlement_Reserve(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::Reserve' is uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    char path[kSettlementPathCapacity];
    sprintf(path, "/%s/Settlement%d/Reserve%d", g_game->name.c_str(),
        settlement->settlementNumber, settlement->player->playerIndex);
    int percent = g_environment->GetInt(path);
    if (percent <= 0)
    {
        stack.Push<int>(0);
        return 0;
    }

    sprintf(path, "/%s/Settlement%d/GoldSpentOnArmy%d", g_game->name.c_str(),
        settlement->settlementNumber, settlement->player->playerIndex);
    int goldSpent = g_environment->GetInt(path);
    sprintf(path, "/%s/Settlement%d/ReservedAt%d", g_game->name.c_str(),
        settlement->settlementNumber, settlement->player->playerIndex);
    int reservedAt = g_environment->GetInt(path);
    unsigned int spending = static_cast<unsigned int>(goldSpent) - static_cast<unsigned int>(reservedAt);
    int reservedGold = static_cast<int>(spending * static_cast<unsigned int>(percent)) / kPercentScale;
    stack.Push(reservedGold);
    return 0;
}

int Script_Settlement_StopReserving(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::StopReserving' is uninitialized or invalid object.");
        return 0;
    }

    char path[kSettlementPathCapacity];
    sprintf(path, "/%s/Settlement%d/Reserve%d", g_game->name.c_str(),
        settlement->settlementNumber, settlement->player->playerIndex);
    g_environment->SetInt(path, 0);
    return 0;
}

int Script_Settlement_ReserveFor(ScriptStack& stack)
{
    int percent = stack.Pop<int>();
    ScriptString* tech = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::ReserveFor' is uninitialized or invalid object.");
        ReleaseScriptString(tech);
        stack.Push(false);
        return 0;
    }
    if (!g_commandCatalog->FindCommandByName(tech->text))
    {
        ReportScriptError("No such command %s", tech->text);
        ReleaseScriptString(tech);
        stack.Push(false);
        return 0;
    }

    char key[SettlementKeyCapacity];
    FormatSettlementKey(key, "/%s/Settlement%d/Reserve%d", settlement);
    int reservedPercent = g_environment->GetInt(key);
    bool isNewReservation = reservedPercent <= 0;
    if (!isNewReservation)
    {
        FormatSettlementKey(key, "/%s/Settlement%d/ReserveFor%d", settlement);
        stl::string reservedTech = g_environment->GetString(key);
        bool isSameTech = reservedTech == tech->text;
        if (!isSameTech || percent == reservedPercent)
        {
            ReleaseScriptString(tech);
            stack.Push(isSameTech);
            return 0;
        }
    }

    FormatSettlementKey(key, "/%s/Settlement%d/Reserve%d", settlement);
    g_environment->SetInt(key, percent);
    FormatSettlementKey(key, "/%s/Settlement%d/ReserveFor%d", settlement);
    g_environment->SetString(key, tech->text);
    if (isNewReservation)
    {
        FormatSettlementKey(key, "/%s/Settlement%d/GoldSpentOnArmy%d", settlement);
        int goldSpentOnArmy = g_environment->GetInt(key);
        FormatSettlementKey(key, "/%s/Settlement%d/ReservedAt%d", settlement);
        g_environment->SetInt(key, goldSpentOnArmy);
    }
    ReleaseScriptString(tech);
    stack.Push(true);
    return 0;
}

int Script_Settlement_CanAfford(ScriptStack& stack)
{
    int food = stack.Pop<int>();
    int gold = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    bool canAfford = false;
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'CanAfford' is uninitialized or invalid object.");
    }
    else
    {
        canAfford = GetSettlementMaxAffordCount(settlement, 0, gold, food, 1) > 0;
    }
    stack.Push(canAfford);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 215 of 269 trials agree. First difference: call #5 to 006c4bc0: stack argument 5 is 0x1 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
int Script_Settlement_MaxAffordCount(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int affordableCount = 0;
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'AffordCount' is uninitialized or invalid object.");
    }
    else
    {
        CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
        if (!command)
            ReportScriptError("No such command %s", commandName->text);
        else
            affordableCount = GetCommandAffordCount(settlement, command, commandName->text);
    }
    ReleaseScriptString(commandName);
    stack.Push(affordableCount);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 207 of 269 trials agree. First difference: call #5 to 006c4bc0: stack argument 5 is 0x1 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
int Script_Settlement_CanAfford_2(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    bool canAfford = false;
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'CanAfford' is uninitialized or invalid object.");
    }
    else
    {
        CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
        if (!command)
            ReportScriptError("No such command %s", commandName->text);
        else
            canAfford = GetCommandAffordCount(settlement, command, commandName->text) >= 1;
    }
    ReleaseScriptString(commandName);
    stack.Push(canAfford);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 205 of 269 trials agree. First difference: call #5 to 006c4bc0: stack argument 5 is 0x1 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
int Script_Settlement_CanAfford_3(ScriptStack& stack)
{
    int count = stack.Pop<int>();
    ScriptString* commandName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    bool canAfford = false;
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'CanAfford' is uninitialized or invalid object.");
    }
    else
    {
        CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
        if (!command)
            ReportScriptError("No such command %s", commandName->text);
        else
            canAfford = count <= GetCommandAffordCount(settlement, command, commandName->text);
    }
    ReleaseScriptString(commandName);
    stack.Push(canAfford);
    return 0;
}

int Script_Settlement_FindResearchLab(ScriptStack& stack)
{
    ScriptString* technologyName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CommandDefinition* research = g_commandCatalog->FindCommandByName(technologyName->text);
    if (!research)
    {
        ReportScriptError("No such upgrade %s", technologyName->text);
    }
    ReleaseScriptString(technologyName);

    CVXBuilding* found = 0;
    if (research)
    {
        for (stl::deque<unsigned short>::iterator buildingId = settlement->areaObjectIds.begin();
            buildingId != settlement->areaObjectIds.end(); ++buildingId)
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(*buildingId));
            if (BuildingSupportsResearch(building, research))
            {
                found = building;
                break;
            }
        }
    }

    if (found)
    {
        stack.PushHandle(found->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Settlement_CanResearch(ScriptStack& stack)
{
    ScriptString* researchName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'CanResearch' is uninitialized or invalid object.");
        ReleaseScriptString(researchName);
        stack.Push(false);
        return 0;
    }

    CommandDefinition* research = g_commandCatalog->FindCommandByName(researchName->text);
    if (!research)
    {
        ReportScriptError("No such upgrade %s", researchName->text);
        ReleaseScriptString(researchName);
        stack.Push(false);
        return 0;
    }
    if (!FindIdleUpgradeResearchBuilding(settlement, research))
    {
        ReleaseScriptString(researchName);
        stack.Push(false);
        return 0;
    }

    stl::string requirements = research->requirements;
    unsigned int position = 0;
    for (;;)
    {
        const stl::string scope = ReadNextDelimitedToken(&requirements, &position);
        const stl::string name = ReadNextDelimitedToken(&requirements, &position);
        stl::string value = ReadNextDelimitedToken(&requirements, &position);
        if (scope == "NamePlr" || scope == "NameSet")
        {
            // TODO: unverified, no check reaches it: which values of the variable allow the research.
            value = scope == "NamePlr" ? GetPlayerVariable(settlement->player->playerIndex + 1, name)
                                       : GetSettlementVariable(settlement->settlementNumber, name);
            ReleaseScriptString(researchName);
            stack.Push(value.empty());
            return 0;
        }
        if (position == kEndOfText)
        {
            // TODO: unverified, no check reaches it: the answer for an upgrade without a variable.
            ReleaseScriptString(researchName);
            stack.Push(false);
            return 0;
        }
    }
}

int Script_Settlement_Research(ScriptStack& stack)
{
    ScriptString* researchName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::Research' is uninitialized or invalid object.");
        ReleaseScriptString(researchName);
        return 0;
    }
    CommandDefinition* research = g_commandCatalog->FindCommandByName(researchName->text);
    if (!research)
    {
        ReportScriptError("No such upgrade %s", researchName->text);
        ReleaseScriptString(researchName);
        return 0;
    }
    if (GetSettlementMaxAffordCount(settlement, research->populationCost, research->goldCost, research->foodCost, 1) < 1)
    {
        ReleaseScriptString(researchName);
        return 0;
    }
    CVXBuilding* building = FindIdleUpgradeResearchBuilding(settlement, research);
    if (building)
    {
        unsigned int queueFlags = QueueResearch;
        unsigned char scriptFlag = 0;
        unsigned short targetId = NoResearchTarget;
        Point32 position = {static_cast<unsigned short>(building->Handle), 0};
        ExecuteObjectCommand(building->Handle, research, &position, &targetId, &queueFlags, &scriptFlag,
                             settlement->player->playerIndex);
    }
    ReleaseScriptString(researchName);
    return 0;
}

int Script_Settlement_GoldSpentOnArmy(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::GoldSpentOnArmy' is uninitialized or invalid object.");
        return 0;
    }
    char path[256];
    sprintf(path, "/%s/Settlement%d/GoldSpentOnArmy%d",
            g_game->name, settlement->settlementNumber, settlement->player->playerIndex);
    stack.Push(g_environment->GetInt(path));
    return 0;
}

int Script_Settlement_SpentGoldOnArmy(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(
            "Parameter #1 in function 'Settlement::SpentGoldOnArmy' is uninitialized or invalid object.");
        return 0;
    }

    char path[256];
    sprintf(path, "/%s/Settlement%d/GoldSpentOnArmy%d",
        g_game->name.c_str(), settlement->settlementNumber, settlement->player->playerIndex);
    int spent = g_environment->GetInt(path);
    g_environment->SetInt(path, WrappedSum(spent, amount));
    return 0;
}

int Script_Settlement_GoldSpentOnTech(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::GoldSpentOnTech' is uninitialized or invalid object.");
        return 0;
    }
    char path[256];
    sprintf(path, "/%s/Settlement%d/GoldSpentOnTech%d",
            g_game->name, settlement->settlementNumber, settlement->player->playerIndex);
    stack.Push(g_environment->GetInt(path));
    return 0;
}

int Script_Settlement_SpentGoldOnTech(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(
            "Parameter #1 in function 'Settlement::SpentGoldOnTech' is uninitialized or invalid object.");
        return 0;
    }

    char path[256];
    sprintf(path, "/%s/Settlement%d/GoldSpentOnTech%d",
        g_game->name.c_str(), settlement->settlementNumber, settlement->player->playerIndex);
    int spent = g_environment->GetInt(path);
    g_environment->SetInt(path, WrappedSum(spent, amount));
    return 0;
}

int Script_Settlement_CheckTechBudget(ScriptStack& stack)
{
    int budgetPercent = stack.Pop<int>();
    ScriptString* technology = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::CheckTechBudget' is uninitialized or invalid object.");
        ReleaseScriptString(technology);
        stack.Push(false);
        return 0;
    }

    const CommandDefinition* command = g_commandCatalog->FindCommandByName(technology->text);
    if (!command)
    {
        ReportScriptError("No such command %s", technology->text);
        ReleaseScriptString(technology);
        stack.Push(false);
        return 0;
    }

    int cost = command->goldCost;
    int availableGold = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId))->cur_gold;
    int reservedGold = GetReservedGold(settlement);

    if (GetBudgetValue(settlement, RESERVE_PERCENT_KEY) != 0 && IsTechnologyReserved(settlement, technology->text))
    {
        if (cost <= reservedGold)
        {
            ReleaseScriptString(technology);
            stack.Push(true);
            return 0;
        }
        cost -= reservedGold;
    }

    int armySpending = GetBudgetValue(settlement, ARMY_SPENDING_KEY);
    int technologySpending = GetBudgetValue(settlement, TECHNOLOGY_SPENDING_KEY);
    ReleaseScriptString(technology);

    int technologyTotal = technologySpending + cost;
    int totalFunds = armySpending + availableGold - reservedGold + technologyTotal;
    stack.Push(technologyTotal <= totalFunds * budgetPercent / 100);
    return 0;
}

int Script_NearestStronghold(ScriptStack& stack)
{
    unsigned int playerFilter = stack.Pop<unsigned int>();
    unsigned int playerNumber = stack.Pop<unsigned int>();
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestStronghold(
        position.x, position.y, static_cast<int>(playerNumber - 1), playerFilter);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_NearestStronghold_2(ScriptStack& stack)
{
    unsigned int playerNumber = stack.Pop<unsigned int>();
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestStronghold(
        position.x, position.y, static_cast<int>(playerNumber - 1), DefaultSettlementPlayerFilter);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_NearestStronghold_3(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestStronghold(position.x, position.y, -1, DefaultSettlementPlayerFilter);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_GetSettlements(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(static_cast<unsigned int>(stack.Pop<int>()) - 1);
    ScriptString* filter = stack.PopString();
    ScriptObjectList* settlements = new ScriptObjectList;
    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || (playerIndex >= 0 && settlement->player->playerIndex != playerIndex))
        {
            continue;
        }

        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (building->GetSelectionClass()->IsDerivedFromName(filter->text))
        {
            building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
            settlements->objectIds.push_back(building->Handle);
        }
        world = g_world;
    }

    ReleaseScriptString(filter);
    ++settlements->referenceCount;
    stack.PushNullObject();
    stack.Push(settlements);
    stack.PushCleanupRecord(ObjectListScriptValueType);
    return 0;
}

int Script_NearestSet(ScriptStack& stack)
{
    unsigned int playerFilter = stack.Pop<unsigned int>();
    unsigned int playerNumber = stack.Pop<unsigned int>();
    ScriptString* className = stack.PopString();
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestSettlementByClass(
        position.x, position.y, className->text, static_cast<int>(playerNumber - 1), playerFilter);
    ReleaseScriptString(className);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_NearestSet_2(ScriptStack& stack)
{
    unsigned int playerNumber = stack.Pop<unsigned int>();
    ScriptString* className = stack.PopString();
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestSettlementByClass(
        position.x, position.y, className->text, static_cast<int>(playerNumber - 1), DefaultSettlementPlayerFilter);
    ReleaseScriptString(className);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_NearestSet_3(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    CVXSettlement* settlement = FindNearestSettlementByClass(
        position.x, position.y, "Building", -1, DefaultSettlementPlayerFilter);
    stack.PushHandle(settlement ? settlement->Handle : 0xffff);
    return 0;
}

int Script_Settlement_GetEconomyScript(ScriptStack& stack)
{
    unsigned int playerNumber = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    unsigned int script = GetSettlementEconomyScript(settlement, static_cast<int>(playerNumber - 1));
    stack.Push(script);
    return 0;
}

int Script_Settlement_RunEconomyScript(ScriptStack& stack)
{
    int script = stack.Pop<int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    settlement->player->ai->RunSettlementEconomyScript(settlement, script);
    return 0;
}

int Script_Settlement_EconomyScript(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXAI* ai = settlement->player->ai;
    unsigned int script = ai ? ai->GetSettlementEconomyScript(settlement) : 0;
    stack.Push(script);
    return 0;
}

int Script_Settlement_GetGaika(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    unsigned int gaika = settlement ? static_cast<unsigned short>(GetSettlementGaika(settlement)) : 0;
    stack.Push(gaika);
    return 0;
}

int Script_Settlement_CancelSupply(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::CancelSupply' is uninitialized or invalid object.");
        return 0;
    }

    unsigned char scriptFlag = 0;
    unsigned int queueFlags = 1;
    const unsigned int playerIndex = settlement->player->playerIndex;
    unsigned short targetId = InvalidObjectHandle;
    CHandleObject* building = static_cast<CHandleObject*>(ResolveHandle(settlement->centralBuildingId));
    const unsigned short buildingId = building->Handle;
    Point32 position;
    ExecuteObjectCommand(buildingId, g_commandCatalog->FindCommandByName("stoptribute"), &position,
        &targetId, &queueFlags, &scriptFlag, playerIndex);
    return 0;
}

int Script_Gate_Inside(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("Parameter #1 in function 'Gate::Inside( Squad )' is uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    int playerIndex = squadId & SquadPlayerMask;
    unsigned int squadIndex = squadId >> SquadIndexShift;
    stl::deque<unsigned short>::iterator unit = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
    for (; unit != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++unit)
    {
        CVXUnit* member = static_cast<CVXUnit*>(ResolveHandle(*unit));
        if (!gate->HasEmptyPathToSettlementDestination(member))
        {
            stack.Push(false);
            return 0;
        }
    }

    stack.Push(true);
    return 0;
}

int Script_Gate_Outside(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("Parameter #1 in function 'Gate::Outside( Squad )' is uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    int playerIndex = squadId & SquadPlayerMask;
    unsigned int squadIndex = squadId >> SquadIndexShift;
    stl::deque<unsigned short>::iterator unit = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
    for (; unit != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++unit)
    {
        CVXUnit* member = static_cast<CVXUnit*>(ResolveHandle(*unit));
        if (gate->HasEmptyPathToSettlementDestination(member))
        {
            stack.Push(false);
            return 0;
        }
    }

    stack.Push(true);
    return 0;
}

int Script_Settlement_UpgradeBestBarrack(ScriptStack& stack)
{
    unsigned int bestScore = stack.Pop<unsigned int>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(
            "Parameter #1 in function 'Settlement::UpgradeBestBarrack' is uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    CVXBarrack* bestBarrack = 0;
    CommandDefinition* bestCommand = 0;
    ScriptObjectList selection;
    unsigned int time = g_game->commandTime;
    if (time > FirstBarrackUpgradeTime)
    {
        for (unsigned int index = 0; index < settlement->areaObjectIds.size(); ++index)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(settlement->areaObjectIds[index]));
            if (!IsBarracks(object) || !object)
                continue;

            CObject* typeObject = static_cast<CObject*>(object);
            if (!typeObject)
                continue;

            CVXBarrack* barrack = static_cast<CVXBarrack*>(typeObject->CastTo(g_cvxBarrackClassName));
            if (!barrack)
                continue;

            CommandDefinition* command = g_commandCatalog->FindCommandByName("Barrack Level 1");
            stl::string text;
            selection.objectIds.clear();
            selection.objectIds.push_back(barrack->Handle);

            if (!ReadLocalizedTextForCopiedObjectSelection(command, &selection, &text))
            {
                command = 0;
                if (time >= SecondBarrackUpgradeTime)
                {
                    command = g_commandCatalog->FindCommandByName("Barrack Level 2");
                    if (!ReadLocalizedTextForCopiedObjectSelection(command, &selection, &text))
                    {
                        command = 0;
                        if (time >= ThirdBarrackUpgradeTime)
                        {
                            unsigned int race = barrack->ReadDefinitionExtensionWord();
                            const char* prefix = GetRaceLetterPrefix(race, 0);
                            char commandName[32];
                            sprintf(commandName, "%sBarrack Level 3", prefix);
                            command = g_commandCatalog->FindCommandByName(commandName);
                            if (!ReadLocalizedTextForCopiedObjectSelection(command, &selection, &text))
                                command = 0;
                        }
                    }
                }
            }

            if (static_cast<unsigned int>(barrack->GetCommandCount()) > bestScore && command)
            {
                bestScore = barrack->GetCommandCount();
                bestBarrack = barrack;
                bestCommand = command;
            }
        }
    }

    if (bestBarrack)
    {
        unsigned int queueFlags = 0;
        unsigned char scriptFlag = 0;
        unsigned short target = InvalidTargetId;
        Point32 position = {};
        ExecuteObjectCommand(bestBarrack->Handle, bestCommand, &position, &target,
            &queueFlags, &scriptFlag, bestBarrack->player->playerIndex);
    }
    stack.Push(bestBarrack != 0);
    return 0;
}

int Script_Settlement_RepairAll(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #1 in function 'Settlement::RepairAll' is uninitialized or invalid object.");
        return 0;
    }

    for (unsigned int index = 0; index < settlement->areaObjectIds.size(); ++index)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->areaObjectIds[index]));
        if (!building || building->buildingState != BrokenBuildingState)
            continue;

        for (stl::list<unsigned int>::iterator commandIndex = building->definition->commonCommands.begin();
             commandIndex != building->definition->commonCommands.end(); ++commandIndex)
        {
            CommandDefinition* command = g_commandCatalog->GetCommandByIndex(*commandIndex);
            if (command->actionName != "repair")
                continue;

            if (GetSettlementMaxAffordCount(settlement, command->populationCost,
                command->goldCost, command->foodCost, 1) >= 1)
            {
                Point32 position;
                unsigned short target = InvalidTargetId;
                unsigned int queueFlags = 1;
                unsigned char scriptFlag = 0;
                ExecuteObjectCommand(building->Handle, command, &position, &target,
                    &queueFlags, &scriptFlag, building->player->playerIndex);
            }
            break;
        }
    }
    return 0;
}
