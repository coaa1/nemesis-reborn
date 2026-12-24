#include "editor/ObjectProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DefaultTool.h"
#include "editor/GroupProperties.h"
#include "editor/InnPositionDialog.h"
#include "editor/ItemHolderProperties.h"
#include "editor/MapEditorGame.h"
#include "editor/SettlementProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/Building.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/Query.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/TownHall.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "resource/TemplatePropertyReader.h"
#include "resource/TranslationTable.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/ObjectFeedback.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int loadingFlag = 0x1000;

enum
{
    propertyNotificationArgument = 500,
    objectNameControlId = 0x1000007,
    settlementNameControlId = 0x3000003,
    settlementBuildingFlag = 1u << 23,
    nameBufferCapacity = 512,
    ideographicSpace = 0x3000,
    appendListItem = -1
};

bool IsNameContent(char* position)
{
    unsigned short character = 0;
    return DecodeUtf8ToUcs2(&character, 1, reinterpret_cast<const unsigned char*>(position), 1) &&
        character > ' ' && character != ideographicSpace;
}

void TrimEditedName(char* text)
{
    char* end = text;
    while (*end)
        ++end;

    char* first = text;
    while (first < end && !IsNameContent(first))
        first = AdvanceUtf8Characters(first, 1);

    while (first < end)
    {
        char* previous = AdvanceUtf8Characters(end, -1);
        if (IsNameContent(previous))
            break;
        end = previous;
    }

    const unsigned int length = static_cast<unsigned int>(end - first);
    if (first > text)
        stl::copy(first, end, text);
    text[length] = '\0';
}

void ReadAndNormalizeEditedName(CUITextW* control, char* text)
{
    control->CopyText(text, nameBufferCapacity - 1);
    TrimEditedName(text);
    control->SetText(text, 1);
}

enum ObjectPropertyRefresh
{
    refreshGeneralProperties = 0x02,
    refreshGroupMembership = 0x04,
    refreshReferencedObjects = 0x08,
    refreshUnitProperties = 0x10,
    refreshUnitEntitySelection = 0x20,
    refreshItemSelections = 0x40,
    refreshAllProperties = ~0u
};

const unsigned short invalidObjectId = 0xffff;

bool MatchesPropertyNotification(const char* notification, const char* expected)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(notification),
                          reinterpret_cast<const unsigned char*>(expected)) == 0;
}

constexpr unsigned int unitObjectFlag = 0x400000;
constexpr unsigned int buildingObjectFlag = 0x800000;
constexpr int objectIdLimit = 0x10000;
constexpr unsigned char objectPropertiesWindowMask = 4;

enum BrowserNodePlacement
{
    placeUnderParent = 2,
    placeUnderHeading = 3
};

const char* const namedUnitsBrowserPath = "CurMap/NamedUnits";
const int insertNamedUnitEntry = 1;
const char* const objectPropertiesIniPath = "EditorIni/AdvObjProps.ini";
const short dialogCascadeMarginX = 10;
const short dialogCascadeMarginY = 80;
const short dialogCascadeStep = 20;
const short dialogCascadeLimit = 150;
const unsigned int keepDefaultTab = 1;

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

void CollectScriptObjects(ScriptObjectList& selection, ScriptObjectList& scriptObjects)
{
    for (auto objectId = selection.objectIds.begin(); objectId != selection.objectIds.end(); ++objectId)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
        if (CastObject(object, g_scriptObjClassName))
            scriptObjects.objectIds.push_back(*objectId);
    }
}

CObjPropsDlg* FindOpenPropertiesDialog(const ScriptObjectList& objects)
{
    for (EditorDialogUpdateNode* node = g_dialogUpdateListSentinel->next; node != g_dialogUpdateListSentinel;
         node = node->next)
    {
        CObjPropsDlg* dialog = static_cast<CObjPropsDlg*>(CastObject(node->listener, kObjectPropertiesDialogClassName));
        if (dialog && AreScriptObjectListsEquivalent(&objects, &dialog->selectedObjects))
            return dialog;
    }
    return nullptr;
}

// Returns null when the selected object has no property layout.
const char* ChoosePropertyLayout(const ScriptObjectList& objects)
{
    if (objects.objectIds.size() > 1)
        return "AdvMultipleUnitsProps";

    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objects.objectIds.front()));
    if (object && (object->dwFlags & buildingObjectFlag))
        return "AdvBuildingProps";
    if (CastObject(object, g_cvxWagonClassName))
        return "AdvWagonProps";
    if (object && (object->dwFlags & unitObjectFlag))
        return "AdvUnitProps";
    return nullptr;
}

CUIDialog* CreatePropertiesParent()
{
    AdventureObjectInspectorDialog* inspector = new AdventureObjectInspectorDialog(g_uiRootWindow);
    inspector->LoadFromFile(objectPropertiesIniPath, "AdvObjPropsParent", nullptr, kSharedDialogArgumentBlock);
    inspector->Initialize();
    return inspector;
}

void CascadeDialog(CUIDialog* dialog)
{
    const short offsetX = static_cast<short>(g_propertyDialogCascadeOffset + dialogCascadeMarginX);
    const short offsetY = static_cast<short>(g_propertyDialogCascadeOffset + dialogCascadeMarginY);
    Rect16 bounds;
    bounds.left = static_cast<short>(dialog->bounds[0] + offsetX);
    bounds.top = static_cast<short>(dialog->bounds[1] + offsetY);
    bounds.right = static_cast<short>(dialog->bounds[2] + offsetX);
    bounds.bottom = static_cast<short>(dialog->bounds[3] + offsetY);
    dialog->SetBounds(&bounds, 1, 1);

    g_propertyDialogCascadeOffset += dialogCascadeStep;
    if (g_propertyDialogCascadeOffset > dialogCascadeLimit)
        g_propertyDialogCascadeOffset = 0;
}

class PropertyBrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

enum
{
    innNameButtonId = 0x01000036,
    namedObjectControlFlag = 0x200,
    firstItemSlotControlId = 0x06000001,
    lastItemSlotControlId = 0x06000004,
    removalMode = 1
};

CVXScriptObj* ResolveFirstObject(const ScriptObjectList& objects)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(objects.objectIds.front()));
}

const unsigned int namedUnitFlag = 0x400000;

int OpenPropertiesDialog(CObjPropsDlg* dialog, const char* layout)
{
    const int loadError = reinterpret_cast<int>(
        dialog->LoadFromFile(objectPropertiesIniPath, layout, nullptr, kSharedDialogArgumentBlock));
    return loadError ? loadError : dialog->Initialize();
}

enum
{
    firstItemSelectionControl = 0x06000001,
    lastItemSelectionControl = 0x06000004,
    inventoryOwnerFlag = 0x400000
};

void RestoreSelectedInventory(CObjPropsDlg& dialog)
{
    CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(dialog.selectedObjects.objectIds.front()));
    if (!object)
    {
        return;
    }

    while (object->GetItemCount())
    {
        object->RemoveItemAt(0, 1);
    }

    for (unsigned int controlId = firstItemSelectionControl; controlId <= lastItemSelectionControl; ++controlId)
    {
        CUIComboBox* combo = static_cast<CUIComboBox*>(
            dialog.FindChildOfClass(controlId, g_itemSelectionComboClassName));
        if (!combo)
        {
            break;
        }

        CUISList* list = combo->listControl;
        if (list->lastSelectedIndex >= list->itemCount)
        {
            break;
        }

        const char* const* itemId = reinterpret_cast<const char* const*>(
            list->items[list->lastSelectedIndex].dataString);
        if (!itemId || !*itemId)
        {
            continue;
        }

        const char* selectedItemId = *itemId;
        object = static_cast<CVXScriptObj*>(ResolveHandle(dialog.selectedObjects.objectIds.front()));
        if (object && (object->dwFlags & inventoryOwnerFlag))
        {
            CVXItem* item = CreateItemById(selectedItemId);
            if (item)
            {
                object->AddItem(item);
            }
        }
    }
}

enum PropertyNotification
{
    selectionChanged = 0x0e,
    listActivated = 0x10,
    controlActivated = 0x12345604,
    comboSelectionChanged = 0x1a000004,
    textChanged = 0x02babde1,
    textEditFinished = 0x02babde7,
    textFocusChanged = 0x02bb3de7
};

