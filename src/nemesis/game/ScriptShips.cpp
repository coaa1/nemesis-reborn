#include "game/ScriptShips.h"

#include "base/Geometry.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/ArmySquad.h"
#include "game/GlobalAI.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Ship.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "world/SpatialCoverage.h"
#include "world/UnitPathDestination.h"

#include "stl/deque.h"
#include "stl/vector.h"

namespace
{
const unsigned int kInitialCandidateDistance = 900000000;
const unsigned int kBoardingDistance = 150;
const int kStayPointAttempts = 100;
const int kStayPointRadius = 500;
const unsigned int kActionRetryDelay = 1500;
const int kActionWithoutAttackTarget = 4;
const int kScriptWaitResult = 3;
const unsigned int kNavigationCellShift = 4;
const unsigned int kOccupancyWordShift = 5;
const unsigned int kOccupancyWordMask = (1u << kOccupancyWordShift) - 1;

void RemoveInvalidBoardingCandidates(CVXShip* ship)
{
    auto& candidates = ship->unitstoboard.objectIds;
    for (auto candidate = candidates.begin(); candidate != candidates.end();)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*candidate));
        if (!unit || unit->IsDead())
        {
            candidates.erase(candidate);
            candidate = candidates.begin();
        }
        else
        {
            ++candidate;
        }
    }
}

unsigned int BoardingCandidateDistance(const CVXUnit* unit, const CVXShip* ship)
{
    unsigned int dx = static_cast<unsigned int>(unit->position.x) - static_cast<unsigned int>(ship->position.x);
    unsigned int dy = static_cast<unsigned int>(unit->position.y) - static_cast<unsigned int>(ship->position.y);
    return IntegerSquareRoot(dx * dx + dy * dy);
}

// Drops the units that died or no longer exist from the queue of those waiting to board.
void RemoveInvalidBoardingCandidates(stl::deque<unsigned short>& candidates)
{
    stl::deque<unsigned short>::iterator position = candidates.begin();
    while (position != candidates.end())
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*position));
        if (!unit || unit->IsDead())
        {
            candidates.erase(position);
            position = candidates.begin();
        }
        else
        {
            ++position;
        }
    }
}

// The list behind the reference, looked up again when the reference does not know it yet.
ScriptObjectList* GetList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        char* base = static_cast<char*>(ResolveHandle(reference.resourceId));
        reference.cachedObject = base ? reinterpret_cast<ScriptObjectList*>(base + reference.offset) : 0;
    }
    return reference.cachedObject;
}

int CountListedObjects(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
        reference.ResolveList(&reference.cachedObject);
    return reference.cachedObject->objectIds.size();
}

// Gives up one reference to the list and deletes it when nobody else holds or owns it.
void ReleaseList(ScriptObjListReference& reference)
{
    ScriptObjectList* list = GetList(reference);
    if (!list)
        return;

    --list->referenceCount;
    if (list->referenceCount == 0 && !list->owned)
        delete list;
}

enum ShipScriptValueType
{
    ShipScriptVoid = 0,
    ShipScriptInteger = 1,
    ShipScriptPoint = 6,
    ShipScriptBoolean = 7,
    ShipScriptUnit = 21,
    ShipScriptObjectList = 23,
    ShipScriptShip = 45
};

unsigned int GetNativeScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

const int kConstructionLatentParameter = 13;
const int kIdleLatentParameter = 4;
const unsigned int kSquadPlayerMask = 15;
const unsigned int kSquadIndexMask = 4095;
const unsigned int kSquadIndexShift = 4;
const unsigned int kTransportCommandClearFlags = 2;
const unsigned int kUnsetTransportCoordinate = static_cast<unsigned int>(-1);
}

int Script_Ship_NotifyBoardUnit(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'NotifyBoardUnit' called for an uninitialized or invalid object.");
    }
    else if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'NotifyBoardUnit' is uninitialized or invalid object.");
    }
    else
    {
        ship->QueueUnitForBoarding(unit);
    }
    return 0;
}

int Script_Ship_AreUnitsToBoard(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'AreUnitsToBoard' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
    if (holder->units == holder->maxunits)
    {
        ship->unitstoboard.objectIds.clear();
    }
    else
    {
        RemoveInvalidBoardingCandidates(ship);
    }
    stack.Push(!ship->unitstoboard.objectIds.empty());
    return 0;
}

