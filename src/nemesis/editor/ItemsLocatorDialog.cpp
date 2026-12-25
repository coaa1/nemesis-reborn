#include "editor/ItemsLocatorDialog.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/DefaultTool.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/ItemHolderProperties.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "editor/SequenceEditor.h"
#include "editor/SettlementProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/Item.h"
#include "game/ItemHolder.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Unit.h"
#include "resource/IndexedHandlePool.h"
#include "resource/TranslationTable.h"
#include "ui/Browser.h"
#include "ui/GameFileDialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/Window.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum
{
    itemListControlId = 0x1001,
    locateItemCommand = 0x1002,
    removeItemCommand = 0x1003,
    showItemPropertiesCommand = 0x1004,
    commandNotification = 0x12345604,
    insertAfterNode = 2,
    appendListItem = -1,
    locatorTextCapacity = 1024
};

const unsigned int AppendAtEnd = 0xffffffff;

enum ItemsLocatorControl
{
    ItemListControlId = 0x1001,
    CenterItemCommand = 0x1002,
    RemoveItemCommand = 0x1003,
    ShowHolderCommand = 0x1004
};

const unsigned int CommandNotification = 0x12345604;
const unsigned int ObjectPropertiesMode = 1;

// The tree browser as entries know it: the browser interface first, then the window that shows it.
class BrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

void AppendHolderItem(CUISList* list, CVXScriptObj* holder, CVXItem* item)
{
    char holderName[1024];
    if (const char* name = holder->GetName())
    {
        CopyString(holderName, name);
    }
    else
    {
        CopyString(holderName, holder->GetDisplayName().c_str());
        g_gameLocalization->TranslateInPlace(holderName, sizeof(holderName), kEmptyTextLiteral);
    }

    const stl::string& itemId = item->definition->id;
    TranslationTable* translations = g_defaultItemDefinitions->FindIndexById(itemId.c_str()) == -1
        ? g_customItemDefinitions->translations : g_gameLocalization;
    stl::string itemName;
    if (translations)
    {
        itemName = translations->TranslateNoteText(itemId, "");
    }
    else
    {
        itemName = itemId;
    }

    char row[1024];
    sprintf(row, "%s\t%s", itemName.c_str(), holderName);
    list->InsertItem(AllocateStringCopy(row), nullptr, reinterpret_cast<unsigned int>(item),
        reinterpret_cast<unsigned int>(holder), AppendAtEnd, 1);
}

constexpr int kItemsListControlId = 0x1001;
constexpr unsigned int kAllObjectFlags = ~0u;
constexpr unsigned int kSpatialCellExtent = 256;
constexpr unsigned int kSpatialGridColumns = 128;
constexpr int kPartialRectangleOverlap = 1;
constexpr int kFullRectangleOverlap = 2;

void CollectItemsInRectangle(World& world, RectangleArea& area, ItemLocatorVisitor& visitor)
{
    Rect32 scan = area.bounds;
    scan.Intersect(&world.bounds);

    const unsigned int objectMask = visitor.objectMask;
    const int firstColumn = scan.left / static_cast<int>(kSpatialCellExtent);
    const int columnCount = scan.right / static_cast<int>(kSpatialCellExtent) - firstColumn + 1;
    const unsigned int firstRow = scan.top / static_cast<int>(kSpatialCellExtent);
    const unsigned int lastRow = scan.bottom / static_cast<int>(kSpatialCellExtent);

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const unsigned int left = static_cast<unsigned int>(firstColumn) * kSpatialCellExtent;
        const unsigned int top = row * kSpatialCellExtent;
        Rect32 cellBounds(static_cast<int>(left), static_cast<int>(top),
            static_cast<int>(left + kSpatialCellExtent), static_cast<int>(top + kSpatialCellExtent));

        const unsigned int firstCell = row * kSpatialGridColumns + firstColumn;
        SpatialObjectCell* rowEnd = &world.cells[firstCell + columnCount];
        for (unsigned int cellIndex = firstCell; &world.cells[cellIndex] < rowEnd; ++cellIndex)
        {
            SpatialObjectCell& cell = world.cells[cellIndex];
            if (cell.objectFlags & objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialRectangleOverlap || overlap == kFullRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialRectangleOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectMask) && !visitor.VisitObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellExtent, 0);
        }
    }
}

enum NodePlacement
{
    kInsertAsChild = 2
};
}

