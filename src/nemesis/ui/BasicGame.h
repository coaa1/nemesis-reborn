#pragma once
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "base/RandomGenerator.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/CommandPump.h"
#include "game/CommandSubmission.h"
#include "game/GameHashes.h"
#include "game/GameSettings.h"
#include "game/GameTime.h"
#include "game/Item.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "graphics/MemoryDC.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/LocalizationMountState.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "world/MapMetadata.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/TerrainDefinition.h"

class AmbientSoundController;
class CBFHP;
class CDC;
class CFile;
class CHPFS;
class CVXCmdBase;
class CVXCmdPump;
class CVXCmdUser;
class CVXFog;
class CVXGroupQuery;
class CVXPersistStream;
class CVXPlayerBonus;
class CVXTeamStatus;
class CVXUnit;
class CVXUnitBonuses;
class CWindow;
class ClassPairValueTable;
class ConsoleTextLine;
class GameConsole;
class GameHashes;
class GameMusicController;
class GameStatistics;
class GameTime;
class ItemScriptContext;
class LocalizationMountState;
class MapEditorGame;
class MapMetadata;
struct MapStartPositionReference;
class MapViewportWindow;
class ObjectHighlightList;
class PaletteShaderCache;
class ParkMillerRandomGenerator;
class PlayerData;
class PlayerGameStatistics;
class PlayerState;
class Point16;
class Point32;
class RandomMapSettings;
class RandomMapSettlementLibrary;
class ScenarioSettings;
class ScriptObjectList;
class TVXBasicGameSettings;
class TerrainDefinition;
class ThreadManager;
class WaterstepScheduler;
class World;
class XmlTagHandler;
class ZoomMapInterface;

#pragma pack(push, 2)
// A reference view of the two separately stored map starting coordinates.
struct MapStartPositionReference
{
    MapStartPositionReference(int& horizontalValue, int& verticalValue)
        : horizontal(&horizontalValue), vertical(&verticalValue)
    {
    }
    int& GetX()
    {
        return *horizontal;
    }
    void SetX(int value)
    {
        *horizontal = value;
    }
    __declspec(property(get=GetX, put=SetX)) int x;
    int& GetY()
    {
        return *vertical;
    }
    void SetY(int value)
    {
        *vertical = value;
    }
    __declspec(property(get=GetY, put=SetY)) int y;
    operator Point32() const
    {
        return Point32(*horizontal, *vertical);
    }
    MapStartPositionReference& operator=(const Point32& point)
    {
        *horizontal = point.x;
        *vertical = point.y;
        return *this;
    }

    int* horizontal;
    int* vertical;
};

