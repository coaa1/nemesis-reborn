#include "game/ScriptStrategicMap.h"

#include "base/Geometry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/GlobalAI.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGaika.h"
#include "game/ScriptObjects.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/SmartPathGraph.h"

#include "stl/deque.h"

namespace
{
const int kWaterRegionCategory = 1;
const int kUnspecifiedPathOption = -1;

int ScriptPlayerIndex(int playerId)
{
    return static_cast<int>(static_cast<unsigned int>(playerId) - 1u);
}

const unsigned short kSkippedSquadSourceRegion = 1;
const unsigned int kSquadOwnerMask = 0xf;
const unsigned int kSquadOrderPriority = 2;
const unsigned int kSquadOrderType = 1;
const unsigned int kSquadOrderValue = 3;
const int kTransportRouteNeedsShip = 3;
}

int Script_GAIKA_LSA(ScriptStack& stack)
{
    int gaikaId = stack.Pop<int>();
    stack.Push(ReadGaikaRegionCodeById(gaikaId));
    return 0;
}

int Script_LSA_2(ScriptStack& stack)
{
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    stack.Push(ReadGaikaRegionCodeAtPosition(x, y));
    return 0;
}

int Script_LSA_3(ScriptStack& stack)
{
    Point32 point = stack.Pop<Point32>();
    stack.Push(ReadGaikaRegionCodeAtPosition(point.x, point.y));
    return 0;
}

int Script_Obj_LSA(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    stack.Push(ReadGaikaRegionCodeAtObjectPosition(object));
    return 0;
}

int Script_CheckLsaPath(ScriptStack& stack)
{
    int playerId = stack.Pop<int>();
    int target = stack.Pop<int>();
    int source = stack.Pop<int>();
    stack.Push(FindFilteredGraphPathWithoutOutput(source, target, ScriptPlayerIndex(playerId),
        kEmptyTextLiteral, kUnspecifiedPathOption, kUnspecifiedPathOption));
    return 0;
}

int Script_Ships(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    stack.Push(GetShipCount(ScriptPlayerIndex(playerId), regionId));
    return 0;
}

int Script_AllyShips(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    stack.Push(CountAlliedShips(ScriptPlayerIndex(playerId), regionId));
    return 0;
}

int Script_EnemyShips(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    stack.Push(CountEnemyShips(ScriptPlayerIndex(playerId), regionId));
    return 0;
}

int Script_ShipNeeds(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    stack.Push(GetShipNeeds(ScriptPlayerIndex(playerId), regionId));
    return 0;
}

int Script_ClrShipNeeds(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    g_globalAI->regionCategories[regionId].shipNeed[ScriptPlayerIndex(playerId)] = 0;
    return 0;
}

int Script_IncShipNeeds(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    ++g_globalAI->regionCategories[regionId].shipNeed[ScriptPlayerIndex(playerId)];
    return 0;
}

int Script_IsWaterLsa(ScriptStack& stack)
{
    int regionId = stack.Pop<int>();
    stack.Push(g_globalAI->regionCategories[regionId].category == kWaterRegionCategory);
    return 0;
}

int Script_Settlement_WaterLsa(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
    unsigned int regionId = 0;
    if (building->definition->IsDerivedFromName("BaseShipyard"))
    {
        regionId = building->waterSourceRegion;
    }
    stack.Push(regionId);
    return 0;
}

int Script_Settlement_LandLsa(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
    unsigned int regionId = 0;
    if (building->definition->IsDerivedFromName("BaseShipyard"))
    {
        regionId = building->landSourceRegion;
    }
    stack.Push(regionId);
    return 0;
}

int Script_CheckLP(ScriptStack& stack)
{
    FindFilteredGraphPathWithoutOutput(3, 1, 1, kEmptyTextLiteral, -1, -1);
    return 0;
}

int Script_SendSquadToLsaX(ScriptStack& stack)
{
    int regionCount = static_cast<int>(g_globalAI->regionsEnd - g_globalAI->regions);
    if (regionCount <= 0 || g_globalAI->regions->sourceRegion == kSkippedSquadSourceRegion)
    {
        return 0;
    }

    ObjectSelection* selection = g_userInput->GetSelection();
    CHandleObject* selectedObject = static_cast<CHandleObject*>(ResolveHandle(selection->unitHandles.front()));
    if (!selectedObject)
    {
        return 0;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(selectedObject->CastTo(g_unitClassName));
    if (!unit)
    {
        return 0;
    }

    ArmySquad* squad = GetUnitSquad(unit);
    unsigned int squadId = static_cast<unsigned short>(squad->id);
    unsigned int playerIndex = squad->id & kSquadOwnerMask;
    AddAIExecutionOrder(g_game->currentPlayer[playerIndex].ai->executionAI,
                       kSquadOrderPriority, kSquadOrderType, squadId, kSquadOrderValue, 0);
    return 0;
}

int Script_PrepareAiTransportShip(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    ScriptString* signal = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;
    int destination = stack.Pop<int>();
    int source = stack.Pop<int>();

    stl::deque<unsigned short> path;
    int routeStatus = FindAiTransportRoute(source, destination, playerIndex, signal->text,
                                          target.x, target.y, &path);
    CVXShip* ship = nullptr;
    if (routeStatus == kTransportRouteNeedsShip)
    {
        ship = FindAvailableAITransportShip(path[1], signal->text, target.x, target.y, playerIndex);
        if (ship)
        {
            ship->PrepareAiTransport(signal->text, target.x, target.y);
        }
    }

    stack.PushHandle(ship ? ship->Handle : 0xffff);
    ReleaseScriptString(signal);
    return 0;
}