enum PropertyControlId
{
    objectList = 0x01000002,
    objectPlayer = 0x01000004,
    objectName = 0x01000007,
    objectHealthPercent = 0x0100000a,
    openListedObject = 0x0100000c,
    selectEditedObjects = 0x0100000d,
    objectDisplayName = 0x01000033,
    innPosition = 0x01000036,
    selectListedObjects = 0x01000037,

    groupChoice = 0x02000001,
    addToGroup = 0x02000002,
    groupMembershipList = 0x02000004,
    removeFromGroup = 0x02000005,

    settlementName = 0x03000003,
    settlementPlayer = 0x03000005,
    firstSettlementSetting = 0x03000008,
    secondSettlementSetting = 0x0300000b,
    settlementPopulation = 0x03000011,
    settlementMaxPopulation = 0x03000014,

    unitHealthPercent = 0x04000003,
    objectFlag27Toggle = 0x04000006,
    objectFlag26Toggle = 0x04000008,
    objectFlag19Toggle = 0x0400000a,
    unitLevel = 0x0400000b,
    wagonAmount = 0x0400001b,
    unitFlag18Toggle = 0x0400001f,
    unitFlag17InverseToggle = 0x04000021,
    firstCargoTypeButton = 0x04020021,
    secondCargoTypeButton = 0x04020022,

    unitPortraitName = 0x05000003,
    unitEntityChoice = 0x0500000c,

    containedItemList = 0x07000002,
    removeContainedItem = 0x07000003,
    openContainedItemOwner = 0x07000004
};

enum MapObjectFlag
{
    objectFlag19 = 1 << 19,
    mapUnitObjectFlag = 1 << 22,
    mapBuildingObjectFlag = 1 << 23,
    objectFlag26 = 1 << 26,
    objectFlag27 = 1 << 27
};

enum UnitFlag
{
    unitFlag17 = 1 << 17,
    unitFlag18 = 1 << 18
};

enum PropertyPageMode
{
    generalPropertiesMode = 1,
    itemOwnerPropertiesMode = 6
};

const unsigned int numericTextFlag = 0x04000000;
const unsigned int noSelectedItem = 0xffffffff;
const int noPosition = -1;
const int maxSettlementPopulation = 10000;
const int maxUnitLevel = 1000;
const int maxWagonAmount = 10000;
const int projectionScale = 181;
const int projectionShift = 8;

int ClampProperty(int value, int lowest, int highest)
{
    return value < lowest ? lowest : value > highest ? highest : value;
}

CVXScriptObj* ResolveSelectedObject(unsigned short objectId)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(objectId));
}

CVXScriptObj* GetFirstSelectedObject(CObjPropsDlg& dialog)
{
    return ResolveSelectedObject(dialog.selectedObjects.objectIds.front());
}

template<class Action>
static void ForEachSelectedObject(CObjPropsDlg& dialog, Action action)
{
    stl::deque<unsigned short>& objectIds = dialog.selectedObjects.objectIds;
    for (stl::deque<unsigned short>::iterator objectId = objectIds.begin(); objectId != objectIds.end(); ++objectId)
    {
        if (CVXScriptObj* object = ResolveSelectedObject(*objectId))
            action(object);
    }
}

template<class Target>
static Target* CastSelectedObject(CVXScriptObj* object, const char* className)
{
    CObject* candidate = object;
    return candidate ? static_cast<Target*>(candidate->CastTo(className)) : nullptr;
}

CVXWagon* GetSelectedWagon(CObjPropsDlg& dialog)
{
    CVXScriptObj* object = ResolveSelectedObject(dialog.selectedObjects.objectIds[0]);
    return CastSelectedObject<CVXWagon>(object, g_cvxWagonClassName);
}

CVXSettlement* GetFirstSelectedSettlement(CObjPropsDlg& dialog)
{
    CVXScriptObj* object = GetFirstSelectedObject(dialog);
    if (!object || !(object->dwFlags & mapBuildingObjectFlag))
        return nullptr;
    return static_cast<CVXSettlement*>(ResolveHandle(static_cast<CVXBuilding*>(object)->settlementId));
}

CUISList* FindPropertyList(CObjPropsDlg& dialog, unsigned int controlId)
{
    return static_cast<CUISList*>(dialog.FindChildOfClass(controlId, g_cUISListClassName));
}

CVXUIPlayerComboBox* FindGroupChoice(CObjPropsDlg& dialog)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog.FindChildOfClass(groupChoice, g_itemSelectionComboClassName));
}

bool HasSelectedRow(const CUISList* list)
{
    return list->lastSelectedIndex < list->itemCount;
}

template<class RowData>
static RowData* GetRowData(const CUISList* list, unsigned int index)
{
    return reinterpret_cast<RowData*>(list->items[index].dataString);
}

void ShowSingleObjectProperties(unsigned short objectId, unsigned int mode)
{
    ScriptObjectList selection;
    selection.objectIds.push_back(objectId);
    ShowAdventureObjectProperties(&selection, nullptr, mode);
}

void CenterViewIfHidden(int x, int y)
{
    const Rect32& viewport = g_mapView->viewport;
    if (x < viewport.left || x > viewport.right || y < viewport.top || y > viewport.bottom)
        g_mapView->CenterOn(x, y, 0);
}

int ProjectGroundY(const Point32& position)
{
    int height = g_world->SampleHeight(&position);
    return (position.y * projectionScale >> projectionShift) - height;
}

void ShowMapArea(const Rect32& area)
{
    int top = ProjectGroundY(Point32(area.left, area.top));
    Point32 projected;
    int upperRightY = ProjectWorldPosition(&projected, area.right, area.top)->y;
    int lowerLeftY = ProjectWorldPosition(&projected, area.left, area.bottom)->y;
    int lowerRightY = ProjectWorldPosition(&projected, area.right, area.bottom)->y;
    top = stl::min<int>(top, upperRightY);
    int bottom = stl::max<int>(lowerLeftY, lowerRightY);
    CenterViewIfHidden((area.left + area.right) / 2, (bottom + top) / 2);
}

void EditSelectedGroup(CObjPropsDlg& dialog)
{
    CUISList* groups = FindPropertyList(dialog, groupMembershipList);
    if (!groups || !HasSelectedRow(groups))
        return;
    if (CVXGroupQuery* group = GetRowData<CVXGroupQuery>(groups, groups->lastSelectedIndex))
        EditGroupProperties(group, 0, nullptr);
}

void EditInnPosition(CObjPropsDlg& dialog)
{
    CVXScriptObj* object = GetFirstSelectedObject(dialog);
    if (!object)
        return;
    ShowInnPositionDialog(CastSelectedObject<CVXTownHall>(object, g_townHallClassName));
    dialog.ApplyObjectIds();
}

void SelectEditedObjectsOnMap(CObjPropsDlg& dialog)
{
    CVXToolWnd::RefreshSelectedToolInterface();
    CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
    ForEachSelectedObject(dialog, [tool](CVXScriptObj* object) { tool->SelectObject(object); });
    tool->MergeSelectionCandidates();
    tool->CenterViewOnSelection();
}

void OpenListedObject(CObjPropsDlg& dialog)
{
    CUISList* objects = FindPropertyList(dialog, objectList);
    if (HasSelectedRow(objects))
    {
        ShowSingleObjectProperties(*GetRowData<unsigned short>(objects, objects->lastSelectedIndex),
            generalPropertiesMode);
    }
}

void SelectListedObjectsOnMap(CObjPropsDlg& dialog)
{
    CUISList* objects = FindPropertyList(dialog, objectList);
    CVXToolWnd::RefreshSelectedToolInterface();
    CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
    Rect32 area(noPosition, noPosition, noPosition, noPosition);

    for (unsigned int index = 0; index < objects->itemCount; ++index)
    {
        CVXScriptObj* object = ResolveSelectedObject(*GetRowData<unsigned short>(objects, index));
        if (!object)
            continue;
        const Point32& position = object->position;
        if (area.left == noPosition)
        {
            area = Rect32(position.x, position.y, position.x, position.y);
        }
        else
        {
            area.left = stl::min<int>(area.left, position.x);
            area.top = stl::min<int>(area.top, position.y);
            area.right = stl::max<int>(area.right, position.x);
            area.bottom = stl::max<int>(area.bottom, position.y);
        }
        tool->SelectObject(object);
        tool->MergeSelectionCandidates();
    }

    if (area.left != noPosition)
        ShowMapArea(area);
}

