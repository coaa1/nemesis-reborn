#include "ui/BasicGame.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/RandomGenerator.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DecorationTool.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/MapEditorGame.h"
#include "editor/NoteProperties.h"
#include "engine/Environment.h"
#include "engine/GameMusicController.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/AdventureGame.h"
#include "game/CatapultSpotCache.h"
#include "game/CombatBonusTable.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/CommandSubmission.h"
#include "game/Formation.h"
#include "game/FormationLibrary.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/GameTime.h"
#include "game/MapNotes.h"
#include "game/NamedQuery.h"
#include "game/Party.h"
#include "game/PlayerBonus.h"
#include "game/PlayerProfile.h"
#include "game/PlayerScripts.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptNotes.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Settlement.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "game/UnitBonuses.h"
#include "game/WaitManager.h"
#include "game/Warehouse.h"
#include "game/WaterstepScheduler.h"
#include "graphics/CursorManager.h"
#include "graphics/PaletteShaderCache.h"
#include "graphics/TextImage.h"
#include "platform/NativeWindowPlatform.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/LocalizationMountState.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/AmbientSoundController.h"
#include "ui/ConversationWindow.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/GameControlLoader.h"
#include "ui/GameMenu.h"
#include "ui/InfoBar.h"
#include "ui/IngameChat.h"
#include "ui/KeyScriptBindings.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ObjectHighlight.h"
#include "ui/OptionsDialog.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/StatusVisible.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/Fog.h"
#include "world/MapFileCodec.h"
#include "world/PackedByteGrid.h"
#include "world/Path.h"
#include "world/Pathfinder.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettings.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainView.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum DesyncReportConfiguration
{
    ReportFileFlags = 0x1e
};

enum MapObjectFlags
{
    KeepHiddenWithoutFog = 0x08000000
};

Logger* GetLoggerInline()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void WriteDesyncReport(CFile* file, unsigned int tick, unsigned int hash, unsigned int comparedTo)
{
    char report[1024];
    const int length = sprintf(report, "[DESYNC]\nTick=0x%08x\nHash=0x%08x\nComparedTo=0x%08x\n",
        tick, hash, comparedTo);
    file->Write(report, length, nullptr);
    g_game->DumpSynchronizationState(file);
}

bool IsRevealedWithoutFog(CObject* object)
{
    if (!object)
    {
        return false;
    }
    const CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(object->CastTo(g_cvxVisibleObjClassName));
    return visible && !(visible->owner->dwFlags & KeepHiddenWithoutFog);
}

const int kPlayerCount = 16;
const unsigned int kPackedByteMask = 255;
const unsigned int kBytesPerGridWord = 4;
const unsigned int kHeightSamplesPerMarker = 2;
const unsigned int kFlatTerrainMarker = 11;
const int kYellowRgb555 = 0x7fe0;
const int kGreenRgb555 = 0x03e0;

unsigned int ReadHeightSample(const PackedGrid32x8& grid, unsigned int column, unsigned int row)
{
    const unsigned int word = grid.data[grid.rowStrideWords * row + column / kBytesPerGridWord];
    return (word >> ((column % kBytesPerGridWord) * 8)) & kPackedByteMask;
}

void StoreFlatTerrainMarker(PackedGrid64x8& grid, unsigned int column, unsigned int row, bool flat)
{
    const unsigned int markerColumn = column / kHeightSamplesPerMarker;
    const unsigned int markerRow = row / kHeightSamplesPerMarker;
    unsigned int& word = grid.data[grid.rowStrideWords * markerRow + markerColumn / kBytesPerGridWord];
    const unsigned int shift = (markerColumn % kBytesPerGridWord) * 8;
    word = (word & ~(kPackedByteMask << shift)) | ((flat ? kFlatTerrainMarker : 0u) << shift);
}

const int kDecorGridSide = 16;
const int kDecorSpacing = 4;
const unsigned int kStatisticsIntervalMilliseconds = 1000;
const unsigned int kFrameRateScale = 100;
const int kAlternateSelectionSeason = 3;
const int kAlternateSelectionColor = 0x2fef;
const int kDefaultSelectionColor = 0x7fff;

enum
{
    kViewportTopInset = 80,
    kViewportBottomInset = 54,
    kZoomMapFlags = 0x20,
    kStatisticsRightInset = 400,
    kStatisticsBottomInset = 40,
    kTerrainLayerCapacity = 256
};

// The three terrain layer pointers are the begin, end and capacity of the game's terrain definition vector.
stl::vector<TerrainDefinition>& TerrainLayerVector(CVXBasicGame* game)
{
    return *reinterpret_cast<stl::vector<TerrainDefinition>*>(&game->terrainLayers);
}

void LogConfigurationError(const char* message)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), message);
    }
}

void LogLocalCommandError(const char* message)
{
    if (!GetLoggerInline()->reportInvalidThread)
        return;

    LogFormatted(GetLoggerInline(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetLoggerInline(), message);
}

short InclusiveLength(int first, int last)
{
    return static_cast<short>(last - first + 1);
}

const int kConsoleLeft = 76;
const int kConsoleTop = 20;
const int kConsoleLineCapacity = 12;

enum GameInterfaceLayout
{
    ViewportTopInset = 80,
    ViewportBottomInset = 54,
    ZoomMapHotkey = 32,
    StatisticsRightInset = 400,
    StatisticsBottomInset = 40
};

enum
{
    PlayerSlotCount = 16
};

enum MapInitializationConstants
{
    DefaultSeason = 1,
    MapPlayerSlotCount = 16,
    GoldResource = 0,
    ObserverPlayerIndex = MapPlayerSlotCount - 1,
    ObserverControl = 3,
    SettlementWithoutPopulationScaling = 14,
    UnspecifiedSetting = -1,
    MinimumGameSpeed = 1,
    MaximumGameSpeed = 100000,
    PopulationPercentDivisor = 100,
    TerrainXmlBufferCapacity = 0x800,
    MapStartScriptCount = 8,
    PlayerScriptCount = MapPlayerSlotCount * MapStartScriptCount
};

int ClampGameSpeed(int speed)
{
    return stl::max<int>(MinimumGameSpeed, stl::min<int>(speed, MaximumGameSpeed));
}

const unsigned short NoUnitId = 0xffff;
const int RandomMapPlayerCount = 8;
const int LastPlayableRace = 3;
const unsigned int DumpedHandleCount = 50000;

enum RaceChoice
{
    RandomRace = 4,
    RandomRaceOutsideEditor = 5
};

// Owns a loading stream until the end of the scope.
class ScopedLoadStream
{
public:
    ScopedLoadStream() : stream(new CVXPersistStreamLoad), owned(stream != 0)
    {
    }
    ~ScopedLoadStream()
    {
        if (owned)
            delete stream;
    }
    CVXPersistStreamLoad* Get() const
    {
        return stream;
    }

private:
    ScopedLoadStream(const ScopedLoadStream&);
    ScopedLoadStream& operator=(const ScopedLoadStream&);

    CVXPersistStreamLoad* stream;
    bool owned;
};

void AbortForMissingMap(const stl::string& mapName)
{
    const int messageControlId = 666;

    SelectCursor("default");
    {
        stl::string archiveFilename = mapName + ".bfhp";
        char message[2048];
        RunModalTextDialog(g_keyboardInput, "MenuIni/TransErr.ini",
                           TranslateFormat(g_gameLocalization, message,
                                           "The map you played this game on when the game was saved (%s1) is missing "
                                           "or has been changed",
                                           archiveFilename.c_str()),
                           messageControlId, 0, kSharedDialogArgumentBlock, 0);
    }
    throw kGameLoadAbortError;
}

void LoadCurrentGameEnvironment()
{
    g_environment->entries.clear();

    ScopedLoadStream environmentStream;
    environmentStream.Get()->Open("CurrentGame/env.42");
    g_environment->Persist(environmentStream.Get());
}

bool IsRaceDrawnAtRandom(unsigned int race)
{
    return race == RandomRace || (!g_editorMode && race == RandomRaceOutsideEditor);
}

enum
{
    PlayerCount = 16,
    MissingMapTextControl = 666
};

void ValidatePlayerIndex(unsigned char playerIndex)
{
    if (playerIndex < PlayerCount)
    {
        return;
    }
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), "Invalid Player Index");
    }
    throw g_iniInvalidIntegerError;
}

