#pragma once
#include "app/GameSession.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class TVXBasicGameSettings;

#pragma pack(push, 2)
class CVXGameSingle : virtual public CVXGame
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXGameSingle();
    virtual const char* InitializeGameResources();
    virtual const char* DestroyGameResources();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* ImportGameSettingsFromArchive(const char* filename);
    virtual const char* SaveGameArchive(const char* filename);
    virtual const char* Update();
    virtual int SaveGameXML(char* path);
    virtual void SerializeGameState(CVXPersistStream* stream);
    virtual void OnPlayerJoined(int playerId);
    virtual void OnPlayerLeft(int playerId);
    virtual void OnPlayerDefeated(int playerId);
};
#pragma pack(pop)

extern const int kGameSecondaryVirtualBaseOffsets[2];
extern const int kGamePrimaryVirtualBaseOffsets[3];
