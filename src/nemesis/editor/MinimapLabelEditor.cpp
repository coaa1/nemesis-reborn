#include "editor/MinimapLabelEditor.h"

#include "base/Geometry.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "resource/XmlParser.h"
#include "ui/Button.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MinimapLabels.h"
#include "ui/MinimapTerrainRenderer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/World.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    SelectedLabelControlId = 0x1001,
    MinimapButtonControlId = 0x1002,
    MinimapStatusControlId = 0x1003,
    LabelListControlId = 0x701a,
    MouseMoveMessage = 0x101,
    MouseCaptureMessage = 2,
    LabelPressMessage = 0x111,
    LabelReleaseMessage = 0x112,
    LabelPositionEvent = 0x2dfbdfb,
    VisibleWindowFlag = 2
};

Rect16 WindowBounds(const CWindow* window)
{
    return {window->bounds[0], window->bounds[1], window->bounds[2], window->bounds[3]};
}

Point16 RectangleCenter(const Rect16& bounds)
{
    return {static_cast<short>((int(bounds.left) + bounds.right) / 2),
        static_cast<short>((int(bounds.top) + bounds.bottom) / 2)};
}

void CenterRectangle(Rect16& bounds, const Point16& center)
{
    Point16 oldCenter = RectangleCenter(bounds);
    short dx = static_cast<short>(center.x - oldCenter.x);
    short dy = static_cast<short>(center.y - oldCenter.y);
    bounds.left = static_cast<short>(bounds.left + dx);
    bounds.right = static_cast<short>(bounds.right + dx);
    bounds.top = static_cast<short>(bounds.top + dy);
    bounds.bottom = static_cast<short>(bounds.bottom + dy);
}

bool ContainsPoint(const Rect16& bounds, const Point16& point)
{
    return point.x >= bounds.left && point.x <= bounds.right &&
        point.y >= bounds.top && point.y <= bounds.bottom;
}

constexpr unsigned int kLabelTextControlId = 0x1001;
constexpr unsigned int kMinimapControlId = 0x1002;
constexpr unsigned int kLabelListControlId = 0x701a;
constexpr unsigned int kLabelXmlBufferCapacity = 0x800;

void ReloadMinimapLabels(stl::vector<MinimapLabel*>& labels)
{
    MinimapLabelXmlHandler handler(&labels);
    labels.clear();
    XmlParseContext parser(&handler, g_memoryPointerPool, 0);
    parser.ParseFile("CurrentMap/labels.xml", kLabelXmlBufferCapacity);
}

void PopulateLabelList(UpdatingPropertyDialog* host, unsigned int controlIdBase,
    const stl::vector<MinimapLabel*>& labels)
{
    auto* list = static_cast<CUISList*>(host->FindChildOfClass(controlIdBase | kLabelListControlId,
        g_cUISListClassName));
    if (!list)
    {
        return;
    }
    for (unsigned int index = 0; index < labels.size(); ++index)
    {
        list->InsertItem(labels[index]->text, nullptr, 0, 0, -1, 1);
    }
    list->Invalidate(nullptr, 1);
}

void SaveMinimapLabels(stl::vector<MinimapLabel*>& labels)
{
    MinimapLabelXmlHandler writer(&labels);
    writer.SaveFile("CurrentMap/labels.xml");
}

enum MinimapDialogControl : unsigned int
{
    StatusControlId = 0x1003
};

enum LabelEditorControl : unsigned int
{
    LabelEditorListControlId = 0x701a,
    LabelTextControlId = 0x7024,
    ApplyTextControlId = 0x7026,
    PlaceLabelControlId = 0x7027,
    AddLabelControlId = 0x7028,
    RemoveLabelControlId = 0x7029,
    ControlGroupMask = 0xffff0000
};

enum NotificationCode : unsigned int
{
    SelectionChangedNotification = 0xe,
    TextCommittedNotification = 0x2babde4,
    LabelMovedNotification = 0x2dfbdfb,
    ControlActivatedNotification = 0x12345604
};

enum WindowFlag : unsigned int
{
    VisibleFlag = 0x2,
    PlacementDialogFlags = 0x400 | VisibleFlag
};

