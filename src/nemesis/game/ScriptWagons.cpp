#include "game/ScriptWagons.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/Building.h"
#include "game/ScriptObjectLists.h"
#include "game/Settlement.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"
#include "world/World.h"

namespace
{
constexpr int GoldResource = 0;
constexpr int FoodResource = 1;
constexpr unsigned int FoodCargoFlag = 0x20000000u;
constexpr unsigned int LoyaltyThread = 9;
constexpr unsigned int LoyaltyCapThread = 10;
constexpr int LoyaltyScale = 10;
constexpr unsigned int ScriptVoid = 0;
constexpr unsigned int ScriptInteger = 1;
constexpr unsigned int ScriptWagon = 0x1a;

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

void UpdateFoodCargoFlag(CVXWagon& wagon, bool hasFood)
{
    if (hasFood)
    {
        wagon.dwFlags |= FoodCargoFlag;
        if (wagon.spatialCell)
            wagon.spatialCell->objectFlags |= FoodCargoFlag;
    }
    else
    {
        wagon.dwFlags &= ~FoodCargoFlag;
        if (wagon.spatialCell)
            RecalculateSpatialCellFlags(wagon.spatialCell);
    }
}

void HandleEmptyWagon(CVXWagon& wagon)
{
    if (wagon.cargoAmount == 0 && g_editorMode == 0 && !wagon.IsDead())
        wagon.OnDeath();
}

void StartWagonCapture(CVXWagon& wagon)
{
    if (wagon.captureActive)
        return;

    wagon.ScheduleThread(LoyaltyThread, g_wagonLoyaltyInterval);
    wagon.ScheduleThread(LoyaltyCapThread, g_wagonLoyaltyCapInterval);
    wagon.captureActive = true;
}
}

int Script_Wagon_amount(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::amount' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(wagon->cargoAmount);
    return 0;
}

int Script_Wagon_restype(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::restype' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(wagon->cargoType);
    return 0;
}

int Script_Wagon_SetFood(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::SetFood' called for an uninitialized or invalid object.");
        return 0;
    }

    wagon->cargoType = FoodResource;
    wagon->cargoAmount = amount;
    UpdateFoodCargoFlag(*wagon, amount > 0);
    HandleEmptyWagon(*wagon);
    return 0;
}

int Script_Wagon_SetGold(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::SetGold' called for an uninitialized or invalid object.");
        return 0;
    }

    wagon->cargoType = GoldResource;
    wagon->cargoAmount = amount;
    UpdateFoodCargoFlag(*wagon, false);
    HandleEmptyWagon(*wagon);
    return 0;
}

int Script_Wagon_LoadFood(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::LoadFoodEx' called for an uninitialized or invalid object.");
        return 0;
    }

    CVXMapObj* source = wagon->FindLoadingSource();
    int previousAmount = wagon->cargoAmount;
    if ((previousAmount != 0 && wagon->cargoType != FoodResource) || !source)
        return 0;

    int availableCapacity = wagon->definition->cargoCapacity - previousAmount;
    if (amount < 0)
        amount = 0;
    else if (amount > availableCapacity)
        amount = availableCapacity;

    wagon->cargoType = FoodResource;
    CVXBuilding* building = static_cast<CVXBuilding*>(source);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    int loadedAmount = warehouse->TakeResource(amount, FoodResource);
    wagon->cargoAmount = previousAmount + loadedAmount;
    UpdateFoodCargoFlag(*wagon, wagon->cargoAmount > 0 && wagon->cargoType == FoodResource);
    HandleEmptyWagon(*wagon);
    return 0;
}

int Script_Wagon_LoadGold(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::LoadGoldEx' called for an uninitialized or invalid object.");
        return 0;
    }

    CVXMapObj* source = wagon->FindLoadingSource();
    int previousAmount = wagon->cargoAmount;
    if ((previousAmount != 0 && wagon->cargoType != GoldResource) || !source)
        return 0;

    int availableCapacity = wagon->definition->cargoCapacity - previousAmount;
    if (amount < 0)
        amount = 0;
    else if (amount > availableCapacity)
        amount = availableCapacity;

    wagon->cargoType = GoldResource;
    CVXBuilding* building = static_cast<CVXBuilding*>(source);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    int loadedAmount = warehouse->TakeResource(amount, GoldResource);
    wagon->cargoAmount = previousAmount + loadedAmount;
    UpdateFoodCargoFlag(*wagon, wagon->cargoAmount > 0 && wagon->cargoType == FoodResource);
    HandleEmptyWagon(*wagon);
    return 0;
}

int Script_Wagon_loyalty(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'scWagonLoyalty' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(wagon->loyalty / LoyaltyScale);
    return 0;
}

int Script_Wagon_SetLoyalty(ScriptStack& stack)
{
    int loyalty = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::SetLoyalty' called for an uninitialized or invalid object.");
        return 0;
    }
    if (loyalty < 0 || loyalty > 100)
    {
        ReportScriptError("Wagon::SetLoyalty: Loyalty must be between 0 and 100");
        return 0;
    }
    wagon->loyalty = loyalty * LoyaltyScale;
    return 0;
}

int Script_Wagon_DecreaseLoyalty(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::DecreaseLoyalty' called for an uninitialized or invalid object.");
        return 0;
    }
    if (amount < 0)
    {
        ReportScriptError("Wagon::DecreaseLoyalty: Decrease amount must be positive");
        return 0;
    }
    StartWagonCapture(*wagon);
    wagon->accumulatedLoyaltyChange -= static_cast<unsigned int>(amount) * LoyaltyScale;
    return 0;
}

int Script_Wagon_StartCapture(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::StartCapture' called for an uninitialized or invalid object.");
        return 0;
    }
    StartWagonCapture(*wagon);
    return 0;
}

int Script_Wagon_StopCapture(ScriptStack& stack)
{
    CVXWagon* wagon = stack.PopObject<CVXWagon>();
    if (!wagon)
    {
        ReportScriptError("The function 'Wagon::StopCapture' called for an uninitialized or invalid object.");
        return 0;
    }
    wagon->DeleteThread(LoyaltyThread);
    wagon->DeleteThread(LoyaltyCapThread);
    wagon->loyalty = g_defaultWagonLoyalty;
    wagon->captureActive = false;
    return 0;
}

int RegisterWagonScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_amount), "Wagon::amount", ScriptInteger, 1, ScriptWagon);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_restype), "Wagon::restype", ScriptInteger, 1, ScriptWagon);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_SetFood), "Wagon::SetFood", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_SetGold), "Wagon::SetGold", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_LoadFood), "Wagon::LoadFood", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_LoadGold), "Wagon::LoadGold", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_loyalty), "Wagon::loyalty", ScriptInteger, 1, ScriptWagon);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_SetLoyalty), "Wagon::SetLoyalty", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_DecreaseLoyalty), "Wagon::DecreaseLoyalty", ScriptVoid, 2, ScriptWagon, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_StartCapture), "Wagon::StartCapture", ScriptVoid, 1, ScriptWagon);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Wagon_StopCapture), "Wagon::StopCapture", ScriptVoid, 1, ScriptWagon);
    return 0;
}
