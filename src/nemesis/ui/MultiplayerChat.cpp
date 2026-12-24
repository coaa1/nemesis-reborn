#include "ui/MultiplayerChat.h"

#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "ui/Button.h"
#include "ui/Dialog.h"
#include "ui/GameSettingsDialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned int kChatInputId = 0x9003;
constexpr unsigned int kChatHistoryId = 0x9002;
constexpr unsigned int kFocusChatInput = 0x8112;
constexpr unsigned int kTextSubmitted = 0x02babde4;
constexpr unsigned int kCancelChat = 0x02babde5;
constexpr unsigned int kActivateCancelButton = 0x12345604;
constexpr unsigned int kChatInputFlagArgument = 0x200000;
constexpr unsigned int kChatBufferSize = 1024;
constexpr int kChatConversionCapacity = 1000;
constexpr unsigned short kBroadcastPeer = 0xffff;
}

int MultiplayerChatDialog::Initialize()
{
    LoadFromFile("MenuIni/MPChat.ini", nullptr, nullptr,
                 reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    CUITextW* input = static_cast<CUITextW*>(FindChildOfClass(kChatInputId, g_cUITextWClassName));
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(input);
    input->ModifyFlags(kChatInputFlagArgument, 0, 1);
    input->SetCaretPosition(input->textLength, false, false);
    return InterfaceDialog::Initialize();
}

void MultiplayerChatDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message != kFocusChatInput)
    {
        return;
    }
    CUITextW* input = static_cast<CUITextW*>(FindChildOfClass(kChatInputId, g_cUITextWClassName));
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(input);
    input->ModifyFlags(kChatInputFlagArgument, 0, 1);
    input->SetCaretPosition(input->textLength, false, false);
}

int MultiplayerChatDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == kTextSubmitted)
    {
        if (notification.source->GetId() == kChatInputId)
        {
            CUITextW* input = static_cast<CUITextW*>(FindChildOfClass(kChatInputId, g_cUITextWClassName));
            CUITextW* history = static_cast<CUITextW*>(FindChildOfClass(kChatHistoryId, g_cUITextWClassName));
            char enteredText[4096];
            char message[4096];
            input->CopyText(enteredText, 256);
            if (enteredText[0])
            {
                sprintf(message, history->textLength ? "\n%s: %s" : "%s: %s",
                        g_currentProfile->name.c_str(), enteredText);
                networkShell->SendData(enteredText, kBroadcastPeer, kBroadcastPeer);
                AppendChatMessage(message, 1);
                input->SetText(reinterpret_cast<const unsigned char*>(kEmptyTextLiteral), 1);
            }
        }
    }
    else if (notification.notificationCode == kCancelChat)
    {
        CUIDialog* dialog = g_gameSettingsDialog;
        if (!dialog)
        {
            dialog = g_menuFrame->currentMenu;
        }
        CUIButton* cancelButton = static_cast<CUIButton*>(
            dialog->FindChildOfClass(dialog->cancelButtonId, g_cUIButtonClassName));
        if (cancelButton)
        {
            cancelButton->NotifyControl(cancelButton->targetId, kActivateCancelButton, dialog->cancelButtonId, 0, 0);
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

void MultiplayerChatDialog::AppendChatMessage(const char* message, unsigned char force)
{
    CUITextW* history = static_cast<CUITextW*>(FindChildOfClass(kChatHistoryId, g_cUITextWClassName));
    char currentText[kChatBufferSize];
    unsigned short convertedText[kChatBufferSize] = {};
    if (!force)
    {
        unsigned int suffixLength = CountUtf8Characters(reinterpret_cast<const unsigned char*>(message)) - 1;
        history->CopyText(currentText, kChatConversionCapacity);
        if (history->textLength >= suffixLength)
        {
            const char* suffix = AdvanceUtf8Characters(currentText, history->textLength - suffixLength);
            if (strcmp(suffix, message + 1) == 0)
            {
                return;
            }
        }
    }

    unsigned int length = history->textLength;
    if (history->textLimit - length < kChatBufferSize)
    {
        unsigned int minimum = length - history->textLimit + kChatBufferSize + 1;
        unsigned int line = 0;
        for (; line < history->lineCount && history->lineStarts[line] < minimum; ++line)
        {
        }
        unsigned int removeCount = line < history->lineCount ? history->lineStarts[line] : length;
        while (removeCount < length && history->textBuffer[removeCount] == '\n')
        {
            ++removeCount;
        }
        history->ReplaceTextRange(0, removeCount, nullptr, 0, 1);
    }
    DecodeUtf8ToUcs2(convertedText, kChatConversionCapacity,
                     reinterpret_cast<const unsigned char*>(message), -1);
    unsigned int end = history->textLength;
    history->ReplaceTextRange(end, end, convertedText, -1, 0);
    history->EnsureTextPositionVisible(history->textLength - 1, true);
}
