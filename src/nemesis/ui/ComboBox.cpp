#include "ui/ComboBox.h"

#include "base/Geometry.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/TextImage.h"
#include "resource/TranslationTable.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned int InvalidComboIndex = 0xffffffffu;
constexpr unsigned int ComboLayoutNotification = 0x02dfbdfbu;
constexpr unsigned int ComboSelectionNotification = 0x1a000004u;
constexpr unsigned int WindowHidden = 2u;
constexpr unsigned int WindowDisabled = 0x100u;
constexpr unsigned int ComboDropLocked = 0x200u;
constexpr unsigned int ComboTextMode = 0x400000u;
constexpr unsigned int ComboButtonSuppressed = 0x800000u;
constexpr unsigned int ComboTextFlags = 0x580000u;

Rect16 ComboWindowBounds(const CWindow* window)
{
    return {window->bounds[0], window->bounds[1], window->bounds[2], window->bounds[3]};
}

void ClearComboListSelection(CUIComboBox* comboBox)
{
    CUISList* list = comboBox->listControl;
    if (list->lastSelectedIndex < list->itemCount)
        list->SetItemSelected(list->lastSelectedIndex, 0, 0, 1);
}

void UpdateComboPopupBounds(CUIComboBox* comboBox, int moveChildren)
{
    if (!comboBox->droppedDown)
    {
        comboBox->popupDialog->CUIDialog::SetBounds(comboBox->bounds, 0, moveChildren);
        return;
    }
    Rect16 popupBounds = ComboWindowBounds(comboBox);
    popupBounds.bottom = static_cast<short>(
        popupBounds.top + static_cast<short>(comboBox->expandedHeight));
    comboBox->popupDialog->CUIDialog::SetBounds(&popupBounds, 0, moveChildren);
}

void RelayoutComboPopup(CUIComboBox& comboBox)
{
    if (!comboBox.droppedDown)
    {
        comboBox.popupDialog->CUIDialog::SetBounds(comboBox.bounds, 0, 1);
        return;
    }

    Rect16 popupBounds = {comboBox.bounds[0], comboBox.bounds[1], comboBox.bounds[2], comboBox.bounds[3]};
    popupBounds.bottom = static_cast<short>(popupBounds.top + static_cast<short>(comboBox.expandedHeight));
    comboBox.popupDialog->CUIDialog::SetBounds(&popupBounds, 0, 1);
}

const unsigned int DropDownBlocked = 0x200;
const unsigned int KeepFocusOnDropDown = 0x01000000;
const unsigned int FitDropDownToItems = 0x02000000;
const int MinimumDropDownRows = 2;
const int DropDownFontPadding = 8;
const int DropDownBottomInset = 2;

Rect16 CopyWindowBounds(const CWindow& window)
{
    return {window.bounds[0], window.bounds[1], window.bounds[2], window.bounds[3]};
}

void MoveDropDownControl(CWindow* control, unsigned short heightChange)
{
    Rect16 rectangle = CopyWindowBounds(*control);
    rectangle.top = static_cast<short>(rectangle.top + heightChange);
    rectangle.bottom = static_cast<short>(rectangle.bottom + heightChange);
    control->SetBounds(&rectangle, 1, 0);
}

void StretchDropDownControl(CWindow* control, unsigned short heightChange)
{
    Rect16 rectangle = CopyWindowBounds(*control);
    rectangle.bottom = static_cast<short>(rectangle.bottom + heightChange);
    control->SetBounds(&rectangle, 1, 0);
}

void ResizeDropDownListControl(CWindow* control, short comboTop, short comboBottom, int popupHeight)
{
    Rect16 rectangle = CopyWindowBounds(*control);
    rectangle.bottom = static_cast<short>(
        comboTop - comboBottom + popupHeight + rectangle.top - DropDownBottomInset);
    control->SetBounds(&rectangle, 1, 0);
}

