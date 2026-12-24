#include "game/Warehouse.h"

#include "game/Command.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const unsigned short InvalidWarehouseHandle = 0xffff;

enum WarehouseResource
{
    GoldResource,
    FoodResource
};

ScriptClassDefinition* FindWarehouseTransportClass(const char* name)
{
    auto found = g_objectClassRegistry->classes.find(stl::string(name));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

int WithdrawResource(int& available, int amount)
{
    if (available < amount)
        amount = available;
    available = static_cast<int>(static_cast<unsigned int>(available) - static_cast<unsigned int>(amount));
    return amount;
}

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

ScriptClassDefinition* FindScriptClass(const char* className)
{
    const auto entry = g_objectClassRegistry->classes.find(className);
    return entry == g_objectClassRegistry->classes.end() ? nullptr : entry->second;
}
}

// Compiler gap: not proven equal to the original (different: 6 of 25 trials agree. First difference: memory at 0x10300020: original leaves 0x42168000, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
void* CreateWarehouse()
{
    return new CVXWarehouse;
}

void WarehouseSupplyLink::Persist(CVXPersistStream* stream)
{
    stream->SerializeHandle(&warehouseHandle, "warehouse_handle");
    stream->SerializeUnsignedInt(&resourceType, "resource_type");
}

const char* CVXWarehouse::GetClassName()
{
    return g_warehouseClassName;
}

void* CVXWarehouse::CastTo(const char* className)
{
    if (className == g_warehouseClassName)
        return this;
    return CHandleObject::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 0 of 88 trials agree. First difference: call #0: original calls 00484c70, rebuilt calls 004e90e0). The game runs the original machine code for this function.
CVXWarehouse::CVXWarehouse(
    unsigned short settlementHandle, unsigned int maxGold, unsigned int maxFood,
    unsigned int currentGold, unsigned int currentFood)
    : CHandleObject(), settlement_handle(settlementHandle),
      resourceLimits{static_cast<int>(maxGold), static_cast<int>(maxFood)},
      resourceValues{static_cast<int>(currentGold), static_cast<int>(currentFood)},
      suppliedList(), supplyTarget()
{
    g_traderClassId = FindWarehouseTransportClass("Trader");
    g_shipSClassId = FindWarehouseTransportClass("ShipS");
    suspend = 0;
    preserve = 0;
    wagonbuildstart = 0;
    wagonbuildfinish = 0;
    Boatbuildstart = 0;
    Boatbuildfinish = 0;
}

// Compiler gap: not proven equal to the original (different: 88 of 269 trials agree. First difference: call #0: original calls 00484bc0, rebuilt calls 0048a290). The game runs the original machine code for this function.
CVXWarehouse::~CVXWarehouse()
{
}

void CVXWarehouse::AddResource(int amount, int resourceType)
{
    const int updated = static_cast<int>(
        static_cast<unsigned int>(resourceValues[resourceType]) + static_cast<unsigned int>(amount));
    resourceValues[resourceType] = stl::min(resourceLimits[resourceType], updated);
}

int CVXWarehouse::TakeResource(int amount, int resourceType)
{
    return WithdrawResource(resourceValues[resourceType], amount);
}

void CVXWarehouse::RemoveSupplyLink(CVXWarehouse* warehouse, int resourceType)
{
    WarehouseSupplyLink requested;
    requested.warehouseHandle = warehouse->Handle;
    requested.resourceType = resourceType;
    const auto found = stl::find_if(suppliedList.begin(), suppliedList.end(),
        [&requested](const WarehouseSupplyLink& link)
        {
            return link.warehouseHandle == requested.warehouseHandle && link.resourceType == requested.resourceType;
        });
    if (found == suppliedList.end())
        return;

    if (nextSupplied != found)
    {
        suppliedList.erase(found);
        return;
    }

    nextSupplied = suppliedList.erase(found);
    if (nextSupplied == suppliedList.end())
        nextSupplied = suppliedList.begin();
}

CVXUnit* CVXWarehouse::CreateResourceTransport(int amount, int resourceType, int useBoat)
{
    ScriptClassDefinition* transportClass = useBoat ? g_shipSClassId : g_traderClassId;
    if (amount >= transportClass->cargoCapacity)
        amount = transportClass->cargoCapacity;
    amount = WithdrawResource(resourceValues[resourceType], amount);
    if (amount == 0)
        return nullptr;

    CVXMapObj* created = nullptr;
    g_objectClassRegistry->CreateObject(transportClass, &created);
    CVXWagon* transport = static_cast<CVXWagon*>(created);
    transport->cargoType = resourceType;
    transport->SetAmount(amount);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlement_handle));
    transport->SetPlayer(settlement->player->playerIndex);
    settlement = static_cast<CVXSettlement*>(ResolveHandle(settlement_handle));
    transport->EnterHolder(settlement->unitHolderId, 1);
    RegisterUnitWithAI(transport);
    return transport;
}

