#pragma once
#include "base/Object.h"
#include "editor/AreaProperties.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptObjectList.h"
#include "game/ItemHolder.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/PropertyDialog.h"

class CBrowseable;
class CBrowser;
class CHandleObject;
class CObject;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class CVXItem;
class CVXItemHolder;
class CVXUIPlayerComboBox;
class ObjectSelectionPropertiesDialog;
struct ScriptObjectHandle;
class ScriptObjectList;

#pragma pack(push, 2)
class ItemContainerEntry : public CUIAdvBrowseable
{
public:
    virtual ~ItemContainerEntry();
    virtual void CreatePropertyDialog();
    ItemContainerEntry() : CUIAdvBrowseable("Unnamed", "EditorIni/AdvItemHolder.ini", nullptr, 0) {}
    ItemContainerEntry(const unsigned short* holderId) : CUIAdvBrowseable("Unnamed", "EditorIni/AdvItemHolder.ini", nullptr, 0) { StoreUnsignedShortText(holderId); }
    ItemContainerEntry(const char* name, const unsigned short* holderId) : CUIAdvBrowseable(name, "EditorIni/AdvItemHolder.ini", nullptr, 1) { StoreUnsignedShortText(holderId); }
};

class ItemHolderPropertiesDialog : public ObjectSelectionPropertiesDialog
{
public:
    virtual ~ItemHolderPropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    virtual void OnObjectChanged(ScriptObjectHandle object);
    void RefreshItemSelections(int reset);
    ItemHolderPropertiesDialog(unsigned int argument, CBrowseable* entry, unsigned short holderId) : ObjectSelectionPropertiesDialog(argument, reinterpret_cast<unsigned int>(entry), holderId) {}

    CVXItemHolder* itemHolder;
};

// Creates an editor browseable for an item holder handle.
class ItemHolderEditorEntryFactory
{
public:
    virtual CObject* CreateBrowseable(int unused);
    ItemHolderEditorEntryFactory(unsigned short id) : holderId(id) {}

    unsigned short holderId;
};

// Spatial visitor retaining submission context and destination for item-holder browseables.
class ItemHolderBrowseableCollector
{
public:
    bool VisitObject(void* object);

    unsigned int objectMask;
    CUITreeBrowseable* category;
    CBrowser* browser;
};

// Spatial visitor containing an object mask and destination script object list.
class ItemHolderIdCollector
{
public:
    bool VisitObject(void* object);

    unsigned int objectMask;
    ScriptObjectList* results;
};
#pragma pack(pop)

void PopulateItemSelection(CVXUIPlayerComboBox* owner, CVXItem* selected);
int GetItemSelectionIndex(CVXItem* selection);
const char* GetItemIdBySelectionIndex(int index);
void PopulateItemHolderBrowser(CBrowser* browser, CUITreeBrowseable* parent);
void RegisterMapItemHolder(CHandleObject* holder);
void UnregisterMapItemHolder(CHandleObject* holder);
void ShowItemHolderInAdventureExplorer(const CVXItemHolder* holder);
CUIAdvBrowseable* FindMapItemHolderBrowseable(CBrowser* source);
void DeleteAllMapItemHolders(CUIAdvBrowseable* entry);
