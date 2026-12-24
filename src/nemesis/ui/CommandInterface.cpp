#include "ui/CommandInterface.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/StringUtilities.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "game/CommandRegistry.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/Dialog.h"
#include "ui/DiplomacyWindow.h"
#include "ui/GameMenu.h"
#include "ui/HelpViewer.h"
#include "ui/IngameChat.h"
#include "ui/InterfaceCommand.h"
#include "ui/InterfaceWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotesWindow.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
const unsigned int DisabledControlFlag = 0x200;
const unsigned int VisibleWindowFlag = 2;
const unsigned int CommandNotification = 0x12345604;
const unsigned int FirstCommandSlot = 0x6000;
const unsigned int LastCommandSlot = 0x7000;
const unsigned int CancelCommand = 0x7003;
const unsigned int RefreshCommandsNotification = 0x17050002;
const unsigned int PeriodicRefreshNotification = 0x17070000;
const unsigned int FadeNotification = 0x17050001;
const unsigned int CommandRefreshInterval = 500;
const unsigned int kInitialCommandSlotCount = 16;

enum
{
    ShowHelpOverlayMessage = 1,
    HideHelpOverlayMessage = 2,
    ShowHelpOverlayNotification = 0x8001,
    HideHelpOverlayNotification = 0x8002,
    InterfaceHelpMessage = 0x122,
    CommandHelpMessage = 0x8122,
    CommandControlId = 0x6000,
    CommandControlLimit = 0x7000
};

enum
{
    SelectionActionControlId = 0x7003,
    EnabledControlFlag = 0x200,
    CommandButtonSpacing = 4,
    AnyControlKeyMode = 2,
    InterfaceUpdateEvent = 0x17050001
};

unsigned int NormalizeHotkeyCharacter(unsigned int character)
{
    return towupper(character);
}

void EnableMenuControl(CVXUIEmptySelectionMenu* menu, int controlId)
{
    CWindow* control = static_cast<CWindow*>(menu->FindChildOfClass(controlId, g_cWindowClassName));
    if (control)
        control->ModifyFlags(EnabledControlFlag, 0, 1);
}

enum
{
    kSynchronizedHandleLimit = 50000,
    kDiagnosticHandleLimit = 65535,
    kScriptHistoryEntries = 100,
    kMessageCopyCapacity = 4096,
    kNoDisplayMode = 0xffff,
    kFileServiceCapacity = 32,
    kInitialCacheEntries = 100,
    kResourceCacheLimit = 512 * 1024,
    kSocketContext = 64,
    kScopeBufferCapacity = 65536,
    kEditorLaunch = 0,
    kDirectMultiplayerLaunch = 1,
    kMainMenuLaunch = 2,
    kDiscPromptControl = 0x29a,
    kCancelDiscPrompt = 0x1111,
    kHealthyHeap = -2,
    kDiagnosticPathCapacity = 2048,
    kSelectionControlEnabled = 0x200,
    kSelectionControlVisible = 2,
    kSelectionUpdateEvent = 0x17050001,
    kGaikaExplored = 1u << 1,
    kGaikaRevealed = 1u << 2
};

enum
{
    LowerInterfaceHelpMessage = 0x122,
    CommandActivated = 0x12345604,
    MainMenuControl = 0x1001,
    NotesControl = 4098,
    QuickSaveControl = 4099,
    QuickLoadControl = 4100,
    DiplomacyControl = 4101,
    ChatControl = 4102,
    MiniMapControl = 4103,
    HelpControl = 4104,
    PartyControl = 4105
};

enum EmptySelectionMenuControlId
{
    MainMenuTooltipControl = 0x1001,
    NotesTooltipControl,
    QuickSaveTooltipControl,
    QuickLoadTooltipControl,
    DiplomacyTooltipControl,
    ChatTooltipControl,
    MiniMapTooltipControl,
    HelpTooltipControl,
    PartyTooltipControl
};

const unsigned int ShowControlHelp = 0x8122;
}

bool CheckUICommandAvailability(const CommandDefinition* command, stl::string* failureText)
{
    if (!command->availabilityKey[0] || !g_userInput)
    {
        return true;
    }
    if (g_userInput->CanIssueUICommand(command))
    {
        return true;
    }

    *failureText = g_gameLocalization->TranslateNoteText(kSpaceSeparatorText, kEmptyTextLiteral).c_str();
    return false;
}

