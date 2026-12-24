#include "game/MultiplayerGame.h"

#include "app/GameSession.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "engine/ThreadManager.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "network/NetShell.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"

#include "stl/deque.h"

namespace
{
const unsigned char kIteratorInitialized = 1;

void SetPendingSynchronizerByte(unsigned char requestedByte)
{
    if (g_multiplayerSynchronizer)
    {
        g_multiplayerSynchronizer->hasPendingByte = true;
        g_multiplayerSynchronizer->pendingByte = requestedByte;
    }
}
}

const char* CVXGameMultiplayer::GetClassName()
{
    return kMultiplayerGameClassName;
}

void* CVXGameMultiplayer::CastTo(const char* className)
{
    if (className == kMultiplayerGameClassName)
    {
        return this;
    }

    return CVXGame::CastTo(className);
}

const char* CVXGameMultiplayer::InitializeGameResources()
{
    return CVXGame::InitializeGameResources();
}

const char* CVXGameMultiplayer::DestroyGameResources()
{
    return CVXGame::DestroyGameResources();
}

const char* CVXGameMultiplayer::InitializeGameFromSettings(TVXBasicGameSettings* settings)
{
    CObject* object = settings;
    TVXGameMultiSettings* multiplayer = object ? static_cast<TVXGameMultiSettings*>(object->CastTo(kMultiplayerSettingsClassToken)) : nullptr;
    if (const char* error = CVXGame::InitializeGameFromSettings(settings))
    {
        return error;
    }
    g_multiplayerSynchronizer = new MultiplayerSynchronizer(multiplayer->multiplayerOptions, &commandPump, g_eventDispatcher);
    if (!settings->random)
    {
        g_mapView->CenterOn(currentPlayer->startPoint.x, currentPlayer->startPoint.y, 0);
    }
    g_world->CompileVictoryConditionScript();
    ThreadManager* manager = threadManagers[0];
    manager->auxiliaryEntries = nullptr;
    manager->ownsEntries = 0;
    return nullptr;
}

const char* CVXGameMultiplayer::EndGame()
{
    if (g_multiplayerSynchronizer)
    {
        delete g_multiplayerSynchronizer;
        g_multiplayerSynchronizer = nullptr;
    }
    return CVXGame::EndGame();
}

const char* CVXGameMultiplayer::Update()
{
    if (const char* error = CVXGame::Update())
    {
        return error;
    }
    unsigned int now = g_keyboardInput->GetEventStamp();
    unsigned int before = gameTime.gameTime;
    gameTime.Update(now);
    PollGlobalSocketShellEvents();
    g_multiplayerSynchronizer->ProcessReceivedDatagrams();
    if (gameTime.currentTime >= gameTime.tickEnd)
    {
        g_multiplayerSynchronizer->HandleEvent(4, -1, -1, -1);
    }
    gameStatistics.GetActivePlayerStatistics(currentPlayer - players)->duration += gameTime.gameTime - before;
    UpdatePerformanceStatistics(now);
    return nullptr;
}

void CVXGameMultiplayer::OnPlayerJoined(int requestedByte)
{
    if (!IsPaused())
    {
        SetPendingSynchronizerByte(static_cast<unsigned char>(requestedByte));
    }
}

void CVXGameMultiplayer::OnPlayerLeft(int requestedByte)
{
    if (IsPaused())
    {
        SetPendingSynchronizerByte(static_cast<unsigned char>(requestedByte));
    }
}

void CVXGameMultiplayer::QueueByte(unsigned char requestedByte)
{
    SetPendingSynchronizerByte(requestedByte);
}

int CVXGameMultiplayer::IsPaused()
{
    return gameTime.paused;
}

int IsMultiplayerSession()
{
    if (!g_game || !g_game->CastTo(kMultiplayerGameClassName))
        return false;
    int occupiedSlots = 0;
    TVXGameMultiSettings* settings = static_cast<TVXGameMultiSettings*>(g_editableGameSettings);
    for (unsigned int slot : settings->multiplayerOptions)
    {
        if (slot != 0)
            ++occupiedSlots;
    }
    return occupiedSlots > 1;
}

void InitializeSharedEmptyUintDequeIterator()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}
