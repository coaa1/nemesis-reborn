#include "app/GameSession.h"

#include "app/Application.h"
#include "app/LaunchOptions.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardString.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ExplorerState.h"
#include "editor/MapEditorGame.h"
#include "game/AdventureGame.h"
#include "game/CommandReplay.h"
#include "game/Game.h"
#include "game/GameOptions.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/MultiplayerGame.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/SinglePlayerGame.h"
#include "graphics/CursorManager.h"
#include "graphics/VXImage.h"
#include "network/GameLocator.h"
#include "network/NetShell.h"
#include "network/TcpNetworkSession.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IniConfiguration.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/GameControlLoader.h"
#include "ui/GameMenu.h"
#include "ui/MainMenu.h"
#include "ui/MapViewportWindow.h"
#include "ui/MediaWindow.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TransportationWindow.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

#include "stl/string.h"

namespace
{
enum
{
    kInsertDiscTextControl = 0x29a,
    kDialogCancel = 0x1111,
    kNoDisplayMode = 0xffff,
    kSaveBeforeMapTest = 0,
    kContinueMapTest = 1,
    kCancelMapTest = 2
};

const int kDiscPromptTextControl = 0x29a;
const int kDiscPromptCancel = 0x1111;
const unsigned short kNoOriginalDisplayMode = 0xffff;

enum
{
    kDialogCancelled = 0x1111,
    kDiscPromptControlId = 0x29a,
    kMenuPending = -1,
    kJoinConnectionAttempts = 30,
    kJoinRequestCount = 8,
    kDefaultGameSpeed = 100000,
    kDefaultPlayerMask = 15,
    kPlayerCount = 16
};

const unsigned int kRandomPlayerChoices[] = {0, 1, 3, 2};

Logger* GetSessionLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ReportMenuLoadFailure()
{
    if (GetSessionLogger()->reportInvalidThread)
    {
        LogFormatted(GetSessionLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSessionLogger(), "failed to load menu mainframe");
    }
}

const int kMusicPollInterval = 500;
const int kEditorGameType = 2;
const int kRandomMapTeamCount = 8;
const int kMenuMusicPriority = 500;
const unsigned int kMenuMusicCategory = 1;
const unsigned int kFullSoundVolume = 100;
const int kUnpositionedSound = -1;
const int kStatisticsOpenMode = 15;

SessionGameConfiguration* GetSessionSettings()
{
    return static_cast<SessionGameConfiguration*>(static_cast<void*>(g_editableGameSettings));
}

enum
{
    TranslationErrorTextControl = 666
};

void LogSessionError(const char* message)
{
    if (GetSessionLogger()->reportInvalidThread)
    {
        LogFormatted(GetSessionLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSessionLogger(), message);
    }
}

void RegisterMapScrollCallback()
{
    if (!g_mapScrollCallbackRegistered)
    {
        g_eventDispatcher->RegisterCallback(HandleMapScrollMessage, 0);
        g_mapScrollCallbackRegistered = true;
    }
}

void UnregisterMapScrollCallback()
{
    if (g_mapScrollCallbackRegistered)
    {
        g_eventDispatcher->UnregisterCallback(HandleMapScrollMessage);
        g_mapScrollCallbackRegistered = false;
    }
}

void DeleteSession()
{
    if (g_game)
    {
        delete g_game;
        g_game = nullptr;
    }
}

void ShowSessionError(const char* message)
{
    RunModalTextDialog(g_keyboardInput, "MenuIni/TransErr.ini",
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral)),
        TranslationErrorTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
}

void PrintSessionNotification(const char* message)
{
    PrintConsoleFormatted(g_game->console, g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral).c_str());
}

void ProcessSaveRequest()
{
    g_mapViewport->UpdateMapViewportRedraw();
    if (HasConversationWindows())
        return;

    g_deferredSessionActionActive = true;
    SelectCursor("wait");
    if (g_editorMode)
    {
        if (g_game->SaveGameArchive(g_testSvgFilename.c_str()))
        {
            SelectCursor("default");
            ShowSessionError("Error saving scenario/adventure file");
        }
    }
    else
    {
        const char* error = SaveGame(g_testSvgFilename.c_str());
        if (error)
        {
            SelectCursor("default");
            ShowSessionError("Error saving game");
        }
        else
        {
            PrintSessionNotification("Game saved.");
            stl::string previewFilename = g_testSvgFilename;
            previewFilename += ".bmp";
            SaveViewportPreviewBitmap(previewFilename);
        }
    }
    SelectCursor("default");
    g_saveGameRequested = false;
    g_deferredSessionActionActive = false;
}