void SelectListedObjectOnMap(CObjPropsDlg& dialog)
{
    CUISList* objects = FindPropertyList(dialog, objectList);
    if (!HasSelectedRow(objects))
        return;
    CVXScriptObj* object = ResolveSelectedObject(*GetRowData<unsigned short>(objects, objects->lastSelectedIndex));
    if (!object)
        return;

    CVXToolWnd::RefreshSelectedToolInterface();
    CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
    tool->SelectObject(object);
    tool->MergeSelectionCandidates();

    Point32 position = object->position;
    CenterViewIfHidden(position.x, ProjectGroundY(position));
}

void ChangeGroupMembership(CObjPropsDlg& dialog, bool adding)
{
    CVXUIPlayerComboBox* groups = FindGroupChoice(dialog);
    if (!groups)
        return;
    const unsigned int maxGroupNameLength = 256;
    char name[512];
    groups->textControl->CopyText(name, maxGroupNameLength);
    if (adding && !name[0])
        return;

    CVXGroupQuery* group = g_groupQueryNameRegistry->FindNamedQuery(stl::string(name));
    if (!group && adding)
        group = CreateNamedEditorGroup(name);
    if (!group)
        return;

    ForEachSelectedObject(dialog, [group, adding](CVXScriptObj* object)
    {
        if (adding)
            group->AddObject(object);
        else
            group->RemoveObject(object);
    });
    dialog.ApplyAndNotifyPropertyChange("Groups");
    g_propertyDialogUpdateInProgress = 1;
    dialog.RefreshGroupMembershipLists();
    g_propertyDialogUpdateInProgress = 0;
}

void SetObjectFlag(CVXMapObj* object, unsigned int flag, bool enabled)
{
    SpatialObjectCell* cell = object->spatialCell;
    if (enabled)
    {
        object->dwFlags |= flag;
        if (cell)
            cell->objectFlags |= flag;
        return;
    }
    object->dwFlags &= ~flag;
    if (cell)
        RecalculateSpatialCellFlags(cell);
}

void ApplyObjectFlagToggle(CObjPropsDlg& dialog, unsigned int controlId, unsigned int flag)
{
    CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(controlId, g_cUIButtonClassName));
    if (!button)
        return;
    bool enabled = button->value != 0;
    ForEachSelectedObject(dialog, [flag, enabled](CVXScriptObj* object) { SetObjectFlag(object, flag, enabled); });
    dialog.ApplyObjectIds();
}

void ApplyUnitFlagToggle(CObjPropsDlg& dialog, unsigned int controlId, unsigned int flag, bool inverted)
{
    CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(controlId, g_cUIButtonClassName));
    if (!button)
        return;
    bool enabled = (button->value != 0) != inverted;
    ForEachSelectedObject(dialog, [flag, enabled](CVXScriptObj* object)
    {
        if (CVXUnit* unit = CastSelectedObject<CVXUnit>(object, g_unitClassName))
            unit->SetUnitFlags(flag, enabled);
    });
    dialog.ApplyObjectIds();
}

void SetWagonCargoType(CObjPropsDlg& dialog, unsigned int cargoType)
{
    if (CVXWagon* wagon = GetSelectedWagon(dialog))
        wagon->cargoType = cargoType;
}

void OpenContainedItemOwner(CObjPropsDlg& dialog)
{
    CUISList* items = FindPropertyList(dialog, containedItemList);
    if (!items || !HasSelectedRow(items))
        return;
    CVXItem* item = GetRowData<CVXItem>(items, items->lastSelectedIndex);
    ShowSingleObjectProperties(item->owner->Handle, itemOwnerPropertiesMode);
}

void RemoveContainedItem(CObjPropsDlg& dialog)
{
    CUISList* items = FindPropertyList(dialog, containedItemList);
    if (!items || !HasSelectedRow(items))
        return;
    unsigned int selectedIndex = items->lastSelectedIndex;
    dialog.ApplyObjectIds();
    items->RemoveItems(selectedIndex, 1, 1);
}

// Returns whether the notification needs no further handling.
bool HandleControlActivation(CObjPropsDlg& dialog, unsigned int controlId, unsigned int buttonValue)
{
    switch (controlId)
    {
    case innPosition:
        EditInnPosition(dialog);
        return true;
    case selectEditedObjects:
        SelectEditedObjectsOnMap(dialog);
        return true;
    case openListedObject:
        OpenListedObject(dialog);
        return true;
    case selectListedObjects:
        SelectListedObjectsOnMap(dialog);
        return true;
    case addToGroup:
    case removeFromGroup:
        ChangeGroupMembership(dialog, controlId == addToGroup);
        return true;
    case objectFlag27Toggle:
        ApplyObjectFlagToggle(dialog, controlId, objectFlag27);
        return true;
    case objectFlag26Toggle:
        ApplyObjectFlagToggle(dialog, controlId, objectFlag26);
        return true;
    case objectFlag19Toggle:
        ApplyObjectFlagToggle(dialog, controlId, objectFlag19);
        return true;
    case unitFlag18Toggle:
        ApplyUnitFlagToggle(dialog, controlId, unitFlag18, false);
        return true;
    case unitFlag17InverseToggle:
        ApplyUnitFlagToggle(dialog, controlId, unitFlag17, true);
        return true;
    case firstCargoTypeButton:
        SetWagonCargoType(dialog, buttonValue != 0);
        return false;
    case secondCargoTypeButton:
        SetWagonCargoType(dialog, buttonValue == 0);
        return false;
    case openContainedItemOwner:
        OpenContainedItemOwner(dialog);
        return true;
    case removeContainedItem:
        RemoveContainedItem(dialog);
        return true;
    default:
        return false;
    }
}

void ShowGroupInChoice(CObjPropsDlg& dialog, const ListEntry& groupRow)
{
    CVXUIPlayerComboBox* groups = FindGroupChoice(dialog);
    if (!groups)
        return;
    CUISList* choices = groups->listControl;
    for (unsigned int index = 0; index < choices->itemCount; ++index)
    {
        if (choices->items[index].dataString == groupRow.dataString)
        {
            groups->SetSelectedIndex(index, 0);
            return;
        }
    }
    choices->SetItemSelected(noSelectedItem, 0, 0, 1);
}

void SetSettlementPlayer(CObjPropsDlg& dialog, unsigned int playerIndex)
{
    CVXSettlement* settlement = GetFirstSelectedSettlement(dialog);
    if (!settlement)
        return;
    settlement->SetPlayer(playerIndex);
    dialog.ApplyAndNotifyPropertyChange("Settlements");
    dialog.ApplyObjectIds();
}

// Returns whether the notification needs no further handling.
bool HandleRowSelection(CObjPropsDlg& dialog, unsigned int controlId, const CUISList* list)
{
    unsigned int selectedIndex = list->lastSelectedIndex;
    if (selectedIndex >= list->itemCount)
        return true;

    switch (controlId)
    {
    case objectPlayer:
        ForEachSelectedObject(dialog, [selectedIndex](CVXScriptObj* object) { object->SetPlayer(selectedIndex); });
        dialog.ApplyObjectIds();
        return true;
    case objectList:
        SelectListedObjectOnMap(dialog);
        return true;
    case groupMembershipList:
        ShowGroupInChoice(dialog, list->items[selectedIndex]);
        return true;
    case unitEntityChoice:
        if (GetFirstSelectedObject(dialog))
            dialog.ApplyObjectIds();
        return true;
    case settlementPlayer:
        SetSettlementPlayer(dialog, selectedIndex);
        return true;
    default:
        return false;
    }
}

void SetHealthPercent(CObjPropsDlg& dialog, int percent)
{
    ForEachSelectedObject(dialog, [percent](CVXScriptObj* object)
    {
        object->SetHealth(object->maxhealth * percent / 100);
    });
    dialog.ApplyObjectIds();
}

void SetSettlementName(CObjPropsDlg& dialog, const char* name)
{
    CVXSettlement* settlement = GetFirstSelectedSettlement(dialog);
    if (!settlement)
        return;
    settlement->name = name;
    dialog.ApplyAndNotifyPropertyChange("Settlements");
}