void FitComboBoxDropDownToItems(CUIComboBox& comboBox)
{
const int previousHeight = comboBox.expandedHeight;
Point16 itemSize = {0, 0};
comboBox.listControl->GetItemSize(0, &itemSize);
const int rowHeight = comboBox.listControl->verticalItemSpacing + itemSize.y + 1;
const int contentHeight = comboBox.listControl->itemCount * rowHeight;

ListFontMetrics metrics;
int minimumHeight = static_cast<int>(comboBox.font->GetListMetrics(&metrics)->height) + DropDownFontPadding;
if (contentHeight > minimumHeight)
{
    minimumHeight = contentHeight;
}
else
{
    ListFontMetrics repeatedMetrics;
    minimumHeight = static_cast<int>(comboBox.font->GetListMetrics(&repeatedMetrics)->height) + DropDownFontPadding;
}

comboBox.expandedHeight = minimumHeight;
if (minimumHeight + comboBox.bounds[3] > comboBox.desktop->bounds[3])
{
    int rowCount = (comboBox.desktop->bounds[3] - comboBox.bounds[3]) / rowHeight;
    if (rowCount <= MinimumDropDownRows)
    {
        rowCount = MinimumDropDownRows;
    }
    comboBox.expandedHeight = rowCount * rowHeight;
}
comboBox.expandedHeight += static_cast<short>(comboBox.bounds[3] - comboBox.bounds[1] + 1);

const unsigned short newHeight = static_cast<unsigned short>(comboBox.expandedHeight);
const unsigned short heightChange = static_cast<unsigned short>(newHeight - previousHeight);

ResizeDropDownListControl(comboBox.listControl, comboBox.bounds[1], comboBox.bounds[3], newHeight);
ResizeDropDownListControl(comboBox.listFrame, comboBox.bounds[1], comboBox.bounds[3], static_cast<short>(comboBox.expandedHeight));

MoveDropDownControl(comboBox.movingControl, heightChange);

StretchDropDownControl(comboBox.stretchControl, heightChange);
StretchDropDownControl(comboBox.secondaryStretchControl, heightChange);

if (heightChange != 0)
{
    comboBox.listControl->EnsureItemVisible(0, 1, 1);
}
}

enum KeyEventMessage
{
    KeyDownMessage = 0x202,
    FocusRequestMessage = 0x204,
    KeyRepeatMessage = 0x8202
};

// The key code sits in the high word of a key notification's argument.
const unsigned int TabKeyArgument = VK_TAB << 16;

const unsigned int RefreshPlayerListNotification = 0x02dfbdfb;
const unsigned int AppendListItem = static_cast<unsigned int>(-1);
}

const char* CUIComboBox::GetClassName()
{
    return g_itemSelectionComboClassName;
}