const char* ProcessLoadRequest(bool& aborted)
{
    g_scriptObjectLifecycleSuppressed = true;
    SelectCursor("wait");
    const char* error;
    if (g_game && g_editorMode)
    {
        error = g_game->EndGame();
        if (error)
        {
            LogSessionError("Error on game shutdown");
            SelectCursor("default");
            g_scriptObjectLifecycleSuppressed = false;
            g_loadGameRequested = false;
            return error;
        }

        error = g_game->ImportGameSettingsFromArchive(g_testSvgFilename.c_str());
        if (error)
        {
            LogSessionError("Error Loading Game");
            SelectCursor("default");
            ShowSessionError("Error loading scenario/adventure file");
            g_scriptObjectLifecycleSuppressed = false;
            g_loadGameRequested = false;
            return error;
        }
    }
    else
    {
        error = GamePersistence::LoadGame(g_testSvgFilename.c_str());
        if (error == kGameLoadAbortError && error)
        {
            DeleteSession();
            g_loadGameRequested = false;
            g_scriptObjectLifecycleSuppressed = false;
            aborted = true;
            return nullptr;
        }

        if (!error)
        {
            PrintSessionNotification("Game loaded.");
        }
        else if (error != g_fileNotFoundError)
        {
            LogSessionError("Error Loading Game");
            SelectCursor("default");
            if (error != kGameLoadAbortError)
                ShowSessionError("Error loading game");
            g_scriptObjectLifecycleSuppressed = false;
            g_loadGameRequested = false;
            return error;
        }

        if (g_game)
            g_game->OnPlayerLeft(0);
    }

    RegisterMapScrollCallback();
    SelectCursor("default");
    g_loadGameRequested = false;
    g_scriptObjectLifecycleSuppressed = false;
    return nullptr;
}

const char* ProcessReplayRequest()
{
    SelectCursor("wait");
    const char* error = LoadCommandReplay(g_testSvgFilename.c_str());
    if (g_game)
        g_game->OnPlayerLeft(0);
    if (g_userInput)
        g_userInput->SetInputEnabled(0, 1);
    RegisterMapScrollCallback();
    SelectCursor("default");
    g_loadSavedGameRequested = false;

    if (!error)
        return nullptr;
    if (error != g_iniInvalidIntegerError)
        return error;

    LogSessionError("Error Loading demo, invalid format");
    ShowSessionError("This replay is in invalid format and cannot be loaded. "
        "It has probably been saved with a different version of the game!");
    return g_game ? nullptr : error;
}

const char* ProcessMapChangeRequest()
{
    if (HasConversationWindows())
        return nullptr;

    g_game->OnPlayerJoined(0);
    g_game->VisitDirtyRegionMask();
    SelectCursor("wait");
    const char* error = g_game->ChangeMap(&g_emptyString);
    if (error)
    {
        LogSessionError("Error changing maps");
        SelectCursor("default");
        g_mapChangeRequested = false;
        return error;
    }

    SelectCursor("default");
    g_emptyString.clear();
    g_mapChangeRequested = false;
    g_game->OnPlayerLeft(0);
    return nullptr;
}

const char* ShutDownGame()
{
    UnregisterMapScrollCallback();
    const char* error = g_game->EndGame();
    if (!error)
        error = g_game->DestroyGameResources();
    if (!error)
        DeleteSession();
    return error;
}