int Script_Ship_BestCandidateToBoard(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    CVXUnit* bestCandidate = nullptr;
    unsigned int bestDistance = kInitialCandidateDistance;
    if (!ship)
    {
        ReportScriptError("The function 'BestCandidateToBoard' called for an uninitialized or invalid object.");
    }
    else
    {
        RemoveInvalidBoardingCandidates(ship);
        auto& candidates = ship->unitstoboard.objectIds;
        for (auto position = candidates.begin(); position != candidates.end(); ++position)
        {
            CVXUnit* candidate = static_cast<CVXUnit*>(ResolveHandle(*position));
            unsigned int distance = BoardingCandidateDistance(candidate, ship);
            if (distance < bestDistance && static_cast<unsigned int>(candidate->holderId == 0) != ship->holderId)
            {
                bestDistance = distance;
                bestCandidate = candidate;
            }
        }
    }
    if (bestCandidate)
    {
        stack.PushHandle(bestCandidate->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Ship_BoardUnit(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'BoardUnit' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'BoardUnit' is uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    bool boarded = BoardingCandidateDistance(unit, ship) < kBoardingDistance && ship->BoardUnit(unit) != 0;
    stack.Push(boarded);
    return 0;
}

int Script_Ship_NotifyBoardUnitCancel(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'NotifyBoardUnitCancel' called for an uninitialized or invalid object.");
    }
    else if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'NotifyBoardUnitCancel' is uninitialized or invalid object.");
    }
    else
    {
        ship->CancelUnitBoarding(unit);
    }
    return 0;
}

int Script_Ship_NotifyShipBoardingCancel(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'NotifyShipBoardingCancel' called for an uninitialized or invalid object.");
        return 0;
    }
    ship->CancelBoarding();
    return 0;
}

int Script_Ship_UnboardUnits(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference units = stack.Pop<ScriptObjListReference>();
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'UnboardUnits' called for an uninitialized or invalid object.");
        return 0;
    }

    stl::vector<Point32> positions;
    CollectShipUnboardingPositions(ship->position.x, ship->position.y, &positions);
    for (int index = 0; index < CountListedObjects(units) && !positions.empty(); ++index)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(GetList(units)->objectIds[index]));
        CVXHolder* holder = static_cast<CVXHolder*>(ship->ResolveContainingObject());
        if (unit->holderId == holder->Handle)
        {
            Point32 position = TakeRandomPoint(&positions);
            unit->ExitHolder(position.x, position.y);
        }
    }
    ReleaseList(units);
    return 0;
}

int Script_Ship_UnboardAllUnits(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'UnboardAllUnits' called for an uninitialized or invalid object.");
        return 0;
    }
    UnboardAllShipUnits(ship);
    return 0;
}

int Script_Ship_FindPointToStay(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    unsigned int region = ReadGaikaRegionCodeAtObjectPosition(ship);
    for (int attempt = 0; attempt < kStayPointAttempts; ++attempt)
    {
        int dy = g_game->randomGenerators[0].NextInt(-kStayPointRadius, kStayPointRadius);
        int dx = g_game->randomGenerators[0].NextInt(-kStayPointRadius, kStayPointRadius);
        unsigned int y = static_cast<unsigned int>(ship->position.y) + static_cast<unsigned int>(dy);
        unsigned int x = static_cast<unsigned int>(ship->position.x) + static_cast<unsigned int>(dx);
        if (ReadGaikaRegionCodeAtPosition(x, y) != region)
        {
            continue;
        }

        const SpatialBitGrid& grid = g_world->coverageGrid;
        unsigned int cellX = x >> kNavigationCellShift;
        unsigned int cellY = y >> kNavigationCellShift;
        unsigned int word = grid.words[cellY * grid.wordsPerRow + (cellX >> kOccupancyWordShift)];
        bool blocked = ((word >> (cellX & kOccupancyWordMask)) & 1) != 0;
        if (!blocked && IsDestinationClear(ship, x, y, ship->definition->stepLength))
        {
            Point32 position;
            position.x = static_cast<int>(x);
            position.y = static_cast<int>(y);
            stack.Push(position);
            return 0;
        }
    }
    stack.Push(ship->position);
    return 0;
}

int Script_Ship_UnitsCount(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'UnitsCount' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
    stack.Push(holder->units);
    return 0;
}

int Script_Ship_UnitsMax(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'UnitsMax' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
    stack.Push(holder->maxunits);
    return 0;
}

int Script_SetActionAndClearAttackTarget(ScriptStack& stack)
{
    stack.PopStorage<unsigned char>();
    unsigned int* delay = stack.PopStorage<unsigned int>();
    CVXShip* ship = stack.PopObject<CVXShip>();
    *delay = kActionRetryDelay;
    if (ship->bBuildAnimation == 0)
    {
        ship->forceIdleRequested = 1;
        ship->SetAction(kActionWithoutAttackTarget);
        short target = -1;
        ship->SetAttackTarget(&target);
    }
    return kScriptWaitResult;
}

int Script_Ship_HasAiTransport(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'HasAiTransport' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(ship->aiTransport != kEmptyTextLiteral);
    return 0;
}

int Script_Ship_GetUnitsOnBoard(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
    ScriptObjectList* units = new ScriptObjectList(holder->containedUnits);
    ++units->referenceCount;
    stack.PushHandle(holder->Handle);
    stack.Push<ScriptObjectList*>(units);
    stack.PushCleanupRecord(ShipScriptObjectList);
    return 0;
}

