#include "editor/ItemHolderProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/AdventureExplorer.h"
#include "editor/AreaProperties.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DefaultTool.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptObjectList.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptMap.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Browser.h"
#include "ui/ComboBox.h"
#include "ui/DragDrop.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/TextControl.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/TerrainPassability.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
const unsigned int kAppendItem = 0xffffffff;

bool IsDefaultItem(const stl::string& id)
{
    const ItemDefinitionLibrary* library = g_defaultItemDefinitions;
    for (ItemDefinition** position = library->definitionsBegin; position != library->definitionsEnd; ++position)
    {
        if (CompareStrings(reinterpret_cast<const unsigned char*>((*position)->id.c_str()),
                           reinterpret_cast<const unsigned char*>(id.c_str())) == 0)
        {
            return true;
        }
    }
    return false;
}

bool IsReplacedByCustomItem(const ItemDefinition& definition)
{
    const ItemDefinition* replacement = g_customItemDefinitions->FindById(definition.id.c_str());
    return replacement && !replacement->absentFromOtherLibrary;
}

void AddItemChoice(CUISList* list, const char* label, ItemDefinition* definition)
{
    list->InsertItem(AllocateStringCopy(label), nullptr, reinterpret_cast<unsigned int>(definition), 0, kAppendItem, 1);
}

void AssignItemLabel(stl::string& label, const ItemDefinition& definition)
{
    TranslationTable* translations = IsDefaultItem(definition.id) ? g_gameLocalization
                                                                  : g_customItemDefinitions->translations;
    if (!translations)
    {
        label = definition.id;
        return;
    }

    label = translations->TranslateNoteText(definition.id, "");
}

const unsigned char* asUnsignedText(const char* text)
{
    return reinterpret_cast<const unsigned char*>(text);
}

bool IsDefaultItemOverridden(const ItemDefinition* definition)
{
    for (ItemDefinition** current = g_customItemDefinitions->definitionsBegin;
         current != g_customItemDefinitions->definitionsEnd; ++current)
    {
        ItemDefinition* volatile candidate = *current;
        if (CompareStrings(asUnsignedText(candidate->id.begin()),
                           asUnsignedText(definition->id.begin())) == 0)
        {
            return candidate != nullptr && candidate->absentFromOtherLibrary == 0;
        }
    }
    return false;
}

enum
{
    HolderDisplayNameControl = 0x5001,
    HolderScriptNameControl = 0x5002,
    HolderPositionControl = 0x5003,
    FirstHolderItemControl = 0x5004,
    HolderItemSelectorCount = 4,
    InsertAsChild = 2,
    SpatialGridWidth = 128,
    PartialCellOverlap = 1,
    FullCellOverlap = 2
};

enum HolderControlId
{
    holderNameControlId = 0x5001,
    holderPositionControlId = 0x5003
};

enum HolderDialogEvent
{
    ObjectIdsEdited = 0x02babde1,
    ObjectIdsCommitted = 0x1a000004,
    ControlCommand = 0x12345604
};

enum HolderDialogCommand
{
    CenterOnHolder = 0x5008,
    DeleteHolder = 0x5009
};

constexpr unsigned int kAllObjectFlags = 0xffffffffu;
constexpr int kSpatialCellSize = 256;
constexpr unsigned int kSpatialRowCells = 128;
constexpr unsigned int kInsertAsChild = 2;

template<class Visitor>
void CollectItemHolders(World* world, RectangleArea& area, Visitor& visitor, bool excludeFeedback)
{
    Rect32 bounds = area.bounds;
    bounds.Intersect(&world->bounds);
    const int firstColumn = bounds.left / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    const unsigned int firstRow = bounds.top / kSpatialCellSize;
    const unsigned int lastRow = bounds.bottom / kSpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowCells + column];
            if (cell.objectFlags & visitor.objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == 1 || overlap == 2)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == 1 && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if (!(object->dwFlags & visitor.objectMask))
                        {
                            continue;
                        }
                        if (excludeFeedback && ContainsFeedbackObject(object))
                        {
                            continue;
                        }
                        if (!visitor.VisitObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
}