void SetSettlementPopulation(CObjPropsDlg& dialog, bool changesMaximum, int amount)
{
    CVXSettlement* settlement = GetFirstSelectedSettlement(dialog);
    if (!settlement)
        return;
    int& population = changesMaximum ? settlement->maxPopulation : settlement->population;
    population = ClampProperty(amount, 1, maxSettlementPopulation);
    dialog.ApplyAndNotifyPropertyChange("Settlements");
    dialog.ApplyObjectIds();
}

void RaiseUnitsToLevel(CObjPropsDlg& dialog, int level)
{
    level = ClampProperty(level, 1, maxUnitLevel);
    ForEachSelectedObject(dialog, [level](CVXScriptObj* object)
    {
        if (object->dwFlags & mapUnitObjectFlag)
            static_cast<CVXUnit*>(object)->AddExperience(GetLevelExperienceThreshold(level), 1);
    });
    dialog.ApplyObjectIds();
}

void SetWagonAmount(CObjPropsDlg& dialog, int amount)
{
    if (CVXWagon* wagon = GetSelectedWagon(dialog))
        wagon->SetAmount(ClampProperty(amount, 0, maxWagonAmount));
}

void SetUnitPortrait(CObjPropsDlg& dialog, const char* portraitName)
{
    CVXScriptObj* object = GetFirstSelectedObject(dialog);
    if (!object)
        return;
    CVXUnit* unit = object->dwFlags & mapUnitObjectFlag ? static_cast<CVXUnit*>(object) : nullptr;
    if (!unit->icon)
        unit->icon = new ConversationActorIcon;
    unit->icon->name = portraitName;
    unit->icon->portrait = AcquireSharedBitmap(portraitName, nullptr);
    dialog.ApplyObjectIds();
}

// Returns whether the notification needs no further handling.
bool HandleTextChange(CObjPropsDlg& dialog, unsigned int controlId, CUITextW* textControl)
{
    char text[512];
    textControl->CopyText(text, sizeof(text) - 1);
    int number = textControl->HasFlags(numericTextFlag) ?
        ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text)) : 0;

    switch (controlId)
    {
    case objectName:
        dialog.SetSelectedObjectName(text);
        return true;
    case objectDisplayName:
        dialog.SetSelectedObjectDisplayName(text);
        return true;
    case objectHealthPercent:
    case unitHealthPercent:
        SetHealthPercent(dialog, number);
        return true;
    case settlementName:
        SetSettlementName(dialog, text);
        return true;
    case firstSettlementSetting:
        dialog.SetSettlementSetting(0, number);
        return true;
    case secondSettlementSetting:
        dialog.SetSettlementSetting(1, number);
        return true;
    case settlementPopulation:
    case settlementMaxPopulation:
        SetSettlementPopulation(dialog, controlId == settlementMaxPopulation, number);
        return true;
    case unitLevel:
        RaiseUnitsToLevel(dialog, number);
        return true;
    case wagonAmount:
        SetWagonAmount(dialog, number);
        return true;
    case unitPortraitName:
        SetUnitPortrait(dialog, text);
        return true;
    default:
        return false;
    }
}

enum ObjectPropertyControlId
{
    generalPropertiesSection = 0x30001,
    unitEntitySection = 0x30005,
    unitItemsSection = 0x30006,
    containedItemsSection = 0x30007,
    objectDescriptionControl = 0x1000002,
    objectOwnerControl = 0x1000004,
    objectNameControl = 0x1000007,
    objectHealthPercentControl = 0x100000a,
    objectDisplayNameControl = 0x1000033,
    innNameButton = 0x1000036,
    unitAppearanceControl = 0x5000003,
    unitClassControl = 0x500000c,
    firstUnitItemControl = 0x6000001,
    containedItemsControl = 0x7000002
};

enum ObjectPropertyFlags
{
    visibleControlFlag = 2,
    disabledControlFlag = 0x200
};

enum
{
    noSelectedOwner = -1,
    mixedSelectedOwners = -2,
    unitItemSelectorCount = 4,
    percentScale = 100,
    objectDescriptionBufferSize = 512,
    containedItemDescriptionBufferSize = 1024,
    percentageBufferSize = 12
};

void ClearObjectPropertyList(CUISList* list)
{
    list->destroyItemCallback = ReleaseAllocatedValue;
    list->RemoveItems(0, list->itemCount, 1);
}

void RefreshObjectDisplayNameControl(CObjPropsDlg& dialog, CVXScriptObj* object)
{
    CUITextW* displayName = static_cast<CUITextW*>(
        dialog.FindChildOfClass(objectDisplayNameControl, g_cUITextWClassName));
    if (!displayName)
        return;

    CVXUnit* unit = static_cast<CVXUnit*>(CastObject(object, g_unitClassName));
    const char* text;
    if (unit)
    {
        text = unit->username.empty() ? kEmptyTextLiteral : unit->username.begin();
    }
    else
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(CastObject(object, g_buildingClassName));
        text = building && !building->username.empty() ? building->username.begin() : kEmptyTextLiteral;
    }
    displayName->SetText(text, 1);
}

void RefreshInnNameButton(CObjPropsDlg& dialog, CVXScriptObj* object)
{
    CWindow* button = static_cast<CWindow*>(dialog.FindChildOfClass(innNameButton, g_classNameCUIImgButton));
    if (!button)
        return;

    if (!object->GetSelectionClass()->IsDerivedFromName("Inn"))
        button->ModifyFlags(0, visibleControlFlag, 1);
    else if (object->GetName())
        button->ModifyFlags(0, disabledControlFlag, 1);
    else
        button->ModifyFlags(disabledControlFlag, 0, 1);
}

stl::vector<ScriptClassDefinition*> GetCanonicalClassDefinitions(CVXSCRegistry* registry)
{
    stl::vector<ScriptClassDefinition*> definitions;
    for (auto entry = registry->classes.begin(); entry != registry->classes.end(); ++entry)
    {
        if (entry->first == entry->second->className.begin())
            definitions.push_back(entry->second);
    }
    stl::sort(definitions.begin(), definitions.end(),
        [](ScriptClassDefinition* first, ScriptClassDefinition* second)
        {
            return strcmp(first->className.begin(), second->className.begin()) < 0;
        });
    return definitions;
}

enum : unsigned int
{
    generalTab = 0x30001,
    groupTab = 0x30002,
    settlementTab = 0x30003,
    unitTab = 0x30004,
    objectDescription = 0x1000002,
    objectOwner = 0x1000004,
    objectHealth = 0x100000a,
    innButton = 0x1000036,
    availableGroups = 0x2000001,
    membershipGroups = 0x2000004,
    settlementOwner = 0x3000005,
    settlementGold = 0x3000008,
    settlementFood = 0x300000b,
    populationControlsFirst = 0x300000c,
    unitHealth = 0x4000003,
    unitFlag27Button = 0x4000006,
    unitFlag26Button = 0x4000008,
    unitPropertyFlagButton = 0x400000a,
    unitOrder18Button = 0x400001f,
    unitInverseOrder17Button = 0x4000021,
    wagonCargoZeroButton = 0x4020021,
    wagonCargoOtherButton = 0x4020022
};

enum SelectionValue
{
    noSelectionValue = -1,
    mixedSelectionValue = -2,
    uncheckedValue = 0,
    checkedValue = 1,
    mixedCheckValue = 2
};

constexpr unsigned int propertyControlClearFlags = 1;
constexpr unsigned int populationControlSetFlags = 0x8002;
constexpr int unavailableMaxPopulation = -15000000;
constexpr unsigned int appendListItemUnsigned = static_cast<unsigned int>(-1);
constexpr unsigned int unitHealthPercentScale = 100;
constexpr unsigned int numberBufferSize = 12;
constexpr unsigned int groupLabelBufferSize = 536;

stl::string EmptyPropertyTranslationContext()
{
    stl::string context;
    context.reserve(1);
    return context;
}

const char* FindRegisteredGroupName(CVXGroupQuery* group)
{
    const auto& queries = g_groupQueryNameRegistry->registryMode == 0
        ? g_groupQueryNameRegistry->secondaryQueries : g_groupQueryNameRegistry->queries;
    for (auto entry = queries.begin(); entry != queries.end(); ++entry)
    {
        if (entry->second == group)
            return entry->first.c_str();
    }
    return g_fallbackNameStringBegin;
}

