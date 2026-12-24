#include "ui/GameMenu.h"

#include "base/Geometry.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/GameSettings.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerCommand.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "ui/Button.h"
#include "ui/ConfirmDialog.h"
#include "ui/Dialog.h"
#include "ui/GameFileDialog.h"
#include "ui/IngameChat.h"
#include "ui/LoadGameDialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/string.h"

namespace
{
enum
{
    pausedMenuSetFlags = 2,
    pausedMenuClearFlags = 1,
    maximumPausedMenuSiblings = 6,
    adventureSaveCategory = 1,
    standardSaveCategory = 2,
    inGameDialogMode = 2
};

enum MenuControlId
{
    loadGameControl = 0x1001,
    saveGameControl = 0x1002,
    optionsControl = 0x1003,
    restartControl = 0x1004,
    statisticsControl = 0x1005,
    quitControl = 0x1006,
    resumeControl = 0x1007,
    outcomeButtonControl = 0x1008,
    messageReferenceControl = 0x1009,
    messageTextControl = 0x100a,
    titleTextControl = 0x1007f,
    textAdjacentControl = 0x75ee,
    textParentControl = 0x75ef
};

enum MenuNotification
{
    menuCommandNotification = 0x12345604,
    confirmationNotification = 0x02dfbdfd
};

enum ConfirmationAction
{
    noConfirmation = 0,
    restartConfirmation = 1,
    quitConfirmation = 2
};

enum MenuValue
{
    disabledWindowFlag = 0x200,
    activeWindowFlag = 2,
    defeatedPlayerState = 2,
    firstFaction = 1,
    firstFactionButtonValue = 0,
    otherFactionButtonValue = 1,
    defeatedButtonValue = 2,
    advancedGameCategory = 1,
    singleGameCategory = 2,
    endGameCategory = 3,
    endGameDialogMode = 3,
    messageBottomMargin = 5
};

bool HasEnabledNetworkPeers()
{
    return g_multiplayerSynchronizer && g_multiplayerSynchronizer->networkSession &&
        g_multiplayerSynchronizer->networkSession->enabledPeerMask != 0;
}

stl::string TakeString(stl::string& source)
{
    stl::string value;
    value.swap(source);
    return value;
}

void ShowEndGameConfirmation(CVXUIEndGameMenu* menu, stl::string key, stl::string suffix)
{
    const stl::string translated = g_gameLocalization->TranslateNoteText(TakeString(key), TakeString(suffix));
    CVXUIConfirm* dialog = new CVXUIConfirm(0);
    dialog->LoadMenu();
    dialog->ShowConfirmation(translated.c_str(), menu);
    menu->ModifyFlags(0, activeWindowFlag, 1);
    dialog->ModifyFlags(activeWindowFlag, 0, 1);
}

enum EndGameMenuControl
{
    endGameSaveGameControl = 0x1002,
    endGameOptionsControl = 0x1003,
    endGameRestartControl = 0x1004,
    endGameStatisticsControl = 0x1005,
    endGameOutcomeButtonControl = 0x1008,
    endGameMessageReferenceControl = 0x1009,
    endGameMessageTextControl = 0x100a,
    endGameTextAdjacentControl = 0x75ee,
    endGameTextParentControl = 0x75ef,
    endGameTitleTextControl = 0x1007f
};

enum OutcomeButtonValue
{
    firstFactionOutcomeButtonValue = 0,
    otherFactionOutcomeButtonValue = 1,
    defeatedOutcomeButtonValue = 2
};

struct MenuLayout
{
    Rect16 bounds;
    Rect16 rootBounds;
    Rect16 referenceBounds;
};

void DisableMenuControl(CUIDialog* menu, unsigned int controlId)
{
    CWindow* control = static_cast<CWindow*>(menu->FindChildOfClass(controlId, g_cWindowClassName));
    if (control)
        control->ModifyFlags(disabledWindowFlag, 0, 1);
}

void DisableReplayControls(CUIDialog* menu)
{
    DisableMenuControl(menu, endGameSaveGameControl);
    DisableMenuControl(menu, endGameOptionsControl);
    DisableMenuControl(menu, endGameRestartControl);
    DisableMenuControl(menu, endGameOutcomeButtonControl);
    DisableMenuControl(menu, endGameMessageReferenceControl);
}

void DisableUnavailableControls(CUIDialog* menu)
{
    if (g_game->savedGameActionsEnabled)
    {
        DisableMenuControl(menu, endGameSaveGameControl);
        DisableMenuControl(menu, endGameStatisticsControl);
    }
    else if (g_showScriptCompilationErrorsInConsole)
    {
        DisableMenuControl(menu, endGameStatisticsControl);
    }
}

void ShowOutcome(CUIButton* outcomeButton, bool defeated)
{
    if (defeated)
        outcomeButton->SetValue(defeatedOutcomeButtonValue, 1);
    else if (g_game->currentPlayer->race == firstFaction)
        outcomeButton->SetValue(firstFactionOutcomeButtonValue, 1);
    else
        outcomeButton->SetValue(otherFactionOutcomeButtonValue, 1);
}

void UpdateRestartControl(CUIDialog* menu)
{
    CWindow* restartButton = static_cast<CWindow*>(menu->FindChildOfClass(endGameRestartControl, g_cWindowClassName));
    if (!restartButton)
        return;

    if (g_game && g_game->CastTo(kMultiplayerGameClassName))
        restartButton->ModifyFlags(disabledWindowFlag, 0, 1);
    else
        restartButton->ModifyFlags(0, disabledWindowFlag, 1);
}

short Midpoint(short first, short last)
{
    return static_cast<short>((first + last) / 2);
}

void CenterWithin(Rect16& bounds, const Rect16& area)
{
    short deltaX = Midpoint(area.left, area.right) - Midpoint(bounds.left, bounds.right);
    short deltaY = Midpoint(area.top, area.bottom) - Midpoint(bounds.top, bounds.bottom);
    bounds.left += deltaX;
    bounds.right += deltaX;
    bounds.top += deltaY;
    bounds.bottom += deltaY;
}

constexpr unsigned int kControlActivated = 0x12345604;
constexpr unsigned int kConfirmationCompleted = 0x02dfbdfd;
constexpr unsigned int kMenuAwaitingConfirmationFlags = 2;
constexpr unsigned int kMenuReadyFlags = 1;
constexpr unsigned int kInGameDialogMode = 2;
constexpr unsigned int kConfirmationWindowFlagArgument = 2;
constexpr int kAdventureSavedGameCategory = 1;
constexpr int kStandaloneSavedGameCategory = 2;

enum GameMenuCommand
{
    kCommandLoadGame = 0x1001,
    kCommandSaveGame,
    kCommandOptions,
    kCommandRestart,
    kCommandSurrender,
    kCommandQuit,
    kCommandResume
};

enum PendingGameMenuAction
{
    NoPendingAction,
    RestartGame,
    SurrenderGame,
    QuitGame
};

void SubmitPendingInput()
{
    if (g_userInput)
    {
        g_userInput->SubmitCurrentTickControllerEvent();
    }
}

int GetSavedGameCategory()
{
    if (g_game && g_game->CastTo(g_cvxGameAdvClassName))
    {
        return kAdventureSavedGameCategory;
    }
    if ((g_game && g_game->CastTo(kSingleGameClassName)) ||
        (g_game && g_game->CastTo(kMultiplayerGameClassName)))
    {
        return kStandaloneSavedGameCategory;
    }
    return 0;
}
}