void SaveFogVisibility(CVXPersistStream* stream, CVXFog* fog)
{
    unsigned int visibility = fog->visibilityFogEnabled;
    unsigned int exploration = fog->explorationFogEnabled;
    stream->SerializeUnsignedInt(&visibility, "fogvisible");
    stream->SerializeUnsignedInt(&exploration, "explvisible");
}

void LoadFogVisibility(CVXPersistStream* stream, CVXFog* fog)
{
    unsigned int visibility;
    unsigned int exploration;
    stream->SerializeUnsignedInt(&visibility, "fogvisible");
    stream->SerializeUnsignedInt(&exploration, "explvisible");
    if (visibility)
    {
        fog->EnableVisibilityFog();
    }
    else
    {
        fog->DisableVisibilityFog();
    }
    if (exploration)
    {
        fog->EnableExplorationFog();
    }
    else
    {
        fog->DisableExplorationFog();
    }
}

void AbortLoadOnMissingMap(const stl::string& archiveName)
{
    SelectCursor("default");
    {
        stl::string filename = archiveName + ".bfhp";
        char message[2048];
        char* text = TranslateFormat(g_gameLocalization, message,
            "The map you played this game on when the game was saved (%s1) is missing or has been changed",
            filename.c_str());
        RunModalTextDialog(g_keyboardInput, "MenuIni/TransErr.ini", text,
            MissingMapTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
    }
    throw kGameLoadAbortError;
}

void SerializeRandomSeed(CVXPersistStream* stream, ParkMillerRandomGenerator& generator)
{
    unsigned int seed;
    if (stream->loading == 1)
    {
        stream->SerializeInt(&seed, "seed");
        generator.SetSeed(seed);
        return;
    }
    seed = generator.GetSeed();
    stream->SerializeInt(&seed, "seed");
}

enum
{
    SerializedPlayerCount = 16,
    LoadStreamMode = 1,
    kTerrainCellCenterOffset = 32,
    kTerrainCellCoordinateShift = 6,
    kTerrainCellsPerWordShift = 2,
    kTerrainCellWithinWordMask = 3,
    kTerrainCellBits = 8,
    kWaterTerrain = 13
};

enum
{
    ActivePlayer = 1,
    DefeatedPlayer = 2,
    VictoriousPlayer = 3,
    ScriptCommandIndex = 8,
    ScriptCommandInterval = 100,
    LocalPlayerCount = 8
};

struct ScriptCommandSource
{
    explicit ScriptCommandSource(unsigned int size) : text(new char[size])
    {
    }

    ~ScriptCommandSource()
    {
        delete[] text;
    }

    char* text;
};

bool IsScriptIdentifier(const char* text)
{
    char character = *text++;
    if (!((character >= 'A' && character <= 'Z') ||
          (character >= 'a' && character <= 'z') || character == '_'))
        return false;
    for (; *text; ++text)
    {
        character = *text;
        if (!((character >= 'A' && character <= 'Z') ||
              (character >= 'a' && character <= 'z') ||
              (character >= '0' && character <= '9') || character == '_'))
            return false;
    }
    return true;
}

enum PlayerLimits
{
    EndGamePlayerSlotCount = 16,
    ActivePlayerSlotCount = 8
};

enum PlayerOutcome
{
    PlayerStillPlaying = 1,
    PlayerDefeated = 2,
    PlayerVictorious = 3
};

enum PlayerControl
{
    HumanControl = 0
};

typedef stl::vector<PlayerState*> PlayerList;

// The number of Z bins follows the part of the map view that its class declares.
PlayerState* FindPlayer(CVXBasicGame* game, int playerIndex)
{
    return playerIndex < EndGamePlayerSlotCount ? &game->players[playerIndex] : nullptr;
}

bool IsStillPlaying(const PlayerState* player)
{
    return player->status == PlayerStillPlaying;
}

bool Contains(const PlayerList& players, PlayerState* player)
{
    return stl::find(players.begin(), players.end(), player) != players.end();
}

void MarkGameOver(CVXBasicGame* game)
{
    if (game->game_over)
        return;
    g_userInput->SetPendingCommand(nullptr);
    game->game_over = 1;
}

void SetCurrentPlayerOutcome(CVXBasicGame* game, PlayerOutcome outcome)
{
    const int playerIndex = game->currentPlayer->playerIndex;
    // Players who are still in the game have their own record, the others share the common one.
    PlayerGameStatistics& statistics = IsStillPlaying(FindPlayer(g_game, playerIndex))
        ? g_game->playerStatistics[playerIndex]
        : g_game->gameStatistics;
    statistics.GetOverallScore();
    game->currentPlayer->status = outcome;
}

void ClearCurrentPlayerCommands(CVXBasicGame* game)
{
    const unsigned int objectMask = g_game->GetPlayerByIndex(game->currentPlayer->playerIndex)->playerMask;
    RectangleArea wholeMap(&g_world->bounds);
    g_world->ClearScriptObjectCommandsInRectangle(&wholeMap, &objectMask);
}

void CollectPlayersStillPlaying(PlayerList& players)
{
    for (int index = 0; index < ActivePlayerSlotCount; ++index)
    {
        PlayerState* player = g_game->GetPlayerByIndex(index);
        if (IsStillPlaying(player))
            players.push_back(player);
    }
}

bool DecideVictory(CVXBasicGame* game, const PlayerList& survivors)
{
    if (survivors.empty())
    {
        SetCurrentPlayerOutcome(game, PlayerDefeated);
        ClearCurrentPlayerCommands(game);
        return false;
    }

    PlayerList winners;
    DeclarePlayerVictory(survivors.front(), &winners);
    const bool won = Contains(winners, game->currentPlayer);
    SetCurrentPlayerOutcome(game, won ? PlayerVictorious : PlayerDefeated);
    return won;
}

void EndGameWithDefeat(CVXBasicGame* game, PlayerState* loser, bool wasPlaying)
{
    PlayerList players;
    players.push_back(loser);
    DefeatPlayers(&players);

    players.clear();
    CollectPlayersStillPlaying(players);
    if (CanPlayersWinTogether(&players))
    {
        MarkGameOver(game);
        const bool won = DecideVictory(game, players);
        if (wasPlaying)
        {
            RefreshTeamStatusDisplay();
            game->FinishLocalGame(won);
        }
    }
    else if (loser == game->currentPlayer)
    {
        MarkGameOver(game);
        SetCurrentPlayerOutcome(game, PlayerDefeated);
        if (wasPlaying)
            game->FinishLocalGame(false);
    }
}

void EndGameWithVictory(CVXBasicGame* game, PlayerState* winner, bool wasPlaying)
{
    PlayerList winners;
    MarkGameOver(game);
    DeclarePlayerVictory(winner, &winners);
    const bool won = Contains(winners, game->currentPlayer);
    if (wasPlaying)
        game->FinishLocalGame(won);
}

bool IsAnyHumanStillPlaying()
{
    for (int index = 0; index < ActivePlayerSlotCount; ++index)
    {
        const PlayerState& player = g_game->players[index];
        if (IsStillPlaying(&player) && player.control == HumanControl)
            return true;
    }
    return false;
}

void StopComputerPlayers()
{
    for (int index = 0; index < ActivePlayerSlotCount; ++index)
    {
        PlayerState& player = g_game->players[index];
        if (IsStillPlaying(&player) && player.ai)
        {
            delete player.ai;
            player.ai = nullptr;
        }
    }
}

void RefreshLayeredObjects(const MapView* mapView)
{
    for (unsigned int bin = 0; bin < mapView->zBinCount; ++bin)
    {
        for (VisibleSortNode* node = mapView->zBinLists[bin]->head; node; node = node->next)
        {
            if (node->layerIndex)
                ApplyZeroStateToUnflaggedVisibleObject(node->owner);
        }
    }
}

void RevealMap(CVXBasicGame* game)
{
    if (game->fogEnabled)
    {
        game->fog->DisableVisibilityFog();
        game->fog->DisableExplorationFog();
        g_mapView->RedrawMap();
        RefreshLayeredObjects(g_mapView);
        game->fogEnabled = 0;
    }
    g_world->explorationMap->ExploreAll();
}
}

