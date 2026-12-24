#include "ui/IngameChat.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MessageCommand.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    chatTextId = 0x1004,
    chatPlayerComboId = 0x2009,
    recipientGroupId = 0x20100,
    allRecipientsId = 0x20101,
    alliedRecipientsId = 0x20102,
    singleRecipientId = 0x20103,
    allRecipients = 1,
    alliedRecipients = 2,
    singleRecipient = 3,
    selectablePlayerCount = 8,
    initialChatWindowFlag = 1,
    flagClearedOnChatClose = 2,
    chatHistoryDestroyedFlag = 1,
    previousHistoryEvent = 0x02babdea,
    nextHistoryEvent = 0x02babdeb,
    sendChatEvent = 0x02babde4,
    closeChatEvent = 0x02babde5,
    controlActivatedEvent = 0x12345604,
    playerSelectedEvent = 0x1a000004,
    sendButtonId = 0x1001,
    chatCancelButtonId = 0x1002,
    sendPositionButtonId = 0x1007,
    dialogKeyPress = 0x8201,
    focusChatMessage = 0x112,
    chatTextCapacity = 512,
    noMapCoordinate = -1,
    playerNameCapacity = 1000,
    chatLayoutArgument = 0x1007f,
    chatLayoutControlId = 0x75ee,
    chatLayoutParentId = 0x75ef,
    fallbackRecipientIndex = 1
};

void SaveChatDialogState(ChatDialogState& state, InterfaceDialog* dialog)
{
    state.hasSavedState = 1;
    state.recipientMode = dialog->GetSelectedRadioButtonId(recipientGroupId);
    CUIComboBox* recipients = static_cast<CUIComboBox*>(
        dialog->FindChildOfClass(chatPlayerComboId, g_itemSelectionComboClassName));
    state.recipientIndex = recipients->GetSelectedIndex();
    dialog->GetBounds(&state.windowBounds);
    g_uiRootWindow->GetBounds(&state.rootBounds);
}

enum ChatControlId
{
    chatMessageTextId = 0x1004,
    recipientComboId = 0x2009,
    recipientRadioGroupId = 0x20100,
    allRecipientsButtonId = 0x20101,
    unprotectedRecipientsButtonId = 0x20102,
    selectedRecipientButtonId = 0x20103,
    adjacentControlOptions = 0x1007f,
    adjacentControlId = 0x75ee,
    adjacentParentId = 0x75ef
};

// Values of the recipient radio group, in the order of its buttons.
enum RecipientMode
{
    firstRecipientMode = 1,
    secondRecipientMode = 2,
    thirdRecipientMode = 3
};

enum
{
    windowVisibleFlag = 1,
    chatPlayerCount = 8,
    maximumPlayerCount = 16,
    tabKey = 9
};

PlayerState* GetPlayer(int playerIndex)
{
    return playerIndex < maximumPlayerCount ? &g_game->players[playerIndex] : nullptr;
}

enum
{
    controlKey = 17
};
}

int InitializeChatHistory()
{
    new (&g_chatHistory) stl::vector<stl::string>();
    return atexit(DestroyChatHistory);
}

void DestroyChatHistory()
{
    if (g_chatHistoryDestructionFlags & chatHistoryDestroyedFlag)
        return;
    g_chatHistoryDestructionFlags |= chatHistoryDestroyedFlag;
    g_chatHistory.~vector();
}

void InitializeChatDialogState()
{
    g_chatDialogState.hasSavedState = 0;
    g_chatDialogState.rootBounds.left = 0;
    g_chatDialogState.rootBounds.top = 0;
    g_chatDialogState.rootBounds.right = -1;
    g_chatDialogState.rootBounds.bottom = -1;
    atexit(ChatDialogStateExitNoOp);
}

void ChatDialogStateExitNoOp()
{
}

unsigned int ReleaseChatResources()
{
    delete g_ingameChatWindow;
    g_ingameChatWindow = nullptr;
    g_chatHistory.clear();
    return 0;
}