void AddPropertyListItem(CUISList* list, const char* text, void* value)
{
    list->InsertItem(AllocateStringCopy(text), nullptr, reinterpret_cast<unsigned int>(value),
                     0, appendListItemUnsigned, 1);
}

void MergeCheckValue(int& commonValue, bool value)
{
    if (commonValue == noSelectionValue)
        commonValue = value;
    else if (commonValue != value)
        commonValue = mixedCheckValue;
}

void SetPropertyCheckValue(CObjPropsDlg& dialog, unsigned int id, int value)
{
    CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(id, g_cUIButtonClassName));
    if (button)
        button->SetValue(value == noSelectionValue ? mixedCheckValue : value, 1);
}

constexpr unsigned int unitPropertyBit27Mask = 1u << 27;
constexpr unsigned int unitPropertyBit26Mask = 1u << 26;
constexpr unsigned int unitOrderBit18Mask = 1u << 18;
constexpr unsigned int unitOrderBit17Mask = 1u << 17;

struct PropertyText
{
    PropertyText() : hasText(false)
    {
    }

    ~PropertyText()
    {
        Reset();
    }

    void ReadInnKey(CVXTownHall* townHall)
    {
        new (&text) stl::string(GetObjectInnKey(townHall));
        hasText = true;
        if (text.empty())
            text = RegisterInn(townHall);
    }

    const char* TranslateUnnamed()
    {
        const char* translatedText = (new (&text) stl::string(
            g_gameLocalization->TranslateNoteText(stl::string("Unnamed"), stl::string(""))))->c_str();
        hasText = true;
        return translatedText;
    }

    void Reset()
    {
        if (hasText)
        {
            text.~string();
            hasText = false;
        }
    }

    union
    {
        stl::string text;
    };
    bool hasText;
};
}

const char* InterfaceDialog::LoadFromFile(
    const char* path, const char* name, const char* paramsName, unsigned int flags)
{
    ModifyFlags(0, loadingFlag, 1);
    if (!path || !*path)
        return g_invalidCompressionArgumentError;
    char defaultName[40];
    char defaultParamsName[40];
    if (!name)
    {
        const char* basename = strrchr(path, '/');
        basename = basename ? basename + 1 : path;
        strncpy(defaultName, basename, sizeof(defaultName));
        defaultName[39] = 0;
        char* extension = strchr(defaultName, '.');
        if (extension)
            *extension = 0;
        name = defaultName;
    }
    if (!paramsName)
    {
        strncpy(defaultParamsName, name, 33);
        defaultParamsName[32] = 0;
        strcat(defaultParamsName, " Params");
        paramsName = defaultParamsName;
    }
    IniFile loader(100, 1000, g_memoryPointerPool, 0);
    const char* error = loader.LoadFromFile(path);
    if (error)
        return error;
    TemplatePropertyReader properties(&loader, paramsName, name);
    error = LoadFromProperties(&properties, flags);
    properties.ReleaseResources();
    return error;
}

const char* InterfaceDialog::LoadFromProperties(
    TemplatePropertyReader* properties, unsigned int flags)
{
    return LoadWindowAndChildObjects(this, properties, nullptr, reinterpret_cast<const ControlDefinitionHandler*>(flags));
}

int ObjectSelectionPropertiesDialog::ApplyAndNotifyPropertyChange(const char* propertyName)
{
    return UpdatingPropertyDialog::ApplyAndNotifyPropertyChange(propertyName);
}

int UpdatingPropertyDialog::ApplyChanges()
{
    modified = 0;
    return 0;
}

int UpdatingPropertyDialog::Initialize()
{
    int initializationResult = LayoutEventDialog::Initialize();
    Refresh();
    CObject* parentObject = parent;
    if (parentObject)
    {
        CUIAdvPropertyDlg* owner = static_cast<CUIAdvPropertyDlg*>(parentObject->CastTo(g_cuiAdvPropertyDlgClassName));
        if (owner)
        {
            owner->SetTargetDialog(this);
        }
    }
    return initializationResult;
}

ObjectSelectionPropertiesDialog::ObjectSelectionPropertiesDialog(
    unsigned int parentWindow, unsigned int browseableToken, unsigned short objectId)
    : UpdatingPropertyDialog(parentWindow, browseableToken, propertyNotificationArgument), selectedObjects()
{
    selectedObjects.objectIds.push_front(objectId);
}

ObjectSelectionPropertiesDialog::ObjectSelectionPropertiesDialog(
    unsigned int parentWindow, unsigned int browseableToken, ScriptObjectList* source)
    : UpdatingPropertyDialog(parentWindow, browseableToken, propertyNotificationArgument), selectedObjects(*source)
{
}

int ObjectSelectionPropertiesDialog::ApplyObjectIds()
{
    const int status = IsModified();
    if (status)
        return status;

    for (auto object = selectedObjects.objectIds.begin(); object != selectedObjects.objectIds.end(); ++object)
        FormatDialogValue(this, "%d", static_cast<unsigned int>(*object));

    return 0;
}

int ObjectSelectionPropertiesDialog::ContainsObjectId(unsigned short objectId)
{
    if (objectId == invalidObjectId)
        return 0;

    return stl::find(selectedObjects.objectIds.begin(), selectedObjects.objectIds.end(), objectId) !=
        selectedObjects.objectIds.end();
}

int IsDecimalUint16Text(const char* text)
{
    const char* cursor = text;
    while (*cursor >= '0' && *cursor <= '9')
        ++cursor;
    return *cursor == '\0' &&
        ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text)) < objectIdLimit;
}

unsigned short* ParseObjectId(unsigned short* result, const char* text)
{
    const char* cursor = text;
    while (*cursor >= '0' && *cursor <= '9')
        ++cursor;
    if (*cursor == '\0' &&
        ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text)) < objectIdLimit)
    {
        *result = static_cast<unsigned short>(
            ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text)));
    }
    else
    {
        *result = invalidObjectId;
    }
    return result;
}

void PopulateNamedUnitsBrowser(CBrowser* browser, CUITreeBrowseable* parent)
{
    CUIAdvBrowseable* heading = new CUIAdvBrowseable("Named units", kEmptyTextLiteral, "NamedUnits", 0);
    RegisterEditorObject(heading);
    browser->InsertNode(heading, parent, placeUnderParent);

    for (const auto& namedQuery : g_namedObjectQueryRegistry->queries)
    {
        const unsigned short objectId = namedQuery.second->GetResults()->objectIds.front();
        const CVXMapObj* object = static_cast<const CVXMapObj*>(ResolveHandle(objectId));
        if (!object || !(object->dwFlags & unitObjectFlag))
            continue;

        const char* name = namedQuery.first.c_str();
        NamedUnitBrowseable* entry = new NamedUnitBrowseable(
            *name ? name : g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral).c_str(),
            objectId);
        RegisterEditorObject(entry);
        browser->InsertNode(entry, heading, placeUnderHeading);
    }

    SortBrowseableChildren(heading, nullptr);
}

void NamedUnitBrowseable::CreatePropertyDialog()
{
    const unsigned short objectId =
        static_cast<unsigned short>(ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(storedText)));
    ScriptObjectList objects;
    objects.objectIds.push_back(objectId);

    propertyDialog = new CObjPropsDlg(
        &objects, static_cast<CUIDialog*>(static_cast<PropertyBrowserWindow*>(GetBrowseToken())->GetParentWindow()),
        reinterpret_cast<unsigned int>(this));
    CenterReferencedObjectAndRevealEntry();
    static_cast<CObjPropsDlg*>(propertyDialog)->LoadFromFile(
        "EditorIni/AdvObjProps.ini", "AdvUnitProps", nullptr, kSharedDialogArgumentBlock);
    propertyDialog->Initialize();
}

void SetObjectNameAndUpdateBrowser(CVXScriptObj* object, const char* name)
{
    if (object->GetName())
    {
        SetNumberedPropertyBrowserEntryText(namedUnitsBrowserPath, object->Handle,
            *name ? name : g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral).c_str());
        object->SetName(name);
    }
    else
    {
        object->SetName(name);
        NamedUnitBrowserEntry entry(object->Handle);
        InsertPropertyBrowserEntry(namedUnitsBrowserPath, &entry, insertNamedUnitEntry);
    }
    SortNamedBrowseableInPropertyDialogs(namedUnitsBrowserPath, nullptr);
}

