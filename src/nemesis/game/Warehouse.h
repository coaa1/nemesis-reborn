#pragma once
#include "stl/list.h"
#include "base/Object.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CHandleObject;
class CVXPersistStream;
class CVXPersistent;
class CVXUnit;
class ScriptClassDefinition;
class WarehouseSupplyLink;

#pragma pack(push, 2)
class WarehouseSupplyLink : public CVXPersistent
{
public:
    virtual void Persist(CVXPersistStream* stream);
    WarehouseSupplyLink() : CVXPersistent(), warehouseHandle(0xffff), resourceType(2)
    {
    }

    unsigned short warehouseHandle;
    unsigned int resourceType;
};

class CVXWarehouse : public CHandleObject, virtual public CObject
{
public:
    virtual ~CVXWarehouse();
    virtual void Persist(CVXPersistStream* stream);
    virtual void UpdateInventory();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXWarehouse(unsigned short settlementHandle, unsigned int maxGold, unsigned int maxFood, unsigned int currentGold, unsigned int currentFood);
    void AddResource(int amount, int resourceType);
    int TakeResource(int amount, int resourceType);
    void RemoveSupplyLink(CVXWarehouse* warehouse, int resourceType);
    CVXUnit* CreateResourceTransport(int amount, int resourceType, int useBoat);
    void ResetSupplyState(int unused);
    void SendResourceTransport(WarehouseSupplyLink* destination, int useBoat);
    int& GetMaximumGold() { return resourceLimits[0]; }
    const int& GetMaximumGold() const { return resourceLimits[0]; }
    void SetMaximumGold(int value) { resourceLimits[0] = value; }
    __declspec(property(get=GetMaximumGold, put=SetMaximumGold)) int max_gold;
    int& GetMaximumFood() { return resourceLimits[1]; }
    const int& GetMaximumFood() const { return resourceLimits[1]; }
    void SetMaximumFood(int value) { resourceLimits[1] = value; }
    __declspec(property(get=GetMaximumFood, put=SetMaximumFood)) int max_food;
    int& GetCurrentGold() { return resourceValues[0]; }
    const int& GetCurrentGold() const { return resourceValues[0]; }
    void SetCurrentGold(int value) { resourceValues[0] = value; }
    __declspec(property(get=GetCurrentGold, put=SetCurrentGold)) int cur_gold;
    int& GetCurrentFood() { return resourceValues[1]; }
    const int& GetCurrentFood() const { return resourceValues[1]; }
    void SetCurrentFood(int value) { resourceValues[1] = value; }
    __declspec(property(get=GetCurrentFood, put=SetCurrentFood)) int cur_food;
    CVXWarehouse() : CHandleObject(0), settlement_handle(0xffff), suppliedList(), supplyTarget()
    {
    }

    unsigned short settlement_handle;
    int resourceLimits[2];
    int resourceValues[2];
    stl::list<WarehouseSupplyLink> suppliedList;
    stl::list<WarehouseSupplyLink>::iterator nextSupplied;
    WarehouseSupplyLink supplyTarget;
    unsigned int preserve;
    unsigned int suspend;
    int wagonbuildstart;
    int wagonbuildfinish;
    int Boatbuildstart;
    int Boatbuildfinish;
};
#pragma pack(pop)

void* CreateWarehouse();
void PersistWarehouseSupplyLink(WarehouseSupplyLink* link, CVXPersistStream* stream, const char* name);

extern const char* g_warehouseClassName;
extern const char kWarehouseTraderClassName[7];
extern ScriptClassDefinition* g_traderClassId;
extern ScriptClassDefinition* g_shipSClassId;
