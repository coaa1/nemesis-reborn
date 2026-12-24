#pragma once
#include "app/GameSession.h"
#include "game/Game.h"
#include "game/GameSettings.h"

class MultiplayerSynchronizer;
class TVXBasicGameSettings;

#pragma pack(push, 2)
class CVXGameMultiplayer : virtual public CVXGame
{
public:
    CVXGameMultiplayer();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual const char* InitializeGameResources();
    virtual const char* DestroyGameResources();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* Update();
    virtual void OnPlayerJoined(int playerId);
    virtual void OnPlayerLeft(int playerId);
    static void __stdcall QueueByte(unsigned char requestedByte);
    virtual int IsPaused();
};
#pragma pack(pop)

int IsMultiplayerSession();
void InitializeSharedEmptyUintDequeIterator();

extern MultiplayerSynchronizer* g_multiplayerSynchronizer;