void* CUIComboBox::CastTo(const char* className)
{
    if (className == g_itemSelectionComboClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUIComboBox::CUIComboBox(CWindow* parentWindow)
    : CUIControl(parentWindow, nullptr, WindowHidden, 0, 0, nullptr),
      savedModalWindow(nullptr), savedFocusWindow(nullptr), textControl(nullptr), listControl(nullptr),
      dropDownButton(nullptr), auxiliaryControlId(0), movingControl(nullptr), layoutInitialized(0),
      layoutOptions(0), listFrame(nullptr), stretchControl(nullptr), font(nullptr), fontOptions(0),
      buttonImage(nullptr), imageOptions{}, popupDialog(nullptr), secondaryStretchControl(nullptr),
      expandedHeight(0), selectedIndex(InvalidComboIndex), droppedDown(0), colorTable{}
{
}

int CUIComboBox::HandleEvent(void* event)
{
    if (listFrame && listControl && textControl && dropDownButton &&
        static_cast<WindowEvent*>(event)->notificationCode == ComboLayoutNotification)
    {
        layoutInitialized = 0;
        popupDialog->Initialize();
        if (popupDialog)
        {
            UpdateComboPopupBounds(this, 1);
            static_cast<CUIDialog*>(parent)->BringChildToFront(popupDialog, 0);
            parent->Invalidate(nullptr, 1);
        }
    }
    return CUIControl::HandleEvent(event);
}

unsigned int CUIComboBox::GetSelectedIndex()
{
    return selectedIndex < listControl->itemCount ? selectedIndex : InvalidComboIndex;
}

void CVXUIPlayerComboBox::SetSelectedIndex(unsigned int index, int notify)
{
    ClearComboListSelection(this);

    const char* selectedText;
    if (index < listControl->itemCount)
    {
        selectedIndex = index;
        listControl->SetItemSelected(index, 1, 0, 1);
        listControl->SetHoveredIndex(selectedIndex, 0, 1);
        listControl->EnsureItemVisible(selectedIndex, 1, 1);
        selectedText = listControl->items[index].text;
    }
    else
    {
        selectedIndex = InvalidComboIndex;
        listControl->SetHoveredIndex(InvalidComboIndex, 0, 1);
        selectedText = kEmptyTextLiteral;
    }
    textControl->SetText(reinterpret_cast<const unsigned char*>(selectedText), 1);
    if (notify)
        NotifyControl(targetId, ComboSelectionNotification, selectedIndex, 0, 0);
}

void CUIComboBox::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    CWindow::SetBounds(newBounds, redraw, moveChildren);
    if (!popupDialog)
    {
        return;
    }

    RelayoutComboPopup(*this);
    static_cast<CUIDialog*>(parent)->BringChildToFront(popupDialog, 0);
    parent->Invalidate(nullptr, 1);
}

void CUIComboBox::SetDroppedDown(int expand)
{
    if (HasFlags(DropDownBlocked) || ((droppedDown == 0) == (expand == 0)))
    {
        return;
    }

    droppedDown = expand != 0;
    if (droppedDown)
    {
        if (HasFlags(FitDropDownToItems))
        {
            FitComboBoxDropDownToItems(*this);
        }

        savedModalWindow = desktop->modalWindow;
        savedFocusWindow = desktop->focusedWindow;
        desktop->SetModalWindow(popupDialog);
        if (!HasFlags(KeepFocusOnDropDown))
        {
            desktop->SetFocus(listControl);
        }
        popupDialog->SetParent(desktop, 1);
        listControl->EnsureItemVisible(listControl->lastSelectedIndex, 1, 1);
    }
    else
    {
        if (!HasFlags(KeepFocusOnDropDown))
        {
            desktop->SetFocus(savedFocusWindow);
        }
        desktop->SetModalWindow(savedModalWindow);
        CWindow* popupParent = GetParentWindow();
        popupDialog->SetParent(popupParent, 1);
    }

    if (popupDialog)
    {
        if (droppedDown)
        {
            Rect16 popupBounds = CopyWindowBounds(*this);
            popupBounds.bottom = static_cast<short>(popupBounds.top + static_cast<short>(expandedHeight));
            popupDialog->CUIDialog::SetBounds(&popupBounds, 0, 0);
        }
        else
        {
            popupDialog->CUIDialog::SetBounds(bounds, 0, 0);
        }
        parent->BringChildToFront(popupDialog, 0);
        parent->Invalidate(nullptr, 1);
    }
    Invalidate(nullptr, 1);
}

void CUIComboBox::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == FocusRequestMessage)
    {
        desktop->SetFocus(textControl);
        return;
    }

    if (message != KeyDownMessage && message != KeyRepeatMessage)
        return;
    if (static_cast<short>(key) != VK_TAB)
        return;

    const CWindow* focusedWindow = desktop->focusedWindow;
    if (!focusedWindow || focusedWindow->parent != this)
        return;
    if (desktop->inputDispatcher->IsKeyDown(VK_CONTROL))
        return;

    // The parent handles Tab itself, so focus leaves the combo box as a whole.
    NotifyControl(parent->GetId(), KeyDownMessage, TabKeyArgument, 0, -1);
}