void CreateZoomMap(CWindow* parent, int hotkey)
{
    g_zoomMapView = new ZoomMapView(parent, hotkey);
    g_zoomMap = g_zoomMapView;
}

void CVXBasicGame::DestroyZoomMap()
{
    g_zoomMap->Hide();
    delete g_zoomMapView;
    g_zoomMapView = nullptr;
    g_zoomMap = nullptr;
}

void CVXBasicGame::DarkenHelpOverlay(void* surface, const Point16* offset)
{
}

void CVXBasicGame::OnPlayerJoined(int playerId)
{
}

PlayerState* CVXBasicGame::GetPlayerByIndex(int index)
{
    return index < kPlayerCount ? &players[index] : nullptr;
}

void ShowFlatTerrain()
{
    const unsigned int columns = g_world->terrainView->heightGrid.width >> 5;
    const unsigned int rows = g_world->terrainView->heightGrid.height >> 5;
    if (columns <= 2 || rows <= 2)
        return;

    for (unsigned int row = 1; row < rows - 1; ++row)
    {
        for (unsigned int column = 1; column < columns - 1; ++column)
        {
            TerrainView& terrain = *g_world->terrainView;
            const unsigned int height = ReadHeightSample(terrain.heightGrid, column, row);
            const bool flat = height == ReadHeightSample(terrain.heightGrid, column - 1, row)
                && height == ReadHeightSample(terrain.heightGrid, column, row - 1)
                && height == ReadHeightSample(terrain.heightGrid, column - 1, row - 1);
            StoreFlatTerrainMarker(terrain.terrainGrid, column, row, flat);
        }
    }
}

void CVXBasicGame::InitializeDecorPositionOffsets()
{
    for (int row = 0; row < kDecorGridSide; ++row)
    {
        for (int column = 0; column < kDecorGridSide; ++column)
        {
            Point32& offset = g_decorPositionOffsets[row * kDecorGridSide + column];
            offset.x = column * kDecorSpacing;
            offset.y = row * kDecorSpacing;
        }
    }
}

const char* CVXBasicGame::GetClassName()
{
    return g_cvxBasicGameClassName;
}

