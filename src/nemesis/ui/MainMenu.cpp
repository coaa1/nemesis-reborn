#include "ui/MainMenu.h"

#include "app/Application.h"
#include "app/UpdateChecker.h"
#include "base/Memory.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/PlayerState.h"
#include "game/ScriptObjectLists.h"
#include "graphics/VXImage.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IniConfiguration.h"
#include "resource/XmlParser.h"
#include "ui/AdventureMenu.h"
#include "ui/Button.h"
#include "ui/Credits.h"
#include "ui/Dialog.h"
#include "ui/HelpViewer.h"
#include "ui/List.h"
#include "ui/LoadGameDialog.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ProfileMenu.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "world/RandomMapGenerator.h"

#include "stl/string.h"

namespace
{
enum MainMenuControl
{
    CopyrightText = 0x1020,
    CopyrightShadow = 0x1021,
    VersionText = 0x1030,
    VersionShadow = 0x1031,
    ProfileStatisticsList = 0x2017,
    ProfileStatisticsTitle = 0x2011,
    ProfileBackdrop = 0x2010,
    SinglePlayerButton = 0x1002,
    MultiplayerButton = 0x1003,
    LoadGameButton = 0x1004,
    OptionsButton = 0x1005,
    CreditsButton = 0x1006,
    QuitButton = 0x1007,
    EditorButton = 0x1008,
    AdventureButton = 0x1009,
    SkirmishButton = 0x1010,
    ProfileButton = 0x1011,
    UpdateButton = 0x1041,
    TipText = 0x1053,
    NextTipButton = 0x1054,
    TipHelpButton = 0x1055
};

const int NoTipSelected = -1;
const unsigned int BuildComponentMask = 0xff;
const unsigned int BuildMajorShift = 16;
const unsigned int BuildMinorShift = 8;
const unsigned int DisabledWindowFlag = 0x200;
const unsigned int InitialUpdatePollNotification = 0x1934f937;
const unsigned int ControlCommandNotification = 0x12345604;
const unsigned int UpdatePollIntervalMs = 15000;
const unsigned int GameSeedMultiplier = 0x87654321;

bool TipHasHelp(const MenuHelpLinksXmlReader* tips, int index)
{
    return tips && index >= 0 && index < static_cast<int>(tips->entries.size())
        && !tips->entries[index].second.empty();
}

enum MainMenuNotification
{
    UpdatePollNotification = 0x1934f937
};

enum GameArchiveType
{
    PlayableGameArchive = 0,
    EditorGameArchive = 2
};

const unsigned int IniSectionIndexSize = 0x10;
const unsigned int IniEntryIndexSize = 0x80;
const int MessageBoxTextControl = 0x1002;
const int NoTipShownYet = -1;
const int ScenarioLoadCategory = 2;
const unsigned int MainMenuDialogMode = 1;
const unsigned int OfflineNetworkMode = 1;

// Never dereferenced: it only keeps the menu from taking commands while the load dialog is open.
LoadGameDialog* const LoadGameDialogOpen = reinterpret_cast<LoadGameDialog*>(1);

void EnableButton(CUIButton* button, bool enabled)
{
    button->ModifyFlags(enabled ? 0 : DisabledWindowFlag, enabled ? DisabledWindowFlag : 0, 1);
}

bool IsValidTip(const MenuHelpLinksXmlReader* tips, int tipIndex)
{
    return tips && tipIndex >= 0 && tipIndex < static_cast<int>(tips->entries.size());
}

// Reopens the map edited last; a map that no longer loads is forgotten.
const char* LoadLastEditedMap(TVXBasicGameSettings** gameSettings)
{
    if (!g_menuFrame || !g_menuFrame->settings)
        return g_variantSelectionError;

    IniConfiguration* configuration = g_menuFrame->settings->GetConfiguration();
    char lastMap[512] = {};
    configuration->ReadString("Editor", "LastMap", lastMap, sizeof(lastMap));
    if (!lastMap[0])
        return g_variantSelectionError;

    const char* loadError = CreateGameSettingsFromArchive(lastMap, gameSettings, EditorGameArchive, nullptr);
    if (loadError)
        configuration->SetString("Editor", "LastMap", "");
    return loadError;
}

bool StartSinglePlayerGame()
{
    g_editorMode = 0;
    TVXBasicGameSettings* gameSettings = nullptr;
    if (CreateGameSettingsFromArchive(g_singleplayerMap, &gameSettings, PlayableGameArchive, nullptr))
        return false;
    g_menuFrame->AcceptResult(gameSettings);
    return true;
}

bool StartEditor()
{
    g_editorMode = 1;
    TVXBasicGameSettings* gameSettings = nullptr;
    LoadPlayerColors();
    if (LoadLastEditedMap(&gameSettings) &&
        CreateGameSettingsFromArchive("packs/emptyscn", &gameSettings, EditorGameArchive, nullptr))
        return false;
    g_menuFrame->AcceptResult(gameSettings);
    return true;
}

void OpenSkirmishMenu()
{
    CVXUIMultiplayerGame* menu = new CVXUIMultiplayerGame(OfflineNetworkMode);
    menu->networkShell = nullptr;

    GameSettings* gameSettings = static_cast<GameSettings*>(menu->GetGameSettings());
    if (g_currentProfile)
        *gameSettings = g_currentProfile->ExportProfileGameSettings();
    else
        InitializeDefaultGameSettings(gameSettings);

    unsigned int seed = g_keyboardInput->GetEventStamp() * GameSeedMultiplier;
    static_cast<GameSettings*>(menu->GetGameSettings())->randomSeed = seed;
    g_menuFrame->RequestMenuChange(menu);
}

void ShowEditorUnavailableMessage()
{
    const stl::string translated = g_gameLocalization->TranslateNoteText(
        "The editor is only available in the full version of Nemesis of the Roman Empire.", "");
    RunModalTextDialog(g_keyboardInput, "menuini/okmsgbox.ini", GetTranslatedStringData(translated),
        MessageBoxTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
}
}

const char* CVXUIMainMenu::GetClassName()
{
    return g_cVXUIMainMenuClassName;
}

void* CVXUIMainMenu::CastTo(const char* className)
{
    if (className == g_cVXUIMainMenuClassName)
        return this;
    return CVXUIMenu::CastTo(className);
}

CVXUIMainMenu::CVXUIMainMenu()
    : CVXUIMenu(), loadGameDialog(nullptr), tips(nullptr), LastTip(NoTipSelected), allTipsShown(false)
{
}

CVXUIMainMenu::~CVXUIMainMenu()
{
    IniFile settingsFile(IniSectionIndexSize, IniEntryIndexSize, g_memoryPointerPool, 0);
    settingsFile.LoadFromFile("settings.ini");

    IniConfiguration* configuration = settingsFile.GetConfiguration();
    configuration->SetInteger("Tips", "AllShown", allTipsShown ? 1 : 0);
    configuration->SetInteger("Tips", "LastTip", LastTip);
    configuration->SaveToFile("settings.ini");
    delete tips;
}

const char* CVXUIMainMenu::LoadMenu()
{
    tips = new MenuHelpLinksXmlReader;
    if (tips)
        MapLoadParameters::ParseXmlFile(reinterpret_cast<unsigned int>("CurrentLang/tips.xml"));
    return InterfaceDialog::LoadFromFile("menuini/mainmenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

void CVXUIMainMenu::ShowNextTip()
{
    if (LastTip == NoTipShownYet)
    {
        IniFile settingsFile(IniSectionIndexSize, IniEntryIndexSize, g_memoryPointerPool, 0);
        if (!settingsFile.LoadFromFile("settings.ini"))
        {
            IniConfiguration* configuration = settingsFile.GetConfiguration();
            int allShown = 0;
            configuration->ReadInteger("Tips", "AllShown", &allShown);
            allTipsShown = allShown != 0;

            int savedTip = NoTipShownYet;
            configuration->ReadInteger("Tips", "LastTip", &savedTip);
            LastTip = savedTip;
        }
    }
    if (LastTip < NoTipShownYet)
        LastTip = NoTipShownYet;

    const unsigned int tipCount = tips ? tips->entries.size() : 0;
    if (tipCount == 0)
        return;

    if (!allTipsShown)
    {
        ++LastTip;
        if (LastTip >= static_cast<int>(tipCount))
            allTipsShown = true;
    }
    if (allTipsShown)
    {
        const int previousTip = LastTip;
        LastTip = static_cast<unsigned int>(rand()) % tipCount;
        if (LastTip == previousTip)
            LastTip = static_cast<unsigned int>(LastTip + 1) % tipCount;
    }

    CUITextW* tipText = static_cast<CUITextW*>(FindChildOfClass(TipText, g_cUITextWClassName));
    if (tipText)
        tipText->SetText(tips->entries[LastTip].first.c_str(), 1);
}

int CVXUIMainMenu::Initialize()
{
    const char* copyrightPath = g_fileExists("CurrentLang/copyrights.txt")
        ? "CurrentLang/copyrights.txt" : "data/copyrights.txt";
    char* copyrightText = LoadFileToBuffer(copyrightPath, 0, nullptr);
    if (copyrightText)
    {
        CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(CopyrightText, g_cUITextWClassName));
        if (text)
            text->SetText(copyrightText, 1);
        text = static_cast<CUITextW*>(FindChildOfClass(CopyrightShadow, g_cUITextWClassName));
        if (text)
            text->SetText(copyrightText, 1);
        GetMemoryPool()->Free(copyrightText);
    }

    char versionText[256];
    unsigned int version = g_buildNumber;
    if (version & BuildComponentMask)
        sprintf(versionText, "%d.%02d.%02d", version >> BuildMajorShift, (version >> BuildMinorShift) & BuildComponentMask, version & BuildComponentMask);
    else
        sprintf(versionText, "%d.%02d", version >> BuildMajorShift, (version >> BuildMinorShift) & BuildComponentMask);

    CUITextW* versionLabel = static_cast<CUITextW*>(FindChildOfClass(VersionText, g_cUITextWClassName));
    CUITextW* versionShadow = static_cast<CUITextW*>(FindChildOfClass(VersionShadow, g_cUITextWClassName));
    if (versionLabel)
        versionLabel->SetText(versionText, 1);
    if (versionShadow)
        versionShadow->SetText(versionText, 1);

    CUISList* statistics = static_cast<CUISList*>(FindChildOfClass(ProfileStatisticsList, g_cUISListClassName));
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(ProfileStatisticsTitle, g_cUITextWClassName));
    PopulateProfileStatistics(statistics, title, g_currentProfile);
    FindChildOfClass(ProfileBackdrop, g_cvxUIMenuBackClassName);
    CUIButton* profileButton = static_cast<CUIButton*>(FindChildOfClass(ProfileButton, g_cUIButtonClassName));
    FindChildOfClass(SinglePlayerButton, g_cUIButtonClassName);
    FindChildOfClass(AdventureButton, g_cUIButtonClassName);
    FindChildOfClass(SkirmishButton, g_cUIButtonClassName);
    FindChildOfClass(MultiplayerButton, g_cUIButtonClassName);
    FindChildOfClass(LoadGameButton, g_cUIButtonClassName);
    FindChildOfClass(EditorButton, g_cUIButtonClassName);
    FindChildOfClass(OptionsButton, g_cUIButtonClassName);
    FindChildOfClass(CreditsButton, g_cUIButtonClassName);
    FindChildOfClass(QuitButton, g_cUIButtonClassName);
    FindChildOfClass(UpdateButton, g_cUIButtonClassName);

    if (g_currentProfile->name == g_nonameString)
        profileButton->SetValue(1, 1);

    srand(g_keyboardInput->GetEventStamp());
    ShowNextTip();

    CUIButton* helpButton = static_cast<CUIButton*>(FindChildOfClass(TipHelpButton, g_cUIButtonClassName));
    if (helpButton)
    {
        bool hasHelp = TipHasHelp(tips, LastTip);
        helpButton->ModifyFlags(hasHelp ? 0 : DisabledWindowFlag, hasHelp ? DisabledWindowFlag : 0, 1);
    }
    PostNotification(this, InitialUpdatePollNotification, 0, 0, 0);
    return InterfaceDialog::Initialize();
}

int CVXUIMainMenu::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    if (notification->notificationCode == UpdatePollNotification)
    {
        PostNotification(this, UpdatePollNotification, 0, 0, UpdatePollIntervalMs);
        CUIButton* updateButton = static_cast<CUIButton*>(FindChildOfClass(UpdateButton, g_cUIButtonClassName));
        if (updateButton)
        {
            EnableButton(updateButton, IsUpdateFileAvailable());
            updateButton->SetValue(HasPendingUpdate() ? 1 : 0, 1);
        }
        return 0;
    }