class CVXBasicGame : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual unsigned int ReadEditorWindowStoredWord();
    virtual int SaveCurrentMap();
    virtual void SerializeSimulationState(CVXPersistStream* stream);
    virtual const char* InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects, int unusedInterfaceOption, RandomMapSettings* randomMapSettings);
    virtual const char* ReleaseGameState();
    virtual const char* MountGameArchive(char* name);
    virtual int UnmountGameArchive();
    virtual int SelectMap(char* mapName);
    virtual int UnmountCurrentMap();
    virtual const char* CreateViewResources();
    virtual void DestroyViewResources();
    virtual const char* CreateGameInterface();
    virtual void DestroyGameInterface();
    virtual void SetPaused(int paused);
    virtual ~CVXBasicGame();
    virtual void EndPlayerGame(int* playerIndex, int defeated);
    virtual void OnPlayerJoined(int playerId);
    virtual void OnPlayerLeft(int playerId);
    virtual void OnPlayerDefeated(int playerId);
    virtual int IsPaused();
    virtual void VisitDirtyRegionMask();
    virtual void Resume();
    virtual int CanProcessInput();
    virtual void InvokeKeyboardInputCallback();
    virtual const char* InitializeGameResources();
    virtual const char* DestroyGameResources();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* Update();
    virtual const char* ChangeMap(const stl::string* mapName);
    virtual const char* SaveGameArchive(const char* filename);
    virtual const char* ImportGameSettingsFromArchive(const char* filename);
    virtual int SaveGameXML(char* path);
    virtual void SerializeGameState(CVXPersistStream* stream);
    virtual const char* DumpSynchronizationState(CFile* stream);
    virtual void AddPartyUnit(CVXUnit* unit);
    virtual void RemovePartyUnit(CVXUnit* unit);
    virtual void SetHelpOverlayHiddenState(int hidden);
    virtual void DarkenHelpOverlay(void* surface, const Point16* offset);
    virtual const char* ExecuteScriptCommand(char* commandText);
    static void DestroyZoomMap();
    PlayerState* GetPlayerByIndex(int index);
    static void InitializeDecorPositionOffsets();
    CVXBasicGame();
    void UpdatePerformanceStatistics(unsigned int currentTime);
    char* GetTranslatedSeasonName(char* destination);
    void SetNextSeason(unsigned int nextSeason);
    int GetDefaultSelectionCircleColor();
    unsigned int IsFogEnabled();
    void EnableFog();
    void ApplyFogDisable();
    void EnqueueLocalCommand(CVXCmdBase* command);
    unsigned int AllocateCommandId();
    void FinishLocalGame(int unused);
    void SetCurrentPlayer(int index);
    const char* ForwardScriptCommandThroughGameBase(char* commandText);
    void DestroyMultiplayerEndWindowAndForwardToBase();
    int ChangeTerrainSet(int terrainId);
    static void IgnoreOptionalNotification() {}
    PlayerGameStatistics* GetPlayerStatisticsRecords()
    {
        return playerStatistics;
    }
    unsigned int& GetCommandTime() { return gameTime.gameTime; }
    void SetCommandTime(unsigned int value) { gameTime.gameTime = value; }
    __declspec(property(get=GetCommandTime, put=SetCommandTime)) unsigned int commandTime;
    int& GetSpeed() { return gameTime.gameSpeed; }
    void SetSpeed(int value) { gameTime.gameSpeed = value; }
    __declspec(property(get=GetSpeed, put=SetSpeed)) int speed;
    unsigned int& GetInterfaceFrame() { return gameTime.tickCount; }
    void SetInterfaceFrame(unsigned int value) { gameTime.tickCount = value; }
    __declspec(property(get=GetInterfaceFrame, put=SetInterfaceFrame)) unsigned int interfaceFrame;
    unsigned int& GetScoreDisplayTime() { return gameTime.lastTime; }
    void SetScoreDisplayTime(unsigned int value) { gameTime.lastTime = value; }
    __declspec(property(get=GetScoreDisplayTime, put=SetScoreDisplayTime)) unsigned int scoreDisplayTime;
    unsigned int GetCommandTime() const { return gameTime.gameTime; }
    int GetSpeed() const { return gameTime.gameSpeed; }
    unsigned int GetInterfaceFrame() const { return gameTime.tickCount; }
    unsigned int GetScoreDisplayTime() const { return gameTime.lastTime; }
    int GetMapWidth() const { return static_cast<int>(mapLoadParameters.width); }
    void SetMapWidth(int value) { mapLoadParameters.width = value; }
    __declspec(property(get=GetMapWidth, put=SetMapWidth)) int mapWidth;
    int GetMapHeight() const { return static_cast<int>(mapLoadParameters.height); }
    void SetMapHeight(int value) { mapLoadParameters.height = value; }
    __declspec(property(get=GetMapHeight, put=SetMapHeight)) int mapHeight;
    stl::string& GetMetadata_mapName()
    {
        return mapLoadParameters.name;
    }
    void SetMetadata_mapName(const stl::string& value)
    {
        mapLoadParameters.name = value;
    }
    __declspec(property(get=GetMetadata_mapName, put=SetMetadata_mapName)) stl::string mapName;
    stl::string& GetMetadata_mapDisplayName()
    {
        return mapLoadParameters.displayName;
    }
    void SetMetadata_mapDisplayName(const stl::string& value)
    {
        mapLoadParameters.displayName = value;
    }
    __declspec(property(get=GetMetadata_mapDisplayName, put=SetMetadata_mapDisplayName)) stl::string mapDisplayName;
    stl::string& GetMetadata_mapDescription()
    {
        return mapLoadParameters.description;
    }
    void SetMetadata_mapDescription(const stl::string& value)
    {
        mapLoadParameters.description = value;
    }
    __declspec(property(get=GetMetadata_mapDescription, put=SetMetadata_mapDescription)) stl::string mapDescription;
    stl::string& GetMetadata_mapExploredArt()
    {
        return mapLoadParameters.exploredArt;
    }
    void SetMetadata_mapExploredArt(const stl::string& value)
    {
        mapLoadParameters.exploredArt = value;
    }
    __declspec(property(get=GetMetadata_mapExploredArt, put=SetMetadata_mapExploredArt)) stl::string mapExploredArt;
    int& GetMetadata_mapNoFog()
    {
        return mapLoadParameters.noFog;
    }
    void SetMetadata_mapNoFog(const int& value)
    {
        mapLoadParameters.noFog = value;
    }
    __declspec(property(get=GetMetadata_mapNoFog, put=SetMetadata_mapNoFog)) int mapNoFog;
    int& GetMetadata_mapNoExplore()
    {
        return mapLoadParameters.noExplore;
    }
    void SetMetadata_mapNoExplore(const int& value)
    {
        mapLoadParameters.noExplore = value;
    }
    __declspec(property(get=GetMetadata_mapNoExplore, put=SetMetadata_mapNoExplore)) int mapNoExplore;
    MapStartPositionReference GetMetadataPosition()
    {
        return MapStartPositionReference(mapLoadParameters.startX, mapLoadParameters.startY);
    }
    void SetMetadataPosition(const Point32& value)
    {
        mapLoadParameters.startX = value.x;
        mapLoadParameters.startY = value.y;
    }
    __declspec(property(get=GetMetadataPosition, put=SetMetadataPosition)) MapStartPositionReference initialCameraPosition;
    void EnqueueLocalCommand(CVXCmdUser* command)
    {
        EnqueueLocalCommand(reinterpret_cast<CVXCmdBase*>(command));
    }
    static void DestroyEmptyDequeIteratorAtExit()
    {
    }
    void DrawOverlay(CDC* renderer, const Point16* offset)
    {
        DarkenHelpOverlay(renderer, offset);
    }
    template<class Editor = class MapEditorGame>
    ConsoleTextLine*& GetPlacementStatusText()
    {
        return static_cast<Editor*>(this)->editorSelection;
    }
    __declspec(property(get=GetPlacementStatusText)) ConsoleTextLine* placementStatusText;
    template<class Editor = class MapEditorGame>
    ConsoleTextLine*& GetBrushStatusText()
    {
        return static_cast<Editor*>(this)->editorState;
    }
    __declspec(property(get=GetBrushStatusText)) ConsoleTextLine* brushStatusText;
    template<class Editor = class MapEditorGame>
    RandomMapSettlementLibrary*& GetTerrainSettlementLibrary()
    {
        return static_cast<Editor*>(this)->settlementLibrary;
    }
    template<class Editor = class MapEditorGame>
    void SetTerrainSettlementLibrary(RandomMapSettlementLibrary* library)
    {
        static_cast<Editor*>(this)->settlementLibrary = library;
    }
    __declspec(property(get=GetTerrainSettlementLibrary, put=SetTerrainSettlementLibrary)) RandomMapSettlementLibrary* terrainSettlementLibrary;
    template<class Editor = class MapEditorGame>
    PlayerData* GetPlayerConfigurations()
    {
        return static_cast<Editor*>(this)->editorPlayers;
    }
    __declspec(property(get=GetPlayerConfigurations)) PlayerData* playerConfigurations;
    unsigned int GetFirstScriptPlayerExplorationMask() const
    {
        return players[-1].explorationMask;
    }
    __declspec(property(get=GetFirstScriptPlayerExplorationMask)) unsigned int firstScriptPlayerExplorationMask;
    PlayerGameStatistics* GetPlayerStatisticsStorage()
    {
        return gameStatistics.players;
    }
    __declspec(property(get=GetPlayerStatisticsStorage)) PlayerGameStatistics* playerStatistics;
    TerrainDefinition* GetTerrainLayersEnd() { return terrainLayers.end(); }
    __declspec(property(get=GetTerrainLayersEnd)) TerrainDefinition* terrainLayersEnd;
    ScenarioSettings& GetScenario() { return scenario; }
    void SetStartMap(const stl::string& name) { scenario.startMap = name; }
    void SetUserInterface(unsigned int value) { scenario.userInterface = static_cast<int>(value); }
    void SetSingleOnly(unsigned int value) { scenario.singleOnly = value; }
    int GetInitialCivilization() const { return scenario.userInterface; }
    stl::string& GetAdventureName() { return scenario.name; }
    void SetAdventureName(const stl::string& value) { scenario.name = value; }
    void SetAdventureName(const char* value) { scenario.name = value; }
    __declspec(property(get=GetAdventureName, put=SetAdventureName)) stl::string adventureName;
    stl::string& GetScenarioText() { return scenario.author; }
    void SetScenarioText(const stl::string& value) { scenario.author = value; }
    void SetScenarioText(const char* value) { scenario.author = value; }
    __declspec(property(get=GetScenarioText, put=SetScenarioText)) stl::string scenarioText;
    stl::string& GetScenarioDetailText() { return scenario.description; }
    void SetScenarioDetailText(const stl::string& value) { scenario.description = value; }
    void SetScenarioDetailText(const char* value) { scenario.description = value; }
    __declspec(property(get=GetScenarioDetailText, put=SetScenarioDetailText)) stl::string scenarioDetailText;
    stl::string& GetNoteMapKey() { return scenario.lastEditedMap; }
    void SetNoteMapKey(const stl::string& value) { scenario.lastEditedMap = value; }
    void SetNoteMapKey(const char* value) { scenario.lastEditedMap = value; }
    __declspec(property(get=GetNoteMapKey, put=SetNoteMapKey)) stl::string noteMapKey;
    stl::string& GetSharedBaseTrailingWord() { return scenario.startMap; }
    void SetSharedBaseTrailingWord(const stl::string& value) { scenario.startMap = value; }
    void SetSharedBaseTrailingWord(const char* value) { scenario.startMap = value; }
    __declspec(property(get=GetSharedBaseTrailingWord, put=SetSharedBaseTrailingWord)) stl::string sharedBaseTrailingWord;
    stl::string& GetVictoryConditionScript() { return scenario.victoryCondition; }
    void SetVictoryConditionScript(const stl::string& value) { scenario.victoryCondition = value; }
    void SetVictoryConditionScript(const char* value) { scenario.victoryCondition = value; }
    __declspec(property(get=GetVictoryConditionScript, put=SetVictoryConditionScript)) stl::string victoryConditionScript;
    stl::string& GetScenarioVariant() { return scenario.victoryThreshold; }
    void SetScenarioVariant(const stl::string& value) { scenario.victoryThreshold = value; }
    void SetScenarioVariant(const char* value) { scenario.victoryThreshold = value; }
    __declspec(property(get=GetScenarioVariant, put=SetScenarioVariant)) stl::string scenarioVariant;
    int GetSavedGameActionsEnabled() const { return static_cast<int>(scenario.adventure); }
    void SetSavedGameActionsEnabled(int value) { scenario.adventure = static_cast<unsigned int>(value); }
    __declspec(property(get=GetSavedGameActionsEnabled, put=SetSavedGameActionsEnabled)) int savedGameActionsEnabled;
    int& GetInitialPlayerIndex() { return scenario.startPlayer; }
    int GetInitialPlayerIndex() const { return scenario.startPlayer; }
    void SetInitialPlayerIndex(int value) { scenario.startPlayer = value; }
    __declspec(property(get=GetInitialPlayerIndex, put=SetInitialPlayerIndex)) int initialPlayerIndex;
    int GetSeason() const { return static_cast<int>(scenario.season); }
    void SetSeason(int value) { scenario.season = static_cast<unsigned int>(value); }
    __declspec(property(get=GetSeason, put=SetSeason)) int season;
    unsigned int GetTerrainHeightEditMask() const { return static_cast<unsigned int>(scenario.userInterface); }
    void SetTerrainHeightEditMask(unsigned int value) { scenario.userInterface = static_cast<int>(value); }
    __declspec(property(get=GetTerrainHeightEditMask, put=SetTerrainHeightEditMask)) unsigned int terrainHeightEditMask;

    CHPFS* archiveDirectory;
    CBFHP* gameArchive;
    unsigned int colorize;
    unsigned int animations;
    stl::string name;
    stl::string archiveName;
    ScenarioSettings scenario;
    MapMetadata mapLoadParameters;
    stl::map<stl::string, stl::string> mapNames;
    unsigned int fogEnabled;
    unsigned int game_over;
    int speedChangesDisabled;
    unsigned int updateStartTime;
    unsigned int frame;
    unsigned int lastprintframe;
    unsigned int lastprinttime;
    unsigned int FPS;
    unsigned int seed;
    unsigned int lastcmdstarttime;
    int difficulty;
    GameStatistics gameStatistics;
    ScriptObjectList party;
    CVXCmdPump commandPump;
    GameTime gameTime;
    unsigned int activeMapState;
    unsigned int terrainLayerCount;
    stl::vector<TerrainDefinition> terrainLayers;
    stl::list<ItemScriptContext*> itemScriptContexts;
    ThreadManager* threadManagers[3];
    ParkMillerRandomGenerator randomGenerators[2];
    PlayerState* currentPlayer;
    PlayerState players[16];
    GameConsole* console;
    ConsoleTextLine* helpText;
    CVXFog* fog;
    unsigned int nextseason;
};

