#pragma once
#include "stl/string.h"
#include "editor/ObjectProperties.h"
#include "game/Query.h"
#include "ui/PropertyDialog.h"
#include "ui/Window.h"

class CBrowser;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class CVXGroupQuery;
class CWindow;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class GroupPropertiesBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~GroupPropertiesBrowseable();
    virtual void CreatePropertyDialog();
    GroupPropertiesBrowseable(const char* displayName, const char* ownerText, CVXGroupQuery* query) : CUIAdvBrowseable(displayName, "EditorIni/AdvGrpProps.ini", ownerText, 1), group(query)
    {
    }

    CVXGroupQuery* group;
};

class GroupPropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual ~GroupPropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void SetButtonEnabled(unsigned int id, int enabled)
    {
        const unsigned int disabledFlag = 0x200;
        CWindow* button = static_cast<CWindow*>(FindChildOfClass(id, g_cUIButtonClassName));
        if (button)
        {
            button->ModifyFlags(enabled ? 0 : disabledFlag, enabled ? disabledFlag : 0, 1);
        }
    }
    GroupPropertiesDialog(unsigned int context, CUIAdvBrowseable* owner, CVXGroupQuery* query) : UpdatingPropertyDialog(context, owner, 500), group(query)
    {
    }

    CVXGroupQuery* group;
};

// Browser callback context that creates an entry for a group query.
class GroupBrowserEntryFactory
{
public:
    virtual void CreateBrowseable(int unused);
    explicit GroupBrowserEntryFactory(CVXGroupQuery* query) : group(query)
    {
    }

    CVXGroupQuery* group;
};
#pragma pack(pop)

const char* EditGroupProperties(CVXGroupQuery* group, unsigned int parent, CUIAdvBrowseable* context);
const char* GetGroupDisplayName(CVXGroupQuery* group);
void DestroyUnnamedGroupLabel();
void DestroyNewGroupLabel();
void PopulateAdventureGroups(CBrowser* browser, CUITreeBrowseable* parent);
CVXGroupQuery* CreateNamedEditorGroup(const char* name);
CUIAdvBrowseable* FindCurrentMapGroupsBrowseable(CBrowser* owner);
void ClearEditorGroups(CUIAdvBrowseable* owner);

extern stl::string g_newGroupLabel;
extern char* g_newGroupLabelAllocationEnd;
extern stl::string g_unnamedGroupLabel;
extern char* g_unnamedGroupLabelAllocationEnd;
extern char g_groupOwnerFormattingBuffer[16];
extern unsigned char g_groupDisplayLabelInitFlags;