Rect16& BoundsOf(CWindow* window)
{
    return reinterpret_cast<Rect16&>(window->bounds);
}

Point16 CenterOf(const Rect16& area)
{
    Point16 center;
    center.x = static_cast<short>((area.left + area.right) / 2);
    center.y = static_cast<short>((area.top + area.bottom) / 2);
    return center;
}

void PlaceAround(Rect16& area, CUITextW* label, const Point32& position)
{
    const unsigned int evenWidth = (label->MeasureMaximumLineWidth() + 1) / 2 * 2;
    const unsigned int height = label->lineHeight;
    area.left = static_cast<short>(position.x - evenWidth / 2);
    area.right = static_cast<short>(area.left + evenWidth);
    area.top = static_cast<short>(position.y - height / 2);
    area.bottom = static_cast<short>(position.y + height);
}

// Kept out of line: after the load the optimizer would drop the null check that a failed allocation relies on.
__declspec(noinline) static void DiscardDialog(MinimapLabelDialog* dialog)
{
    delete dialog;
}

enum MinimapLabelControl
{
    LabelList = 0x701a,
    LabelText = 0x7024,
    LabelCoordinates = 0x7025,
    ApplyLabelText = 0x7026,
    PlaceLabel = 0x7027,
    AddMapLabel = 0x7028,
    RemoveMapLabel = 0x7029
};

constexpr unsigned int LabelButtonState = 0x200;
constexpr unsigned int kLabelListId = 0x701a;
constexpr unsigned int kLabelTextId = 0x7024;

struct LabelTextBuffer
{
    explicit LabelTextBuffer(unsigned int size) : data(new char[size])
    {
    }

    ~LabelTextBuffer()
    {
        delete[] data;
    }

    char* data;

private:
    LabelTextBuffer(const LabelTextBuffer&);
    LabelTextBuffer& operator=(const LabelTextBuffer&);
};

const char MinimapBuildError[] = "Minimap could not be build";

void CenterOnWindow(Rect16& area, CWindow* window)
{
    Point16 center;
    BoundsOf(window).GetCenter(&center);
    area.CenterOnPoint16(&center);
}

void FitWidthToText(Rect16& area, CUITextW* control)
{
    area = BoundsOf(control);
    area.right = static_cast<short>(area.left + control->MeasureMaximumLineWidth() - 1);
}

void MoveCenterTo(Rect16& area, const Point16& target)
{
    const Point16 center = CenterOf(area);
    const short offsetX = static_cast<short>(target.x - center.x);
    const short offsetY = static_cast<short>(target.y - center.y);
    area.left += offsetX;
    area.right += offsetX;
    area.top += offsetY;
    area.bottom += offsetY;
}

Point32 WorldToMinimap(const MinimapLabel& label, const CBitmap& image)
{
    const Rect32& world = g_world->bounds;
    Point32 position;
    position.x = image.width * label.x / (world.right - world.left + 1);
    position.y = image.height * label.y / (world.bottom - world.top + 1);
    return position;
}
}

MinimapLabelEditor::MinimapLabelEditor(unsigned int controlIdBase, UpdatingPropertyDialog* host)
    : selectedLabelIndex(-1), controlIdBase(controlIdBase), minimapNeedsRebuild(true), host(host)
{
}

void MinimapLabelEditor::OnPropertyChanged(const char* section)
{
    if (CompareStrings(reinterpret_cast<const unsigned char*>(section),
        reinterpret_cast<const unsigned char*>("minimap labels")) != 0)
    {
        return;
    }

    ReloadMinimapLabels(labels);
    selectedLabelIndex = -1;
    PopulateLabelList(host, controlIdBase, labels);
}

const char* MinimapLabelEditor::SaveProperties()
{
    MinimapLabelXmlHandler writer(&labels);
    return writer.SaveFile("CurrentMap/labels.xml");
}

void MinimapLabelEditor::RefreshProperties()
{
    ReloadMinimapLabels(labels);
    selectedLabelIndex = -1;
    PopulateLabelList(host, controlIdBase, labels);
}

