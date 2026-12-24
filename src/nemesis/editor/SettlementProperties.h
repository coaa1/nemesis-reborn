#pragma once
#include "ui/PropertyDialog.h"
#include "ui/Window.h"

class CBrowser;
class CUIAdvBrowseable;
class CUISList;
class CUITreeBrowseable;
class CWindow;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class SettlementResourcesEntry : public CUIAdvBrowseable
{
public:
    virtual ~SettlementResourcesEntry();
    virtual void CreatePropertyDialog();
    SettlementResourcesEntry()
        : CUIAdvBrowseable("Settlements", "EditorIni/AdvResources.ini", "resources", 0)
    {
    }
};

class SettlementPropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual ~SettlementPropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void RefreshSettlementList();
    void RefreshSelectedSettlementProperties();
    void ApplySelectedSettlementProperties();
    SettlementPropertiesDialog(unsigned int parentWindow, CUIAdvBrowseable* owner)
        : UpdatingPropertyDialog(parentWindow, owner, 500), settlementKindFilter(0)
    {
    }
    SettlementPropertiesDialog(CWindow* parentWindow, CUIAdvBrowseable* owner)
        : UpdatingPropertyDialog(reinterpret_cast<unsigned int>(parentWindow), owner, 500), settlementKindFilter(0)
    {
    }

    short settlementKindFilter;
};
#pragma pack(pop)

void AddSettlementResourcesEditorMenu(CBrowser* owner, CUITreeBrowseable* parent);
void DrawSettlementResourceRow(CUISList* list, int rowIndex, void* renderer, void* position);

extern const char* const kSettlementKindTranslationKeys[];
extern int g_propertyDialogUpdateInProgress;
extern char g_settlementListNameBuffer[];
