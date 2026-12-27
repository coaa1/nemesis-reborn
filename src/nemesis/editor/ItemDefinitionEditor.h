#pragma once
#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/string.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/PropertyDialog.h"
#include "world/MapObject.h"

class CBrowseable;
class CBrowser;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class CVXItemHolder;
class CVXMapObj;
class CVXUnit;
class ItemDefinition;
class ItemDefinitionLibrary;
class ItemTypeBrowseable;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class ItemTypePropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual ~ItemTypePropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void UpdateActionButtons();
    void CreateCustomItemDefinition();
    void CompileSelectedScript();
    void DeleteSelectedItemDefinition();
    void RestoreDefaultItemDefinition();
    void EditSelectedItemDefinition();
    ItemTypePropertiesDialog(unsigned int context, CUIAdvBrowseable* owner, unsigned int id, int origin)
        : UpdatingPropertyDialog(context, owner, 500), itemTypeId(id), definitionOrigin(origin), selectedTarget(9)
    {
    }

    unsigned int itemTypeId;
    int definitionOrigin;
    int definitionIndex;
    int selectedTarget;
};

class ItemTypeBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~ItemTypeBrowseable();
    virtual void CreatePropertyDialog();
    ItemTypeBrowseable(const char* displayName, const char* section, unsigned int id, int origin)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvItems.ini", section, 1),
          itemTypeId(id), definitionKind(origin)
    {
    }
    ItemTypeBrowseable(const char* displayName, unsigned int id, int origin)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvItems.ini", [id, origin]()
          {
              char section[32];
              sprintf(section, "%citemtype%u", origin ? 'c' : 's', id);
              return stl::string(section);
          }().c_str(), 1), itemTypeId(id), definitionKind(origin)
    {
    }
    ItemTypeBrowseable(const char* displayName, char* section, unsigned int id, int origin)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvItems.ini", [section, id, origin]()
          {
              sprintf(section, "%citemtype%u", origin ? 'c' : 's', id);
              return section;
          }(), 1), itemTypeId(id), definitionKind(origin)
    {
    }

    unsigned int itemTypeId;
    int definitionKind;
};

// Provisional callback context applying item labels and identifiers to browseable entries.
class ItemTypeBrowseableUpdater
{
public:
    virtual int UpdateBrowseable(ItemTypeBrowseable* target);
    ItemTypeBrowseableUpdater(const stl::string& name, unsigned int itemType, int origin)
        : displayName(name), itemTypeId(itemType), definitionKind(origin)
    {
    }
    ItemTypeBrowseableUpdater()
    {
    }

    stl::string displayName;
    unsigned int itemTypeId;
    int definitionKind;
};

// Provisional callback context constructing item browseables for another destination.
class ItemTypeBrowseableFactory
{
public:
    virtual void* CreateBrowseable(CBrowseable* object);
    ItemTypeBrowseableFactory(CBrowser* browser, ItemDefinition* item, unsigned int id, int origin)
        : currentBrowser(browser), displayName(item->id.c_str()), itemTypeId(id), definitionKind(origin)
    {
    }

    CBrowser* currentBrowser;
    const char* displayName;
    unsigned int itemTypeId;
    int definitionKind;
};

// Spatial collector recording inventory slots referencing a selected item definition.
class ItemDefinitionReferenceCollector
{
public:
    bool CollectReferences(CVXMapObj* object);

    unsigned int objectMask;
    stl::list<stl::pair<CVXUnit*, unsigned int>>* unitReferences;
    stl::list<stl::pair<CVXItemHolder*, unsigned int>>* itemHolderReferences;
    ItemDefinition* definition;
    bool firstMatchPerObject;
};
#pragma pack(pop)

stl::string FormatItemTypeOriginSuffix(int origin);
char* FormatItemTypeNotificationName(char* destination, int customLibrary, unsigned int itemType);
int __stdcall ReturnTrueForCallback(int unused);
void PopulateItemTypesTree(CBrowser* tree, CUITreeBrowseable* parent);
unsigned int ValidateItemDefinitions(int* errors, void (*report)(const stl::string*, const char*, int));

extern const char kScriptCompiledCaption[22];
extern const char kOriginSuffixFormat[6];
extern const char kCustomizedOriginName[11];
extern const char kStandardOriginName[9];
extern const char kCustomOriginName[7];
extern const char kSortItemTypesNotification[14];
extern const char kReindexItemsNotification[12];
extern const char kNewItemTypeCaption[14];
extern const char* const kDuplicateItemTypeIdDiagnostic;
extern const char* const kBadUseCountDiagnostic;
extern const char* const kItemScriptFailureDiagnostic;
extern ItemDefinitionLibrary* g_customItemDefinitions;
extern ItemDefinitionLibrary* g_defaultItemDefinitions;