// Compiler gap: not proven equal to the original (different: 244 of 269 trials agree. First difference: memory at 0x10002300: original leaves 0x10002300, rebuilt leaves 0x1000c300). The game runs the original machine code for this function.
void CVXWarehouse::ResetSupplyState(int unused)
{
    suspend = 0;
    preserve = 0;
    g_userInput->RebuildAvailableActions();
    supplyTarget.warehouseHandle = InvalidWarehouseHandle;
    suppliedList.resize(0);
    nextSupplied = suppliedList.end();

    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse)
        {
            warehouse->RemoveSupplyLink(this, GoldResource);
            warehouse->RemoveSupplyLink(this, FoodResource);
        }
        world = g_world;
    }
}

void CVXWarehouse::SendResourceTransport(WarehouseSupplyLink* destination, int useBoat)
{
    int minimumQuantity;
    g_gameplayConfiguration->ReadInteger("GamePlay", "MinResQtyToTransport", &minimumQuantity);
    if (resourceValues[destination->resourceType] < minimumQuantity)
    {
        return;
    }
    if (!ResolveHandle(destination->warehouseHandle))
    {
        return;
    }

    CVXUnit* transport = CreateResourceTransport(
        resourceValues[destination->resourceType], destination->resourceType, useBoat);
    if (!transport)
    {
        return;
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(destination->warehouseHandle));
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
    CVXCmd* command = DispatchCommandBySignatureType(
        transport, "unload", ObjectCommandTarget, settlement->centralBuildingId);
    transport->GiveCommand(command, 1);
}

void CVXWarehouse::Persist(CVXPersistStream* stream)
{
    PersistTagScope warehouseScope(stream, "Warehouse");
    CHandleObject::Persist(stream);
    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeUShort(&settlement_handle, "settlement_handle");
        stream->SerializeLong(&max_gold, "max_gold");
        stream->SerializeLong(&max_food, "max_food");
        stream->SerializeLong(&cur_gold, "cur_gold");
        stream->SerializeLong(&cur_food, "cur_food");
        stream->SerializeUnsignedInt(&preserve, "preserve");
        stream->SerializeUnsignedInt(&suspend, "suspend");
        stream->SerializeInt(&wagonbuildstart, "wagonbuildstart");
        stream->SerializeInt(&wagonbuildfinish, "wagonbuildfinish");
        stream->SerializeInt(&Boatbuildstart, "Boatbuildstart");
        stream->SerializeInt(&Boatbuildfinish, "Boatbuildfinish");
        supplyTarget.Persist(stream);
    }
    {
        PersistTagScope suppliedScope(stream, "supplied_list");
        unsigned int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (stream->loading)
            {
                stream->SerializeInt(&count, "count");
                suppliedList.clear();
            }
            else
            {
                count = suppliedList.size();
                stream->SerializeInt(&count, "count");
            }
        }
        auto supplied = suppliedList.begin();
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (stream->loading)
            {
                WarehouseSupplyLink link;
                PersistWarehouseSupplyLink(&link, stream, "supplied_warehouse");
                suppliedList.push_back(link);
            }
            else
            {
                stream->SerializeObjectReference(&*supplied, "supplied_warehouse");
                ++supplied;
            }
        }
    }
    {
        XmlTagScope nextSuppliedScope(stream, "next_supplied");
        unsigned int index = 0;
        if (stream->loading)
        {
            stream->SerializeInt(&index, "index");
            nextSupplied = suppliedList.begin();
            for (unsigned int step = 0; step < index; ++step)
            {
                ++nextSupplied;
            }
        }
        else
        {
            for (auto link = suppliedList.begin(); link != suppliedList.end() && link != nextSupplied; ++link)
            {
                ++index;
            }
            stream->SerializeInt(&index, "index");
        }
    }
    if (stream->loading == 1 && !g_traderClassId)
    {
        g_traderClassId = FindScriptClass("Trader");
        g_shipSClassId = FindScriptClass("ShipS");
    }
}

void PersistWarehouseSupplyLink(WarehouseSupplyLink* link, CVXPersistStream* stream, const char* name)
{
    DoNothing();
    stream->SerializeObjectReference(link, name);
}