const char* ProcessGameSwitchRequest()
{
    if (g_editorMode)
    {
        SelectCursor("wait");
        const char* error = StartEditorMapTest();
        SelectCursor("default");
        g_gameSwitchRequested = false;
        if (error)
            return error;
        g_gameSwitchRequested = false;
        return nullptr;
    }

    if (!g_showScriptCompilationErrorsInConsole)
    {
        g_gameSwitchRequested = false;
        return nullptr;
    }

    SelectCursor("wait");
    const char* error = ShutDownGame();
    if (!error)
    {
        g_editorMode = true;
        g_showScriptCompilationErrorsInConsole = false;
        delete g_editableGameSettings;
        g_editableGameSettings = g_savedEditorGameSettings;
        g_savedEditorGameSettings = nullptr;
        error = CreateGameForSettings();
        if (!error)
            error = InitializeGameFromSettings();
        if (!error)
        {
            g_game->ApplyFogDisable();
            g_world->explorationMap->ExploreAll();
            RestoreToolWindowState();
        }
    }
    SelectCursor("default");
    g_gameSwitchRequested = false;
    return error;
}

const char* ProcessRestartRequest()
{
    g_restartRequested = false;
    SelectCursor("wait");
    const int savedGameActionsEnabled = g_game->savedGameActionsEnabled;
    const char* error = ShutDownGame();
    if (!error)
    {
        bool reload = false;
        if (savedGameActionsEnabled && g_fileExists(g_adventureSavePath))
        {
            const stl::string& scenarioName = g_editableGameSettings->text;
            reload = LoadGameArchiveMetadata(g_adventureSavePath) == scenarioName;
        }

        if (reload)
        {
            error = GamePersistence::LoadGame(g_adventureSavePath);
            if (g_game)
                g_game->OnPlayerLeft(0);
            RegisterMapScrollCallback();
        }
        else
        {
            error = CreateGameForSettings();
            if (!error)
                error = InitializeGameFromSettings();
        }
    }
    SelectCursor("default");
    return error;
}
}

CVXGameMultiplayer::CVXGameMultiplayer() : CVXBasicGame(), CVXGame()
{
}

void RequestSaveGame(stl::string filename)
{
    g_saveGameRequested = 1;
    g_testSvgFilename = filename;
}

void RequestLoadGame(stl::string filename)
{
    g_loadGameRequested = 1;
    g_testSvgFilename = filename;
}

void RequestLoadSavedGame(stl::string filename)
{
    g_loadSavedGameRequested = 1;
    g_testSvgFilename = filename;
}

void RequestMapChange(stl::string mapName)
{
    CloseTransportationWindow();
    g_mapChangeRequested = 1;
    g_emptyString = mapName;
}

void RequestGameSwitch()
{
    g_gameSwitchRequested = 1;
}

// Compiler gap: not proven equal to the original (different: 0 of 263 trials agree. First difference: call #2 to 006ec890: stack argument 2 is 0x100 in the original, 0x5 in the rebuilt). The game runs the original machine code for this function.
const char* InitializeGameFromSettings()
{
    SelectCursor("default");
    bool accepted = true;
    g_eventDispatcher->RegisterCallback(RestoreDisplayAndExitOnMatchingEvent, 0);
    int present = CheckCdRomFileExists();
    while (!present)
    {
        bool cancelled;
        {
            stl::string message = g_gameLocalization->TranslateNoteText(
                stl::string("Please insert the Celtic Kings - Rage of War CD!"),
                stl::string(kEmptyTextLiteral));
            cancelled = RunModalTextDialog(g_keyboardInput, "MenuIni/Multi.ini",
                GetTranslatedStringData(message), kDiscPromptTextControl, 0,
                kSharedDialogArgumentBlock, 0) == kDiscPromptCancel;
        }
        if (cancelled)
        {
            if (g_originalDisplayMode != kNoOriginalDisplayMode)
            {
                g_keyboardInput->ApplyEnumeratedDisplayMode(g_originalDisplayMode);
            }
            accepted = false;
            break;
        }
        present = CheckCdRomFileExists();
    }
    g_eventDispatcher->UnregisterCallback(RestoreDisplayAndExitOnMatchingEvent);
    if (!accepted)
    {
        return kSessionCancellationResult;
    }
    SelectCursor("wait");
    if (!g_editableGameSettings)
    {
        return g_variantSelectionError;
    }
    const char* error = g_game->InitializeGameResources();
    if (error)
    {
        return error;
    }
    while (g_splashWindow)
    {
        if (!g_keyboardInput->ProcessEvents())
        {
            break;
        }
    }
    error = g_game->InitializeGameFromSettings(g_editableGameSettings);
    if (error)
    {
        return error;
    }
    g_game->OnPlayerLeft(0);
    if (!g_mapScrollCallbackRegistered)
    {
        g_eventDispatcher->RegisterCallback(HandleMapScrollMessage, 0);
        g_mapScrollCallbackRegistered = 1;
    }
    return 0;
}