int Script_Ship_ApplyAiTransport(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
        return 0;

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
    ScriptObjectList units(holder->containedUnits);
    stl::deque<unsigned int>* squadReferences = 0;
    UnboardAllShipUnits(ship);
    RebuildUniqueSquadReferencesFromUnits(&units, &squadReferences);

    if (squadReferences)
    {
        for (stl::deque<unsigned int>::iterator current = squadReferences->begin();
             current != squadReferences->end(); ++current)
        {
            unsigned int x = ship->transportSearchPosition.firstValue;
            unsigned int y = ship->transportSearchPosition.secondValue;
            const char* command = ship->aiTransport.c_str();
            unsigned int reference = *current;
            ArmySquad* stateSource = GetPlayerSquad(reference & kSquadPlayerMask,
                (reference >> kSquadIndexShift) & kSquadIndexMask);
            reference = *current;
            ArmySquad* squad = GetPlayerSquad(reference & kSquadPlayerMask,
                (reference >> kSquadIndexShift) & kSquadIndexMask);
            SetSquadCommand(squad, stateSource->state, 0, kTransportCommandClearFlags, command, x, y);
        }
    }

    ship->aiTransport = kEmptyTextLiteral;
    ship->transportSearchPosition.firstValue = kUnsetTransportCoordinate;
    ship->transportSearchPosition.secondValue = kUnsetTransportCoordinate;
    delete squadReferences;
    return 0;
}

int Script_Ship_ClearAiTransport(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
        return 0;

    ship->aiTransport = kEmptyTextLiteral;
    ship->transportSearchPosition.firstValue = kUnsetTransportCoordinate;
    ship->transportSearchPosition.secondValue = kUnsetTransportCoordinate;
    return 0;
}

int Script_Ship_GetTransPt(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    stack.Push(ship->transportSearchPosition);
    return 0;
}

int Script_Ship_NumUnitsToBoard(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'NumUnitsToBoard' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push<int>(static_cast<int>(ship->unitstoboard.objectIds.size()));
    return 0;
}

int Script_Ship_IsBuilding(ScriptStack& stack)
{
    CVXShip* ship = stack.PopObject<CVXShip>();
    if (!ship)
    {
        ReportScriptError("The function 'IsBuilding' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(ship->BuildFrame > 0);
    return 0;
}

int RegisterShipScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterLatentScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_AnimateConstruction),
        "Ship::ShowBuildAnimation", kConstructionLatentParameter, ShipScriptVoid, 2, ShipScriptShip, ShipScriptPoint);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_NotifyBoardUnit),
        "Ship::NotifyBoardUnit", ShipScriptVoid, 2, ShipScriptShip, ShipScriptUnit);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_AreUnitsToBoard),
        "Ship::AreUnitsToBoard", ShipScriptBoolean, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_BestCandidateToBoard),
        "Ship::BestCandidateToBoard", ShipScriptUnit, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_BoardUnit),
        "Ship::BoardUnit", ShipScriptBoolean, 2, ShipScriptShip, ShipScriptUnit);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_NotifyBoardUnitCancel),
        "Ship::NotifyBoardUnitCancel", ShipScriptVoid, 2, ShipScriptShip, ShipScriptUnit);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_NotifyShipBoardingCancel),
        "Ship::NotifyShipBoardingCancel", ShipScriptVoid, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_UnboardUnits),
        "Ship::UnboardUnits", ShipScriptVoid, 2, ShipScriptShip, ShipScriptObjectList);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_UnboardAllUnits),
        "Ship::UnboardAllUnits", ShipScriptVoid, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_IsPointInWater),
        "IsPointInWater", ShipScriptBoolean, 1, ShipScriptPoint);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_FindPointToStay),
        "Ship::FindPointToStay", ShipScriptPoint, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_UnitsCount),
        "Ship::UnitsCount", ShipScriptInteger, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_UnitsMax),
        "Ship::UnitsMax", ShipScriptInteger, 1, ShipScriptShip);
    RegisterLatentScriptFunction(registry, GetNativeScriptCallbackAddress(Script_SetActionAndClearAttackTarget),
        "Ship::Idle", kIdleLatentParameter, ShipScriptVoid, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_HasAiTransport),
        "Ship::HasAiTransport", ShipScriptBoolean, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_GetUnitsOnBoard),
        "Ship::GetUnitsOnBoard", ShipScriptObjectList, 1, ShipScriptShip);
    registry->RegisterFunctionFromSignature(GetNativeScriptCallbackAddress(Script_Ship_ApplyAiTransport),
        "Ship::ApplyAiTransport", reinterpret_cast<const unsigned char*>("void, Ship ship"));
    registry->RegisterFunctionFromSignature(GetNativeScriptCallbackAddress(Script_Ship_ClearAiTransport),
        "Ship::ClearAiTransport", reinterpret_cast<const unsigned char*>("void, Ship ship"));
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_GetTransPt),
        "Ship::GetTransPt", ShipScriptPoint, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_IsBuilding),
        "Ship::IsBuilding", ShipScriptBoolean, 1, ShipScriptShip);
    RegisterScriptFunction(registry, GetNativeScriptCallbackAddress(Script_Ship_NumUnitsToBoard),
        "Ship::NumUnitsToBoard", ShipScriptInteger, 1, ShipScriptShip);
    return 0;
}