void* CVXBasicGame::CastTo(const char* className)
{
    if (className == g_cvxBasicGameClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 3 of 12 trials agree. First difference: call #0: original calls 005840b0, rebuilt calls 0056a040 (CVXBasicGame member layout: ScenarioSettings at +0x). The game runs the original machine code for this function.
CVXBasicGame::CVXBasicGame()
{
    fogEnabled = 1;
    game_over = 1;
    g_desyncDetected = 0;
    console = nullptr;
    currentPlayer = nullptr;
    helpText = nullptr;
    fog = nullptr;
    activeMapState = 0;
    archiveDirectory = nullptr;
    gameArchive = nullptr;
    seed = 0;
    terrainLayerCount = 0;
    TerrainLayerVector(this).resize(kTerrainLayerCapacity, TerrainDefinition());
    nextseason = 0;
    g_actionShortcuts.Load("data/vxAction.xml");
    randomGenerators[1].SeedFromSystemTime();
    speedChangesDisabled = 0;
    threadManagers[0] = new ThreadManager(1000, 0x20);
    threadManagers[0]->synchronizationChecksum = &g_gameHashesThreadManagerComponent;
    threadManagers[1] = new ThreadManager(1000, 0x20);
    threadManagers[2] = new ThreadManager(1000, 0x20);
}

const char* CVXBasicGame::ChangeMap(const stl::string* mapName)
{
    return g_missingScriptValueSerializerError;
}

int LoadDefaultDecorDefinitions()
{
    return reinterpret_cast<int>(LoadDecorDefinitions("MapObjects/decors/decors.ini"));
}

int RefreshTerrainSetClassAndImageResources()
{
    g_objectClassRegistry->ClearTreeEntryFlagsAndCounters();
    ClearEntityResourceCache();
    return 0;
}

void CVXBasicGame::UpdatePerformanceStatistics(unsigned int currentTime)
{
    if (currentTime <= lastprinttime + kStatisticsIntervalMilliseconds)
    {
        return;
    }

    const unsigned int elapsed = currentTime - lastprinttime;
    FPS = (frame * kFrameRateScale * kStatisticsIntervalMilliseconds
        - lastprintframe * kFrameRateScale * kStatisticsIntervalMilliseconds) / elapsed;
    const unsigned int activityRate = g_statisticsIntervalActivityCount * kStatisticsIntervalMilliseconds / elapsed;
    g_statisticsIntervalActivityCount = 0;
    sprintf(g_fpsStatusText, "F:%d.%02d M:%dK T:%d Pr:%d PF:%d A:%d",
        FPS / kFrameRateScale, FPS % kFrameRateScale, g_displayedMemoryBytes >> 10,
        gameTime.gameTimeTickEnd - gameTime.gameTimeTickStart,
        g_automaticProfilingActive, g_pathfindingRequestCount, activityRate);
    g_performanceStatisticsTextLine->SetText(g_showFpsStatus ? g_fpsStatusText : kEmptyTextLiteral);
    lastprinttime = currentTime;
    lastprintframe = frame;
    g_pathfindingRequestCount = 0;
}

char* CVXBasicGame::GetTranslatedSeasonName(char* destination)
{
    return TranslateSeason(destination, season);
}

void CVXBasicGame::SetNextSeason(unsigned int nextSeason)
{
    nextseason = nextSeason;
}

int CVXBasicGame::GetDefaultSelectionCircleColor()
{
    return season == kAlternateSelectionSeason ? kAlternateSelectionColor : kDefaultSelectionColor;
}

int GetYellowSelectionCircleColor()
{
    return kYellowRgb555;
}

int GetGreenSelectionCircleColor()
{
    return kGreenRgb555;
}

void CVXBasicGame::SetPaused(int paused)
{
    if (game_over != 0 && HasEnabledGameSettingsFlag() == 0)
    {
        return;
    }
    if ((gameTime.paused == 0) == (paused == 0))
    {
        return;
    }

    if (paused)
    {
        gameTime.Pause();
        Resume();
    }
    else
    {
        gameTime.Resume();
        VisitDirtyRegionMask();
    }
}

int CVXBasicGame::IsPaused()
{
    return gameTime.paused;
}

void CVXBasicGame::InvokeKeyboardInputCallback()
{
    g_keyboardInput->RequestQuit();
}

unsigned int CVXBasicGame::IsFogEnabled()
{
    return fogEnabled;
}

void CVXBasicGame::EnableFog()
{
    if (fogEnabled != 0)
    {
        return;
    }
    if (mapNoFog == 0)
    {
        fog->EnableVisibilityFog();
    }
    if (mapNoExplore == 0)
    {
        fog->EnableExplorationFog();
    }
    g_mapView->SetViewport(g_mapView->viewport, 0);
    fogEnabled = 1;
}

void CVXBasicGame::ApplyFogDisable()
{
    if (!fogEnabled)
    {
        return;
    }

    fog->DisableVisibilityFog();
    fog->DisableExplorationFog();
    g_mapView->RedrawMap();

    const MapView* mapView = g_mapView;
    for (unsigned int binIndex = 0; binIndex < mapView->zBinCount; ++binIndex)
    {
        for (VisibleSortNode* node = mapView->zBinLists[binIndex]->head; node; node = node->next)
        {
            if (node->layerIndex && IsRevealedWithoutFog(node->owner))
            {
                node->owner->SetSecondaryHiddenState(0);
            }
        }
    }
    fogEnabled = false;
}

void CVXBasicGame::EnqueueLocalCommand(CVXCmdBase* command)
{
    commandPump.QueueLocalCommand(command);
}

const char* CVXBasicGame::CreateViewResources()
{
    g_mapView = new MapView();
    if (!g_mapView)
    {
        return g_outOfMemoryError;
    }

    console = new GameConsole(g_statusFont, kConsoleLeft, kConsoleTop, kConsoleLineCapacity);
    console->StartScrolling();
    if (!g_editorMode && !g_userInput->IsInputEnabled())
    {
        CreateInfoBarManager(g_statusFont);
    }
    return console ? nullptr : g_outOfMemoryError;
}

void CVXBasicGame::DestroyViewResources()
{
    if (!g_editorMode)
        DestroyInfoBarManager();

    if (console)
    {
        delete console;
        console = nullptr;
    }
    if (g_mapView)
    {
        delete g_mapView;
        g_mapView = nullptr;
    }
}

// Compiler gap: not proven equal to the original (different: 163 of 269 trials agree. First difference: call #5 to 00472880: stack argument 1 is 0x10300000 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
const char* CVXBasicGame::CreateGameInterface()
{
    Point16 topLeft(g_uiRootWindow->bounds[0], g_uiRootWindow->bounds[1]);
    Point16 bottomRight(g_uiRootWindow->bounds[2], g_uiRootWindow->bounds[3]);
    topLeft.y = static_cast<short>(topLeft.y + ViewportTopInset);
    bottomRight.y = static_cast<short>(bottomRight.y - ViewportBottomInset);
    g_mapViewport = new MapViewportWindow(g_uiRootWindow, g_mapView, topLeft, bottomRight);

    Point32 helpPosition;
    const char* error = g_gameplayConfiguration->ReadInteger("HelpText", kCoordinateXText, &helpPosition.x);
    if (error)
    {
        LogConfigurationError("Can't Read lHelpTextX from GameConfig");
        return error;
    }

    error = g_gameplayConfiguration->ReadInteger("HelpText", kCoordinateYText, &helpPosition.y);
    if (error)
    {
        LogConfigurationError("Can't Read lHelpTextY from GameConfig");
        return error;
    }

    helpText = new ConsoleTextLine(helpPosition.x, helpPosition.y, g_statusFont, 0);
    if (!helpText)
    {
        return g_outOfMemoryError;
    }

    Rect32 boundsStorage;
    const Rect32* helpBounds = helpText->GetBounds(&boundsStorage);
    const short helpLeft = static_cast<short>(helpBounds->left);
    const short helpTop = static_cast<short>(helpBounds->top);
    const short helpHeight = InclusiveLength(helpBounds->top, helpBounds->bottom);
    helpText->SetLayoutArguments(topLeft.x + helpLeft, bottomRight.y - helpHeight - helpTop, 0);

    LoadMapScrollSettings();
    CreateZoomMap(g_uiRootWindow, ZoomMapHotkey);
    if (!g_zoomMap)
    {
        return g_outOfMemoryError;
    }

    const short viewportWidth = InclusiveLength(g_mapViewport->bounds[0], g_mapViewport->bounds[2]);
    const short viewportHeight = InclusiveLength(g_mapViewport->bounds[1], g_mapViewport->bounds[3]);
    g_performanceStatisticsTextLine = new ConsoleTextLine(
        viewportWidth - StatisticsRightInset, viewportHeight - StatisticsBottomInset, g_statusFont, 0);
    return nullptr;
}

void CVXBasicGame::DestroyGameInterface()
{
    DestroyZoomMap();

    if (g_performanceStatisticsTextLine)
    {
        delete g_performanceStatisticsTextLine;
        g_performanceStatisticsTextLine = nullptr;
    }
    if (g_mapViewport)
    {
        delete g_mapViewport;
        g_mapViewport = nullptr;
    }
    if (helpText)
    {
        delete helpText;
        helpText = nullptr;
    }
}

const char* CVXBasicGame::InitializeGameResources()
{
    InitializeDecorPositionOffsets();
    InitializeExperienceThresholds();
    g_bonusLibrary = new ClassPairValueTable;
    g_formationLibrary = new FormationLibrary;
    g_userInput = new UserInput;
    g_gameNoteDefinitions = new MapNoteCollection;
    g_mapNoteDefinitions = new MapNoteCollection;
    g_activeNotes = new ActiveNoteCollection;
    g_environment = new CVXEnvironment;
    g_objectHighlights = new ObjectHighlightList;
    g_ambientSoundController = new AmbientSoundController;

    if (g_betaExpired)
        exit(0);

    const char* error = g_objectClassRegistry->Initialize("data/classes");
    if (error)
        return error;
    error = static_cast<const char*>(g_defaultItemDefinitions->LoadXml("data/items.xml"));
    if (error)
        return error;

    if (g_commandCatalog->Resolve(g_objectClassRegistry))
    {
        LogLocalCommandError("Errors while resolving CmdMaps : The game can be resumed, "
                         "but some commands may not work as expected");
    }

    error = g_bonusLibrary->LoadFromFile("data/bonus.xml");
    if (error)
        return error;
    error = g_formationLibrary->Load("data/formations.xml");
    if (error)
        return error;

    LoadScriptConfiguration("data/scdebug.xml");
    const char* compilationError = g_scriptLibrary->CompileScriptFile(
        "data/pathfinderinit.vs", "data/pathfinderinit.vs", "void", 1);
    return compilationError ? g_rleMappingError : nullptr;
}

const char* CVXBasicGame::DestroyGameResources()
{
    delete g_bonusLibrary;
    g_bonusLibrary = nullptr;
    delete g_formationLibrary;
    g_formationLibrary = nullptr;
    delete g_environment;
    g_environment = nullptr;
    delete g_userInput;
    g_userInput = nullptr;
    delete g_mapNoteDefinitions;
    g_mapNoteDefinitions = nullptr;
    delete g_gameNoteDefinitions;
    g_gameNoteDefinitions = nullptr;
    delete g_activeNotes;
    g_activeNotes = nullptr;
    ObjectHighlightList::Destroy(g_objectHighlights);
    g_objectHighlights = nullptr;
    delete g_ambientSoundController;
    g_ambientSoundController = nullptr;
    ReleaseChatResources();

    for (ThreadManager*& manager : threadManagers)
    {
        delete manager;
        manager = nullptr;
    }
    return nullptr;
}

int CVXBasicGame::SaveCurrentMap()
{
    const char* error = MapFileCodec(g_world).SaveMapGrids("CurrentMap/terrain");
    if (!error)
        error = MapFileCodec(g_world).ExportMapObjectsXmlToFile("CurrentMap/map.obj.xml");
    return reinterpret_cast<int>(error);
}

PairedIndexRegistry::~PairedIndexRegistry()
{
}

const char* CVXBasicGame::InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects,
                                     int unusedInterfaceOption, RandomMapSettings* randomMapSettings)
{
    TVXBasicGameSettings* mapSettings = g_editableGameSettings;
    if (season == 0)
    {
        season = DefaultSeason;
    }
    g_game->terrainLayerCount = 0;
    {
        XmlParseContext terrainLoader(reinterpret_cast<void*>(ParseTerrainLayer), g_memoryPointerPool, 0);
        const char* error = static_cast<const char*>(
            terrainLoader.ParseFile("data/terrains.xml", TerrainXmlBufferCapacity));
        if (error)
        {
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            if (g_logger->reportInvalidThread)
            {
                LogFormatted(g_logger, "\r\n ");
                LogFormattedWithContinuationPrefix(GetLogger(), "Error loading terrain layers\n");
            }
            return error;
        }
    }

    if (g_currentTerrainId != season)
    {
        g_objectClassRegistry->ClearTreeEntryFlagsAndCounters();
        ClearEntityResourceCache();
        g_objectClassRegistry->secondaryResolveCount = season;
        g_currentTerrainId = season;
        const char* error = LoadDecorDefinitions("MapObjects/decors/decors.ini");
        if (error)
        {
            return error;
        }
    }
    threadManagers[0]->currentTime = 0;
    threadManagers[2]->currentTime = 0;
    threadManagers[1]->currentTime = 0;

    g_gameMusicController = new GameMusicController;
    g_gameMusicController->InitializeThreads();
    g_waterstepScheduler = new WaterstepScheduler;
    g_waterstepScheduler->StartWaterstepEffects();
    InitializeWaitManager();
    g_unitBonuses = new CVXUnitBonuses;

    if (!g_editorMode)
    {
        for (unsigned int playerIndex = 0; playerIndex != MapPlayerSlotCount; ++playerIndex)
        {
            players[playerIndex].army = new CVXArmy(playerIndex);
        }
    }

    g_localizationMountState.MountLocalGameAndMapFolders(selectedMapName);
    g_customItemDefinitions->LoadXml("CurrentGame/itemsCustom.xml");
    g_commandPumpLogRing.Clear();
    g_commandExecutionHistory.Clear();

    if (mapSettings->configurationValue)
    {
        delete g_world;
        g_world = new World(mapSettings->sizeX, mapSettings->sizeY);
        g_world->LoadConversationsAndTransitionMasks();
    }
    else
    {
        g_templateNamedObjectQueryRegistry = new GroupQueryNameRegistry;
        g_namedObjectQueryRegistry = new GroupQueryNameRegistry;
        g_groupQueryNameRegistry = new GroupQueryNameRegistry;

        const char* error = reinterpret_cast<const char*>(SelectMap(selectedMapName));
        if (error)
        {
            return error;
        }
        if (mapSettings->random || !savedGameActionsEnabled)
        {
            players[ObserverPlayerIndex].control = ObserverControl;
        }

        if (mapSettings->random)
        {
            error = MapLoadParameters::ParseXmlFile("CurrentMap/map.xml");
            if (error)
            {
                return error;
            }
            if (g_world)
            {
                delete g_world;
                g_world = nullptr;
            }
            mapLoadParameters.height = randomMapSettings->mapSize;
            mapLoadParameters.width = randomMapSettings->mapSize;
            GenerateRandomMap(randomMapSettings, &g_world);
        }
        else
        {
            error = LoadCurrentMapAfterXmlParse("CurrentMap/map.xml", &mapLoadParameters, 1, initializeObjects);
            if (error)
            {
                return error;
            }
            if (!g_editorMode)
            {
                ReplaceMutableSettlements();
            }
        }
    }

    const char* error = CreateViewResources();
    if (error)
    {
        return error;
    }
    if (!mapSettings->configurationValue)
    {
        g_teamStatus = new CVXTeamStatus;
        g_teamStatus->Initialize();
    }
    g_paletteShaderCache = new PaletteShaderCache;
    if (gameTime.Initialize(g_keyboardInput->GetEventStamp()))
    {
        return g_variantSelectionError;
    }

    updateStartTime = static_cast<unsigned int>(-1);
    frame = 0;
    lastprintframe = 0;
    lastprinttime = 0;
    FPS = 0;

    fog = new CVXFog;
    fog->StartVisibilityThread();
    if (!mapSettings->configurationValue)
    {
        if (fogEnabled && !mapNoFog)
        {
            fog->EnableVisibilityFog();
        }
        else
        {
            fog->DisableVisibilityFog();
        }
        fog->EnableExplorationFog();
        if (mapNoExplore)
        {
            g_world->explorationMap->ExploreAll();
        }
    }
    if (!g_editorMode)
    {
        ResetCatapultSpotCache(g_world->settlements.size());
    }
    if (!mapSettings->configurationValue)
    {
        InitializeReferencePathfinder();
    }
    else
    {
        g_referencePathfinder = nullptr;
    }
    activeMapState = 1;

    if (!mapSettings->configurationValue)
    {
        error = CreateGameInterface();
        if (error)
        {
            return error;
        }
    }
    if (!mapSettings->configurationValue || !mapSettings->random)
    {
        for (auto position = g_world->settlements.begin(); position != g_world->settlements.end(); ++position)
        {
            CVXSettlement* settlement = *position;
            if (!settlement || settlement->player->playerIndex == SettlementWithoutPopulationScaling)
            {
                continue;
            }
            if (mapSettings->startingGold != static_cast<unsigned int>(UnspecifiedSetting)
                && settlement->goldProduction)
            {
                CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
                warehouse->resourceValues[GoldResource] = mapSettings->startingGold;
            }
            settlement = *position;
            int scaledPopulation = static_cast<int>(mapSettings->worldPopulation
                                                   * static_cast<unsigned int>(settlement->maxPopulation));
            settlement->maxPopulation = scaledPopulation / PopulationPercentDivisor;
        }
        if (!mapSettings->exploration)
        {
            g_world->explorationMap->ExploreAll();
        }
    }

    int requestedSpeed;
    if (mapSettings->gameSpeed == static_cast<unsigned int>(UnspecifiedSetting))
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "NormalSpeed", &requestedSpeed);
        gameTime.gameSpeed = ClampGameSpeed(requestedSpeed);
        g_gameplayConfiguration->ReadInteger("GamePlay", "NormalSpeed", &requestedSpeed);
    }
    else
    {
        speedChangesDisabled = 1;
        gameTime.gameSpeed = ClampGameSpeed(mapSettings->gameSpeed);
        requestedSpeed = mapSettings->gameSpeed;
    }
    g_options.SetScaledOptionPosition(requestedSpeed);

    if (!mapSettings->configurationValue)
    {
        int executionInterval;
        g_gameplayConfiguration->ReadInteger("GamePlay", "AIHelperExecutionInterval", &executionInterval);
        g_aiHelper = new CVXAIHelper(g_game->threadManagers[0], executionInterval);
        g_aiHelper->Initialize();
    }
    if (!g_editorMode)
    {
        if (mapSettings->configurationValue)
        {
            return nullptr;
        }
        InitializeAI(mapSettings);
    }
    if (!mapSettings->configurationValue)
    {
        g_playerBonus = new CVXPlayerBonus;
        g_playerBonus->InitializeMapStartScripts();
        g_playerBonus->InitializePlayerBonuses(mapSettings);
        g_playerScripts = new CVXPlayerScripts;
        g_playerScripts->Initialize();
    }
    return nullptr;
}

