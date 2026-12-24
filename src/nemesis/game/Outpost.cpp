#include "game/Outpost.h"

#include "base/Geometry.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/World.h"

namespace
{
constexpr int TowerPointKind = 7;
constexpr int MaximumTowerPoints = 64;

int ClampProjectedCoordinate(int coordinate, int maximum)
{
    if (coordinate < 0)
        return 0;
    return coordinate > maximum ? maximum : coordinate;
}

bool ContainsPoint(const Rect32& bounds, const Point32& point)
{
    return point.x >= bounds.left && point.x <= bounds.right && point.y >= bounds.top && point.y <= bounds.bottom;
}

Point32 OffsetOnScreen(Point32 worldPosition, const Point32& screenOffset)
{
    worldPosition.ClampToRect(&g_world->bounds);
    Point32 projected;
    ProjectWorldPosition(&projected, worldPosition.x, worldPosition.y);

    const Rect32& mapBounds = g_mapView->projectedMapBounds;
    const int x = ClampProjectedCoordinate(screenOffset.x + projected.x, mapBounds.right);
    const int y = ClampProjectedCoordinate(screenOffset.y + projected.y, mapBounds.bottom);
    Point32 result;
    UnprojectTerrainPoint(&result, x, y);
    return result;
}

ScriptClassDefinition* FindTowerDefinition()
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    auto found = registry->classes.find("FakeTower");
    ScriptClassDefinition* towerClass = found == registry->classes.end() ? nullptr : found->second;
    return reinterpret_cast<ScriptClassDefinition*>(towerClass);
}

void PlaceTowers(const CVXOutpost& outpost, CVXSettlement* settlement, const Point32* screenOffsets, int count)
{
    for (int index = 0; index < count; ++index)
    {
        Point32 towerPosition = OffsetOnScreen(outpost.position, screenOffsets[index]);
        if (!ContainsPoint(g_world->bounds, towerPosition))
            continue;

        CVXBuilding* tower = new CVXBuilding(FindTowerDefinition());
        tower->Initialize();
        tower->SetPlayer(outpost.player->playerIndex);
        tower->SetPosition(&towerPosition, 1, 1);
        settlement->AddBuilding(tower->Handle);
    }
}

const unsigned short InvalidScriptResource = 0xffff;
const unsigned int TributeDiplomacyFlag = 4;

bool CanOutpostUseBuildingCommand(unsigned short settlementId, int command)
{
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    bool hasTribute = false;
    if (warehouse->supplyTarget.warehouseHandle != InvalidScriptResource)
    {
        CVXWarehouse* target = static_cast<CVXWarehouse*>(ResolveHandle(warehouse->supplyTarget.warehouseHandle));
        CVXSettlement* targetSettlement = static_cast<CVXSettlement*>(ResolveHandle(target->settlement_handle));
        CVXSettlement* ownerSettlement = static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
        if (targetSettlement->player == ownerSettlement->player)
        {
            hasTribute = true;
        }
        else
        {
            ownerSettlement = static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
            target = static_cast<CVXWarehouse*>(ResolveHandle(warehouse->supplyTarget.warehouseHandle));
            targetSettlement = static_cast<CVXSettlement*>(ResolveHandle(target->settlement_handle));
            hasTribute =
                (targetSettlement->player->diplomacyFlags[ownerSettlement->player->playerIndex] & TributeDiplomacyFlag) != 0;
        }
    }

    int tributeCommand = g_commandCatalog->GetCommandIndex("tribute");
    if (command == tributeCommand && hasTribute)
        return false;
    int stopTributeCommand = g_commandCatalog->GetCommandIndex("stoptribute");
    return command != stopTributeCommand || hasTribute;
}
}

void* CreateBuildingVariantWithReservedNameBuffer()
{
    return new CVXOutpost();
}

const char* CVXOutpost::GetClassName()
{
    return g_outpostClassName;
}

void* CVXOutpost::CastTo(const char* className)
{
    if (className == g_outpostClassName)
        return this;
    return CVXBuilding::CastTo(className);
}

CVXMapObj* CVXOutpost::Clone(CVXMapObj** result)
{
    CVXOutpost* copy = new CVXOutpost(definition);
    *result = copy;
    copy->Initialize();
    return CopyTo(*result);
}

CVXOutpost::CVXOutpost(ScriptClassDefinition* definition) : CVXBuilding(definition)
{
}

void CVXOutpost::CreateTowers(unsigned int argument)
{
    if (g_editorMode != 0)
        return;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    EntityResource* resource = GetSelectionClass()->GetEntityResource();
    Point32 towerOffsets[MaximumTowerPoints];
    const int towerCount = resource->GetPointsByKind(TowerPointKind, towerOffsets, MaximumTowerPoints);
    PlaceTowers(*this, settlement, towerOffsets, towerCount);
}

int CVXOutpost::CanExecuteCommand(int command)
{
    if (settlementId != InvalidScriptResource && !CanOutpostUseBuildingCommand(settlementId, command))
        return 0;
    return CVXBuilding::CanExecuteCommand(command);
}

void CVXOutpost::Persist(CVXPersistStream* stream)
{
    CVXBuilding::Persist(stream);
}
