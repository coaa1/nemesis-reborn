#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/InterfaceWindow.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

class CBrowser;
class CObject;
class CUIAdvBrowseable;
class CUIComboBox;
class CUIDialog;
class CUITreeBrowseable;
class CVXScriptObj;
class CVXUnit;
class CWindow;
class InterfaceDialog;
class ObjectSelectionPropertiesDialog;
class Rect16;
class ScriptClassDefinition;
struct ScriptObjectHandle;
class ScriptObjectList;

#pragma pack(push, 2)
class ObjectSelectionPropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual int ApplyAndNotifyPropertyChange(const char* propertyName);
    virtual void HandlePropertyNotification(const char* notification);
    virtual void OnObjectChanged(ScriptObjectHandle object);
    ObjectSelectionPropertiesDialog(unsigned int parentWindow, unsigned int browseableToken, unsigned short objectId);
    ObjectSelectionPropertiesDialog(unsigned int parentWindow, unsigned int browseableToken, ScriptObjectList* source);
    int ApplyObjectIds();
    int ContainsObjectId(unsigned short objectId);
    void ApplyObjectId(unsigned short objectId)
    {
        FormatDialogValue(this, "%d", static_cast<unsigned int>(objectId));
    }

    ScriptObjectList selectedObjects;
};

class CObjPropsDlg : public ObjectSelectionPropertiesDialog, virtual public CObject
{
public:
    virtual ~CObjPropsDlg();
    virtual int HandleEvent(void* event);
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CObjPropsDlg(ScriptObjectList* objects, CUIDialog* parent, unsigned int unused);
    void RefreshGeneralProperties();
    void RefreshGroupMembershipLists();
    void RefreshReferencedObjectProperties();
    void RefreshUnitProperties();
    void RefreshUnitEntitySelection();
    void RefreshUnitItemSelections();
    void RefreshContainedItems();
    void SetSelectedObjectName(const char* name);
    void SetSelectedObjectDisplayName(const char* name);
    void SetSettlementSetting(int index, int value);
    void CommitNameEdits();
    void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
    {
        enum { dialogKeyRelease = 0x8202, keyRelease = 0x202, tabKey = 9, controlKey = 17 };
        if ((message == dialogKeyRelease || message == keyRelease) &&
            static_cast<unsigned short>(key) == tabKey && desktop->focusedWindow)
        {
            if (!desktop->inputDispatcher->IsKeyDown(controlKey))
                FocusNextControl();
        }
        CUIDialog::HandleKeyEvent(message, key, keyData);
    }
    void HandleKeyEvent(int message, short key, int keyData)
    {
        enum { dialogKeyRelease = 0x8202, keyRelease = 0x202, tabKey = 9, controlKey = 17 };
        if ((message == dialogKeyRelease || message == keyRelease) &&
            static_cast<unsigned short>(key) == tabKey && desktop->focusedWindow)
        {
            if (!desktop->inputDispatcher->IsKeyDown(controlKey))
                FocusNextControl();
        }
        CUIDialog::HandleKeyEvent(message, key, keyData);
    }
    void ApplyObjectId(unsigned short objectId)
    {
        FormatDialogValue(this, "%d", static_cast<unsigned int>(objectId));
    }
    CObjPropsDlg(CUIDialog* parent, ScriptObjectList* objects)
        : ObjectSelectionPropertiesDialog(reinterpret_cast<unsigned int>(parent), 0u, objects)
    {
    }
    void Draw(void* renderer, Rect16* bounds)
    {
        CUIDialog::Draw(renderer, bounds);
    }
    void HandleInputMessage(unsigned int message, unsigned int argument)
    {
        enum
        {
            firstActivationMessage = 0x111,
            secondActivationMessage = 0x121,
            firstDialogActivationMessage = 0x8111,
            secondDialogActivationMessage = 0x8121
        };
        if (message == firstActivationMessage || message == secondActivationMessage ||
            message == firstDialogActivationMessage || message == secondDialogActivationMessage)
        {
            if (GetParentWindow()->nextSibling)
                g_uiRootWindow->BringChildToFront(GetParentWindow(), 1);
        }
        CUIDialog::HandleInputMessage(message, argument);
    }
};

class NamedUnitBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~NamedUnitBrowseable();
    virtual void CreatePropertyDialog();
    NamedUnitBrowseable(const char* name, unsigned short objectId)
        : CUIAdvBrowseable(name, "", nullptr, 1)
    {
        StoreUnsignedShortText(&objectId);
    }
    NamedUnitBrowseable(const char* name, const char* iniPath, unsigned short objectId)
        : CUIAdvBrowseable(name, iniPath, nullptr, 1)
    {
        StoreUnsignedShortText(&objectId);
    }
    NamedUnitBrowseable(const char* name, const char* iniPath, const unsigned short& objectId)
        : CUIAdvBrowseable(name, iniPath, nullptr, 1)
    {
        StoreUnsignedShortText(&objectId);
    }
    NamedUnitBrowseable(const char* name, const char* iniPath, const unsigned short* objectId)
        : CUIAdvBrowseable(name, iniPath, nullptr, 1)
    {
        StoreUnsignedShortText(objectId);
    }
};

class AdventureObjectInspectorDialog : public InterfaceDialog
{
public:
    virtual ~AdventureObjectInspectorDialog();
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    explicit AdventureObjectInspectorDialog(CWindow* parent) : InterfaceDialog(parent)
    {
        g_registeredInterfaceWindows.push_back(this);
    }
};

// Factory for a named-unit browser entry identified by an object handle.
class NamedUnitBrowserEntry
{
public:
    virtual CObject* CreateBrowseable(unsigned int unused);
    explicit NamedUnitBrowserEntry(unsigned short id) : objectId(id)
    {
    }

    unsigned short objectId;
};

// Class-option population context holding combo box, selected unit, and Unit class definition.
class UnitEntitySelectionContext
{
public:
    void AddClassOption(stl::string label, ScriptClassDefinition* classDefinition);

    CUIComboBox* comboBox;
    CVXUnit* unit;
    ScriptClassDefinition* unitClassDefinition;
};
#pragma pack(pop)

int IsDecimalUint16Text(const char* text);
unsigned short* ParseObjectId(unsigned short* result, const char* text);
void PopulateNamedUnitsBrowser(CBrowser* browser, CUITreeBrowseable* parent);
void SetObjectNameAndUpdateBrowser(CVXScriptObj* object, const char* name);
int ShowAdventureObjectProperties(ScriptObjectList* selection, CUIDialog* parent, unsigned int mode);

extern const char* g_cUIButtonClassName;
extern const char kUnnamedCaption[8];
extern const char* const kObjectPropertiesDialogClassName;
extern short g_propertyDialogCascadeOffset;
