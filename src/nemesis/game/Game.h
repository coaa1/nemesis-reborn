#pragma once
#include "stl/string.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "game/CFBManager.h"
#include "game/CommandReplay.h"
#include "game/GameSettings.h"
#include "resource/FileCopy.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/BasicGame.h"
#include "ui/GlobalSpellsVisible.h"
#include "world/RandomMapSettings.h"

class CBFHP;
class CFile;
class CHPFS;
class CVXCFBMan;
class CVXMapObj;
class CVXPersistStream;
class CVXPersistStreamLoad;
class CommandReplayState;
class FileCopy;
class Point16;
class RandomMapSettings;
class ScriptPersistenceContext;
class TVXBasicGameSettings;
class ViewDarkeningOverlay;

#pragma pack(push, 2)
class CVXGame : virtual public CVXBasicGame
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void OnPlayerJoined(int playerId);
    virtual void OnPlayerLeft(int playerId);
    virtual void OnPlayerDefeated(int playerId);
    virtual unsigned int ReadEditorWindowStoredWord();
    virtual const char* InitializeGameResources();
    virtual const char* DestroyGameResources();
    virtual const char* InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects, int unusedInterfaceOption, RandomMapSettings* randomMapSettings);
    virtual const char* ReleaseGameState();
    virtual void SerializeSimulationState(CVXPersistStream* stream);
    virtual void SetHelpOverlayHiddenState(int hidden);
    virtual void DarkenHelpOverlay(void* surface, const Point16* offset);
    virtual const char* CreateGameInterface();
    virtual void DestroyGameInterface();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* MountGameArchive(char* name);
    virtual int UnmountGameArchive();
    virtual int SelectMap(char* mapName);
    virtual const char* Update();
    virtual int SaveGameXML(char* path);
    virtual const char* SaveGameArchive(const char* filename);
    virtual const char* ImportGameSettingsFromArchive(const char* filename);
    virtual void SerializeGameState(CVXPersistStream* stream);
    virtual int SaveCurrentMap();
    ~CVXGame();
    CVXGame() : helpOverlay(nullptr)
    {
    }
    CVXGame(ViewDarkeningOverlay* initialHelpOverlay) : helpOverlay(initialHelpOverlay)
    {
    }

    CVXCFBMan* cfbManager;
    ViewDarkeningOverlay* helpOverlay;
    CommandReplayState replayState;
};

// Persistent root of a saved game: saving and loading run its Persist over the whole game state.
class GamePersistence : virtual public CVXPersistent
{
public:
    static const char* LoadGame(const char* filename);
    virtual void Persist(CVXPersistStream* stream);
    static const char* Load(const char* filename)
    {
        return LoadGame(filename);
    }
    ~GamePersistence()
    {
    }
};

// Owns an incremental file copy and deletes it on destruction.
struct BuildingFileCopy
{
    ~BuildingFileCopy();
    explicit BuildingFileCopy(FileCopy* value) : copy(value) {}

    FileCopy* copy;
};
#pragma pack(pop)

void InitializePersistentClassRegistry();
void DestroyPersistentClassRegistry();
const char* MountCurrentGameArchive(const char* filename, CBFHP** archiveOut, CHPFS** directoryOut, CFile** streamOut, int* fallbackOut, CFile* context);
int UnmountCurrentGameArchive(CBFHP** archiveOut, CHPFS** directoryOut, CFile** optionalStreamOut);
void InitializeGameSubsystems();
int ShutdownGameSubsystems();
bool __stdcall RunEligibleObjectInventoryCallbacks(CVXMapObj* object);
void InitializeLoadGameFilename();
void DestroyLoadGameFilename();
const char* SaveGame(const char* filename);
stl::string LoadGameArchiveMetadata(const char* filename);
void LogPlayError();

extern const int kBasicGameVirtualBasePlacement[2];
extern const int kPersistenceScopeBaseOffsets[3];
extern const int kPersistenceScopeEmbeddedBaseOffsets[2];
extern const int kPersistenceScopeEmbeddedBaseDisplacement;
extern char g_gameArchiveExtension[6];
extern const char g_currentGameMapsFolder[18];
extern stl::string g_loadGameFilename;
extern CVXPersistStreamLoad* g_gameLoadStream;
extern ScriptPersistenceContext* g_scriptPersistenceContext;