void DestroyPausedMenu()
{
    if (!g_pausedMenu)
        return;

    g_pausedMenu->ModifyFlags(0, pausedMenuSetFlags, pausedMenuClearFlags);
    g_pausedMenu->Invalidate(nullptr, 1);
    delete g_pausedMenu;
    g_pausedMenu = nullptr;
}

void ShowPausedMenu()
{
    if (g_pausedMenu)
        return;

    int siblingCount = 0;
    for (CWindow* child = g_uiRootWindow->lastChild; child; child = child->previousSibling)
        ++siblingCount;
    if (siblingCount > maximumPausedMenuSiblings)
        return;

    g_pausedMenu = new PausedGameDialog(g_uiRootWindow,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

bool IsPauseMenuPresent()
{
    return g_pausedMenu != nullptr;
}

void InitializeEndGameMessage()
{
    new (&g_endGameMessage) stl::string(kEmptyTextLiteral);
    atexit(DestroyEndGameMessage);
}

void DestroyEndGameMessage()
{
    g_endGameMessage.~string();
}

const char* CVXUIEndGameMenu::GetClassName()
{
    return kEndGameMenuClassName;
}

void* CVXUIEndGameMenu::CastTo(const char* className)
{
    if (className == kEndGameMenuClassName)
        return this;
    return CUIDialog::CastTo(className);
}

CVXUIEndGameMenu::CVXUIEndGameMenu() : InterfaceDialog(g_uiRootWindow)
{
}

void CVXUIEndGameMenu::LoadMenu()
{
    InterfaceDialog::LoadFromFile("menuini/endgamemenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CVXUIEndGameMenu::Initialize()
{
    if (g_ingameChatWindow)
        g_ingameChatWindow->Close();

    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(endGameTitleTextControl, g_cUITextWClassName));
    CUIButton* outcomeButton = static_cast<CUIButton*>(FindChildOfClass(endGameOutcomeButtonControl, g_cUIButtonClassName));

    bool replay = HasEnabledGameSettingsFlag() != 0;
    bool defeated = false;
    if (!replay)
    {
        DisableUnavailableControls(this);
        defeated = g_game->currentPlayer->status == defeatedPlayerState;
    }

    if (title)
    {
        const char* outcome = replay ? "Replay" : defeated ? "You lose" : "You win";
        title->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(outcome, kEmptyTextLiteral)), 1);
    }

    if (replay)
    {
        DisableReplayControls(this);
    }
    else
    {
        if (outcomeButton)
            ShowOutcome(outcomeButton, defeated);
        UpdateRestartControl(this);
    }

    PositionNamedControlsBesideDialogText(this, endGameTitleTextControl, endGameTextAdjacentControl, endGameTextParentControl);

    CWindow* reference = static_cast<CWindow*>(FindChildOfClass(endGameMessageReferenceControl, g_cWindowClassName));
    CUITextW* message = static_cast<CUITextW*>(FindChildOfClass(endGameMessageTextControl, g_cUITextWClassName));
    message->SetText(g_endGameMessage.c_str(), 1);

    MenuLayout layout;
    message->GetBounds(&layout.bounds);
    reference->GetBounds(&layout.referenceBounds);
    int lineHeight = message->lineHeight;
    int textHeight = message->GetRowCount() * lineHeight;
    layout.bounds.bottom = static_cast<short>(layout.referenceBounds.bottom - messageBottomMargin);
    layout.bounds.top = static_cast<short>(layout.referenceBounds.bottom - textHeight - messageBottomMargin);
    message->SetBounds(&layout.bounds, 1, 0);

    int initialized = InterfaceDialog::Initialize();

    GetBounds(&layout.bounds);
    g_uiRootWindow->GetBounds(&layout.rootBounds);
    CenterWithin(layout.bounds, layout.rootBounds);
    SetBounds(&layout.bounds, 1, 1);
    return initialized;
}

int CVXUIEndGameMenu::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == menuCommandNotification)
    {
        unsigned int command = notification->source->GetId();
        switch (command)
        {
        case loadGameControl:
        {
            int category;
            if (g_game && g_game->CastTo(g_cvxGameAdvClassName))
                category = advancedGameCategory;
            else if (g_game && g_game->CastTo(kSingleGameClassName))
                category = singleGameCategory;
            else
                break;

            if (g_userInput)
                g_userInput->SubmitCurrentTickControllerEvent();
            ShowLoadGameDialog(category, endGameDialogMode);
            break;
        }
        case saveGameControl:
            if (g_userInput)
                g_userInput->SubmitCurrentTickControllerEvent();
            ShowSaveGameDialog(endGameCategory, endGameDialogMode);
            break;
        case optionsControl:
            if (g_userInput)
                g_userInput->SubmitCurrentTickControllerEvent();
            ShowOptionsDialog(endGameDialogMode);
            break;
        case restartControl:
            g_endGameConfirmationAction = restartConfirmation;
            ShowEndGameConfirmation(this, "Do you really want to restart?", kEmptyTextLiteral);
            break;
        case statisticsControl:
            if (g_userInput)
                g_userInput->SubmitCurrentTickControllerEvent();
            ShowStatisticsWindow();
            break;
        case quitControl:
            g_endGameConfirmationAction = quitConfirmation;
            ShowEndGameConfirmation(this, "Do you really want to quit?", kEmptyTextLiteral);
            break;
        case resumeControl:
            if (g_userInput)
                g_userInput->SubmitCurrentTickControllerEvent();
            break;
        }
    }
    else if (notification->notificationCode == confirmationNotification)
    {
        if (notification->firstParameter == 0)
        {
            if (g_endGameConfirmationAction == restartConfirmation)
            {
                g_restartRequested = 1;
                return 0;
            }
            if (g_endGameConfirmationAction == quitConfirmation)
            {
                if (g_showScriptCompilationErrorsInConsole)
                {
                    g_gameSwitchRequested = 1;
                    return 0;
                }
                if (HasEnabledNetworkPeers())
                {
                    ShowMultiplayerEndWindow();
                    return 0;
                }
                g_game->InvokeKeyboardInputCallback();
                return 0;
            }
        }
        else
        {
            ModifyFlags(activeWindowFlag, 0, 1);
        }
        g_endGameConfirmationAction = noConfirmation;
    }
    return InterfaceDialog::HandleEvent(event);
}

