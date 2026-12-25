#include "editor/AreaProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/AdventureExplorer.h"
#include "editor/AreaTool.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "editor/ToolWindow.h"
#include "game/AdventureArea.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "resource/Browseable.h"
#include "resource/HPFileSystem.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/DragDrop.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/Area.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"

namespace
{
class AreaToolBrowser : public CBrowser, public CUITree
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

enum AreaPropertyControl
{
    AreaNameControl = 1,
    AreaPositionControl = 3,
    TargetAreaControl = 8,
    TransitionBackgroundControl = 9,
    NextMapControl = 0x107,
    CircularAreaButton = 0x21001,
    RectangularAreaButton = 0x21002,
    NextMapLabel = 0x5000,
    TargetAreaLabel = 0x5001
};

const unsigned int HiddenControlFlag = 2;
const unsigned int AreaBrowserPlacement = 2;
const int AreaHandleSize = 16;
const int ProjectedVerticalScale = 181;
const int ProjectedVerticalScaleShift = 8;

AreaPropertyBrowseable* CreateAreaPropertyBrowseable(const char* displayName, CVXArea* area)
{
    AreaPropertyBrowseable* item = new AreaPropertyBrowseable(displayName, area);
    if (item->area)
    {
        unsigned short areaId = item->area->Handle;
        item->StoreUnsignedShortText(&areaId);
    }
    return item;
}

void InvalidateAreaEditHandles(CVXEditAreaToolWnd* tool, bool initializeBounds)
{
    for (unsigned int index = 0; index < tool->editHandles.size(); ++index)
    {
        Rect32 bounds;
        if (initializeBounds)
        {
            bounds.SetPositionAndSize(0, 0, AreaHandleSize, AreaHandleSize);
        }
        else
        {
            bounds = Rect32(0, 0, AreaHandleSize - 1, AreaHandleSize - 1);
        }
        bounds.MoveCenterTo(&tool->editHandles[index].position);
        Rect32 invalidBounds = bounds;
        InvalidateMapRectangle(&invalidBounds);
    }
}

void ConvertAreaShape(CVXArea& area, bool circular)
{
    if (circular)
    {
        area.circle.center.x = (area.rectangle.bounds.right + area.rectangle.bounds.left) / 2;
        area.circle.center.y = (area.rectangle.bounds.bottom + area.rectangle.bounds.top) / 2;
        area.circle.radius = (area.rectangle.bounds.right - area.rectangle.bounds.left + 1) / 2;
        return;
    }

    int diameter = area.circle.radius * 2;
    Rect32& bounds = area.rectangle.bounds;
    bounds.left = 0;
    bounds.top = 0;
    bounds.right = diameter - 1;
    bounds.bottom = diameter - 1;
    int horizontalOffset = area.circle.center.x - (bounds.left + bounds.right) / 2;
    int verticalOffset = area.circle.center.y - (bounds.top + bounds.bottom) / 2;
    bounds.left += horizontalOffset;
    bounds.top += verticalOffset;
    bounds.right += horizontalOffset;
    bounds.bottom += verticalOffset;
}

int PropertyDialogErrorCode(const char* error)
{
    return reinterpret_cast<int>(error);
}

enum
{
    kInvalidObjectId = 0xffff,
    kObjectIdLimit = 0x10000
};

bool ContainsOnlyDigits(const char* text)
{
    while (*text >= '0' && *text <= '9')
        ++text;
    return *text == '\0';
}

int GetPropertyDialogParentWindow(CBrowseable& browseable)
{
    CUITreeBrowser& browser = *static_cast<CUITreeBrowser*>(browseable.GetBrowseToken());
    // The browser is a tree browser; the original reads its window part's parent through a getter it shares with CDDObject.
    return reinterpret_cast<CDDObject&>(static_cast<CCommonTreeBox&>(browser)).CDDObject::ReadFirstStoredDragWord();
}

enum
{
    areaNameControl = 1,
    selectAreaControl = 8,
    centerAreaControl = 4,
    deleteAreaControl = 5,
    alternateSelectionControl = 0x107,
    selectionControlFirst = 0x21001,
    selectionControlSecond = 0x21002,
    nameEditedNotification = 0x02babde1,
    alternateSelectionNotification = 0x1a000004,
    selectionNotification = 0x12345606,
    clickedNotification = 0x12345604,
    areaNameCapacity = 255,
    localizationCapacity = 1024,
    projectedYScale = 181,
    projectedYShift = 8
};

const int kMaxDisplayNameLength = 1024;
const int kAreaEntryInsertionMode = 1;
}

