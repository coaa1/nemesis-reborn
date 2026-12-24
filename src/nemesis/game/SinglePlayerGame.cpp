#include "game/SinglePlayerGame.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/AdventureGame.h"
#include "game/CommandPump.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/GameMenu.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/Path.h"
#include "world/World.h"

namespace
{
const unsigned int kStatisticsIntervalMilliseconds = 1000;
const unsigned int kFrameRateScale = 100;
const int kCommandTickMilliseconds = 150;
const int kPlayerStatisticsState = 1;
}

const char* CVXGameSingle::GetClassName()
{
    return kSingleGameClassName;
}

void* CVXGameSingle::CastTo(const char* className)
{
    if (className == kSingleGameClassName)
        return this;

    CVXGame* game = this;
    if (className == g_cvxGameClassName)
        return game;

    CVXBasicGame* basicGame = game;
    if (className == g_cvxBasicGameClassName)
        return basicGame;

    return basicGame->CObject::CastTo(className);
}

CVXGameSingle::CVXGameSingle() : CVXGame(nullptr)
{
}

const char* CVXGameSingle::InitializeGameResources()
{
    return CVXBasicGame::InitializeGameResources();
}

const char* CVXGameSingle::DestroyGameResources()
{
    return CVXBasicGame::DestroyGameResources();
}

const char* CVXGameSingle::InitializeGameFromSettings(TVXBasicGameSettings* settings)
{
    CObject* object = settings;
    if (object)
    {
        object->CastTo(kDerivedExtendedConfigurationTypeToken);
    }
    const char* error = CVXGame::InitializeGameFromSettings(settings);
    if (!error && !settings->configurationValue)
    {
        if (!settings->random)
        {
            Point32 position = currentPlayer->GetInitialCameraPosition();
            g_mapView->CenterOn(position.x, position.y, 0);
        }
        g_world->CompileVictoryConditionScript();
    }
    return error;
}

const char* CVXGameSingle::EndGame()
{
    g_viewLocked = 0;
    g_soundManager->StopAllSoundSlots();
    g_followedUnitId = 0xffff;
    ReleaseGameState();
    DestroyConversationWindows();
    if (g_globalConversations)
    {
        delete g_globalConversations;
        g_globalConversations = nullptr;
    }
    if (g_localConversations)
    {
        delete g_localConversations;
        g_localConversations = nullptr;
    }
    UnmountGameArchive();
    activeMapState = 0;
    g_uiRootWindow->ModifyFlags(0, 0x400, 0);
    return nullptr;
}

const char* CVXGameSingle::ImportGameSettingsFromArchive(const char* filename)
{
    return CVXGame::ImportGameSettingsFromArchive(filename);
}

const char* CVXGameSingle::SaveGameArchive(const char* filename)
{
    return CVXGame::SaveGameArchive(filename);
}

const char* CVXGameSingle::Update()
{
    const char* error = CVXGame::Update();
    if (error)
        return error;

    const unsigned int previousGameTime = gameTime.gameTime;
    if (HasEnabledGameSettingsFlag() && previousGameTime >= static_cast<unsigned int>(replayState.savedTime))
    {
        OnPlayerJoined(0);
        VisitDirtyRegionMask();
        g_userInput->SetInputEnabled(1, 1);
    }

    const unsigned int now = g_keyboardInput->GetEventStamp();
    gameTime.Update(now);
    if (gameTime.currentTime >= gameTime.tickEnd)
    {
        gameTime.BeginTick(kCommandTickMilliseconds, 0);
        if (!game_over)
            commandPump.Tick();
    }

    const unsigned int elapsedGameTime = gameTime.gameTime - previousGameTime;
    const int playerIndex = static_cast<int>(currentPlayer - players);
    PlayerState* player = playerIndex < 16 ? &g_game->players[playerIndex] : 0;
    PlayerGameStatistics& statistics = player->status == kPlayerStatisticsState
        ? gameStatistics.players[playerIndex] : gameStatistics.fallbackStatistics;
    statistics.duration += elapsedGameTime;

    if (now > lastprinttime + kStatisticsIntervalMilliseconds)
    {
        const unsigned int interval = now - lastprinttime;
        FPS = (frame * kFrameRateScale * kStatisticsIntervalMilliseconds
            - lastprintframe * kFrameRateScale * kStatisticsIntervalMilliseconds) / interval;
        const unsigned int activityRate = g_statisticsIntervalActivityCount
            * kStatisticsIntervalMilliseconds / interval;
        g_statisticsIntervalActivityCount = 0;
        sprintf(g_fpsStatusText, "F:%d.%02d M:%dK T:%d Pr:%d PF:%d A:%d",
            FPS / kFrameRateScale, FPS % kFrameRateScale, g_displayedMemoryBytes >> 10,
            gameTime.gameTimeTickEnd - gameTime.gameTimeTickStart, g_automaticProfilingActive,
            g_pathfindingRequestCount, activityRate);
        g_performanceStatisticsTextLine->SetText(g_showFpsStatus ? g_fpsStatusText : kEmptyTextLiteral);
        lastprinttime = now;
        lastprintframe = frame;
        g_pathfindingRequestCount = 0;
    }
    return 0;
}

int CVXGameSingle::SaveGameXML(char* path)
{
    return CVXGame::SaveGameXML(path);
}

void CVXGameSingle::SerializeGameState(CVXPersistStream* stream)
{
    CVXGame::SerializeGameState(stream);
}

void CVXGameSingle::OnPlayerJoined(int playerId)
{
    SetPaused(1);
}

void CVXGameSingle::OnPlayerLeft(int playerId)
{
    SetPaused(0);
}

void CVXGameSingle::OnPlayerDefeated(int playerId)
{
    SetPaused(!IsPaused());
}