void OpenLoadDialogForCurrentGame()
{
    if (g_userInput)
        g_userInput->SubmitCurrentTickControllerEvent();

    if (g_game && g_game->CastTo(g_cvxGameAdvClassName))
    {
        ShowLoadGameDialog(adventureSaveCategory, inGameDialogMode);
        return;
    }
    if ((g_game && g_game->CastTo(kSingleGameClassName)) ||
        (g_game && g_game->CastTo(kMultiplayerGameClassName)))
    {
        ShowLoadGameDialog(standardSaveCategory, inGameDialogMode);
    }
}

void OpenSaveDialogForCurrentGame()
{
    if (g_userInput)
        g_userInput->SubmitCurrentTickControllerEvent();

    if (g_game && g_game->CastTo(g_cvxGameAdvClassName))
    {
        ShowSaveGameDialog(adventureSaveCategory, inGameDialogMode);
        return;
    }
    if ((g_game && g_game->CastTo(kSingleGameClassName)) ||
        (g_game && g_game->CastTo(kMultiplayerGameClassName)))
    {
        ShowSaveGameDialog(standardSaveCategory, inGameDialogMode);
    }
}

const char* CVXUIGameMenu::GetClassName()
{
    return g_cvxUIGameMenuClassName;
}

void* CVXUIGameMenu::CastTo(const char* className)
{
    if (className == g_cvxUIGameMenuClassName)
        return this;
    return CUIDialog::CastTo(className);
}