AreaPropertiesDialog::AreaPropertiesDialog(int dialogId, void* owner, CVXArea* editedArea)
    : ObjectSelectionPropertiesDialog(dialogId, reinterpret_cast<unsigned int>(owner), editedArea->Handle),
      area(editedArea)
{
    if (g_editorToolsTree->GetCurrentNode() != g_editAreasToolItem)
    {
        static_cast<AreaToolBrowser*>(g_editorToolsTree)->SelectNode(
            g_editAreasToolItem ? &g_editAreasToolItem->treeLinks : nullptr);
    }

    CObject* currentTool = g_currentEditorTool;
    if (currentTool)
    {
        CVXEditAreaToolWnd* tool = static_cast<CVXEditAreaToolWnd*>(
            currentTool->CastTo(g_cvxEditAreaToolWndClassName));
        if (tool)
        {
            tool->SelectArea(static_cast<CVXAdvArea*>(area));
        }
    }
}

int AreaPropertiesDialog::Initialize()
{
    CVXUIPlayerComboBox* combo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(NextMapControl, g_itemSelectionComboClassName));
    if (combo)
    {
        for (const auto& map : g_game->mapNames)
        {
            stl::string label = map.second;
            char text[1024];
            CopyString(text, label.c_str());
            const char* error = combo->listControl->InsertItem(AllocateStringCopy(text), nullptr, 0, 0, -1, 1);
            combo->listControl->destroyItemCallback = ReleaseAllocatedValue;
            if (error)
            {
                return PropertyDialogErrorCode(error);
            }
        }
        combo->SetSelectedIndex(0, 1);
    }

    Refresh();
    return UpdatingPropertyDialog::Initialize();
}

void AreaPropertiesDialog::OnObjectChanged(ScriptObjectHandle object)
{
    if (object.id == area->Handle)
        Refresh();
}