void CUIComboBox::SetFlags(unsigned int newFlags, int redraw)
{
    bool suppressButton = (newFlags & ComboButtonSuppressed) != 0;
    if (dropDownButton)
        dropDownButton->ModifyFlags(suppressButton ? 0 : WindowDisabled | WindowHidden,
                                   suppressButton ? WindowDisabled | WindowHidden : 0, redraw);
    if (suppressButton)
        SetDroppedDown(0);

    if (textControl)
        textControl->ModifyFlags(newFlags & ComboTextMode ? ComboTextFlags : 0,
                                 newFlags & ComboTextMode ? 0 : ComboTextFlags, redraw);
    if (popupDialog)
        popupDialog->ModifyFlags(newFlags & WindowHidden ? WindowHidden : 0,
                                 newFlags & WindowHidden ? 0 : WindowHidden, redraw);

    if (newFlags & WindowDisabled)
    {
        if (dropDownButton && !suppressButton)
            dropDownButton->ModifyFlags(WindowDisabled, WindowHidden, redraw);
        if (textControl)
            textControl->ModifyFlags(WindowDisabled, 0, redraw);
        if (listControl)
            listControl->ModifyFlags(WindowDisabled, 0, redraw);
        if (popupDialog)
            popupDialog->ModifyFlags(WindowDisabled, 0, redraw);
        SetDroppedDown(0);
    }
    else
    {
        if (dropDownButton && !suppressButton)
            dropDownButton->ModifyFlags(WindowHidden, WindowDisabled, redraw);
        if (textControl)
            textControl->ModifyFlags(0, WindowDisabled, redraw);
        if (listControl)
            listControl->ModifyFlags(0, WindowDisabled, redraw);
        if (popupDialog)
            popupDialog->ModifyFlags(0, WindowDisabled, redraw);
    }
    if (dropDownButton)
        dropDownButton->ModifyFlags(newFlags & ComboDropLocked ? ComboDropLocked : 0,
                                   newFlags & ComboDropLocked ? 0 : ComboDropLocked, redraw);
    CWindow::SetFlags(newFlags, redraw);
}

void CUIComboBox::SetSelectedIndex(unsigned int index)
{
    ClearComboListSelection(this);
    if (index >= listControl->itemCount)
    {
        listControl->SetHoveredIndex(InvalidComboIndex, 0, 1);
        return;
    }
    listControl->SetItemSelected(index, 1, 0, 1);
    listControl->SetHoveredIndex(index, 0, 1);
    listControl->EnsureItemVisible(index, 1, 1);
}

const char* CVXUIPlayerComboBox::GetClassName()
{
    return g_uiPlayerComboBoxClassName;
}

void* CVXUIPlayerComboBox::CastTo(const char* className)
{
    if (className == g_uiPlayerComboBoxClassName)
    {
        return this;
    }
    return CUIComboBox::CastTo(className);
}

CVXUIPlayerComboBox::CVXUIPlayerComboBox(CWindow* parentWindow, unsigned int numberPlayers)
    : CUIComboBox(parentWindow), numberPlayers(numberPlayers)
{
}

void CVXUIPlayerComboBox::RefreshPlayerList(int selection)
{
    listControl->RemoveItems(0, listControl->itemCount, 1);
    char* destination = playerNames;
    for (unsigned int index = 0; index < numberPlayers; ++index)
    {
        const char* name = g_game->players[index].name.c_str();
        if (*name)
        {
            strcpy(destination, name);
        }
        else
        {
            TranslateFormat(g_gameLocalization, destination, "Player %d1", index + 1);
        }
        listControl->InsertItem(destination, nullptr, 0, 0, AppendListItem, 1);
        destination += strlen(destination) + 1;
    }
    listControl->SetFirstVisibleItem(0, 0, 0, 0);
    SetSelectedIndex(0, selection);
}

int CVXUIPlayerComboBox::HandleEvent(void* event)
{
    int handled = CUIComboBox::HandleEvent(event);
    if (static_cast<WindowEvent*>(event)->notificationCode == RefreshPlayerListNotification)
    {
        RefreshPlayerList(1);
    }
    return handled;
}
