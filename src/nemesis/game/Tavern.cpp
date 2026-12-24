#include "game/Tavern.h"

#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/Settlement.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"

namespace
{
// A tavern in this state accepts commands without looking at the settlement's loan.
constexpr int kBuildingStateWithoutLoanChecks = 3;

CVXSettlement* FindSettlement(unsigned short settlementId)
{
    return static_cast<CVXSettlement*>(ResolveHandle(settlementId));
}
}

void* CreateTavern()
{
    return new CVXTavern;
}

CVXTavern::~CVXTavern()
{
}

const char* CVXTavern::GetClassName()
{
    return kTavernRuntimeClassName;
}

void* CVXTavern::CastTo(const char* className)
{
    if (className == kTavernRuntimeClassName)
    {
        return this;
    }
    return CVXBuilding::CastTo(className);
}

int CVXTavern::CanExecuteCommand(int command)
{
    if (buildingState == kBuildingStateWithoutLoanChecks)
    {
        return CVXBuilding::CanExecuteCommand(command);
    }

    if (command == g_commandCatalog->GetCommandIndex("getloan") && FindSettlement(settlementId)->HasLoan())
    {
        return 0;
    }

    if (command == g_commandCatalog->GetCommandIndex("getloanR") && FindSettlement(settlementId)->HasLoan())
    {
        return 0;
    }

    if (command == g_commandCatalog->GetCommandIndex("repayloan"))
    {
        if (!FindSettlement(settlementId)->HasLoan())
        {
            return 0;
        }

        const unsigned short warehouseId = FindSettlement(settlementId)->warehouseId;
        const CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId));
        if (warehouse->GetCurrentGold() == 0)
        {
            return 0;
        }
    }

    return CVXBuilding::CanExecuteCommand(command);
}

CVXMapObj* CVXTavern::Clone(CVXMapObj** result)
{
    CVXTavern* clone = new CVXTavern(definition);
    *result = clone;
    clone->Initialize();
    return CopyTo(*result);
}