void AreaPropertiesDialog::Refresh()
{
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(AreaNameControl, g_cUITextWClassName));
    CWindow* combo = static_cast<CWindow*>(FindChildOfClass(NextMapControl, g_itemSelectionComboClassName));
    CWindow* target = static_cast<CWindow*>(FindChildOfClass(TargetAreaControl, g_cUITextWClassName));
    CWindow* background = static_cast<CWindow*>(
        FindChildOfClass(TransitionBackgroundControl, g_cUIBkgndClassName));
    CUIButton* circleButton = static_cast<CUIButton*>(FindChildOfClass(CircularAreaButton, g_cUIButtonClassName));
    CUIButton* rectangleButton = static_cast<CUIButton*>(
        FindChildOfClass(RectangularAreaButton, g_cUIButtonClassName));
    CWindow* nextMapLabel = static_cast<CWindow*>(FindChildOfClass(NextMapLabel, g_cUITextWClassName));
    CWindow* targetAreaLabel = static_cast<CWindow*>(FindChildOfClass(TargetAreaLabel, g_cUITextWClassName));

    char text[1024];
    if (area->GetName())
    {
        CopyString(text, area->GetName());
    }
    else
    {
        text[0] = '\0';
    }
    title->SetText(text, 1);

    CUITextW* position = static_cast<CUITextW*>(FindChildOfClass(AreaPositionControl, g_cUITextWClassName));
    Point32 center;
    area->GetCenter(&center);
    sprintf(text, "%d,%d", center.x, center.y);
    if (position)
    {
        position->SetText(text, 1);
    }

    CObject* areaObject = area;
    if (!areaObject)
    {
        return;
    }
    CVXAdvArea* adventureArea = static_cast<CVXAdvArea*>(areaObject->CastTo(kAdventureAreaClassName));
    if (!adventureArea)
    {
        return;
    }

    g_game->mapNames.find(adventureArea->NextMap);
    combo->ModifyFlags(0, HiddenControlFlag, 1);
    target->ModifyFlags(0, HiddenControlFlag, 1);
    background->ModifyFlags(0, HiddenControlFlag, 1);
    nextMapLabel->ModifyFlags(0, HiddenControlFlag, 1);
    targetAreaLabel->ModifyFlags(0, HiddenControlFlag, 1);

    if (adventureArea->isCircular)
    {
        circleButton->SetValue(1, 1);
        rectangleButton->SetValue(0, 1);
    }
    else
    {
        circleButton->SetValue(0, 1);
        rectangleButton->SetValue(1, 1);
    }

    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int AreaPropertiesDialog::ApplyChanges()
{
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(AreaNameControl, g_cUITextWClassName));
    FindChildOfClass(NextMapControl, g_itemSelectionComboClassName);
    FindChildOfClass(TargetAreaControl, g_cUITextWClassName);
    FindChildOfClass(TransitionBackgroundControl, g_cUIBkgndClassName);
    CUIButton* circleButton = static_cast<CUIButton*>(FindChildOfClass(CircularAreaButton, g_cUIButtonClassName));
    FindChildOfClass(RectangularAreaButton, g_cUIButtonClassName);

    CObject* areaObject = area;
    CVXAdvArea* adventureArea = areaObject
        ? static_cast<CVXAdvArea*>(areaObject->CastTo(kAdventureAreaClassName)) : nullptr;
    if (!adventureArea)
    {
        return PropertyDialogErrorCode(g_variantSelectionError);
    }

    char name[1024];
    const char* error = nameControl->CopyText(name, sizeof(name));
    if (error)
    {
        return PropertyDialogErrorCode(error);
    }
    if (!area->SetName(name))
    {
        return PropertyDialogErrorCode(g_rleMappingError);
    }

    adventureArea->NextMap.assign(kEmptyTextLiteral, kEmptyTextLiteral + StringLength(kEmptyTextLiteral));
    adventureArea->TargetArea.assign(kEmptyTextLiteral, kEmptyTextLiteral + StringLength(kEmptyTextLiteral));

    bool circular = circleButton->value == 1;
    if (area->isCircular != circular)
    {
        CObject* currentTool = g_currentEditorTool;
        CVXEditAreaToolWnd* tool = currentTool ? static_cast<CVXEditAreaToolWnd*>(
            currentTool->CastTo(g_cvxEditAreaToolWndClassName)) : nullptr;
        if (tool)
        {
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, area, 1);
            InvalidateAreaEditHandles(tool, true);
        }

        area->isCircular = circular;
        ConvertAreaShape(*area, circular);

        if (tool)
        {
            Point32 centerOutput;
            Point32 center = *area->GetCenter(&centerOutput);
            int height = g_world->SampleHeight(&center);
            center.y = ((center.y * ProjectedVerticalScale) >> ProjectedVerticalScaleShift) - height;
            tool->UpdateEditHandles(center, 1);
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, area, 1);
            InvalidateAreaEditHandles(tool, false);
        }
    }

    modified = 0;
    return 0;
}

int AreaPropertiesDialog::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    unsigned int controlId = notification.source ? notification.source->GetId() : 0;
    unsigned int command = notification.notificationCode;
    bool selectArea = false;

    switch (controlId)
    {
    case areaNameControl:
    case selectAreaControl:
        if (command != nameEditedNotification)
            return UpdatingPropertyDialog::HandleEvent(event);
        selectArea = true;
        break;
    case alternateSelectionControl:
        if (command != alternateSelectionNotification)
            return UpdatingPropertyDialog::HandleEvent(event);
        selectArea = true;
        break;
    case selectionControlFirst:
    case selectionControlSecond:
        if (command != selectionNotification)
            return UpdatingPropertyDialog::HandleEvent(event);
        selectArea = true;
        break;
    }

    if (selectArea)
        ApplyObjectId(area->Handle);

    if (controlId == areaNameControl)
    {
        CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(areaNameControl, g_cUITextWClassName));
        char name[256];
        nameControl->CopyText(name, areaNameCapacity);
        if (!name[0])
        {
            CopyString(name, "Unnamed");
            g_gameLocalization->TranslateInPlace(name, localizationCapacity, "advarea");
        }
        SetNumberedPropertyBrowserEntryText("CurMap/Areas", area->Handle, name);
        SortNamedBrowseableInPropertyDialogs("CurMap/Areas", nullptr);
    }
    else if (controlId == centerAreaControl && command == clickedNotification)
    {
        Point32 center;
        area->GetCenter(&center);
        Point32 projectedCenter = center;
        int height = g_world->SampleHeight(&projectedCenter);
        projectedCenter.y = static_cast<int>(static_cast<unsigned int>(projectedCenter.y) * projectedYScale)
            >> projectedYShift;
        projectedCenter.y -= height;
        g_mapView->CenterOn(projectedCenter.x, projectedCenter.y, 0);
    }
    else if (controlId == deleteAreaControl && command == clickedNotification)
    {
        browseable->ClosePropertyDialog();
        if (g_currentEditorTool)
        {
            CVXEditAreaToolWnd* areaTool = static_cast<CVXEditAreaToolWnd*>(
                g_currentEditorTool->CastTo(g_cvxEditAreaToolWndClassName));
            if (areaTool)
            {
                areaTool->DeleteSelectedArea();
                return 0;
            }
        }
        RemoveNumberedPropertyBrowserEntry("CurMap/Areas", area->Handle, 1);
        delete area;
        area = nullptr;
        return 0;
    }

    return UpdatingPropertyDialog::HandleEvent(event);
}