void MinimapLabelEditor::AddLabel(const char** text, const Point32* position)
{
    MinimapLabel* label = new MinimapLabel(*text, position);
    labels.push_back(label);

    auto* list = static_cast<CUISList*>(host->FindChildOfClass(controlIdBase | kLabelListControlId,
        g_cUISListClassName));
    if (list)
    {
        list->InsertItem(label->text, nullptr, 0, 0, -1, 1);
        list->SelectOnlyItem(list->itemCount - 1, 1, 1);
        list->EnsureItemVisible(list->itemCount - 1, 1, 1);
        list->Invalidate(nullptr, 1);
    }

    SaveMinimapLabels(labels);
    host->ApplyAndNotifyPropertyChange("minimap labels");
}

void MinimapLabelEditor::RemoveLabel(unsigned int index)
{
    if (index >= labels.size())
    {
        return;
    }

    MinimapLabel* label = labels[index];
    if (label)
    {
        free(label->text);
        delete label;
    }
    labels.erase(labels.begin() + index);

    auto* list = static_cast<CUISList*>(host->FindChildOfClass(controlIdBase | kLabelListControlId,
        g_cUISListClassName));
    if (list)
    {
        list->RemoveItems(index, 1, 1);
        if (selectedLabelIndex < static_cast<int>(list->itemCount))
        {
            list->SelectOnlyItem(selectedLabelIndex, 1, 1);
        }
        else
        {
            selectedLabelIndex = -1;
        }
        list->Invalidate(nullptr, 1);
    }

    SaveMinimapLabels(labels);
    host->ApplyAndNotifyPropertyChange("minimap labels");
}

int MinimapLabelEditor::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    const unsigned int sourceId = notification.source ? notification.source->GetId() : 0;
    if ((sourceId & ControlGroupMask) != controlIdBase)
    {
        if (notification.notificationCode == LabelMovedNotification)
            RefreshSelectionControls();
        return 0;
    }

    if (notification.notificationCode == SelectionChangedNotification)
    {
        CUISList* labelList = static_cast<CUISList*>(
            host->FindChildOfClass(controlIdBase | LabelEditorListControlId, g_cUISListClassName));
        if (labelList)
        {
            selectedLabelIndex = labelList->FindFirstSelectedItem();
            if (selectedLabelIndex >= 0 && selectedLabelIndex < static_cast<int>(labelList->itemCount))
                RefreshSelectionControls();
        }

        CUITextW* labelText = static_cast<CUITextW*>(
            host->FindChildOfClass(controlIdBase | LabelTextControlId, g_cUITextWClassName));
        if (labelText)
        {
            labelText->SelectAll();
            static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(labelText);
        }
        return 0;
    }

    if (notification.notificationCode == TextCommittedNotification)
    {
        ApplySelectedLabelText();
        return 0;
    }

    if (notification.notificationCode != ControlActivatedNotification)
        return 0;

    if (sourceId == (controlIdBase | AddLabelControlId))
    {
        const stl::string labelText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText("<New label>", "")));
        const char* text = labelText.c_str();
        const Rect32& worldBounds = g_world->bounds;
        const Point32 worldCenter((worldBounds.right - worldBounds.left + 1) / 2,
                                  (worldBounds.bottom - worldBounds.top + 1) / 2);
        AddLabel(&text, &worldCenter);
        RefreshSelectionControls();
    }
    else if (sourceId == (controlIdBase | RemoveLabelControlId))
    {
        RemoveLabel(selectedLabelIndex);
        RefreshSelectionControls();
    }
    else if (sourceId == (controlIdBase | ApplyTextControlId))
    {
        ApplySelectedLabelText();
    }
    else if (sourceId == (controlIdBase | PlaceLabelControlId) && selectedLabelIndex != -1)
    {
        ApplySelectedLabelText();
        MinimapLabelDialog* dialog = new MinimapLabelDialog(g_uiRootWindow, selectedLabelIndex, this);
        if (dialog->LoadFromFile("EditorIni/MapPlace.ini", "PlaceDlg", nullptr, kDefaultDialogLoadArgument))
        {
            DiscardDialog(dialog);
            return 0;
        }
        dialog->Initialize();
        g_uiRootWindow->BringChildToFront(dialog, 1);
    }
    return 0;
}