int ItemsLocatorDialog::Initialize()
{
    int error = UpdatingPropertyDialog::Initialize();
    if (error)
        return error;

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(itemListControlId, g_cUISListClassName));
    if (!list)
        return reinterpret_cast<int>(g_invalidCompressionArgumentError);

    list->destroyItemCallback = ReleaseAllocatedValue;
    list->drawRowCallback = DrawSettlementResourceRow;
    list->measureItemCallback = MeasureGameFileListItem;
    list->SetItemCount(list->itemCount, 1);
    return 0;
}

int ItemsLocatorDialog::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(ItemListControlId, g_cUISListClassName));
    const unsigned int command = notification->source ? notification->source->GetId() : 0;
    if (list->lastSelectedIndex >= list->itemCount)
        return UpdatingPropertyDialog::HandleEvent(event);

    const ListEntry& row = list->items[list->lastSelectedIndex];
    CVXScriptObj* object = reinterpret_cast<CVXScriptObj*>(row.containingObject);
    CVXItem* item = reinterpret_cast<CVXItem*>(row.dataString);
    CVXUnit* unit = static_cast<CVXUnit*>(CastObject(object, g_unitClassName));
    CVXItemHolder* holder = static_cast<CVXItemHolder*>(CastObject(object, g_cvxItemHolderClassName));
    if (notification->notificationCode != CommandNotification)
        return UpdatingPropertyDialog::HandleEvent(event);

    switch (command)
    {
    case CenterItemCommand:
    {
        CVXToolWnd::RefreshSelectedToolInterface();
        CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
        tool->SelectObject(object);
        tool->MergeSelectionCandidates();
        tool->CenterViewOnSelection();
        break;
    }
    case RemoveItemCommand:
        object->RemoveItemAt(unit->FindInventoryItem(item), 0);
        if (unit)
            ApplyAndNotifyPropertyChange("ObjProps");
        else
            FormatDialogValue(this, "%d", holder->Handle);
        Refresh();
        ApplyAndNotifyPropertyChange("ItemsLocator");
        break;
    case ShowHolderCommand:
        if (holder)
        {
            ShowItemHolderInAdventureExplorer(holder);
        }
        else
        {
            ScriptObjectList selection;
            selection.objectIds.push_back(unit->Handle);
            ShowAdventureObjectProperties(&selection, nullptr, ObjectPropertiesMode);
        }
        break;
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void ItemsLocatorDialog::Refresh()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(kItemsListControlId, g_cUISListClassName));
    list->RemoveItems(0, list->itemCount, 1);

    World* world = g_world;
    RectangleArea area(world->bounds);
    ItemLocatorVisitor visitor = {kAllObjectFlags, list};
    CollectItemsInRectangle(*world, area, visitor);
}

bool ItemLocatorVisitor::VisitObject(CVXMapObj* object)
{
    if (CVXUnit* unit = static_cast<CVXUnit*>(CastObject(object, g_unitClassName)))
    {
        for (int index = 0; index < static_cast<int>(unit->GetItemCount()); ++index)
        {
            if (CVXItem* item = unit->GetItem(index))
                AppendHolderItem(list, unit, item);
        }
    }
    if (CVXItemHolder* holder = static_cast<CVXItemHolder*>(CastObject(object, g_cvxItemHolderClassName)))
    {
        for (unsigned int index = 0; index < holder->GetItemCount(); ++index)
        {
            if (CVXItem* item = holder->GetItem(index))
                AppendHolderItem(list, holder, item);
        }
    }
    return true;
}

void ItemsLocatorDialog::HandlePropertyNotification(const char* notification)
{
    const unsigned char* name = reinterpret_cast<const unsigned char*>(notification);
    const unsigned char itemsLocator[] = "ItemsLocator";
    const unsigned char objectProperties[] = "ObjProps";
    const bool isItemsLocator = CompareStrings(name, itemsLocator) == 0;
    const bool isObjectProperties = CompareStrings(name, objectProperties) == 0;
    if (isObjectProperties || isItemsLocator)
    {
        Refresh();
    }
}

void AddItemsLocator(CBrowser* owner, CUITreeBrowseable* parent)
{
    const stl::string title = g_gameLocalization->TranslateNoteText(kItemsLocatorTitle, kEditorTranslationSuffix);

    ItemSearchEntry* entry = new ItemSearchEntry(title.c_str());
    RegisterEditorObject(entry);
    owner->InsertNode(entry, parent, kInsertAsChild);
}

void ItemSearchEntry::CreatePropertyDialog()
{
    propertyDialog = new ItemsLocatorDialog(reinterpret_cast<unsigned int>(
        static_cast<BrowserWindow*>(GetBrowseToken())->GetParentWindow()), this);
    CUIAdvBrowseable::CreatePropertyDialog();
}