const char* CVXBasicGame::ReleaseGameState()
{
    delete g_playerBonus;
    g_playerBonus = nullptr;
    delete g_playerScripts;
    g_playerScripts = nullptr;
    DestroyGameInterface();
    DestroyWaitManager();
    ReleaseAI();
    delete g_aiHelper;
    g_aiHelper = nullptr;
    UnmountCurrentMap();
    UnmountLocalGameData();
    delete fog;
    fog = nullptr;
    delete g_teamStatus;
    g_teamStatus = nullptr;
    delete g_waterstepScheduler;
    g_waterstepScheduler = nullptr;
    DestroyViewResources();
    DestroyReferencePathfinder();
    delete g_paletteShaderCache;
    g_paletteShaderCache = nullptr;
    delete g_world;
    g_world = nullptr;
    delete g_unitBonuses;
    g_unitBonuses = nullptr;
    DestroyQueries();
    if (!g_editorMode)
    {
        for (PlayerState& player : players)
        {
            player.ReleaseOwnedGameStateObject();
        }
    }
    delete g_gameMusicController;
    g_gameMusicController = nullptr;
    threadManagers[0]->ClearScheduledThreads();
    threadManagers[2]->ClearScheduledThreads();
    threadManagers[1]->ClearScheduledThreads();
    activeMapState = 0;
    return nullptr;
}

