#include "editor/SettlementProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "game/Building.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/Warehouse.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/GameFileDialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

namespace
{
enum SettlementControlId
{
    firstKindButton = 1,
    lastKindButton = 4,
    settlementList = 5,
    goldText = 6,
    applyGoldButton = 7,
    foodText = 8,
    applyFoodButton = 9,
    populationText = 12,
    applyPopulationButton = 13,
    firstColumnHeading = 0x50b
};

enum SettlementKind
{
    allSettlementKinds = 0,
    goldProducingSettlement = 1,
    foodProducingSettlement = 2,
    nonProducingSettlement = 3
};

enum SettlementNotification
{
    settlementButtonClicked = 0x12345604,
    settlementSelectionChanged = 14,
    settlementPropertyEdited = 0x2babde1
};

const unsigned int disabledControlFlag = 2;
const unsigned int noSettlementSelection = ~0u;
const int transparentRowBackground = -1;

void UpdateSettlementKindButtons(SettlementPropertiesDialog& dialog)
{
    for (unsigned int buttonId = firstKindButton; buttonId <= lastKindButton; ++buttonId)
    {
        CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(buttonId, g_cUIButtonClassName));
        if (button)
        {
            button->SetValue(buttonId == static_cast<unsigned int>(dialog.settlementKindFilter + 1), 1);
        }
    }
}

int ParseSettlementPropertyValue(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
}

struct SettlementRowText
{
    explicit SettlementRowText(int length) : text(new unsigned short[length + 1])
    {
    }

    ~SettlementRowText()
    {
        delete[] text;
    }

    unsigned short* text;
};

int GetSettlementKind(const CVXSettlement& settlement)
{
    if (!settlement.goldProduction && !settlement.foodProduction)
    {
        return nonProducingSettlement;
    }
    return !settlement.goldProduction ? foodProducingSettlement : goldProducingSettlement;
}

// Property browsers are windows as well; the browser interface comes first in their layout.
class BrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};
}

void AddSettlementResourcesEditorMenu(CBrowser* owner, CUITreeBrowseable* parent)
{
    SettlementResourcesEntry* entry = new SettlementResourcesEntry();
    owner->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(entry)), parent, 2);
}

void SettlementResourcesEntry::CreatePropertyDialog()
{
    propertyDialog = new SettlementPropertiesDialog(
        static_cast<BrowserWindow*>(GetBrowseToken())->GetParentWindow(), this);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void DrawSettlementResourceRow(CUISList* list, int rowIndex, void* renderer, void* position)
{
    const ListEntry& row = list->items[rowIndex];
    unsigned int state = list->hoveredIndex == rowIndex;
    if (list->selectedIndex == rowIndex)
    {
        state += 2;
    }
    if (row.flags & 1)
    {
        state += 4;
    }

    const Rect16& rowBounds = *static_cast<const Rect16*>(position);
    int background = list->textBackgroundColors[state];
    if (background != transparentRowBackground)
    {
        static_cast<CDC*>(renderer)->FillRect(position, background);
    }

    const unsigned char* utf8Text = reinterpret_cast<const unsigned char*>(row.text);
    int length = CountUtf8Characters(utf8Text);
    SettlementRowText text(length);
    DecodeUtf8ToUcs2(text.text, length, utf8Text, length);
    text.text[length] = 0;

    const unsigned short* column = text.text;
    int controlId = firstColumnHeading;
    while (*column)
    {
        CWindow* heading = list->parent->FindChildById(controlId++);
        const unsigned short* columnEnd = column;
        while (*columnEnd && *columnEnd != '\t')
        {
            ++columnEnd;
        }
        if (heading)
        {
            Point16 topLeft = {static_cast<short>(heading->bounds[0] - list->bounds[0]), rowBounds.top};
            Point16 bottomRight = {rowBounds.right, rowBounds.bottom};
            DrawAndMeasureWideText(topLeft, bottomRight, nullptr, list->font, column,
                static_cast<int>(columnEnd - column), renderer, list->textColors[state],
                transparentRowBackground, false, false, false, false);
        }
        column = columnEnd + (*columnEnd != 0);
    }
}

int SettlementPropertiesDialog::Initialize()
{
    int error = UpdatingPropertyDialog::Initialize();
    if (error)
    {
        return error;
    }

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
    if (!list)
    {
        return reinterpret_cast<int>(g_invalidCompressionArgumentError);
    }

    list->destroyItemCallback = ReleaseAllocatedValue;
    list->drawRowCallback = DrawSettlementResourceRow;
    list->measureItemCallback = MeasureGameFileListItem;
    list->SetItemCount(list->itemCount, 1);
    return 0;
}

void SettlementPropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (IsDecimalUint16Text(notification) ||
        CompareStrings(reinterpret_cast<const unsigned char*>(notification),
            reinterpret_cast<const unsigned char*>("Settlements")) == 0)
    {
        Refresh();
    }
}

