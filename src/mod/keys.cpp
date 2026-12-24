// The game's hook on every window message: focus, Alt+Enter, the mouse wheel, Escape and the clipboard keys.
#include "app/Application.h"

#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjectLists.h"
#include "network/TcpNetworkSession.h"
#include "platform/CRuntime.h"
#include "platform/NativeWindowPlatform.h"
#include "platform/WindowEventDispatcher.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "ui/IngameChat.h"
#include "ui/MapViewportWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "camera.h"
#include "display.h"

void toggleWindowed();

namespace
{
const unsigned int PlatformWindowEvent = 9;
const unsigned int TextInputSource = 0x10;
const unsigned int CloseApplication = 0x600;
const unsigned int ConfineCursor = 0x704;
const unsigned int ReleaseCursor = 0x703;
const unsigned int RestoreViewportFocus = 0x2897122;
const unsigned int DismissChat = 0x2babde7;
const unsigned int KeyPressed = 0x201;
const unsigned int MouseWheel = 0x1200;
const unsigned int ControlModifier = 2;
const unsigned int ShiftModifier = 8;
const unsigned int AltModifier = 1;
const unsigned int NativeWindowHandleProperty = 0x20004;
const unsigned int ClipboardCapacity = 0x2800;
const int CancelSavePrompt = 2;
const unsigned int ControlKey = 0x11;           // VK_CONTROL
const unsigned int EnterKey = 0x0d;
const unsigned int EscapeKey = 0x1b;
const unsigned int InsertKey = 0x2d;
const unsigned int DeleteKey = 0x2e;

enum ClipboardAction { Copy = 1, Cut = 2, Paste = 3, SelectAll = 4 };
}

int HandleApplicationEvent(void* eventData, int* result)
{
    WindowEvent* event = static_cast<WindowEvent*>(eventData);
    wchar_t text[ClipboardCapacity];

    if (event->notificationCode == ConfineCursor || event->notificationCode == ReleaseCursor) {
        void* window;
        g_applicationWindowInterface->GetProperty(NativeWindowHandleProperty, &window);
        display::confineMouse(window, event->notificationCode == ConfineCursor);     // the game came to the front, or left it
    }

    if (event->notificationCode == KeyPressed && event->secondParameter == AltModifier && event->firstParameter >> 16 == EnterKey) {
        toggleWindowed();
        return 0;
    }

    if (event->notificationCode == MouseWheel && g_game) {      // the wheel went through the selected units: now it does with Ctrl
        if (!g_keyboardInput->IsKeyDown(ControlKey) && camera::wheel(event->secondParameter))
            return 0;
    }

    if (g_game && camera::mouseEvent(event->notificationCode, short(event->firstParameter), short(event->firstParameter >> 16)))
        return 0;

    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);

    if (event->notificationCode == CloseApplication && event->type == PlatformWindowEvent && !desktop->modalWindow) {
        if (PromptToSaveEditorChanges() == CancelSavePrompt)
            return 1;

        if (g_game) {
            if (!g_editorMode) {
                if (g_showScriptCompilationErrorsInConsole) {
                    g_gameSwitchRequested = 1;
                    return 1;
                }
                if (g_multiplayerSynchronizer && g_multiplayerSynchronizer->networkSession &&
                    g_multiplayerSynchronizer->networkSession->enabledPeerMask) {
                    ShowMultiplayerEndWindow();
                    return 1;
                }
            }
            g_game->InvokeKeyboardInputCallback();
        } else {
            *result = 1;
            g_keyboardInput->RequestQuit();
        }
        return 1;
    }

    if (g_betaExpired && !g_showingBetaExpiryMessage)
        exit(0);

    if (event->notificationCode == RestoreViewportFocus && event->source == desktop &&
        !desktop->focusedWindow && !desktop->modalWindow) {
        desktop->SetFocus(g_mapViewport);
        return 0;
    }

    if (event->type != PlatformWindowEvent || event->notificationCode != KeyPressed)
        return 1;

    ClipboardAction action;
    const unsigned int key = event->firstParameter >> 16;

    if (event->secondParameter == ControlModifier) {
        switch (key) {
        case InsertKey:
        case 'C':
            action = Copy;
            break;
        case 'A':
            action = SelectAll;
            break;
        case 'V':
            action = Paste;
            break;
        case 'X':
            action = Cut;
            break;
        default:
            return 1;
        }
    } else if (event->secondParameter == ShiftModifier) {
        if (key == InsertKey)
            action = Paste;
        else if (key == DeleteKey)
            action = Cut;
        else
            return 1;
    } else {
        if (key != EscapeKey || !g_ingameChatWindow)
            return 1;
        desktop->SubmitTimedEvent(g_ingameChatWindow, DismissChat, 0, 0, 0);
        return 0;
    }

    PlatformWindow* source = reinterpret_cast<PlatformWindow*>(event->source);
    if (!source || source->eventSourceKind != TextInputSource)
        return 1;

    CWindow* focusedWindow = reinterpret_cast<CWindow*>(source->eventSourceId)->desktop->focusedWindow;
    if (!focusedWindow)
        return 1;
    CUITextW* editor = static_cast<CUITextW*>(focusedWindow->CastTo(g_cUITextWClassName));
    if (!editor)
        return 1;

    unsigned short* selectionText = reinterpret_cast<unsigned short*>(text);
    if (action == SelectAll) {
        editor->SelectAll();
    } else if (action == Paste) {
        GetClipboardText(text, ClipboardCapacity);
        editor->InsertText(selectionText);
    } else {
        if (action == Copy)
            editor->CopySelection(selectionText, ClipboardCapacity);
        else
            editor->CutSelection(selectionText, ClipboardCapacity);
        SetClipboardText(text);
    }
    return 1;
}