void MinimapLabelEditor::RefreshSelectionControls()
{
    auto* removeButton = static_cast<CWindow*>(host->FindChildOfClass(
        controlIdBase | RemoveMapLabel, g_cUIButtonClassName));
    auto* text = static_cast<CUITextW*>(host->FindChildOfClass(controlIdBase | LabelText, g_cUITextWClassName));
    auto* coordinates = static_cast<CUITextW*>(host->FindChildOfClass(
        controlIdBase | LabelCoordinates, g_cUITextWClassName));
    auto* list = static_cast<CUISList*>(host->FindChildOfClass(controlIdBase | LabelList, g_cUISListClassName));
    auto* placeButton = static_cast<CWindow*>(host->FindChildOfClass(
        controlIdBase | PlaceLabel, g_cUIButtonClassName));
    if (selectedLabelIndex == -1)
    {
        if (removeButton)
        {
            removeButton->ModifyFlags(LabelButtonState, 0, 1);
        }
        if (placeButton)
        {
            placeButton->ModifyFlags(LabelButtonState, 0, 1);
        }
        if (text && coordinates)
        {
            text->SetText(kEmptyTextLiteral, 1);
            coordinates->SetText(kEmptyTextLiteral, 1);
        }
        return;
    }
    if (removeButton)
    {
        removeButton->ModifyFlags(0, LabelButtonState, 1);
    }
    if (placeButton)
    {
        placeButton->ModifyFlags(0, LabelButtonState, 1);
    }
    if (text && list && coordinates)
    {
        MinimapLabel* label = labels[selectedLabelIndex];
        text->SetText(label->text, 1);
        char formattedCoordinates[256];
        sprintf(formattedCoordinates, "<%d>,<%d>", label->x, label->y);
        coordinates->SetText(formattedCoordinates, 1);
    }
}

void MinimapLabelEditor::ApplySelectedLabelText()
{
    if (selectedLabelIndex < 0 || selectedLabelIndex >= static_cast<int>(labels.size()))
    {
        RefreshSelectionControls();
        return;
    }

    CUITextW* text = static_cast<CUITextW*>(
        host->FindChildOfClass(controlIdBase | kLabelTextId, g_cUITextWClassName));
    CUISList* list = static_cast<CUISList*>(
        host->FindChildOfClass(controlIdBase | kLabelListId, g_cUISListClassName));
    if (!text || !list)
    {
        RefreshSelectionControls();
        return;
    }

    {
        MinimapLabel* label = labels[selectedLabelIndex];
        unsigned int bufferSize = text->textLength + 1;
        LabelTextBuffer buffer(bufferSize);
        text->CopyText(buffer.data, bufferSize);
        if (strcmp(label->text, buffer.data) != 0)
        {
            free(label->text);
            label->text = _strdup(buffer.data);
            list->items[selectedLabelIndex].text = label->text;
            list->Invalidate(nullptr, 1);
            {
                MinimapLabelXmlHandler writer(&labels);
                writer.SaveFile("CurrentMap/labels.xml");
            }
            host->ApplyAndNotifyPropertyChange("minimap labels");
        }
    }
    RefreshSelectionControls();
}

MinimapLabelDialog::MinimapLabelDialog(CWindow* parent, unsigned int labelIndex, MinimapLabelEditor* editor)
    : InterfaceDialog(parent), labelDraggingEnabled(false), labelIndex(labelIndex), editor(editor), draggedLabel(nullptr)
{
    SetMinimapImage(editor->minimapNeedsRebuild ? nullptr : g_world->minimapBitmap);
}

