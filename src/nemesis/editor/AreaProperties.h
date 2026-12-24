#pragma once
#include "base/Strings.h"
#include "editor/ObjectProperties.h"
#include "ui/PropertyDialog.h"
#include "world/Area.h"

class CBrowser;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class CVXArea;
struct ScriptObjectHandle;

#pragma pack(push, 2)
// Sixteen-bit handle of a script object, passed by value.
struct ScriptObjectHandle
{

    unsigned short id;
};

class AreaPropertiesDialog : public ObjectSelectionPropertiesDialog
{
public:
    virtual ~AreaPropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void Refresh();
    virtual int ApplyChanges();
    virtual void OnObjectChanged(ScriptObjectHandle object);
    AreaPropertiesDialog(int dialogId, void* owner, CVXArea* area);

    CVXArea* area;
};

class AreaPropertyBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~AreaPropertyBrowseable();
    virtual void CreatePropertyDialog();
    AreaPropertyBrowseable(const char* displayName, CVXArea* editedArea)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvArea.ini", nullptr, 1), area(editedArea)
    {
    }
    AreaPropertyBrowseable(const char* displayName, CVXArea* editedArea, const unsigned short* objectId)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvArea.ini", nullptr, 1), area(editedArea)
    {
        if (objectId)
        {
            unsigned short areaId = *objectId;
            StoreUnsignedShortText(&areaId);
        }
    }

    CVXArea* area;
};

// Provisional polymorphic browser entry containing a display label and area pointer.
class AreaPropertyBrowserEntry
{
public:
    virtual void CreateBrowseable(int unused);
    AreaPropertyBrowserEntry(const char* displayName, CVXArea* editedArea) : area(editedArea)
    {
        CopyString(label, displayName);
    }

    char label[1024];
    CVXArea* area;
};
#pragma pack(pop)

void PopulateAreaPropertyBrowser(CBrowser* browser, CUITreeBrowseable* parent);
void AddAreaToPropertyBrowser(CVXArea* area);
void RemoveAreaFromPropertyBrowser(const CVXArea* area);
void ShowSelectedMapAreaInExplorer(const CVXArea* area);

extern const char* g_cvxEditAreaToolWndClassName;