const char* CreateGameForSettings()
{
    if (g_editorMode)
    {
        g_game = new MapEditorGame;
        return nullptr;
    }
    if (!g_editableGameSettings)
    {
        if (GetSessionLogger()->reportInvalidThread)
        {
            LogFormatted(GetSessionLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetSessionLogger(), "Invalid game settings");
        }
        return g_variantSelectionError;
    }
    CObject* settings = g_editableGameSettings;
    if (settings && settings->CastTo(kMultiplayerSettingsClassToken))
    {
        g_game = new CVXGameMultiplayer;
        return nullptr;
    }
    settings = g_editableGameSettings;
    if (settings && settings->CastTo(kDerivedExtendedConfigurationTypeToken))
    {
        g_game = new CVXGameSingle;
        return nullptr;
    }
    settings = g_editableGameSettings;
    if (settings && settings->CastTo(kAlternateExtendedConfigurationTypeToken))
    {
        g_game = new CVXGameAdv;
        return nullptr;
    }
    if (GetSessionLogger()->reportInvalidThread)
    {
        LogFormatted(GetSessionLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSessionLogger(), "Unrecognized type of game settings");
    }
    return g_variantSelectionError;
}

const char* StartEditorMapTest()
{
    if (!g_editorMode)
    {
        return g_variantSelectionError;
    }

    stl::string mapArchive;
    stl::string startMap;
    if (!g_game)
    {
        return g_variantSelectionError;
    }
    MapEditorGame* editor = static_cast<MapEditorGame*>(g_game->CastTo(g_cvxBasicGameClassName));
    if (!editor)
    {
        return g_variantSelectionError;
    }

    int choice = kContinueMapTest;
    if (IsEditorModified())
    {
        SelectCursor("default");
        choice = RunEditorYesNoCancelDialog(
            "Before testing, the map must be saved. Do you want to save the map?");
        SelectCursor("wait");
    }
    if (choice == kCancelMapTest)
    {
        return 0;
    }
    if (choice == kSaveBeforeMapTest)
    {
        g_game->SaveGameArchive(g_game->archiveName.c_str());
    }

    CaptureToolWindowState();
    editor->SaveCurrentGameFiles();
    mapArchive = editor->archiveName;
    startMap = editor->noteMapKey.c_str();
    editor->ExportGameSettings(g_editableGameSettings);
    g_savedEditorGameSettings = g_editableGameSettings;

    if (g_mapScrollCallbackRegistered)
    {
        g_eventDispatcher->UnregisterCallback(HandleMapScrollMessage);
        g_mapScrollCallbackRegistered = 0;
    }

    const char* error = g_game->EndGame();
    if (error)
    {
        return error;
    }
    error = g_game->DestroyGameResources();
    if (error)
    {
        return error;
    }
    delete g_game;
    g_game = 0;
    g_editorMode = 0;
    g_showScriptCompilationErrorsInConsole = 1;

    TVXBasicGameSettings* settings;
    error = CreateGameSettingsFromArchive(mapArchive.c_str(), &settings, 0, 0);
    if (error)
    {
        return error;
    }
    settings->text = mapArchive;
    settings->scenario.startMap = startMap;
    g_editableGameSettings = settings;

    error = CreateGameForSettings();
    if (error)
    {
        return error;
    }
    return InitializeGameFromSettings();
}