IngameChatWindow::IngameChatWindow(int includeMapPosition)
    : InterfaceDialog(g_uiRootWindow)
{
    g_chatIncludeMapPosition = includeMapPosition;
    if (g_ingameChatWindow)
    {
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(g_ingameChatWindow);
        return;
    }

    InterfaceDialog::LoadFromFile("menuini/IngameChat.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    ModifyFlags(windowVisibleFlag, 0, 1);

    CUIButton* allRecipients = static_cast<CUIButton*>(
        CUIDialog::FindChildOfClass(allRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* unprotectedRecipients = static_cast<CUIButton*>(
        CUIDialog::FindChildOfClass(unprotectedRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* selectedRecipient = static_cast<CUIButton*>(
        CUIDialog::FindChildOfClass(selectedRecipientButtonId, g_cUIButtonClassName));
    CVXUIPlayerComboBox* recipients = static_cast<CVXUIPlayerComboBox*>(
        CUIDialog::FindChildOfClass(recipientComboId, g_itemSelectionComboClassName));
    recipients->listControl->destroyItemCallback = ReleaseAllocatedValue;

    char playerName[1000];
    for (unsigned int playerIndex = 0; playerIndex < chatPlayerCount; ++playerIndex)
    {
        const PlayerState* player = GetPlayer(playerIndex);
        if (player->control == 0 && player != g_game->currentPlayer)
        {
            CopyString(playerName, player->name.c_str());
            const char* itemText = AllocateStringCopy(playerName);
            recipients->listControl->InsertItem(itemText, nullptr, 0, 0, -1, 1);
        }
    }

    recipients->SetSelectedIndex(0, 0);
    allRecipients->SetValue(1, 1);
    unprotectedRecipients->SetValue(0, 1);
    selectedRecipient->SetValue(0, 1);

    CUITextW* text = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(chatMessageTextId, g_cUITextWClassName));
    g_ingameChatWindow = this;
    desktop->SetFocus(text);
    PositionNamedControlsBesideDialogText(this, adjacentControlOptions, adjacentControlId, adjacentParentId);
    InterfaceDialog::Initialize();

    if (g_chatDialogState.hasSavedState)
    {
        Rect16 screenBounds;
        g_uiRootWindow->GetBounds(&screenBounds);
        const Rect16& savedRootBounds = g_chatDialogState.rootBounds;
        if (screenBounds.left == savedRootBounds.left && screenBounds.top == savedRootBounds.top &&
            screenBounds.right == savedRootBounds.right && screenBounds.bottom == savedRootBounds.bottom)
        {
            SetBounds(&g_chatDialogState.windowBounds, 1, 1);
        }
        else
        {
            Rect16 bounds;
            Rect16 rootBounds;
            Point16 center;
            GetBounds(&bounds);
            g_uiRootWindow->GetBounds(&rootBounds);
            rootBounds.GetCenter(&center);
            bounds.CenterOnPoint16(&center);
            SetBounds(&bounds, 1, 1);
        }

        if (g_chatDialogState.recipientMode < firstRecipientMode ||
            g_chatDialogState.recipientMode > thirdRecipientMode)
            g_chatDialogState.recipientMode = firstRecipientMode;
        SelectRadioButton(recipientRadioGroupId, g_chatDialogState.recipientMode);

        CVXUIPlayerComboBox* savedRecipients = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(recipientComboId, g_itemSelectionComboClassName));
        if (g_chatDialogState.recipientIndex >= chatPlayerCount)
            g_chatDialogState.recipientIndex = 1;
        savedRecipients->SetSelectedIndex(g_chatDialogState.recipientIndex, 0);
    }
    else
    {
        Rect16 bounds;
        Rect16 rootBounds;
        GetBounds(&bounds);
        g_uiRootWindow->GetBounds(&rootBounds);
        Point16 center =
        {
            static_cast<short>((rootBounds.left + rootBounds.right) / 2),
            static_cast<short>((rootBounds.top + rootBounds.bottom) / 2)
        };
        bounds.CenterOnPoint16(&center);
        SetBounds(&bounds, 1, 1);
    }
}

void IngameChatWindow::SendMessage()
{
    CUIButton* allRecipients = static_cast<CUIButton*>(
        FindChildOfClass(allRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* unprotectedRecipients = static_cast<CUIButton*>(
        FindChildOfClass(unprotectedRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* selectedRecipient = static_cast<CUIButton*>(
        FindChildOfClass(selectedRecipientButtonId, g_cUIButtonClassName));
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(chatTextId, g_cUITextWClassName));
    char message[512];
    text->CopyText(message, sizeof(message));
    int messageLength = StringLength(message);
    if (!IsMultiplayerSession() && messageLength != 0)
        g_game->ExecuteScriptCommand(message);

    CVXChatMessage* command = new CVXChatMessage;
    command->playersmask = 0;
    command->Submit(g_game->currentPlayer);
    if (g_chatIncludeMapPosition || g_keyboardInput->IsKeyDown(controlKey))
    {
        command->mapX = (g_mapView->viewport.right + g_mapView->viewport.left) / 2;
        command->mapY = (g_mapView->viewport.bottom + g_mapView->viewport.top) / 2;
    }
    else
    {
        command->mapX = -1;
        command->mapY = -1;
    }
    command->text = message;

    if (allRecipients->value == 1)
    {
        command->playersmask = 0xffff;
    }
    else if (unprotectedRecipients->value == 1)
    {
        command->playersmask = static_cast<unsigned short>(~g_game->currentPlayer->enemyMask);
    }
    else if (selectedRecipient->value == 1)
    {
        CUIComboBox* recipients = static_cast<CUIComboBox*>(
            FindChildOfClass(recipientComboId, g_itemSelectionComboClassName));
        unsigned int selectedIndex = recipients->GetSelectedIndex();
        unsigned int recipientIndex = 0;
        for (unsigned int playerIndex = 0; playerIndex < chatPlayerCount; ++playerIndex)
        {
            PlayerState* player = &g_game->players[playerIndex];
            if (player->control == 0 && player != g_game->currentPlayer)
            {
                if (selectedIndex == recipientIndex)
                {
                    command->playersmask = static_cast<unsigned short>(1u << playerIndex);
                    break;
                }
                ++recipientIndex;
            }
        }
    }

    const unsigned int senderBit = static_cast<unsigned char>(g_game->currentPlayer->playerIndex) & 31u;
    command->playersmask = static_cast<unsigned short>(command->playersmask | (1u << senderBit));
    g_game->EnqueueLocalCommand(command);
    stl::string historyEntry(message);
    g_chatHistory.push_back(historyEntry);
    g_chatHistoryIndex = 0;
}

void IngameChatWindow::Close()
{
    if (!g_ingameChatWindow)
        return;
    ModifyFlags(0, flagClearedOnChatClose, 1);
    SaveChatDialogState(g_chatDialogState, this);
    desktop->SetFocus(g_mapViewport);
    Invalidate(nullptr, 1);
    delete this;
}

void IngameChatWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != dialogKeyPress || static_cast<unsigned short>(key) != tabKey)
    {
        HandleTabNavigation(message, key, keyData);
        return;
    }

    CUIButton* firstButton = static_cast<CUIButton*>(FindChildOfClass(allRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* secondButton =
        static_cast<CUIButton*>(FindChildOfClass(unprotectedRecipientsButtonId, g_cUIButtonClassName));
    CUIButton* thirdButton =
        static_cast<CUIButton*>(FindChildOfClass(selectedRecipientButtonId, g_cUIButtonClassName));

    if (firstButton->value == 1)
        SelectRadioButton(recipientRadioGroupId, secondRecipientMode);
    else if (secondButton->value == 1)
        SelectRadioButton(recipientRadioGroupId, thirdRecipientMode);
    else if (thirdButton->value == 1)
        SelectRadioButton(recipientRadioGroupId, firstRecipientMode);
}

int IngameChatWindow::HandleEvent(void* event)
{
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(chatTextId, g_cUITextWClassName));
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    bool saveThroughMember = false;
    switch (notification->notificationCode)
    {
    case previousHistoryEvent:
    case nextHistoryEvent:
        if (!g_chatHistory.empty())
        {
            int lastIndex = static_cast<int>(g_chatHistory.size()) - 1;
            if (notification->notificationCode == previousHistoryEvent)
                g_chatHistoryIndex = g_chatHistoryIndex == 0 ? lastIndex : g_chatHistoryIndex - 1;
            else
                g_chatHistoryIndex = g_chatHistoryIndex == lastIndex ? 0 : g_chatHistoryIndex + 1;
            text->SetText(g_chatHistory[g_chatHistoryIndex].c_str(), 1);
            text->SetCaretPosition(g_chatHistory[g_chatHistoryIndex].size(), true, false);
        }
        return InterfaceDialog::HandleEvent(event);
    case sendChatEvent:
        SendMessage();
        break;
    case closeChatEvent:
        break;
    case controlActivatedEvent:
        switch (notification->source ? notification->source->GetId() : 0)
        {
        case sendButtonId:
            SendMessage();
            break;
        case sendPositionButtonId:
            g_chatIncludeMapPosition = 1;
            SendMessage();
            saveThroughMember = true;
            break;
        case chatCancelButtonId:
            saveThroughMember = true;
            break;
        default:
            return InterfaceDialog::HandleEvent(event);
        }
        break;
    case playerSelectedEvent:
        SelectRadioButton(singleRecipientId, singleRecipient);
        return InterfaceDialog::HandleEvent(event);
    default:
        return InterfaceDialog::HandleEvent(event);
    }
    if (!g_ingameChatWindow)
        return 0;
    ModifyFlags(0, flagClearedOnChatClose, 1);
    if (saveThroughMember)
        g_chatDialogState.SaveFromDialog(this);
    else
        SaveChatDialogState(g_chatDialogState, this);
    desktop->SetFocus(g_mapViewport);
    Invalidate(nullptr, 1);
    delete this;
    return 0;
}

__declspec(noinline) void ChatDialogState::SaveFromDialog(InterfaceDialog* dialog)
{
    if (dialog)
        SaveChatDialogState(*this, dialog);
}

void IngameChatWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == focusChatMessage)
    {
        CWindow* text = static_cast<CUITextW*>(FindChildOfClass(chatTextId, g_cUITextWClassName));
        desktop->SetFocus(text);
    }
    CUIDialog::HandleInputMessage(message, argument);
}