CObject* NamedUnitBrowserEntry::CreateBrowseable(unsigned int unused)
{
    CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
    if (!unit || !(unit->dwFlags & namedUnitFlag))
        return nullptr;

    const char* name = unit->GetName();
    return RegisterEditorObject(new NamedUnitBrowseable(
        name && *name ? name
                      : g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral).c_str(),
        kEmptyTextLiteral, &objectId));
}

const char* CObjPropsDlg::GetClassName()
{
    return kObjectPropertiesDialogClassName;
}

void* CObjPropsDlg::CastTo(const char* className)
{
    if (className == kObjectPropertiesDialogClassName)
        return this;

    return CUIDialog::CastTo(className);
}

int ShowAdventureObjectProperties(ScriptObjectList* selection, CUIDialog* parent, unsigned int mode)
{
    ScriptObjectList scriptObjects;
    CollectScriptObjects(*selection, scriptObjects);
    if (scriptObjects.objectIds.empty())
        return 0;

    if (CObjPropsDlg* openDialog = FindOpenPropertiesDialog(scriptObjects))
    {
        g_uiRootWindow->BringChildToFront(openDialog->parent, 1);
        return 0;
    }

    const char* layout = ChoosePropertyLayout(scriptObjects);
    if (!layout)
        return 0;

    if (!parent)
        parent = CreatePropertiesParent();
    CascadeDialog(parent);

    CObjPropsDlg* dialog = new CObjPropsDlg(parent, &scriptObjects);
    const int error = OpenPropertiesDialog(dialog, layout);
    if (error)
    {
        delete dialog;
        return error;
    }

    if (mode != keepDefaultTab)
        dialog->SelectTab(mode);
    ShowEditorWindows(objectPropertiesWindowMask, 0);
    return 0;
}

CObjPropsDlg::CObjPropsDlg(ScriptObjectList* objects, CUIDialog* parent, unsigned int unused)
    : ObjectSelectionPropertiesDialog(reinterpret_cast<unsigned int>(parent), 0, objects)
{
}

// Compiler gap: not proven equal to the original (different: 77 of 136 trials agree. First difference: memory at this+0x8c or 0x1004008c: original leaves 0x00737750, rebuilt leaves 0x00738de4). The game runs the original machine code for this function.
CObjPropsDlg::~CObjPropsDlg()
{
    CommitNameEdits();
    RestoreSelectedInventory(*this);
}

void CObjPropsDlg::HandlePropertyNotification(const char* notification)
{
    unsigned short objectId;
    ParseObjectId(&objectId, notification);

    unsigned int refreshMask = 0;
    if (ContainsObjectId(objectId))
        refreshMask = refreshAllProperties;
    else if (MatchesPropertyNotification(notification, "ObjProps"))
        refreshMask = refreshAllProperties;
    else if (MatchesPropertyNotification(notification, "Groups"))
        refreshMask = refreshGroupMembership;
    else if (MatchesPropertyNotification(notification, "Settlements"))
        refreshMask = refreshReferencedObjects;
    else if (MatchesPropertyNotification(notification, "Selection"))
        refreshMask = refreshAllProperties;
    else if (MatchesPropertyNotification(notification, "ItemTypes"))
        refreshMask = refreshItemSelections;
    else if (MatchesPropertyNotification(notification, "Players"))
        refreshMask = refreshGeneralProperties | refreshReferencedObjects;

    g_propertyDialogUpdateInProgress = 1;
    if (refreshMask & refreshGeneralProperties)
        RefreshGeneralProperties();
    if (refreshMask & refreshGroupMembership)
        RefreshGroupMembershipLists();
    if (refreshMask & refreshReferencedObjects)
        RefreshReferencedObjectProperties();
    if (refreshMask & refreshUnitProperties)
        RefreshUnitProperties();
    if (refreshMask & refreshUnitEntitySelection)
        RefreshUnitEntitySelection();
    if (refreshMask & refreshItemSelections)
    {
        RefreshUnitItemSelections();
        RefreshContainedItems();
    }
    g_propertyDialogUpdateInProgress = 0;
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

void CObjPropsDlg::Refresh()
{
    g_propertyDialogUpdateInProgress = 1;
    RefreshGeneralProperties();
    RefreshGroupMembershipLists();
    RefreshReferencedObjectProperties();
    RefreshUnitProperties();
    RefreshUnitEntitySelection();
    RefreshUnitItemSelections();
    RefreshContainedItems();
    modified = 0;
    ClearQueuedDialogAndComboEvents();
    g_propertyDialogUpdateInProgress = 0;
}

int CObjPropsDlg::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    CWindow* source = notification->source;
    unsigned int controlId = source ? source->GetId() : 0;

    if ((notification->notificationCode == textEditFinished || notification->notificationCode == textFocusChanged) &&
        (controlId == objectName || controlId == settlementName))
    {
        CommitNameEdits();
    }

    if (notification->notificationCode == listActivated)
    {
        // Activating a list row acts like pressing the button that belongs to the list.
        switch (controlId)
        {
        case objectList:
            controlId = openListedObject;
            break;
        case containedItemList:
            controlId = openContainedItemOwner;
            break;
        case groupMembershipList:
            EditSelectedGroup(*this);
            return 0;
        default:
            return 0;
        }
        notification->notificationCode = controlActivated;
    }

    if (notification->notificationCode == controlActivated)
    {
        desktop->SetFocus(this);
        if (HandleControlActivation(*this, controlId, notification->secondParameter))
            return 0;
    }

    if (notification->notificationCode == selectionChanged || notification->notificationCode == comboSelectionChanged)
    {
        if (!controlId)
            return 0;
        CUISList* list = static_cast<CUISList*>(source);
        if (notification->notificationCode == comboSelectionChanged)
        {
            list = static_cast<CUIComboBox*>(source)->listControl;
            ApplyObjectIds();
        }
        if (HandleRowSelection(*this, controlId, list))
            return 0;
    }

    if (notification->notificationCode == textChanged)
    {
        if (!source || HandleTextChange(*this, controlId, static_cast<CUITextW*>(source)))
            return 0;
    }

    return ObjectSelectionPropertiesDialog::HandleEvent(event);
}

void CObjPropsDlg::RefreshGeneralProperties()
{
    if (!FindChildOfClass(generalPropertiesSection, g_cUIButtonClassName))
        return;

    CUITextW* description = static_cast<CUITextW*>(
        FindChildOfClass(objectDescriptionControl, g_cUITextWClassName));
    CUISList* descriptions = static_cast<CUISList*>(
        FindChildOfClass(objectDescriptionControl, g_cUISListClassName));
    CVXUIPlayerComboBox* ownerSelection = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(objectOwnerControl, g_itemSelectionComboClassName));
    CUITextW* name = static_cast<CUITextW*>(FindChildOfClass(objectNameControl, g_cUITextWClassName));
    CUITextW* healthPercent = static_cast<CUITextW*>(
        FindChildOfClass(objectHealthPercentControl, g_cUITextWClassName));

    if (descriptions)
    {
        ClearObjectPropertyList(descriptions);
    }

    int commonOwner = noSelectedOwner;
    for (auto selected = selectedObjects.objectIds.begin(); selected != selectedObjects.objectIds.end(); ++selected)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*selected));
        if (!object)
            continue;

        int x = object->position.x;
        int y = object->position.y;
        char formatted[objectDescriptionBufferSize];
        {
            stl::string displayName = object->GetDisplayName();
            TranslateFormat(g_gameLocalization, formatted, "%s1 at (%d2, %d3)", displayName.data(), x, y);
        }

        if (description)
        {
            description->SetText(formatted, 1);
        }
        else if (descriptions)
        {
            char* rowText = AllocateStringCopy(formatted);
            descriptions->InsertItem(rowText, nullptr, reinterpret_cast<unsigned int>(&*selected), 0, appendListItem, 1);
        }

        int owner = static_cast<int>(object->player->playerIndex);
        if (commonOwner >= 0 && commonOwner != owner)
            commonOwner = mixedSelectedOwners;
        else if (commonOwner != mixedSelectedOwners)
            commonOwner = owner;

        if (name)
        {
            const char* objectName = object->GetName();
            if (objectName)
                name->SetText(objectName, 1);
        }
        if (healthPercent)
        {
            int percent = static_cast<int>(static_cast<unsigned int>(object->health) * percentScale) / object->maxhealth;
            char number[percentageBufferSize];
            FormatLong(percent, number);
            healthPercent->SetText(number, 1);
        }

        RefreshObjectDisplayNameControl(*this, object);

        RefreshInnNameButton(*this, object);
    }

    if (ownerSelection)
        ownerSelection->SetSelectedIndex(commonOwner, 0);
}