bool CheckUICommandConditions(CommandDefinition* command, stl::string* failureText)
{
    if (command->usesPlayerConditions)
    {
        unsigned int playerIndex = g_game->currentPlayer - g_game->players;
        if (!command->ReadLocalizedCommandText(playerIndex, failureText))
            return false;
        return CheckUICommandAvailability(command, failureText);
    }
    if (!command->usesSelectionScript)
        return CheckUICommandAvailability(command, failureText);

    ScriptObjectList* selection = new ScriptObjectList;
    g_userInput->GetSelection()->CopySelectedObjectIds(selection);
    g_commandParameterOverride = command->requirements;
    g_rolloverTextOverride = command->controlText;
    bool accepted = command->ReadLocalizedScriptText(selection, failureText);
    g_commandParameterOverride = kEmptyTextLiteral;
    g_rolloverTextOverride = kEmptyTextLiteral;
    if (!accepted)
        return false;
    return CheckUICommandAvailability(command, failureText);
}

const char* CVXCmdInterface::GetClassName()
{
    return kCVXCmdInterfaceClassName;
}

void* CVXCmdInterface::CastTo(const char* className)
{
    if (className == kCVXCmdInterfaceClassName)
        return this;
    return CVXInterfaceWnd::CastTo(className);
}

CVXCmdInterface::CVXCmdInterface(
    CWindow* parentWindow, stl::list<unsigned int>* availableCommands, const char* optionalFile)
    : CVXInterfaceWnd(parentWindow, optionalFile), commandControlCount(0),
      commandControls(kInitialCommandSlotCount, nullptr), commandDefinitions(kInitialCommandSlotCount, nullptr),
      commandControlState(0), availableCommandIds(availableCommands)
{
}

void CVXCmdInterface::SetControlsDisabled(int disabled)
{
    for (unsigned int index = 0; index != commandControlCount; ++index)
    {
        commandControls[index]->ModifyFlags(disabled ? DisabledControlFlag : 0,
                                            disabled ? 0 : DisabledControlFlag, 1);
    }
}

void CVXCmdInterface::ResetCommandSlots(unsigned int slotCount)
{
    for (unsigned int index = 0; index != commandControlCount; ++index)
    {
        CWindow* control = commandControls[index];
        if (control)
        {
            RemoveChild(control, 1);
            delete control;
        }
        commandControls[index] = nullptr;
        commandDefinitions[index] = nullptr;
    }
    commandControlCount = 0;
    commandControls.resize(slotCount, nullptr);
    commandDefinitions.resize(slotCount, nullptr);
    RebuildCommandControls();
}

int CVXCmdInterface::Initialize()
{
    PostNotification(this, PeriodicRefreshNotification, 0, 0, CommandRefreshInterval);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), FadeNotification);
    int status = InterfaceDialog::Initialize();
    if (initiallyVisible)
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(VisibleWindowFlag, 0, 1);
        ModifyFlags(VisibleWindowFlag, 0, 1);
        initiallyVisible = 1;
    }
    else
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(0, VisibleWindowFlag, 1);
        ModifyFlags(0, VisibleWindowFlag, 1);
        initiallyVisible = 0;
    }
    PostNotification(this, FadeNotification, 0, 0, updateInterval);
    return status;
}

int CVXCmdInterface::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == CommandNotification)
    {
        unsigned int command = notification.firstParameter;
        if (command >= FirstCommandSlot && command <= LastCommandSlot)
            ActivateCommandSlot(command - FirstCommandSlot);
        else if (command == CancelCommand)
            g_userInput->SetPendingCommand(nullptr);
    }
    else if (notification.notificationCode == RefreshCommandsNotification)
    {
        RebuildCommandControls();
    }
    else if (notification.notificationCode == PeriodicRefreshNotification)
    {
        RebuildCommandControls();
        PostNotification(this, PeriodicRefreshNotification, 0, 0, CommandRefreshInterval);
    }
    return CVXInterfaceWnd::HandleEvent(event);
}