const char* CVXBasicGame::InitializeGameFromSettings(TVXBasicGameSettings* settings)
{
    fogEnabled = settings->fogOfWar;
    g_viewLocked = 0;
    seed = 0;
    g_gameHashes.Reset();
    threadManagers[0]->synchronizationChecksum = &g_gameHashes.threads;
    ResetHandleRegistry();
    g_followedUnitId = NoUnitId;

    const bool loadingSavedGame = settings->IsLoadingSavedGame();
    const char* mountError = MountGameArchive(const_cast<char*>(settings->text.c_str()));
    if (mountError)
    {
        if (!loadingSavedGame)
            return mountError;
        AbortForMissingMap(settings->text);
    }

    const ScenarioSettings& scenario = settings->scenario;
    savedGameActionsEnabled = scenario.adventure;
    adventureName = scenario.name;
    scenarioText = scenario.author;
    scenarioDetailText = scenario.description;
    noteMapKey = scenario.lastEditedMap;
    SetStartMap(scenario.startMap);
    victoryConditionScript = scenario.victoryCondition;
    scenarioVariant = scenario.victoryThreshold;
    SetSingleOnly(scenario.singleOnly);
    SetUserInterface(scenario.userInterface);
    initialPlayerIndex = scenario.startPlayer;
    season = scenario.season;
    animations = settings->animateDecors;
    difficulty = settings->difficulty;

    if (g_exitAtSaveStateTransfer)
        exit(0);

    if (!loadingSavedGame)
        LoadCurrentGameEnvironment();

    ResetUsedAIPlayerNames();
    for (int i = 0; i < PlayerSlotCount; ++i)
    {
        PlayerData& configuration = settings->players[i];
        players[i].InitializeForPlayer(i);

        // Drawn for every slot, so the random sequence does not depend on the settings.
        int randomRace = randomGenerators[0].NextInt(0, LastPlayableRace);
        if (i < RandomMapPlayerCount && IsRaceDrawnAtRandom(configuration.race))
        {
            configuration.race = randomRace;
            settings->randomMap.races[i] = static_cast<unsigned char>(randomRace);
        }
        if (configuration.active && configuration.name.empty())
        {
            configuration.name = GenerateAIPlayerName(configuration.race);
        }
    }
    for (int i = 0; i < PlayerSlotCount; ++i)
        settings->players[i].ApplyToPlayer(&players[i]);

    if (!loadingSavedGame)
    {
        bool useFirstPlayer = g_showScriptCompilationErrorsInConsole && !scenario.adventure;
        currentPlayer = &players[useFirstPlayer ? 0 : scenario.startPlayer];
        if (g_userInput)
            g_userInput->InitializeInterface();
        if (GetInfoBarManager())
            GetInfoBarManager()->ReloadImages();
    }

    game_over = 0;
    g_tickLimit = 0;
    RandomMapSettings* randomMap = settings->random && !loadingSavedGame ? &settings->randomMap : 0;
    return InitializeMap(reinterpret_cast<char*>(ReadEditorWindowStoredWord()), 1, !loadingSavedGame, season,
                         randomMap);
}