void CObjPropsDlg::RefreshGroupMembershipLists()
{
    if (!FindChildOfClass(groupTab, g_cUIButtonClassName))
        return;

    CUISList* memberships = static_cast<CUISList*>(FindChildOfClass(membershipGroups, g_cUISListClassName));
    CVXUIPlayerComboBox* groups = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(availableGroups, g_itemSelectionComboClassName));

    if (memberships)
    {
        memberships->destroyItemCallback = ReleaseAllocatedValue;
        memberships->RemoveItems(0, memberships->itemCount, 1);
    }
    if (groups)
    {
        groups->listControl->destroyItemCallback = ReleaseAllocatedValue;
        CUISList* list = groups->listControl;
        list->RemoveItems(0, list->itemCount, 1);
        groups->SetSelectedIndex(static_cast<unsigned int>(noSelectionValue), 1);
    }

    for (auto entry = g_groupQueryNameRegistry->queries.begin();
         entry != g_groupQueryNameRegistry->queries.end(); ++entry)
    {
        CVXGroupQuery* group = entry->second;
        if (!group)
            continue;

        if (groups)
        {
            const char* name = FindRegisteredGroupName(group);
            AddPropertyListItem(groups->listControl, *name ? name
                : g_gameLocalization->TranslateNoteText(stl::string("(Unnamed)"), EmptyPropertyTranslationContext()).c_str(),
                group);
        }

        if (!memberships)
            continue;

        int matching = 0;
        int total = 0;
        for (auto selected = selectedObjects.objectIds.begin();
             selected != selectedObjects.objectIds.end(); ++selected)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*selected));
            if (!object)
                continue;
            ++total;
            if (group->ContainsResultObject(object))
                ++matching;
        }
        if (!matching)
            continue;

        const char* name = FindRegisteredGroupName(group);
        if (total == 1)
        {
            AddPropertyListItem(memberships, *name ? name
                : g_gameLocalization->TranslateNoteText(stl::string("(Unnamed)"), EmptyPropertyTranslationContext()).c_str(),
                group);
        }
        else
        {
            char formatted[groupLabelBufferSize];
            TranslateFormat(g_gameLocalization, formatted, "%s1 (%d2 / %d3)", *name ? name
                : g_gameLocalization->TranslateNoteText(stl::string("(Unnamed)"), stl::string("objprops")).c_str(),
                matching, total);
            AddPropertyListItem(memberships, formatted, group);
        }
    }
}

void CObjPropsDlg::RefreshReferencedObjectProperties()
{
    if (!FindChildOfClass(settlementTab, g_cUIButtonClassName))
        return;

    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(selectedObjects.objectIds.front()));
    if (!building || !(building->dwFlags & buildingObjectFlag))
        return;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    if (!settlement)
        return;

    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(settlementName, g_cUITextWClassName));
    if (text)
        text->SetText(settlement->name.c_str(), 1);

    CVXUIPlayerComboBox* owner = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(settlementOwner, g_itemSelectionComboClassName));
    if (owner)
        owner->SetSelectedIndex(settlement->player->playerIndex, 0);

    char number[28];
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    if (warehouse)
    {
        text = static_cast<CUITextW*>(FindChildOfClass(settlementGold, g_cUITextWClassName));
        if (text)
            text->SetText(FormatLong(warehouse->cur_gold, number), 1);
        text = static_cast<CUITextW*>(FindChildOfClass(settlementFood, g_cUITextWClassName));
        if (text)
            text->SetText(FormatLong(warehouse->cur_food, number), 1);
    }

    if (settlement->maxPopulation == 0 || settlement->maxPopulation == unavailableMaxPopulation)
    {
        for (unsigned int id = populationControlsFirst; id <= settlementMaxPopulation; ++id)
        {
            CWindow* control = static_cast<CWindow*>(FindChildOfClass(id, g_uiControlClassName));
            if (control)
                control->ModifyFlags(0, populationControlSetFlags, propertyControlClearFlags);
        }
        return;
    }

    text = static_cast<CUITextW*>(FindChildOfClass(settlementPopulation, g_cUITextWClassName));
    if (text)
        text->SetText(FormatLong(settlement->population, number), 1);
    text = static_cast<CUITextW*>(FindChildOfClass(settlementMaxPopulation, g_cUITextWClassName));
    if (text)
        text->SetText(FormatLong(settlement->maxPopulation, number), 1);
}

void CObjPropsDlg::RefreshUnitProperties()
{
    if (!FindChildOfClass(unitTab, g_cUIButtonClassName))
        return;

    int percentage = noSelectionValue;
    int level = noSelectionValue;
    int propertyBit27CheckState = noSelectionValue;
    int propertyBit26CheckState = noSelectionValue;
    int editorPropertyFlag = noSelectionValue;
    int orderBit18CheckState = noSelectionValue;
    int orderBit17ClearCheckState = noSelectionValue;

    for (auto selected = selectedObjects.objectIds.begin(); selected != selectedObjects.objectIds.end(); ++selected)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*selected));
        if (!unit)
            continue;

        int healthPercentage = static_cast<int>(static_cast<unsigned int>(unit->health) * unitHealthPercentScale) / unit->maxhealth;
        if (percentage == noSelectionValue)
            percentage = healthPercentage;
        else if (percentage != healthPercentage)
            percentage = mixedSelectionValue;

        if (unit->dwFlags & unitObjectFlag)
            level = GetLevelFromExperience(unit->experience);

        unsigned int flags = unit->dwFlags;
        if (flags & unitObjectFlag)
        {
            MergeCheckValue(propertyBit27CheckState, (flags & unitPropertyBit27Mask) != 0);
            MergeCheckValue(propertyBit26CheckState, (flags & unitPropertyBit26Mask) != 0);
            MergeCheckValue(editorPropertyFlag, unit->ExtractEditorPropertyFlag() != 0);
            unsigned int orders = unit->unitFlags;
            MergeCheckValue(orderBit18CheckState, (orders & unitOrderBit18Mask) != 0);
            MergeCheckValue(orderBit17ClearCheckState, (orders & unitOrderBit17Mask) == 0);
        }
    }

    char number[numberBufferSize];
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(unitHealth, g_cUITextWClassName));
    if (text)
        text->SetText(percentage < 0 ? kEmptyTextLiteral : FormatLong(percentage, number), 1);
    text = static_cast<CUITextW*>(FindChildOfClass(unitLevel, g_cUITextWClassName));
    if (text)
        text->SetText(level < 0 ? kEmptyTextLiteral : FormatLong(level, number), 1);

    CUITextW* cargo = static_cast<CUITextW*>(FindChildOfClass(wagonAmount, g_cUITextWClassName));
    CUIButton* cargoZero = static_cast<CUIButton*>(FindChildOfClass(wagonCargoZeroButton, g_cUIButtonClassName));
    CUIButton* cargoOther = static_cast<CUIButton*>(FindChildOfClass(wagonCargoOtherButton, g_cUIButtonClassName));
    if (cargo && selectedObjects.objectIds.size() != 0)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(selectedObjects.objectIds.front()));
        if (unit)
        {
            CVXWagon* wagon = static_cast<CVXWagon*>(CastObject(unit, g_cvxWagonClassName));
            if (wagon)
            {
                cargo->SetText(FormatLong(wagon->cargoAmount, number), 1);
                if (wagon->cargoType == 0)
                {
                    if (cargoZero)
                        cargoZero->SetValue(checkedValue, 1);
                    if (cargoOther)
                        cargoOther->SetValue(uncheckedValue, 1);
                }
                else
                {
                    if (cargoZero)
                        cargoZero->SetValue(uncheckedValue, 1);
                    if (cargoOther)
                        cargoOther->SetValue(checkedValue, 1);
                }
            }
        }
    }

    SetPropertyCheckValue(*this, unitFlag27Button, propertyBit27CheckState);
    SetPropertyCheckValue(*this, unitFlag26Button, propertyBit26CheckState);
    SetPropertyCheckValue(*this, unitPropertyFlagButton, editorPropertyFlag);
    SetPropertyCheckValue(*this, unitOrder18Button, orderBit18CheckState);
    SetPropertyCheckValue(*this, unitInverseOrder17Button, orderBit17ClearCheckState);
}