void MinimapLabelDialog::SetMinimapImage(CBitmap* source)
{
    if (!source)
    {
        minimapImage = nullptr;
        return;
    }

    minimapImage = new CBitmap(*source);
    CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(MinimapButtonControlId, g_cUIButtonClassName));
    if (!button)
        return;

    Rect16 dialogBounds = WindowBounds(this);
    dialogBounds.right = static_cast<short>(dialogBounds.right +
        static_cast<short>(button->bounds[0] - button->bounds[2] + source->width - 1));
    dialogBounds.bottom = static_cast<short>(dialogBounds.bottom +
        static_cast<short>(button->bounds[1] - button->bounds[3] + source->height - 1));
    CenterRectangle(dialogBounds, RectangleCenter(WindowBounds(g_uiRootWindow)));
    SetBounds(&dialogBounds, 1, 1);
    CUIDialog::CaptureLayoutReferenceAndNotifyChildren();
    DrawMapLabels(minimapImage, &editor->labels, labelIndex, 0);
    button->SetImage(minimapImage, -1, -1, nullptr, 1);

    Rect16 buttonBounds = WindowBounds(button);
    buttonBounds.right = static_cast<short>(buttonBounds.left + source->width);
    buttonBounds.bottom = static_cast<short>(buttonBounds.top + source->height);
    button->SetBounds(&buttonBounds, 1, 0);
    CUIDialog::CaptureLayoutReferenceAndNotifyChildren();
}

// Compiler gap: not proven equal to the original (different: 247 of 266 trials agree. First difference: call #14 to 004a0320: stack argument 3 is 0x1e in the original, 0x1d in the rebuilt). The game runs the original machine code for this function.
int MinimapLabelDialog::Initialize()
{
    CUIButton* minimapButton = static_cast<CUIButton*>(FindChildOfClass(MinimapButtonControlId, g_cUIButtonClassName));
    CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(SelectedLabelControlId, g_cUITextWClassName));
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(StatusControlId, g_cUITextWClassName));

    ModifyFlags(PlacementDialogFlags, 0, 1);
    const int initialized = InterfaceDialog::Initialize();

    {
        Rect16 area = BoundsOf(this);
        CenterOnWindow(area, g_uiRootWindow);
        SetBounds(&area, 1, 1);

        if (status)
        {
            FitWidthToText(area, status);
            CenterOnWindow(area, this);
            status->SetBounds(&area, 1, 0);
        }

        CUIDialog::CaptureLayoutReferenceAndNotifyChildren();
        if (!label || !status)
            return initialized;

        if (!minimapImage)
        {
            status->ModifyFlags(VisibleFlag, 0, 1);
            BuildMiniMapFromTerrainAndObjects("", InvokeKeyboardInputRefresh);
            editor->minimapNeedsRebuild = false;
        }

        if (g_world->minimapBitmap)
        {
            SetMinimapImage(g_world->minimapBitmap);
            status->ModifyFlags(0, VisibleFlag, 1);
            label->ModifyFlags(VisibleFlag, 0, 1);

            const MinimapLabel* selectedLabel = editor->labels[labelIndex];
            label->SetText(selectedLabel->text, 1);

            Point32 position = WorldToMinimap(*selectedLabel, *minimapImage);
            if (minimapButton)
            {
                minimapButton->GetBounds(&area);
                position.x += area.left;
                position.y += area.top;
            }
            PlaceAround(area, label, position);
            area.ConstrainToBounds(&BoundsOf(minimapButton));
            label->SetBounds(&area, 1, 0);
            SubmitTimedEvent(label, LabelMovedNotification, 0, 0, 0);
            labelDraggingEnabled = true;
            return initialized;
        }
    }

    status->ModifyFlags(VisibleFlag, 0, 1);
    status->SetText(reinterpret_cast<const unsigned char*>(
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(MinimapBuildError, ""))), 1);
    Rect16 area;
    FitWidthToText(area, status);
    MoveCenterTo(area, CenterOf(BoundsOf(this)));
    status->SetBounds(&area, 1, 0);
    CUIDialog::CaptureLayoutReferenceAndNotifyChildren();
    return initialized;
}

void MinimapLabelDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* position = reinterpret_cast<const Point16*>(argument);
    if (labelDraggingEnabled)
    {
        if (message == MouseMoveMessage && draggedLabel)
        {
            CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(MinimapButtonControlId, g_cUIButtonClassName));
            if (button && ContainsPoint(WindowBounds(button), *position))
            {
                short newTop = static_cast<short>(position->y - labelDragOffsetY);
                CUITextW* label = draggedLabel;
                Rect16 movedBounds = WindowBounds(label);
                short newLeft = static_cast<short>(position->x - labelDragOffsetX);
                movedBounds.left = newLeft;
                movedBounds.right = static_cast<short>(movedBounds.right + newLeft - label->bounds[0]);
                movedBounds.bottom = static_cast<short>(movedBounds.bottom + newTop - movedBounds.top);
                movedBounds.top = newTop;
                Rect16 limit = WindowBounds(button);
                if (movedBounds.left < limit.left)
                {
                    movedBounds.right = static_cast<short>(movedBounds.right + limit.left - movedBounds.left);
                    movedBounds.left = limit.left;
                    labelDragOffsetX = static_cast<short>(position->x - label->bounds[0]);
                }
                if (movedBounds.right > limit.right)
                {
                    movedBounds.left = static_cast<short>(movedBounds.left + limit.right - movedBounds.right);
                    movedBounds.right = limit.right;
                    labelDragOffsetX = static_cast<short>(position->x - label->bounds[0]);
                }
                if (movedBounds.top < limit.top)
                {
                    movedBounds.bottom = static_cast<short>(movedBounds.bottom + limit.top - movedBounds.top);
                    movedBounds.top = limit.top;
                    labelDragOffsetY = static_cast<short>(position->y - label->bounds[1]);
                }
                if (movedBounds.bottom > limit.bottom)
                {
                    movedBounds.top = static_cast<short>(movedBounds.top + limit.bottom - movedBounds.bottom);
                    movedBounds.bottom = limit.bottom;
                    labelDragOffsetY = static_cast<short>(position->y - label->bounds[1]);
                }
                label->SetBounds(&movedBounds, 1, 0);
                Point16 center = RectangleCenter(movedBounds);
                MoveSelectedLabel(&center);
                CUIDialog::CaptureLayoutReferenceAndNotifyChildren();
            }
        }
        else if (message == MouseCaptureMessage && draggedLabel)
        {
            static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(this);
        }
        else if (message == LabelPressMessage)
        {
            CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(SelectedLabelControlId, g_cUITextWClassName));
            if (label && ContainsPoint(WindowBounds(label), *position))
            {
                draggedLabel = label;
                labelDragOffsetX = static_cast<short>(position->x - label->bounds[0]);
                labelDragOffsetY = static_cast<short>(position->y - label->bounds[1]);
            }
        }
        else if (message == LabelReleaseMessage && draggedLabel)
        {
            draggedLabel = nullptr;
            static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(nullptr);
        }
    }
    CUIDialog::HandleInputMessage(message, argument);
}

void MinimapLabelDialog::MoveSelectedLabel(const Point16* position)
{
    FindChildOfClass(kLabelTextControlId, g_cUITextWClassName);
    auto* minimap = static_cast<CWindow*>(FindChildOfClass(kMinimapControlId, g_cUIButtonClassName));
    if (!minimap)
    {
        return;
    }

    Rect16 minimapBounds;
    minimap->GetBounds(&minimapBounds);
    MinimapLabel* label = editor->labels[labelIndex];
    int oldX = label->x;
    int oldY = label->y;
    int deltaX = static_cast<short>(position->x - minimapBounds.left);
    int deltaY = static_cast<short>(position->y - minimapBounds.top);
    label->x = (g_world->bounds.right - g_world->bounds.left + 1) * deltaX /
        static_cast<short>(minimap->bounds[2] - minimap->bounds[0] + 1);
    int newY = (g_world->bounds.bottom - g_world->bounds.top + 1) * deltaY /
        static_cast<short>(minimap->bounds[3] - minimap->bounds[1] + 1);
    editor->labels[labelIndex]->y = newY;
    label = editor->labels[labelIndex];
    if (oldX == label->x && oldY == label->y)
    {
        return;
    }

    SaveMinimapLabels(editor->labels);
    editor->host->ApplyAndNotifyPropertyChange("minimap labels");
}