const char* CVXBasicGame::EndGame()
{
    g_viewLocked = 0;
    g_soundManager->StopAllSoundSlots();
    g_followedUnitId = static_cast<unsigned short>(-1);
    ReleaseGameState();
    DestroyConversationWindows();
    delete g_globalConversations;
    g_globalConversations = nullptr;
    delete g_localConversations;
    g_localConversations = nullptr;
    UnmountGameArchive();
    activeMapState = 0;
    return nullptr;
}

const char* CVXBasicGame::DumpSynchronizationState(CFile* stream)
{
    if (const char* error = gameTime.Dump(stream))
        return error;
    if (const char* error = commandPump.DumpCommands(stream))
        return error;

    char text[1024];
    int length = sprintf(text, "\n[SEEDS]\ncmdidseed = %08x\nsyncseed = %08x\n", seed, randomGenerators[0].GetSeed());
    if (const char* error = stream->Write(text, length, 0))
        return error;
    if (const char* error = g_gameHashes.WriteReport(stream))
        return error;

    g_commandPumpLogRing.WriteTo(stream);
    length = sprintf(text, "\n[CMDEXEC]\n");
    if (const char* error = stream->Write(text, length, 0))
        return error;
    g_commandExecutionHistory.WriteTo(stream);

    for (unsigned int i = 0; i < DumpedHandleCount; ++i)
    {
        CHandleObject* object = static_cast<CHandleObject*>(g_handlePointers[i]);
        if (!object)
            continue;

        char sectionHeader[256];
        length = sprintf(sectionHeader, "\n[%s]\n", object->GetClassName());
        stream->Write(sectionHeader, length, 0);
        object->WriteDebugInfo(stream);
    }
    return 0;
}

// Compiler gap: not proven equal to the original (different: 37 of 38 trials agree. First difference: call #6: original calls 0070ab57, rebuilt calls 004054c0). The game runs the original machine code for this function.
void CVXBasicGame::SerializeGameState(CVXPersistStream* stream)
{
    if (stream->loading)
    {
        LoadFogVisibility(stream, fog);
    }
    else
    {
        SaveFogVisibility(stream, fog);
    }
    stream->SerializeObjectReference(&g_gameHashes, "hashes");
    stream->SerializeUnsignedInt(&nextseason, "nextseason");
    if (stream->loading)
    {
        {
            XmlTagScope playerTag(stream, "Player");
            unsigned char playerIndex = PlayerCount;
            stream->SerializeUChar(&playerIndex, "id");
            ValidatePlayerIndex(playerIndex);
            currentPlayer = &players[playerIndex];
        }
        const char* error;
        {
            XmlTagScope gameTag(stream, "Game");
            stream->SerializeString(&archiveName, "name");
            UnmountGameArchive();
            error = MountGameArchive(const_cast<char*>(archiveName.c_str()));
        }
        if (!error)
        {
            XmlTagScope mapTag(stream, "Map");
            stream->SerializeString(&name, "name");
            UnmountCurrentMap();
            SelectMap(const_cast<char*>(name.c_str()));
            g_localizationMountState.MountLocalGameAndMapFolders(name.c_str());
            error = MapLoadParameters::ParseXmlFile("CurrentMap/map.xml");
        }
        if (error)
        {
            AbortLoadOnMissingMap(archiveName);
        }
        InitializeWaitManager();
    }
    else
    {
        {
            XmlTagScope playerTag(stream, "Player");
            unsigned char playerIndex = static_cast<unsigned char>(currentPlayer - players);
            stream->SerializeUChar(&playerIndex, "id");
        }
        {
            XmlTagScope gameTag(stream, "Game");
            stream->SerializeString(&archiveName, "name");
        }
        {
            XmlTagScope mapTag(stream, "Map");
            stream->SerializeString(&name, "name");
        }
    }
    g_environment->Persist(stream);
    {
        XmlTagScope settingsTag(stream, "Settings");
        stream->SerializeUnsignedInt(&colorize, "colorize");
        stream->SerializeUnsignedInt(&animations, "animations");
        stream->SerializeUnsignedInt(&game_over, "game_over");
    }
    {
        XmlTagScope commandSeedTag(stream, "CmdIdSeed");
        stream->SerializeInt(&seed, "seed");
    }
    {
        XmlTagScope timeStatisticsTag(stream, "Timestats");
        stream->SerializeInt(&frame, "frame");
        stream->SerializeInt(&lastprintframe, "lastprintframe");
        stream->SerializeInt(&lastprinttime, "lastprinttime");
        lastprinttime = g_keyboardInput->GetEventStamp();
        stream->SerializeInt(&FPS, "FPS");
    }
    gameStatistics.fallbackStatistics.Serialize(stream);
    for (PlayerGameStatistics& statistics : gameStatistics.players)
    {
        statistics.Serialize(stream);
    }
    for (ParkMillerRandomGenerator& generator : randomGenerators)
    {
        SerializeRandomSeed(stream, generator);
    }
    commandPump.Serialize(stream);
    SerializeSimulationState(stream);
    stream->SerializeInt(&lastcmdstarttime, "lastcmdstarttime");
    stream->SerializeObjectReference(&party, "party");
    stream->SerializeUnsignedInt(&g_viewLocked, "viewlocked");
}