// Compiler gap: not proven equal to the original (different: 232 of 237 trials agree. First difference: return value: original 0x79cc40, rebuilt 0x1002c100). The game runs the original machine code for this function.
void CVXCmdInterface::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == ShowHelpOverlayMessage || message == ShowHelpOverlayNotification)
    {
        if (g_game)
            g_game->SetHelpOverlayHiddenState(0);
    }
    else if (message == HideHelpOverlayMessage || message == HideHelpOverlayNotification)
    {
        if (g_game)
            g_game->SetHelpOverlayHiddenState(1);
    }
    else if (message == InterfaceHelpMessage)
    {
        stl::string helpKey;
        const char* configuredHelp = g_gameplayConfiguration->GetString("GamePlay", "LowerInterfaceHelp");
        if (configuredHelp)
        {
            helpKey.append(configuredHelp, strlen(configuredHelp));
            if (IsInputIdle())
                ShowHelp(helpKey.c_str(), nullptr);
        }
        else
        {
            helpKey.clear();
        }
        return;
    }
    else if (message == CommandHelpMessage)
    {
        CWindow* control = FindMatchingChild(argument);
        if (!control || control->GetId() < CommandControlId || control->GetId() > CommandControlLimit)
            return;

        CommandDefinition* definition = commandDefinitions[control->GetId() - CommandControlId];
        if (!definition->helpKey.empty() && IsInputIdle())
            ShowHelp(definition->helpKey.c_str(), nullptr);
        return;
    }

    CVXInterfaceWnd::HandleInputMessage(message, argument);
}

void CVXCmdInterface::RebuildCommandControls()
{
    if (HasChild(static_cast<CDesktop*>(g_uiRootWindow)->GetMouseCapture()))
        return;

    for (unsigned int index = 0; index != commandControlCount; ++index)
    {
        CWindow* control = commandControls[index];
        if (control)
        {
            RemoveChild(control, 1);
            delete control;
        }
        commandControls[index] = 0;
        commandDefinitions[index] = 0;
    }
    commandControlCount = 0;
    if (!g_userInput->currentAction)
    {
        unsigned int initialFlags = initiallyVisible ? VisibleWindowFlag : 0;
        unsigned int count = 0;
        int totalWidth = 0;
        int maximumHeight = 0;
        if (!commandControls.empty())
        {
            for (stl::list<unsigned int>::iterator commandId = availableCommandIds->begin();
                 commandId != availableCommandIds->end(); ++commandId)
            {
                CommandDefinition* definition = g_commandCatalog->GetCommandByIndex(*commandId);
                if (definition && definition->buttonImage)
                {
                    bool eligible = true;
                    if (definition->controlKeyMode != AnyControlKeyMode)
                    {
                        int controlPressed = g_keyboardInput->IsKeyDown(VK_CONTROL);
                        eligible = (definition->controlKeyMode == 0) == (controlPressed == 0);
                    }
                    if (eligible)
                    {
                        stl::string conditionText;
                        bool disabled = CheckUICommandConditions(definition, &conditionText);
                        if (disabled || !conditionText.empty())
                        {
                            CUIButton* button = new CUIButton(this, 0, initialFlags,
                                                             count + CommandControlId, 0);
                            button->SetImage(definition->buttonImage->GetBitmap(), 0, 0, "ABAAC", 1);
                            if (disabled)
                            {
                                stl::string label;
                                if (!conditionText.empty())
                                    label = conditionText;
                                else
                                    definition->CopyControlText(&label);
                                button->SetText(label.c_str());
                                button->ModifyFlags(0, EnabledControlFlag, 1);
                            }
                            else
                            {
                                button->SetText(conditionText.c_str());
                                button->ModifyFlags(EnabledControlFlag, 0, 1);
                            }
                            commandControls[count] = button;
                            commandDefinitions[count] = definition;
                            totalWidth += button->frameWidth + CommandButtonSpacing;
                            if (maximumHeight <= button->frameHeight)
                                maximumHeight = button->frameHeight;
                            ++count;
                        }
                    }
                }
                if (count >= commandControls.size())
                    break;
            }
        }
        commandControlCount = count;
        int x = (static_cast<short>(bounds[2] - bounds[0] + 1) - totalWidth) / 2 + bounds[0];
        for (unsigned int index = 0; index != commandControlCount; ++index)
        {
            CWindow* control = commandControls[index];
            if (!control)
                continue;
            int y = (maximumHeight - static_cast<short>(control->bounds[3] - control->bounds[1] + 1)) / 2
                    + bounds[1];
            Rect16 rectangle = { control->bounds[0], control->bounds[1],
                                 control->bounds[2], control->bounds[3] };
            rectangle.right = static_cast<short>(rectangle.right + static_cast<short>(x - rectangle.left));
            rectangle.bottom = static_cast<short>(rectangle.bottom + static_cast<short>(y - rectangle.top));
            rectangle.left = static_cast<short>(x);
            rectangle.top = static_cast<short>(y);
            control->SetBounds(&rectangle, 1, 0);
            x += static_cast<short>(control->bounds[2] - control->bounds[0] + 1) + CommandButtonSpacing;
        }
        CWindow* selectionControl = static_cast<CWindow*>(
            FindChildOfClass(SelectionActionControlId, g_cUIButtonClassName));
        if (selectionControl)
            selectionControl->ModifyFlags(0, VisibleWindowFlag, 1);
    }
    else
    {
        CWindow* selectionControl = static_cast<CWindow*>(
            FindChildOfClass(SelectionActionControlId, g_cUIButtonClassName));
        if (selectionControl)
        {
            Rect16 rectangle = { selectionControl->bounds[0], selectionControl->bounds[1],
                                 selectionControl->bounds[2], selectionControl->bounds[3] };
            int dy = (static_cast<short>(bounds[3] - bounds[1] + 1)
                      - static_cast<short>(rectangle.bottom - rectangle.top + 1)) / 2;
            int dx = (static_cast<short>(bounds[2] - bounds[0] + 1)
                      - static_cast<short>(rectangle.right - rectangle.left + 1)) / 2;
            rectangle.right = static_cast<short>(rectangle.right - rectangle.left + dx + bounds[0]);
            rectangle.bottom = static_cast<short>(rectangle.bottom - rectangle.top + dy + bounds[1]);
            rectangle.left = static_cast<short>(dx + bounds[0]);
            rectangle.top = static_cast<short>(dy + bounds[1]);
            selectionControl->SetBounds(&rectangle, 1, 0);
            if (initiallyVisible)
                selectionControl->ModifyFlags(VisibleWindowFlag, 0, 1);
            else
                selectionControl->ModifyFlags(0, VisibleWindowFlag, 1);
        }
    }
    static_cast<CDesktop*>(g_uiRootWindow)->UpdateMouseHover(1);
    for (unsigned int index = 0; index != commandControlCount; ++index)
        RefreshActiveObjectHelp(commandControls[index]);
}