void SettlementPropertiesDialog::Refresh()
{
    g_propertyDialogUpdateInProgress = 1;
    UpdateSettlementKindButtons(*this);
    RefreshSettlementList();
    RefreshSelectedSettlementProperties();
    g_propertyDialogUpdateInProgress = 0;
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int SettlementPropertiesDialog::ApplyChanges()
{
    modified = 0;
    return 0;
}

int SettlementPropertiesDialog::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == settlementButtonClicked)
    {
        unsigned int controlId = notification.firstParameter;
        if (controlId >= firstKindButton && controlId <= lastKindButton)
        {
            settlementKindFilter = static_cast<short>(controlId - 1);
            g_propertyDialogUpdateInProgress = 1;
            UpdateSettlementKindButtons(*this);
            RefreshSettlementList();
            RefreshSelectedSettlementProperties();
            g_propertyDialogUpdateInProgress = 0;
            return 0;
        }
        if (controlId >= applyGoldButton && controlId <= applyPopulationButton)
        {
            CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(controlId - 1, g_cUITextWClassName));
            if (!text)
            {
                return 0;
            }
            CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
            if (!list)
            {
                return 0;
            }
            char buffer[32];
            text->CopyText(buffer, sizeof(buffer));
            if (!buffer[0])
            {
                return 0;
            }
            int value = ParseSettlementPropertyValue(buffer);
            for (unsigned int index = 0; index < list->itemCount; ++index)
            {
                CVXSettlement* settlement = g_world->settlements[list->items[index].dataString];
                if (!settlement)
                {
                    continue;
                }
                CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
                if (!warehouse)
                {
                    continue;
                }
                switch (notification.firstParameter)
                {
                case applyGoldButton:
                    warehouse->resourceValues[0] = value;
                    break;
                case applyFoodButton:
                    warehouse->resourceValues[1] = value;
                    break;
                case applyPopulationButton:
                    settlement->population = value;
                    break;
                }
            }
            RefreshSettlementList();
            ApplyAndNotifyPropertyChange("Settlements");
            return 0;
        }
    }
    else if (notification.notificationCode == settlementSelectionChanged)
    {
        RefreshSelectedSettlementProperties();
        CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
        if (list && list->lastSelectedIndex < list->itemCount)
        {
            CVXSettlement* settlement = g_world->settlements[list->items[list->lastSelectedIndex].dataString];
            if (settlement)
            {
                CVXBuilding* townhall = settlement->FindBuildingByClass("CVXTownhall");
                if (townhall)
                {
                    CenterMapViewOnObject(townhall);
                }
            }
        }
    }
    else if (notification.notificationCode == settlementPropertyEdited)
    {
        ApplySelectedSettlementProperties();
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void SettlementPropertiesDialog::RefreshSettlementList()
{
    int savedUpdateState = g_propertyDialogUpdateInProgress;
    g_propertyDialogUpdateInProgress = 1;

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
    if (list)
    {
        unsigned int selectedSettlement = list->lastSelectedIndex < list->itemCount
            ? list->items[list->lastSelectedIndex].dataString
            : noSettlementSelection;
        list->RemoveItems(0, list->itemCount, 1);

        for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
        {
            CVXSettlement* settlement = g_world->settlements[index];
            if (!settlement)
            {
                continue;
            }

            int kind = GetSettlementKind(*settlement);
            if (settlementKindFilter && settlementKindFilter != kind)
            {
                continue;
            }

            CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            if (!warehouse)
            {
                continue;
            }

            const char* name = settlement->name.c_str();
            if (!*name)
            {
                sprintf(g_settlementListNameBuffer, "%s %d",
                    GetTranslatedStringData(
                        g_gameLocalization->TranslateNoteText(kSettlementKindTranslationKeys[kind], kEmptyTextLiteral)),
                    index);
                name = g_settlementListNameBuffer;
            }

            char row[256];
            if (kind == nonProducingSettlement)
            {
                sprintf(row, "%s\t%d\t%d", name, warehouse->resourceValues[0], warehouse->resourceValues[1]);
            }
            else
            {
                sprintf(row, "%s\t%d\t%d\t\t%d", name, warehouse->resourceValues[0], warehouse->resourceValues[1],
                    settlement->population);
            }
            list->InsertItem(AllocateStringCopy(row), nullptr, index, 0, transparentRowBackground, 1);

            if (selectedSettlement == index)
            {
                list->SetItemSelected(list->itemCount - 1, 1, 1, 1);
            }
        }
    }

    g_propertyDialogUpdateInProgress = savedUpdateState;
}

void SettlementPropertiesDialog::RefreshSelectedSettlementProperties()
{
    CUITextW* gold = static_cast<CUITextW*>(FindChildOfClass(goldText, g_cUITextWClassName));
    CUITextW* food = static_cast<CUITextW*>(FindChildOfClass(foodText, g_cUITextWClassName));
    CUITextW* population = static_cast<CUITextW*>(FindChildOfClass(populationText, g_cUITextWClassName));
    int savedUpdateState = g_propertyDialogUpdateInProgress;
    g_propertyDialogUpdateInProgress = 1;
    bool disableControls = settlementKindFilter != nonProducingSettlement;
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
    CVXSettlement* settlement = nullptr;
    if (list && list->lastSelectedIndex < list->itemCount)
    {
        settlement = g_world->settlements[list->items[list->lastSelectedIndex].dataString];
    }

    char buffer[32];
    if (!settlement)
    {
        if (gold)
        {
            gold->SetText(kEmptyTextLiteral, 1);
        }
        if (food)
        {
            food->SetText(kEmptyTextLiteral, 1);
        }
        if (population)
        {
            population->SetText(kEmptyTextLiteral, 1);
        }
    }
    else
    {
        if (!settlement->goldProduction && !settlement->foodProduction)
        {
            disableControls = false;
        }
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse)
        {
            if (gold)
            {
                gold->SetText(FormatLong(warehouse->resourceValues[0], buffer), 1);
            }
            if (food)
            {
                food->SetText(FormatLong(warehouse->resourceValues[1], buffer), 1);
            }
        }
        if (population)
        {
            population->SetText(FormatLong(settlement->population, buffer), 1);
        }
    }

    const int controlIds[] = {10, 0xa01, 0xa02, 11, populationText, 0xc01, 0xc02, applyPopulationButton};
    for (int controlId : controlIds)
    {
        CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(controlId, g_uiControlClassName));
        if (control)
        {
            control->ModifyFlags(disableControls ? disabledControlFlag : 0,
                disableControls ? 0 : disabledControlFlag, 1);
        }
    }
    g_propertyDialogUpdateInProgress = savedUpdateState;
}