    if (loadGameDialog || notification->notificationCode != ControlCommandNotification)
        return InterfaceDialog::HandleEvent(event);

    switch (notification->source->GetId())
    {
    case SinglePlayerButton:
        if (!StartSinglePlayerGame())
            return 0;
        break;

    case MultiplayerButton:
        g_menuFrame->RequestMenuChange(new CVXUIMultiplayerLobby);
        break;

    case LoadGameButton:
        ShowLoadGameDialog(ScenarioLoadCategory, MainMenuDialogMode);
        loadGameDialog = LoadGameDialogOpen;
        break;

    case OptionsButton:
        ShowOptionsDialog(MainMenuDialogMode);
        break;

    case CreditsButton:
        g_menuFrame->RequestMenuChange(new CVXUICreditsMenu);
        break;

    case QuitButton:
        g_menuFrame->Cancel();
        break;

    case EditorButton:
    {
        int isDemoVersion = 0;
        g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &isDemoVersion);
        if (isDemoVersion)
            ShowEditorUnavailableMessage();
        else if (!StartEditor())
            return 0;
        break;
    }

    case AdventureButton:
        g_menuFrame->RequestMenuChange(new CVXUIAdventureMenu);
        break;

    case SkirmishButton:
        OpenSkirmishMenu();
        break;

    case ProfileButton:
        g_menuFrame->RequestMenuChange(new CVXUIProfile);
        break;

    case UpdateButton:
    {
        CUIButton* updateButton = static_cast<CUIButton*>(FindChildOfClass(UpdateButton, g_cUIButtonClassName));
        if (updateButton)
            updateButton->SetValue(0, 1);
        ShowUpdateInformation();
        break;
    }

    case NextTipButton:
    {
        ShowNextTip();
        CUIButton* helpButton = static_cast<CUIButton*>(FindChildOfClass(TipHelpButton, g_cUIButtonClassName));
        if (helpButton)
            EnableButton(helpButton, IsValidTip(tips, LastTip) && !tips->entries[LastTip].second.empty());
        break;
    }

    case TipHelpButton:
        if (IsValidTip(tips, LastTip))
            ShowHelp(tips->entries[LastTip].second.c_str(), "gameini/Help/Help.init");
        break;
    }
    return InterfaceDialog::HandleEvent(event);
}
