#pragma once
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Item.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXItem;
class CVXItemHolder;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXItemHolder : public CVXScriptObj, virtual public CObject
{
public:
    virtual ~CVXItemHolder();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual bool AddItem(CVXItem* item);
    virtual void RemoveItemAt(unsigned int index, int mode);
    virtual void ReplenishConfiguredItem(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    int TransferItemsTo(CVXScriptObj* destination);
    CVXItemHolder() : CVXScriptObj(true) {}
    CVXItemHolder(ScriptClassDefinition* definition) : CVXScriptObj(static_cast<void*>(definition)) {}
};

// Spatial visitor retaining collector, nearest nonempty item holder, and distance.
class NearestItemHolderSearch
{
public:
    bool ConsiderItemHolder(CVXMapObj* candidate);

    unsigned int objectMask;
    CVXScriptObj* collector;
    CVXItemHolder* nearestHolder;
    unsigned int nearestDistance;
};

// An inventory owner and the slot containing a reference to an item definition.
struct InventorySlotReference
{

    CVXScriptObj* owner;
    unsigned int slot;
};
#pragma pack(pop)

void* CreateHolder();
void* CreateItemHolder();