void SettlementPropertiesDialog::ApplySelectedSettlementProperties()
{
    CUITextW* gold = static_cast<CUITextW*>(FindChildOfClass(goldText, g_cUITextWClassName));
    CUITextW* food = static_cast<CUITextW*>(FindChildOfClass(foodText, g_cUITextWClassName));
    CUITextW* population = static_cast<CUITextW*>(FindChildOfClass(populationText, g_cUITextWClassName));
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(settlementList, g_cUISListClassName));
    if (!list || list->lastSelectedIndex >= list->itemCount)
    {
        return;
    }
    CVXSettlement* settlement = g_world->settlements[list->items[list->lastSelectedIndex].dataString];
    if (!settlement)
    {
        return;
    }
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    if (!warehouse)
    {
        return;
    }

    int savedUpdateState = g_propertyDialogUpdateInProgress;
    g_propertyDialogUpdateInProgress = 1;
    char buffer[32];
    if (gold)
    {
        gold->CopyText(buffer, sizeof(buffer));
        warehouse->resourceValues[0] = ParseSettlementPropertyValue(buffer);
    }
    if (food)
    {
        food->CopyText(buffer, sizeof(buffer));
        warehouse->resourceValues[1] = ParseSettlementPropertyValue(buffer);
    }
    if (population)
    {
        population->CopyText(buffer, sizeof(buffer));
        settlement->population = ParseSettlementPropertyValue(buffer);
    }
    RefreshSettlementList();
    ApplyAndNotifyPropertyChange("Settlements");
    g_propertyDialogUpdateInProgress = savedUpdateState;
}
