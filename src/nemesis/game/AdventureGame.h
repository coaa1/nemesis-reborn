#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "app/GameSession.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/Party.h"
#include "game/Unit.h"
#include "resource/HPFileSystem.h"
#include "resource/PersistStream.h"
#include "world/RandomMapSettings.h"

class CHPFS;
class CVXPartyList;
class CVXPersistStream;
class CVXUnit;
class RandomMapSettings;
class TVXBasicGameSettings;

#pragma pack(push, 2)
class CVXGameAdv : public CVXGame
{
public:
    virtual const char* ProcessGameEvent(int eventId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual const char* MountGameArchive(char* name);
    virtual int UnmountGameArchive();
    virtual const char* InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects, int unusedInterfaceOption, RandomMapSettings* randomMapSettings);
    virtual const char* SaveGameArchive(const char* filename);
    virtual const char* ImportGameSettingsFromArchive(const char* filename);
    void ApplyMapTransferState();
    void RestoreSelection(unsigned int centerView);
    virtual const char* ChangeMap(const stl::string* mapName);
    CVXGameAdv();
    ~CVXGameAdv();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* Update();
    void CapturePartyAndApplyTransfer(stl::string transferText);
    void StoreTransferTextAndRequestMap(const stl::string* mapName, stl::string transferText);
    virtual void SerializeGameState(CVXPersistStream* stream);
    void PersistCurrentAdventure(CVXPersistStream* stream);
    virtual void AddPartyUnit(CVXUnit* unit);
    virtual void RemovePartyUnit(CVXUnit* unit);
    virtual void OnPlayerJoined(int playerId);
    virtual void OnPlayerLeft(int playerId);
    virtual void OnPlayerDefeated(int playerId);

    stl::string transferDestinationName;
    CVXPartyList* mapTransferState;
    CHPFS* adventureSaveArchive;
    stl::list<stl::string> savedMapNames;
    int mapChangeMarker;
};
#pragma pack(pop)

extern const int kAdventureGameVirtualBaseOffsets[2];
extern const char kAdventureSaveGamePrefix[13];
extern unsigned int g_displayedMemoryBytes;
extern char g_fpsStatusText[];
extern bool g_showFpsStatus;
extern int g_persistenceVersion;