void PopulateItemSelection(CVXUIPlayerComboBox* owner, CVXItem* selected)
{
    owner->listControl->destroyItemCallback = ReleaseAllocatedValue;
    owner->listControl->RemoveItems(0, owner->listControl->itemCount, 1);

    AddItemChoice(owner->listControl, GetTranslatedStringData(g_gameLocalization->TranslateNoteText("<None>", "")),
                  nullptr);
    owner->SetSelectedIndex(0, 0);

    const ItemDefinitionLibrary* library = g_defaultItemDefinitions;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (ItemDefinition** position = library->definitionsBegin; position != library->definitionsEnd; ++position)
        {
            ItemDefinition* definition = *position;
            if (pass == 0 && IsReplacedByCustomItem(*definition))
            {
                continue;
            }

            stl::string label;
            AssignItemLabel(label, *definition);
            AddItemChoice(owner->listControl, label.c_str(), definition);
            if (selected && selected->definition == definition)
            {
                owner->SetSelectedIndex(owner->listControl->itemCount - 1, 0);
            }
        }
        library = g_customItemDefinitions;
    }
}

int GetItemSelectionIndex(CVXItem* selection)
{
    int index = 0;
    ItemDefinitionLibrary* library = g_defaultItemDefinitions;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (ItemDefinition** current = library->definitionsBegin; current != library->definitionsEnd; ++current)
        {
            ItemDefinition* definition = *current;
            if (pass == 0 && IsDefaultItemOverridden(definition))
                continue;
            ++index;
            if (definition == selection->definition)
                return index;
        }
        library = g_customItemDefinitions;
    }
    return 0;
}

const char* GetItemIdBySelectionIndex(int index)
{
    if (index < 1)
        return nullptr;
    int count = 0;
    ItemDefinitionLibrary* library = g_defaultItemDefinitions;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (ItemDefinition** current = library->definitionsBegin; current != library->definitionsEnd; ++current)
        {
            ItemDefinition* definition = *current;
            if (pass == 0 && IsDefaultItemOverridden(definition))
                continue;
            if (++count == index)
                return definition->id.begin();
        }
        library = g_customItemDefinitions;
    }
    return nullptr;
}

void ItemHolderPropertiesDialog::RefreshItemSelections(int reset)
{
    for (int index = 0; index < HolderItemSelectorCount; ++index)
    {
        CVXItem* item = itemHolder->GetItem(index);
        CVXUIPlayerComboBox* combo = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(FirstHolderItemControl + index, g_itemSelectionComboClassName));
        if (reset)
        {
            PopulateItemSelection(combo, nullptr);
        }
        int selection = 0;
        while (item)
        {
            selection = GetItemSelectionIndex(item);
            if (selection)
            {
                break;
            }
            itemHolder->RemoveItemAt(index, 0);
            delete item;
            item = itemHolder->GetItem(index);
        }
        combo->SetSelectedIndex(selection, 1);
    }
}

int ItemHolderPropertiesDialog::Initialize()
{
    CUITextW* nameText = static_cast<CUITextW*>(FindChildOfClass(holderNameControlId, g_cUITextWClassName));
    itemHolder = static_cast<CVXItemHolder*>(ResolveHandle(*selectedObjects.objectIds.begin()));
    nameText->SetText(itemHolder->GetDisplayName().c_str(), 1);
    RefreshItemSelections(1);
    CUITextW* positionText = static_cast<CUITextW*>(FindChildOfClass(holderPositionControlId, g_cUITextWClassName));
    char position[64];
    sprintf(position, "%d,%d", itemHolder->position.x, itemHolder->position.y);
    positionText->SetText(position, 1);
    return ObjectSelectionPropertiesDialog::Initialize();
}

void ItemHolderPropertiesDialog::OnObjectChanged(ScriptObjectHandle object)
{
    if (ContainsObjectId(object.id))
        Refresh();
}