void PopulateAreaPropertyBrowser(CBrowser* browser, CUITreeBrowseable* parent)
{
    CUIAdvBrowseable* root = new CUIAdvBrowseable("Area properties", kEmptyTextLiteral, "Areas", 0);
    RegisterEditorObject(root);
    browser->InsertNode(root, parent, AreaBrowserPlacement);
    CollectEditorAreas();

    char displayName[1024];
    for (unsigned int index = 0; index < g_areaQueryResults.size(); ++index)
    {
        if (!g_areaQueryResults[index]->GetName())
        {
            strcpy(displayName, "Unnamed");
            g_gameLocalization->TranslateInPlace(displayName, sizeof(displayName), "advarea");
            g_areaQueryResults[index]->SetName(displayName);
        }

        CopyString(displayName, g_areaQueryResults[index]->GetName());
        if (!displayName[0])
        {
            strcpy(displayName, "Unnamed");
            g_gameLocalization->TranslateInPlace(displayName, sizeof(displayName), "advarea");
        }

        AreaPropertyBrowseable* item = CreateAreaPropertyBrowseable(displayName, g_areaQueryResults[index]);
        CObject* registeredItem = RegisterEditorObject(item);
        browser->InsertNode(static_cast<AreaPropertyBrowseable*>(registeredItem), root, AreaBrowserPlacement);
    }

    SortBrowseableChildren(root, nullptr);
}

void AreaPropertyBrowseable::CreatePropertyDialog()
{
    delete propertyDialog;
    propertyDialog = nullptr;
    propertyDialog = new AreaPropertiesDialog(
        GetPropertyDialogParentWindow(*this), this, area);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void AddAreaToPropertyBrowser(CVXArea* area)
{
    char displayName[kMaxDisplayNameLength];
    strcpy(displayName, "Unnamed");
    g_gameLocalization->TranslateInPlace(displayName, sizeof(displayName), "advarea");
    area->SetName(kEmptyTextLiteral);

    AreaPropertyBrowserEntry entry(displayName, area);
    InsertPropertyBrowserEntry("CurMap/Areas", &entry, kAreaEntryInsertionMode);
    SortNamedBrowseableInPropertyDialogs("CurMap/Areas", nullptr);
}

void AreaPropertyBrowserEntry::CreateBrowseable(int unused)
{
    RegisterEditorObject(new AreaPropertyBrowseable(label, area, area ? &area->Handle : nullptr));
}

void RemoveAreaFromPropertyBrowser(const CVXArea* area)
{
    RemoveNumberedPropertyBrowserEntry("CurMap/Areas", area->Handle, 1);
}

void ShowSelectedMapAreaInExplorer(const CVXArea* area)
{
    char path[1024];
    FormatNumberedBrowserPath("CurMap/Areas", area->Handle, path);
    ShowAdventureExplorerEntry(path);
}

void ObjectSelectionPropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (!ContainsOnlyDigits(notification))
        return;

    const unsigned char* digits = reinterpret_cast<const unsigned char*>(notification);
    if (ParseDecimalTextInteger(digits) >= kObjectIdLimit)
        return;

    ScriptObjectHandle object;
    object.id = static_cast<unsigned short>(ParseDecimalTextInteger(digits));
    if (object.id == kInvalidObjectId)
        return;

    stl::deque<unsigned short>& objectIds = selectedObjects.objectIds;
    for (stl::deque<unsigned short>::iterator selected = objectIds.begin(); selected != objectIds.end(); ++selected)
    {
        if (*selected == object.id)
        {
            OnObjectChanged(object);
            return;
        }
    }
}
