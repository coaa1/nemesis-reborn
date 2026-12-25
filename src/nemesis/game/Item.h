#pragma once
#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "game/Ship.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/SpacedPointList.h"

class CHandleObject;
class CVXItem;
class CVXPersistStream;
class CVXScriptObj;
class CVXShip;
class ItemDefinition;
class ScriptObjectList;
class SpacedPointList;

#pragma pack(push, 2)
class CVXHolder : public CHandleObject, virtual public CObject
{
public:
    virtual ~CVXHolder();
    virtual void Persist(CVXPersistStream* stream);
    virtual void LoadGameplayParameters();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXHolder(unsigned short settlement, unsigned int capacity);
    int AddUnit(unsigned int unitHandle, int force);
    stl::deque<unsigned short>::iterator RemoveUnit(unsigned int unitHandle);
    unsigned int CalculateRepairRate();
    void SetShip(unsigned short shipHandle);
    CVXShip* GetShip();
    CVXHolder() : CHandleObject(0), settlementId(0xffff), ship(0xffff), pointLists{SpacedPointList(0), SpacedPointList(0), SpacedPointList(0), SpacedPointList(0)} {}
    stl::deque<unsigned short>::iterator* RemoveUnit(stl::deque<unsigned short>::iterator* output, unsigned int unitHandle)
    {
        *output = RemoveUnit(unitHandle);
        return output;
    }

    unsigned short settlementId;
    unsigned short ship;
    int maxunits;
    int units;
    int maxhealth;
    int health;
    ScriptObjectList containedUnits;
    SpacedPointList pointLists[4];
};

class CVXItem : public CHandleObject, virtual public CObject
{
public:
    virtual ~CVXItem();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXItem(ItemDefinition* definition, int assignHandle);
    const char* Use();
    const char* UseAtPoint(unsigned int x, unsigned int y);
    const char* UseOnObject(unsigned short targetHandle);
    const char* RunScript3(unsigned short targetHandle);
    const char* OnOwnerDeath();
    const char* RunScript5(unsigned short firstHandle, unsigned short secondHandle);
    const char* RunTargetedUseScript(unsigned short targetId);
    const char* RunAddScript();
    const char* RunRemoveScript();
    bool HasFlag(unsigned int bitIndex);
    void StopScripts();
    CVXItem() : CHandleObject(0)
    {
        stl::fill(scriptIds, scriptIds + 9, static_cast<unsigned short>(0xffff));
    }

    unsigned short scriptIds[9];
    CVXScriptObj* owner;
    ItemDefinition* definition;
    int remainingUses;
};

// The nine script strings for an item definition.
struct ItemScripts
{
    stl::string& ForTarget(int target)
    {
        return (&use)[target];
    }

    stl::string use;
    stl::string useAtPoint;
    stl::string useOnObject;
    stl::string target;
    stl::string ownerDeath;
    stl::string twoObjects;
    stl::string targetedUse;
    stl::string add;
    stl::string remove;
};

class ItemScriptContext : public CVXScriptable
{
public:
    virtual ~ItemScriptContext();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    ItemScriptContext(CVXItem* owner, int slot);

    unsigned short itemHandle;
    int scriptSlot;
};
#pragma pack(pop)

void* CreateItem();
void InitializeHolderRegistry();
void DestroyHolderRegistry();
bool GenerateGuidHexString(char* destination, unsigned int capacity);
const char* GetItemScriptTypeName(unsigned int scriptType);
const char* GetItemScriptTypeSignature(unsigned int scriptType);
CVXItem* CreateItemById(const char* id);

extern const char* g_holderClassName;
extern int g_populationRepairBase;
extern const char* const kItemClassToken;
extern const char g_itemDefinitionTag[];
extern unsigned char g_holderRegistryDestructionGuard;
extern ScriptObjectList g_holderRegistry;
extern stl::deque<unsigned short> g_holderHandles;
extern unsigned short* g_holderIdsFinishBlockBegin;
extern unsigned short* g_holderIdsFinishBlockEnd;
extern unsigned short** g_holderIdsFinishMapEntry;
extern unsigned short** g_holderIdsBlockMap;
extern unsigned int g_holderIdsBlockMapCapacity;