void ItemHolderPropertiesDialog::Refresh()
{
    char name[256];
    char coordinates[64];
    CUITextW* nameControl = static_cast<CUITextW*>(
        FindChildOfClass(HolderScriptNameControl, g_cUITextWClassName));
    if (itemHolder->GetName())
    {
        CopyString(name, itemHolder->GetName());
    }
    else
    {
        name[0] = 0;
    }
    nameControl->SetText(reinterpret_cast<const unsigned char*>(name), 1);
    RefreshItemSelections(0);
    CUITextW* positionControl = static_cast<CUITextW*>(
        FindChildOfClass(HolderPositionControl, g_cUITextWClassName));
    sprintf(coordinates, "%d,%d", itemHolder->position.x, itemHolder->position.y);
    positionControl->SetText(reinterpret_cast<const unsigned char*>(coordinates), 1);
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int ItemHolderPropertiesDialog::ApplyChanges()
{
    char name[256];
    CUITextW* nameControl = static_cast<CUITextW*>(
        FindChildOfClass(HolderScriptNameControl, g_cUITextWClassName));
    nameControl->CopyText(name, sizeof(name));
    itemHolder->SetName(name);
    if (!name[0])
    {
        CopyString(name, "Unnamed");
        g_gameLocalization->TranslateInPlace(name, sizeof(name), "advitemholder");
    }
    SetNumberedPropertyBrowserEntryText("CurMap/IHolder", itemHolder->Handle, name);
    while (itemHolder->GetItemCount())
    {
        itemHolder->RemoveItemAt(0, 1);
    }
    for (int index = 0; index < HolderItemSelectorCount; ++index)
    {
        CVXUIPlayerComboBox* combo = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(FirstHolderItemControl + index, g_itemSelectionComboClassName));
        unsigned int selected = combo->GetSelectedIndex();
        if (selected)
        {
            const char* itemId = GetItemIdBySelectionIndex(selected);
            CVXItem* item = CreateItemById(itemId);
            itemHolder->AddItem(item);
        }
    }
    modified = 0;
    return 0;
}

int ItemHolderPropertiesDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == ObjectIdsEdited || notification.notificationCode == ObjectIdsCommitted)
    {
        ApplyObjectIds();
    }
    else if (notification.notificationCode == ControlCommand)
    {
        const unsigned int command = notification.source->GetId();
        if (command == CenterOnHolder)
        {
            CenterMapViewOnObject(itemHolder);
        }
        else if (command == DeleteHolder)
        {
            const unsigned short holderId = itemHolder->Handle;
            EntityResource* definition = itemHolder->GetDefinitionData();
            const int positionX = itemHolder->position.x;
            const int positionY = itemHolder->position.y;
            if (itemHolder->visibleObject)
            {
                itemHolder->visibleObject->SetHiddenState(1);
            }
            itemHolder->ClearThreads();
            if (itemHolder)
            {
                delete itemHolder;
                itemHolder = nullptr;
            }
            RebuildTerrainBlockingForObject(definition, positionX, positionY);
            RemoveNumberedPropertyBrowserEntry("CurMap/IHolder", holderId, 0);
            return 0;
        }
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void PopulateItemHolderBrowser(CBrowser* browser, CUITreeBrowseable* parent)
{
    ConfiguredPropertiesEntry* category = new ConfiguredPropertiesEntry("Item holders", "IHolder", DeleteAllMapItemHolders);
    ItemHolderBrowseableCollector visitor{kAllObjectFlags, category, browser};
    browser->InsertNode(category, parent, kInsertAsChild);
    World* world = g_world;
    RectangleArea area(world->bounds);
    CollectItemHolders(world, area, visitor, true);
}

bool ItemHolderBrowseableCollector::VisitObject(void* object)
{
    CVXMapObj* mapObject = static_cast<CVXMapObj*>(object);
    CObject* query = mapObject;
    if (!query)
    {
        return true;
    }
    CVXItemHolder* holder = static_cast<CVXItemHolder*>(query->CastTo(g_cvxItemHolderClassName));
    if (!holder)
    {
        return true;
    }
    const char* name = holder->GetName();
    unsigned short holderId = holder->Handle;
    ItemContainerEntry* entry = name && *name
        ? new ItemContainerEntry(name, &holderId)
        : new ItemContainerEntry(&holderId);
    CObject* registered = RegisterEditorObject(entry);
    browser->InsertNode(static_cast<CUITreeBrowseable*>(registered), category, InsertAsChild);
    return true;
}

void ItemContainerEntry::CreatePropertyDialog()
{
    const unsigned short holderId = static_cast<unsigned short>(
        ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(storedText)));
    // The browse token is a tree browser; the original reads the parent of its window part through a getter it shares with CDDObject.
    propertyDialog = new ItemHolderPropertiesDialog(
        reinterpret_cast<CDDObject&>(static_cast<CCommonTreeBox&>(*static_cast<CUITreeBrowser*>(GetBrowseToken())))
            .CDDObject::ReadFirstStoredDragWord(),
        this, holderId);
    CenterReferencedObjectAndRevealEntry();
}

void RegisterMapItemHolder(CHandleObject* holder)
{
    if (holder)
    {
        CObject* object = holder;
        if (object)
            object->CastTo(g_cvxItemHolderClassName);
    }
    ItemHolderEditorEntryFactory factory(static_cast<unsigned short>(holder->Handle));
    InsertPropertyBrowserEntry("CurMap/IHolder", &factory, 1);
}