CVXUIGameMenu::CVXUIGameMenu() : InterfaceDialog(g_uiRootWindow)
{
    g_gameSuspensionCount = g_game->IsPaused() != 0;
    if (!IsMultiplayerSession())
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
        ++g_gameSuspensionCount;
    }
}

void CVXUIGameMenu::LoadLayout()
{
    InterfaceDialog::LoadFromFile("menuini/gamemenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CVXUIGameMenu::Initialize()
{
    PositionNamedControlsBesideDialogText(this, titleTextControl, textAdjacentControl, textParentControl);
    int initializationStatus = InterfaceDialog::Initialize();
    Rect16 menuBounds;
    Rect16 rootBounds;
    GetBounds(&menuBounds);
    g_uiRootWindow->GetBounds(&rootBounds);

    CWindow* control = static_cast<CWindow*>(FindChildOfClass(statisticsControl, g_cWindowClassName));
    if (control)
    {
        bool disabled = g_game->savedGameActionsEnabled != 0;
        control->ModifyFlags(disabled ? disabledWindowFlag : 0, disabled ? 0 : disabledWindowFlag, 1);
    }
    control = static_cast<CWindow*>(FindChildOfClass(saveGameControl, g_cWindowClassName));
    if (control)
    {
        bool disabled = g_activeConversation != nullptr || HasEnabledGameSettingsFlag() != 0;
        control->ModifyFlags(disabled ? disabledWindowFlag : 0, disabled ? 0 : disabledWindowFlag, 1);
    }
    if (HasEnabledNetworkPeers())
    {
        CWindow* saveButton = static_cast<CWindow*>(FindChildOfClass(saveGameControl, g_cWindowClassName));
        CWindow* loadButton = static_cast<CWindow*>(FindChildOfClass(loadGameControl, g_cWindowClassName));
        saveButton->ModifyFlags(disabledWindowFlag, 0, 1);
        loadButton->ModifyFlags(disabledWindowFlag, 0, 1);
    }

    control = static_cast<CWindow*>(FindChildOfClass(restartControl, g_cWindowClassName));
    if (control)
    {
        bool disabled = HasEnabledNetworkPeers();
        control->ModifyFlags(disabled ? disabledWindowFlag : 0, disabled ? 0 : disabledWindowFlag, 1);
    }

    Point16 rootCenter;
    rootCenter.x = static_cast<short>((static_cast<int>(rootBounds.left) + rootBounds.right) / 2);
    rootCenter.y = static_cast<short>((static_cast<int>(rootBounds.top) + rootBounds.bottom) / 2);
    Point16 menuCenter;
    menuBounds.GetCenter(&menuCenter);
    menuBounds.Translate(static_cast<short>(rootCenter.x - menuCenter.x),
        static_cast<short>(rootCenter.y - menuCenter.y));
    SetBounds(&menuBounds, 1, 1);
    return initializationStatus;
}

int CVXUIGameMenu::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == kControlActivated)
    {
        const unsigned int command = notification.source->GetId();
        switch (command)
        {
        case kCommandLoadGame:
        case kCommandSaveGame:
        {
            SubmitPendingInput();
            const int category = GetSavedGameCategory();
            if (category == 0)
            {
                break;
            }
            if (command == kCommandLoadGame)
            {
                ShowLoadGameDialog(category, kInGameDialogMode);
            }
            else
            {
                ShowSaveGameDialog(category, kInGameDialogMode);
            }
            break;
        }
        case kCommandOptions:
            SubmitPendingInput();
            ShowOptionsDialog(kInGameDialogMode);
            break;

        case kCommandRestart:
        case kCommandSurrender:
        case kCommandQuit:
        {
            g_gameMenuPendingAction = command - kCommandOptions;
            const char* question = command == kCommandRestart ? "Do you really want to restart?" :
                command == kCommandSurrender ? "Do you really want to surrender?" : "Do you really want to quit?";
            const stl::string translated = g_gameLocalization->TranslateNoteText(question, "");
            CVXUIConfirm* confirmation = new CVXUIConfirm(0);
            confirmation->LoadMenu();
            confirmation->ShowConfirmation(translated.c_str(), this);
            ModifyFlags(0, kMenuAwaitingConfirmationFlags, kMenuReadyFlags);
            confirmation->ModifyFlags(kConfirmationWindowFlagArgument, 0, kMenuReadyFlags);
            break;
        }
        case kCommandResume:
            SubmitPendingInput();
            break;
        }
    }
    else if (notification.notificationCode == kConfirmationCompleted)
    {
        if (notification.firstParameter == 0)
        {
            switch (g_gameMenuPendingAction)
            {
            case RestartGame:
                SubmitPendingInput();
                g_restartRequested = 1;
                return 0;

            case SurrenderGame:
            {
                SubmitPendingInput();
                CVXCmdPlayerSurrender* surrender = new CVXCmdPlayerSurrender;
                surrender->Submit(g_game->currentPlayer);
                g_game->EnqueueLocalCommand(surrender);
                return 0;
            }
            case QuitGame:
                SubmitPendingInput();
                if (g_showScriptCompilationErrorsInConsole)
                {
                    g_gameSwitchRequested = 1;
                    return 0;
                }
                if (g_multiplayerSynchronizer && g_multiplayerSynchronizer->networkSession &&
                    g_multiplayerSynchronizer->networkSession->enabledPeerMask != 0)
                {
                    ShowMultiplayerEndWindow();
                    return 0;
                }
                g_game->InvokeKeyboardInputCallback();
                return 0;
            }
        }
        else
        {
            ModifyFlags(kConfirmationWindowFlagArgument, 0, kMenuReadyFlags);
        }
        g_gameMenuPendingAction = NoPendingAction;
    }

    return InterfaceDialog::HandleEvent(event);
}