const char* RunDefaultGame()
{
    g_saveMinimapBitmap = 1;
    g_editableGameSettings = new SessionGameConfiguration(true);
    stl::string filename = g_batchRunLogPath + "default.ss";
    CVXPersistStreamLoad stream;
    stream.Open(filename.c_str());
    CVXPersistent* serializableSettings = g_editableGameSettings;
    serializableSettings->Persist(&stream);
    stream.Close();
    srand(g_keyboardInput->GetEventStamp());
    g_editableGameSettings->gameSpeed = kDefaultGameSpeed;
    g_editableGameSettings->fogOfWar = 0;
    g_editableGameSettings->exploration = 0;
    g_editableGameSettings->players[0].control = 1;
    g_editableGameSettings->players[0].ai = g_editableGameSettings->players[1].ai;
    g_editableGameSettings->players[0].controlFlags = g_editableGameSettings->players[1].controlFlags;
    CObject* persistentSettings = g_editableGameSettings;
    TVXGameSettings* settings = persistentSettings
        ? static_cast<TVXGameSettings*>(persistentSettings->CastTo(kExtendedConfigurationTypeToken)) : nullptr;
    if (settings)
    {
        settings->normalSeed = rand();
        settings->syncSeed = rand();
        settings->scenario.startPlayer = kDefaultPlayerMask;
    }
    for (int player = 0; player < kPlayerCount; ++player)
    {
        unsigned int randomValue = static_cast<unsigned int>(rand());
        g_editableGameSettings->players[player].race = kRandomPlayerChoices[(randomValue >> 2) & 3];
    }
    const char* error = CreateGameForSettings();
    if (!error)
    {
        error = RunGameSession();
    }
    return error;
}

void WriteGameStatistics()
{
    stl::string path = g_batchRunLogPath + g_sessionOutputStem + ".stats";
    CFile* file = g_openFile(path.c_str(), kStatisticsOpenMode, nullptr);
    if (!file)
        return;

    const char* states[] = {"plNone", "plPlay", "plDead", "plWin"};
    char text[1024];
    for (int player = 0; player < kPlayerCount; ++player)
    {
        unsigned int state = g_game->players[player].status;
        unsigned int team = player < kRandomMapTeamCount ? GetSessionSettings()->randomMap.teams[player]
            : GetSessionSettings()->randomMap.races[player - kRandomMapTeamCount];
        unsigned int race = GetSessionSettings()->players[player].race;
        const char* raceName = GetRaceName(race);
        sprintf(text, "Player %d, race %s, team %d, state %s\n", player, raceName, team, states[state]);
        file->Write(text, strlen(text), nullptr);
    }
    sprintf(text, "\nGame Tick: %u\n", g_game->gameTime.tickCount);
    file->Write(text, strlen(text), nullptr);
    delete file;
}

bool RunMainMenu(unsigned int* destination)
{
    char musicName[256];
    for (;;)
    {
        g_menuRestartRequested = 0;
        g_menuFrame = new CVXUIMenuFrame(destination);
        const char* loadError = g_menuFrame->LoadFromFile("menuini/menuback.ini", nullptr, nullptr,
            kSharedDialogArgumentBlock);
        g_menuButtonFlagOverrideEnabled = 1;
        if (loadError)
            ReportMenuLoadFailure();
        g_menuFrame->Initialize();
        g_menuFrame->RequestMenuChange(new CVXUIMainMenu);

        int musicCountdown = 0;
        while (g_menuFrame->completionStatus == kMenuPending && !g_menuRestartRequested)
        {
            PollGlobalSocketShellEvents();
            if (musicCountdown == 0)
            {
                musicCountdown = kMusicPollInterval;
                if (static_cast<short>(g_soundManager->CountOccupiedSoundEntriesByType(kMenuMusicCategory)) == 0)
                {
                    g_gameplayConfiguration->ReadString("GamePlay", "PregameUIMusic", musicName, sizeof(musicName));
                    g_soundManager->PlaySound(musicName, kMenuMusicPriority, kMenuMusicCategory,
                        kUnpositionedSound, kUnpositionedSound, 0, kFullSoundVolume);
                }
            }
            --musicCountdown;
            if (!g_keyboardInput->ProcessEvents())
            {
                g_menuFrame->Invalidate(nullptr, 1);
                if (g_menuFrame)
                {
                    delete g_menuFrame;
                    g_menuFrame = nullptr;
                }
                return false;
            }
        }

        bool accepted = g_menuFrame->completionStatus != 0;
        g_menuFrame->Invalidate(nullptr, 1);
        g_keyboardInput->ProcessEvents();
        if (g_menuFrame)
        {
            delete g_menuFrame;
            g_menuFrame = nullptr;
        }
        if (!g_menuRestartRequested)
            return accepted;
    }
}