void CVXBasicGame::SerializeSimulationState(CVXPersistStream* stream)
{
    if (stream->loading == LoadStreamMode)
    {
        gameTime.Initialize(g_keyboardInput->GetEventStamp());
    }
    gameTime.Persist(stream);
    g_waitManager->Persist(stream);
    g_unitBonuses->Persist(stream);
    threadManagers[0]->Persist(stream);
    threadManagers[1]->Persist(stream);
    for (int index = 0; index < SerializedPlayerCount; ++index)
    {
        players[index].Persist(stream);
    }
    {
        XmlTagScope scope(stream, "AIHelper");
        g_aiHelper = static_cast<CVXAIHelper*>(stream->SerializeObject(g_aiHelper, "aihelper", 0));
    }
    g_world->Persist(stream);
    PersistQueryRegistries(stream);
    g_teamStatus = static_cast<CVXTeamStatus*>(stream->SerializeObject(g_teamStatus, "teamstatus", 0));
    if (stream->loading == LoadStreamMode)
    {
        g_paletteShaderCache = new PaletteShaderCache;
        g_world->terrainView->LoadTransitionMasks();
    }
    PersistFormations(stream);
    PersistScriptObjectStoreBin(stream);
    PersistAI(stream);
}

const char* CVXBasicGame::ExecuteScriptCommand(char* commandText)
{
    unsigned int length = 0;
    while (commandText[length])
        ++length;
    ScriptCommandSource source(length + 4);
    CopyString(source.text, commandText);
    if (IsScriptIdentifier(commandText))
        AppendString(source.text, "();");
    unsigned int programSize = 0;
    ScriptBytecodeHeader* program = CompileScriptWithParameterString(source.text, "void", &programSize);
    if (!program)
        return g_variantSelectionError;
    if (program->schedulingMarker)
        ScheduleScriptProgramCall(g_world, ScriptCommandIndex, program, 1, 0, ScriptCommandInterval);
    else
    {
        ::ExecuteScriptCommand(program);
        GetMemoryPool()->Free(program);
    }
    return nullptr;
}

unsigned int CVXBasicGame::AllocateCommandId()
{
    return seed++;
}

void CVXBasicGame::FinishLocalGame(int unused)
{
    if (!g_editorMode && !g_showScriptCompilationErrorsInConsole && !g_saveMinimapBitmap &&
        !CastTo(g_cvxGameAdvClassName))
    {
        const int index = static_cast<int>(currentPlayer - players);
        g_currentProfile->RecordGame(&playerStatistics[index]);
        g_currentProfile->Save(nullptr);
    }
    ConversationWindow* conversation = g_activeConversation;
    if (conversation)
    {
        conversation->FinishConversation();
        conversation->Invalidate(nullptr, 1);
        delete conversation;
    }
    g_userInput->SubmitCurrentTickControllerEvent();
    g_userInput->SubmitNextTickControllerEvent();
}

void CVXBasicGame::EndPlayerGame(int* playerIndex, int defeated)
{
    PlayerState* player = FindPlayer(this, *playerIndex);
    if (!IsStillPlaying(player))
        return;

    const bool wasPlaying = IsStillPlaying(currentPlayer);
    if (defeated)
        EndGameWithDefeat(this, player, wasPlaying);
    else
        EndGameWithVictory(this, player, wasPlaying);

    if (g_saveMinimapBitmap)
        return;

    if (!IsAnyHumanStillPlaying())
    {
        StopComputerPlayers();
        if (!savedGameActionsEnabled)
            RevealMap(this);
        g_tickLimit = g_game->gameTime.tickCount;
        if (g_restartOnEndGame)
            g_restartRequested = 1;
    }
    g_userInput->UpdateInterfaceBars();
}

void CVXBasicGame::SetCurrentPlayer(int index)
{
    currentPlayer = &players[index];
    if (g_userInput)
        g_userInput->InitializeInterface();
    if (GetInfoBarManager())
        GetInfoBarManager()->ReloadImages();
}

const char* CVXBasicGame::ForwardScriptCommandThroughGameBase(char* commandText)
{
    return CVXBasicGame::ExecuteScriptCommand(commandText);
}

CVXBasicGame::~CVXBasicGame()
{
}

void CVXBasicGame::DestroyMultiplayerEndWindowAndForwardToBase()
{
    DestroyMultiplayerEndWindow();
    CVXBasicGame::InvokeKeyboardInputCallback();
}

void __stdcall ReportDesync(unsigned int tick, unsigned int hash, unsigned int comparedTo)
{
    g_createDirectory(kDiagnosticDirectory, g_sessionOutputStem.c_str());
    const stl::string path = kDiagnosticDirectory + g_sessionOutputStem + "/desync.txt";
    const char* error;
    CFile* file = g_openFile(path.c_str(), ReportFileFlags, &error);
    if (file)
    {
        WriteDesyncReport(file, tick, hash, comparedTo);
        delete file;
        CopyFileToDebugDirectory(path.c_str());
    }

    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), "Desync detected.");
    }

    const stl::string message = g_gameLocalization->TranslateNoteText("The game instances have become inconsistent.", "");
    ShowUtf8MessageBox("DESYNC", message.c_str(), MB_OK);
    g_desyncDetected = true;
}

void CVXBasicGame::VisitDirtyRegionMask()
{
}

int CVXBasicGame::ChangeTerrainSet(int terrainId)
{
    if (season == terrainId || terrainId == 0)
        return 0;

    g_mapView->DestroyUnmarkedVisibleEntities();
    RefreshTerrainSetClassAndImageResources();
    g_paletteShaderCache->Clear();
    season = terrainId;
    g_objectClassRegistry->secondaryResolveCount = terrainId;
    g_currentTerrainId = terrainId;

    int status = reinterpret_cast<int>(LoadTerrainLayers("data/terrains.xml"));
    if (status != 0)
        return status;

    status = LoadDefaultDecorDefinitions();
    if (status != 0)
        return status;

    RebuildVisibleDecor();
    g_mapView->RedrawMap();
    return 0;
}