CObject* ItemHolderEditorEntryFactory::CreateBrowseable(int unused)
{
    ItemContainerEntry* entry = new ItemContainerEntry(&holderId);
    return RegisterEditorObject(entry);
}

void UnregisterMapItemHolder(CHandleObject* holder)
{
    if (holder)
    {
        CObject* object = holder;
        if (object)
            object->CastTo(g_cvxItemHolderClassName);
    }
    RemoveNumberedPropertyBrowserEntry("CurMap/IHolder", static_cast<unsigned short>(holder->Handle), 0);
}

void ShowItemHolderInAdventureExplorer(const CVXItemHolder* holder)
{
    char path[1024];
    FormatNumberedBrowserPath("CurMap/IHolder", static_cast<unsigned short>(holder->Handle), path);
    ShowAdventureExplorerEntry(path);
}

CUIAdvBrowseable* FindMapItemHolderBrowseable(CBrowser* source)
{
    CBrowseable* root = source->GetFirstNode();
    CBrowseable* cursor = root->GetFirstChildBrowseable();
    do
    {
        CUIAdvBrowseable* browseable = cursor
            ? static_cast<CUIAdvBrowseable*>(cursor->CastTo(kAdventureBrowseableClassName)) : nullptr;
        if (browseable && CompareStrings(asUnsignedText(browseable->storedText),
                                         asUnsignedText("CurMap")) == 0)
        {
            cursor = cursor->GetFirstChildBrowseable();
            do
            {
                CUIAdvBrowseable* holder = cursor
                    ? static_cast<CUIAdvBrowseable*>(cursor->CastTo(kAdventureBrowseableClassName)) : nullptr;
                if (holder && CompareStrings(asUnsignedText(holder->storedText),
                                            asUnsignedText("IHolder")) == 0)
                    return holder;
                cursor = cursor->GetNextSiblingBrowseable();
            } while (cursor);
        }
        cursor = cursor->GetNextSiblingBrowseable();
    } while (cursor);
    return nullptr;
}

void DeleteAllMapItemHolders(CUIAdvBrowseable*)
{
    ScriptObjectList holders;
    ItemHolderIdCollector visitor{kAllObjectFlags, &holders};
    {
        RectangleArea area(g_world->bounds);
        World* world = g_world;
        Rect32 bounds;
        area.CopyViewBounds(&bounds);
        CollectItemHolders(world, area, visitor, false);
    }

    for (unsigned short holderId : holders.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(holderId));
        if (!object)
        {
            continue;
        }
        EntityResource* definition = object->GetDefinitionData();
        const Point32 position = object->position;
        if (object->visibleObject)
        {
            object->visibleObject->SetHiddenState(1);
        }
        object->ClearThreads();
        delete object;
        RebuildTerrainBlockingForObject(definition, position.x, position.y);
    }

    for (EditorDialogUpdateNode* node = g_dialogUpdateListSentinel->next;
         node != g_dialogUpdateListSentinel; node = node->next)
    {
        node->listener->ApplyAndNotifyPropertyChange("ItemsLocator");
    }

    for (CUIAdvExplorerDlg* object : g_propertyDialogs)
    {
        if (!object)
        {
            continue;
        }
        CUIAdvExplorerDlg* dialog = static_cast<CUIAdvExplorerDlg*>(object->CastTo(g_cuiAdvExplorerDlgClassName));
        if (!dialog)
        {
            continue;
        }
        CUIAdvBrowseable* category = FindMapItemHolderBrowseable(dialog->browser);
        CBrowseable* entry = category->GetFirstChildBrowseable();
        while (entry)
        {
            if (entry == dialog->browser->GetCurrentNode())
            {
                category->CreatePropertyDialog();
            }
            CUITreeBrowseable* treeEntry = static_cast<CUITreeBrowseable*>(entry->CastTo(g_treeBrowseableClassName));
            dialog->browser->RemoveNode(treeEntry);
            entry = entry->GetNextSiblingBrowseable();
        }
    }
    MarkEditorModified();
}

bool ItemHolderIdCollector::VisitObject(void* object)
{
    CVXMapObj* mapObject = static_cast<CVXMapObj*>(object);
    CObject* query = mapObject;
    if (query)
    {
        CVXItemHolder* holder = static_cast<CVXItemHolder*>(query->CastTo(g_cvxItemHolderClassName));
        if (holder)
        {
            results->objectIds.push_back(holder->Handle);
        }
    }
    return true;
}