// Owner of two ordered integer indexes and a byte buffer.
struct PairedIndexRegistry
{
    ~PairedIndexRegistry();

    XmlTagHandler tagHandler;
    World* map;
    int nextObjectNumber;
    stl::map<unsigned int, unsigned int> primaryIndex;
    stl::map<unsigned int, unsigned int> secondaryIndex;
    CVXGroupQuery* currentObjectNumber;
    stl::vector<char> byteBuffer;
};
#pragma pack(pop)

void CreateZoomMap(CWindow* parent, int hotkey);
void ShowFlatTerrain();
int LoadDefaultDecorDefinitions();
int RefreshTerrainSetClassAndImageResources();
int GetYellowSelectionCircleColor();
int GetGreenSelectionCircleColor();
void __stdcall ReportDesync(unsigned int tick, unsigned int hash, unsigned int comparedTo);

extern const char* g_cvxBasicGameClassName;
extern const char kDiagnosticDirectory[6];
extern const char* const kGameLoadAbortError;
extern ZoomMapInterface* g_zoomMap;
extern ObjectHighlightList* g_objectHighlights;
extern unsigned int g_startupRgbColor;
extern PaletteShaderCache* g_paletteShaderCache;
extern WaterstepScheduler* g_waterstepScheduler;
extern LocalizationMountState g_localizationMountState;
extern unsigned short g_followedUnitId;
extern ConsoleTextLine* g_performanceStatisticsTextLine;
extern MapViewportWindow* g_mapViewport;
extern int g_currentTerrainId;
extern unsigned int g_statisticsIntervalActivityCount;
extern unsigned int g_inputUnlockTick;
extern GameHashes g_gameHashes;
extern unsigned int g_gameHashesThreadManagerComponent;
extern GameMusicController* g_gameMusicController;
extern ClassPairValueTable* g_bonusLibrary;
extern CVXPlayerBonus* g_playerBonus;
extern CVXTeamStatus* g_teamStatus;
extern CVXUnitBonuses* g_unitBonuses;
extern AmbientSoundController* g_ambientSoundController;
extern int g_desyncDetected;
extern int g_restartOnEndGame;
extern int g_saveMinimapBitmap;