void CVXCmdInterface::ActivateCommandSlot(int index)
{
    stl::string failureText;
    CommandDefinition* definition = commandDefinitions[index];
    if (!definition)
        return;
    if (stl::find(availableCommandIds->begin(), availableCommandIds->end(), definition->index)
        == availableCommandIds->end())
        return;
    if (CheckUICommandConditions(definition, &failureText))
    {
        CVXCmdUI* command = new CVXCmdUI;
        command->Submit(g_game->currentPlayer);
        command->commandDefinition = commandDefinitions[index];
        g_userInput->SetPendingCommand(command);
    }
}

void CVXCmdInterface::ActivateCommandByHotkey(int key)
{
    key = NormalizeHotkeyCharacter(key);
    unsigned short characters[32];
    for (unsigned int index = 0; index != commandControlCount; ++index)
    {
        CommandDefinition* definition = commandDefinitions[index];
        if (!definition || !DecodeUtf8ToUcs2(characters, 32,
            reinterpret_cast<const unsigned char*>(definition->hotkeys.c_str()), -1) || !characters[0])
            continue;
        for (unsigned short* character = characters; *character; ++character)
        {
            if (static_cast<unsigned short>(NormalizeHotkeyCharacter(*character)) != static_cast<unsigned short>(key))
                continue;
            bool accepted;
            {
                stl::string failureText;
                accepted = CheckUICommandConditions(definition, &failureText);
            }
            if (!accepted)
                return;
            CVXCmdUI* command = new CVXCmdUI;
            command->Submit(g_game->currentPlayer);
            command->commandDefinition = definition;
            g_userInput->SetPendingCommand(command);
            return;
        }
    }
}

const char* CVXUIEmptySelectionMenu::GetClassName()
{
    return g_cVXUIEmptySelectionMenuClassName;
}

void* CVXUIEmptySelectionMenu::CastTo(const char* className)
{
    if (className == g_cVXUIEmptySelectionMenuClassName)
        return this;
    return CVXInterfaceWnd::CastTo(className);
}

CVXUIEmptySelectionMenu::CVXUIEmptySelectionMenu(CWindow* parent, const char* filename)
    : CVXInterfaceWnd(parent, filename)
{
}