bool LoadEditorGameSettings(TVXBasicGameSettings** destination)
{
    const char* error = g_variantSelectionError;
    char lastMap[512] = {kEmptyTextLiteral[0]};
    IniFile* settings = new IniFile(32, 128, g_memoryPointerPool, 0);
    IniConfiguration* configuration = static_cast<IniConfiguration*>(static_cast<void*>(settings));
    settings->LoadFromFile("Settings.ini");
    configuration->ReadString("Editor", "LastMap", lastMap, sizeof(lastMap));
    if (lastMap[0])
    {
        error = CreateGameSettingsFromArchive(lastMap, destination, kEditorGameType, nullptr);
        if (error)
        {
            configuration->SetString("Editor", "LastMap", kEmptyTextLiteral);
            configuration->SaveToFile("Settings.ini");
        }
    }
    delete settings;

    if (error && CreateGameSettingsFromArchive("packs/emptyscn", destination, kEditorGameType, nullptr))
    {
        if (GetSessionLogger()->reportInvalidThread)
        {
            LogFormatted(GetSessionLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetSessionLogger(), "Error loading editor : import game settings");
        }
        return false;
    }
    return true;
}

bool RunDirectMultiplayerMenu(TVXBasicGameSettings** destination, LaunchOptions* options)
{
    g_menuFrame = new CVXUIMenuFrame(reinterpret_cast<unsigned int*>(destination));
    const char* loadError = g_menuFrame->LoadFromFile("menuini/menuback.ini", nullptr, nullptr,
        kSharedDialogArgumentBlock);
    g_menuButtonFlagOverrideEnabled = 1;
    if (loadError)
    {
        ReportMenuLoadFailure();
    }
    g_menuFrame->Initialize();
    TcpAddressRetryTask* retryTask = nullptr;
    if (!options->networkMode)
    {
        HostMultiplayerGame(options->ipAddresses, options->addressCount);
        retryTask = new TcpAddressRetryTask(options->ipAddresses, options->addressCount, g_gameDiscoveryPort);
        retryTask->Start();
    }
    else
    {
        JoinMultiplayerGameByAddress(options->ipAddresses[0], kJoinConnectionAttempts, kJoinRequestCount);
    }
    while (g_keyboardInput->ProcessEvents())
    {
        if (g_menuFrame->completionStatus != kMenuPending)
        {
            break;
        }
        PollGlobalSocketShellEvents();
    }
    delete retryTask;
    bool accepted = g_menuFrame->completionStatus != 0;
    if (g_menuFrame)
    {
        delete g_menuFrame;
        g_menuFrame = nullptr;
    }
    return accepted;
}

const char* RunGameSession()
{
    if (!g_loadGameRequested && !g_loadSavedGameRequested)
    {
        SelectCursor("wait");
        const char* error = InitializeGameFromSettings();
        SelectCursor("default");
        if (error)
            return error;
    }

    if (g_editorMode)
        g_soundManager->StopAllSoundSlots();

    while (g_keyboardInput->ProcessEvents())
    {
        const char* error = nullptr;
        if (g_saveGameRequested)
        {
            ProcessSaveRequest();
        }
        else if (g_loadGameRequested)
        {
            bool aborted = false;
            error = ProcessLoadRequest(aborted);
            if (aborted)
                return nullptr;
        }
        else if (g_loadSavedGameRequested)
        {
            error = ProcessReplayRequest();
        }
        else if (g_mapChangeRequested)
        {
            error = ProcessMapChangeRequest();
        }
        else if (g_gameSwitchRequested)
        {
            error = ProcessGameSwitchRequest();
        }
        else if (g_restartRequested)
        {
            error = ProcessRestartRequest();
        }
        else if (g_desyncDetected)
        {
            g_desyncDetected = false;
            break;
        }
        if (error)
            return error;

        if (g_saveMinimapBitmap && g_game->game_over)
        {
            WriteGameStatistics();
            break;
        }

        error = g_game->Update();
        if (error)
        {
            LogSessionError("An error occured during play");
            return error;
        }
    }

    SelectCursor("wait");
    const char* error = ShutDownGame();
    SelectCursor("default");
    return error;
}