void ShowMultiplayerEndWindow()
{
    g_multiplayerEndWindow = new MultiplayerEndWindow(g_uiRootWindow);
    g_multiplayerEndWindow->LoadFromFile("MenuIni/EndMultiplayer.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    g_multiplayerEndWindow->Initialize();

    Rect16 menuBounds;
    Rect16 rootBounds;
    g_multiplayerEndWindow->GetBounds(&menuBounds);
    g_uiRootWindow->GetBounds(&rootBounds);
    Point16 rootCenter;
    rootCenter.x = static_cast<short>((static_cast<int>(rootBounds.left) + rootBounds.right) / 2);
    rootCenter.y = static_cast<short>((static_cast<int>(rootBounds.top) + rootBounds.bottom) / 2);
    menuBounds.CenterOnPoint16(&rootCenter);
    g_multiplayerEndWindow->SetBounds(&menuBounds, 1, 1);

    CVXPlayerWantsToQuit* command = new CVXPlayerWantsToQuit;
    command->Submit(g_game->currentPlayer);
    command->player = static_cast<int>(g_game->currentPlayer - g_game->players);
    command->player_to_quit = static_cast<int>(g_game->currentPlayer - g_game->players);
    g_game->EnqueueLocalCommand(command);
}

int MultiplayerEndWindow::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode != kControlActivated)
    {
        return InterfaceDialog::HandleEvent(event);
    }

    Invalidate(nullptr, 1);
    delete this;
    g_game->InvokeKeyboardInputCallback();
    return 0;
}

__declspec(noinline) void DestroyMultiplayerEndWindow()
{
    if (!g_multiplayerEndWindow)
        return;

    delete g_multiplayerEndWindow;
    g_multiplayerEndWindow = nullptr;
}