int CVXUIEmptySelectionMenu::Initialize()
{
    g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), kSelectionUpdateEvent);
    int initializationResult = InterfaceDialog::Initialize();
    if (initiallyVisible)
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(kSelectionControlVisible, 0, 1);
        ModifyFlags(kSelectionControlVisible, 0, 1);
        initiallyVisible = 1;
    }
    else
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(0, kSelectionControlVisible, 1);
        ModifyFlags(0, kSelectionControlVisible, 1);
        initiallyVisible = 0;
    }
    PostNotification(this, kSelectionUpdateEvent, 0, 0, updateInterval);
    if (HasEnabledGameSettingsFlag())
    {
        EnableMenuControl(this, 0x1002);
        EnableMenuControl(this, 0x1003);
        EnableMenuControl(this, 0x1005);
        EnableMenuControl(this, 0x1006);
    }
    else
    {
        CVXBasicGame* game = g_game;
        if (!game->savedGameActionsEnabled)
        {
            EnableMenuControl(this, 0x1002);
            EnableMenuControl(this, 0x1009);
            game = g_game;
        }
        bool multiplePlayers = false;
        if (game && game->CastTo(kMultiplayerGameClassName))
        {
            int playerCount = 0;
            TVXGameMultiSettings* settings = static_cast<TVXGameMultiSettings*>(g_editableGameSettings);
            for (int index = 0; index < 8; ++index)
            {
                if (settings->multiplayerOptions[index])
                    ++playerCount;
            }
            multiplePlayers = playerCount > 1;
        }
        if (multiplePlayers)
        {
            EnableMenuControl(this, 0x1003);
            EnableMenuControl(this, 0x1004);
        }
        else
        {
            EnableMenuControl(this, 0x1005);
        }
        if (g_game->game_over)
            EnableMenuControl(this, 0x1003);
    }
    return initializationResult;
}

int CVXUIEmptySelectionMenu::HandleEvent(void* event)
{
    if (!g_userInput || g_userInput->inputEnabled)
        return 0;

    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    unsigned int command = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == CommandActivated)
    {
        switch (command)
        {
        case MainMenuControl:
            SubmitControllerStateEventUnlessSuppressed();
            break;
        case NotesControl:
            ShowNotes(stl::string(kEmptyTextLiteral));
            break;
        case QuickSaveControl:
            RequestSaveGame(BuildQuicksaveFilename());
            break;
        case QuickLoadControl:
            RequestLoadGame(BuildQuicksaveFilename());
            break;
        case DiplomacyControl:
            OpenDiplomacyWindow();
            break;
        case ChatControl:
            new IngameChatWindow(g_keyboardInput->IsKeyDown(VK_CONTROL));
            break;
        case MiniMapControl:
            g_zoomMap->Toggle();
            break;
        case HelpControl:
            ShowHelp(nullptr, nullptr);
            break;
        case PartyControl:
            g_userInput->ClearSelection(1u);
            for (unsigned short objectId : g_game->party.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (object)
                    g_userInput->AddToSelection(object, 1);
            }
            break;
        }
    }
    return CVXInterfaceWnd::HandleEvent(event);
}

void CVXUIEmptySelectionMenu::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == 1 || message == 0x8001)
    {
        if (g_game)
        {
            g_game->SetHelpOverlayHiddenState(0);
        }
    }
    else if (message == 2 || message == 0x8002)
    {
        if (g_game)
        {
            g_game->SetHelpOverlayHiddenState(1);
        }
    }
    else if (message == ShowControlHelp)
    {
        CWindow* control = FindMatchingChild(argument);
        stl::string text;
        if (control)
        {
            const char* key = nullptr;
            switch (control->GetId())
            {
            case MainMenuTooltipControl: key = "MainMenuHelp"; break;
            case NotesTooltipControl: key = "NotesHelp"; break;
            case QuickSaveTooltipControl: key = "QSaveHelp"; break;
            case QuickLoadTooltipControl: key = "QLoadHelp"; break;
            case DiplomacyTooltipControl: key = "DiplomacyHelp"; break;
            case ChatTooltipControl: ReadGameplayHelpText("ChatHelp", &text); break;
            case MiniMapTooltipControl: ReadGameplayHelpText("MiniMapHelp", &text); break;
            case HelpTooltipControl: ReadGameplayHelpText("HelpHelp", &text); break;
            case PartyTooltipControl: key = "PartyHelp"; break;
            }
            if (key)
            {
                const char* entry = g_gameplayConfiguration->GetString("GamePlay", key);
                text = entry ? entry : "";
            }
            if (!text.empty() && IsInputIdle())
            {
                ShowHelp(text.c_str(), nullptr);
            }
        }
    }
    CVXInterfaceWnd::HandleInputMessage(message, argument);
}

bool ReadGameplayHelpText(const char* key, stl::string* output)
{
    const char* text = g_gameplayConfiguration->GetString("GamePlay", key);
    if (!text)
    {
        output->clear();
        return false;
    }
    *output = stl::string(text);
    return true;
}