void CObjPropsDlg::RefreshUnitEntitySelection()
{
    if (!FindChildOfClass(unitEntitySection, g_cUIButtonClassName))
        return;

    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(selectedObjects.objectIds.front()));
    if (!unit || !(unit->dwFlags & unitObjectFlag))
        return;

    CUITextW* appearance = static_cast<CUITextW*>(
        FindChildOfClass(unitAppearanceControl, g_cUITextWClassName));
    if (appearance)
        appearance->SetText(unit->icon ? unit->icon->name.begin() : kEmptyTextLiteral, 1);

    CUIComboBox* comboBox = static_cast<CUIComboBox*>(
        FindChildOfClass(unitClassControl, g_itemSelectionComboClassName));
    if (!comboBox)
        return;

    UnitEntitySelectionContext context;
    context.comboBox = comboBox;
    context.unit = unit;
    comboBox->listControl->destroyItemCallback = ReleaseAllocatedValue;
    CUISList* list = comboBox->listControl;
    list->RemoveItems(0, list->itemCount, 1);

    CVXSCRegistry* registry = g_objectClassRegistry;
    auto unitEntry = registry->classes.find(stl::string(g_unitBaseClassName));
    context.unitClassDefinition = unitEntry == registry->classes.end() ? nullptr : unitEntry->second;

    registry = g_objectClassRegistry;
    stl::vector<ScriptClassDefinition*> definitions = GetCanonicalClassDefinitions(registry);

    for (ScriptClassDefinition* definition : definitions)
        context.AddClassOption(stl::string(definition->className.begin()), definition);
}

void UnitEntitySelectionContext::AddClassOption(stl::string label, ScriptClassDefinition* classDefinition)
{
    if (!classDefinition->GetEntityResource() || !unitClassDefinition->IsBaseOf(classDefinition))
        return;

    comboBox->listControl->InsertItem(
        AllocateStringCopy(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(classDefinition->mapName, ""))),
        nullptr, reinterpret_cast<unsigned int>(classDefinition), 0, appendListItem, 1);

    EntityResource* selectedDefinition = unit->GetDefinitionData();
    if (static_cast<void*>(classDefinition->GetEntityResource()) == selectedDefinition)
        static_cast<CVXUIPlayerComboBox*>(comboBox)->SetSelectedIndex(comboBox->listControl->itemCount - 1, 0);
}

void CObjPropsDlg::RefreshUnitItemSelections()
{
    if (!FindChildOfClass(unitItemsSection, g_cUIButtonClassName))
        return;

    CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(selectedObjects.objectIds.front()));
    if (!object || !(object->dwFlags & unitObjectFlag))
        return;

    for (unsigned int index = 0; index < unitItemSelectorCount; ++index)
    {
        CVXUIPlayerComboBox* comboBox = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(firstUnitItemControl + index, g_itemSelectionComboClassName));
        if (comboBox)
        {
            CVXItem* selectedItem = object->GetItem(index);
            PopulateItemSelection(comboBox, selectedItem);
        }
    }
}

void CObjPropsDlg::RefreshContainedItems()
{
    if (!FindChildOfClass(containedItemsSection, g_cUIButtonClassName))
        return;

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(containedItemsControl, g_cUISListClassName));
    if (!list)
        return;

    ClearObjectPropertyList(list);
    for (unsigned short objectId : selectedObjects.objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
        if (!object || !(object->dwFlags & unitObjectFlag))
            continue;

        for (unsigned int index = 0; index < object->GetItemCount(); ++index)
        {
            CVXItem* item = object->GetItem(index);
            if (!item)
                continue;

            int x = object->position.x;
            int y = object->position.y;
            char formatted[containedItemDescriptionBufferSize];
            {
                stl::string displayName = object->GetDisplayName();
                TranslateFormat(g_gameLocalization, formatted, "%s1  in %s2 at (%d3, %d4)",
                    item->definition->id.data(), displayName.data(), x, y);
            }
            char* rowText = AllocateStringCopy(formatted);
            list->InsertItem(rowText, nullptr, reinterpret_cast<unsigned int>(item), 0, appendListItem, 1);
        }
    }
}

void CObjPropsDlg::SetSelectedObjectName(const char* name)
{
    CVXScriptObj* object = ResolveFirstObject(selectedObjects);
    if (!object)
        return;

    PropertyText propertyText;
    ApplyObjectIds();
    CWindow* button = static_cast<CWindow*>(FindChildOfClass(innNameButtonId, g_classNameCUIImgButton));
    if (button)
    {
        CVXTownHall* townHall = static_cast<CVXTownHall*>(object->CastTo(g_townHallClassName));
        if (townHall && townHall->GetSelectionClass()->IsDerivedFromName("Inn"))
        {
            propertyText.ReadInnKey(townHall);
            SetInnName(propertyText.text, stl::string(name));
            button->ModifyFlags(*name ? 0 : namedObjectControlFlag, *name ? namedObjectControlFlag : 0, 1);
            propertyText.Reset();
        }
    }

    if (object->GetSelectionClass()->IsDerivedFromName("Outpost"))
    {
        const bool unnamed = !*name;
        const char* browserText = unnamed ? propertyText.TranslateUnnamed() : name;
        SetNumberedPropertyBrowserEntryText("CurMap/Outposts", object->Handle, browserText);
        if (unnamed)
            propertyText.Reset();
    }
    else if (object->dwFlags & unitObjectFlag)
    {
        if (!name || (!*name && !object->GetName()))
            return;

        SetObjectNameAndUpdateBrowser(object, name);
        return;
    }
    object->SetName(name);
}

void CObjPropsDlg::SetSelectedObjectDisplayName(const char* name)
{
    CVXScriptObj* object = ResolveFirstObject(selectedObjects);
    if (!object)
        return;

    ApplyObjectIds();
    object->SetUserName(stl::string(name));
    CWindow* button = static_cast<CWindow*>(FindChildOfClass(innNameButtonId, g_classNameCUIImgButton));
    if (!button)
        return;

    CVXTownHall* townHall = static_cast<CVXTownHall*>(object->CastTo(g_townHallClassName));
    if (!townHall || !townHall->GetSelectionClass()->IsDerivedFromName("Inn"))
        return;

    stl::string prefix = GetObjectInnKey(townHall);
    if (prefix.empty())
        prefix = RegisterInn(townHall);
    SetInnDisplayName(prefix, stl::string(name));
    button->ModifyFlags(*name ? 0 : namedObjectControlFlag, *name ? namedObjectControlFlag : 0, 1);
}

void CObjPropsDlg::SetSettlementSetting(int index, int value)
{
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(selectedObjects.objectIds.front()));
    if (!building || !(building->dwFlags & buildingObjectFlag))
        return;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    if (!settlement)
        return;

    if (value < 0)
    {
        value = 0;
    }
    else
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (value > warehouse->resourceLimits[index])
        {
            warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            value = warehouse->resourceLimits[index];
        }
    }

    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    warehouse->resourceValues[index] = value;
    ApplyAndNotifyPropertyChange("Settlements");
    ApplyObjectIds();
}

void CObjPropsDlg::CommitNameEdits()
{
    char text[nameBufferCapacity];
    CUITextW* control = static_cast<CUITextW*>(FindChildOfClass(objectNameControlId, g_cUITextWClassName));
    if (control)
    {
        ReadAndNormalizeEditedName(control, text);
        SetSelectedObjectName(text);
    }

    control = static_cast<CUITextW*>(FindChildOfClass(settlementNameControlId, g_cUITextWClassName));
    if (control)
    {
        ReadAndNormalizeEditedName(control, text);
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(selectedObjects.objectIds.front()));
        if (object && (object->dwFlags & settlementBuildingFlag))
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(object);
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
            if (settlement)
            {
                settlement->name = text;
                ApplyAndNotifyPropertyChange("Settlements");
            }
        }
    }

    FlushPendingChanges();
}
