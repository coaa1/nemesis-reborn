#include "game/GameTime.h"

#include "base/Logger.h"
#include "base/Object.h"
#include "game/CommandPump.h"
#include "game/CommandReplay.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/SelectionController.h"
#include "world/RandomMapGenerator.h"

namespace
{
const unsigned int kMillisecondsPerSecond = 1000;
const unsigned int kClockCatchUpPercent = 120;
const unsigned int kPercentScale = 100;
const unsigned int kMaximumUpdateAdvance = 200;
const unsigned int kTickResynchronizationDelay = 2000;
const unsigned int kBeginTickReturnMultiplier = 0x10624dd3;

Logger* GetTimingLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

unsigned int CalculateElapsedTickTime(unsigned int time, unsigned int start, unsigned int end,
    unsigned int duration)
{
    if (time <= start)
        return 0;
    unsigned int elapsed = ((time - start) * duration - start + end - 1u) / (end - start);
    return elapsed > duration ? duration : elapsed;
}

void SerializeTickTime(CVXPersistStream* stream, unsigned int& value, const char* tag)
{
    stream->SerializeInt(reinterpret_cast<int*>(&value), tag);
}

void AdvanceSimulationStep(GameTime& clock, CVXGame* game)
{
    ++clock.gameTime;
    g_game->threadManagers[1]->DispatchThreadsThrough(clock.gameTime);
    g_game->threadManagers[0]->DispatchThreadsThrough(clock.gameTime);
    while (HasEnabledGameSettingsFlag())
    {
        if (game->replayState.nextTickIndex >= game->replayState.tickRecords.size())
            break;
        ReplayTickRecord* record = game->replayState.GetCurrentTickRecord();
        if (clock.gameTime != record->time)
            break;
        CVXBasicGame* replayGame = static_cast<CVXBasicGame*>(static_cast<CObject*>(game));
        replayGame->commandPump.ReplayTick();
    }
}
}

GameTime::GameTime()
    : paused(0), gameSpeed(-1), lastTime(0), currentTime(0), tickStart(0), tickEnd(0),
      gameTime(0), gameTimeTickStart(0), gameTimeTickEnd(0), tickCount(0)
{
}

void GameTime::AdvanceTo(unsigned int targetTime)
{
    CVXGame* game = g_game ? static_cast<CVXGame*>(g_game->CastTo(g_cvxGameClassName)) : nullptr;
    unsigned int feedingTime = g_world->auxiliaryLists->nextTick;
    while (gameTime <= feedingTime && feedingTime < targetTime)
    {
        while (gameTime <= feedingTime)
            AdvanceSimulationStep(*this, game);
        g_world->auxiliaryLists->Advance();
        feedingTime = g_world->auxiliaryLists->nextTick;
    }
    while (gameTime < targetTime)
        AdvanceSimulationStep(*this, game);
}

const char* GameTime::Initialize(unsigned int initialTime)
{
    lastTime = initialTime;
    currentTime = initialTime;
    tickStart = initialTime;
    tickEnd = initialTime + 1u;
    const char* error = g_gameplayConfiguration->ReadInteger("VXTIME", "GameSpeed", &gameSpeed);
    if (error)
    {
        if (GetTimingLogger()->reportInvalidThread)
        {
            LogFormatted(GetTimingLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetTimingLogger(),
                "Can't read GameSpeed from GameConstants file\n");
        }
        return error;
    }
    int interval = gameSpeed / static_cast<int>(kMillisecondsPerSecond);
    gameTime = 0;
    gameTimeTickStart = 0;
    gameTimeTickEnd = interval > 1 ? interval : 1;
    paused = 1;
    return nullptr;
}

void GameTime::Pause()
{
    paused = 1;
}

void GameTime::Resume()
{
    unsigned int previousEnd = tickEnd;
    paused = 0;
    if (currentTime >= previousEnd)
    {
        tickStart += lastTime - previousEnd;
        currentTime = lastTime;
        tickEnd = lastTime;
        return;
    }
    unsigned int targetTime = lastTime;
    currentTime = targetTime;
    unsigned int elapsed = CalculateElapsedTickTime(gameTime, gameTimeTickStart, gameTimeTickEnd,
        previousEnd - tickStart);
    unsigned int shift = targetTime - tickStart - elapsed;
    tickEnd = previousEnd + shift;
    tickStart += shift;
}

void GameTime::Update(unsigned int sampledTime)
{
    unsigned int progress = (sampledTime * kClockCatchUpPercent - lastTime * kClockCatchUpPercent)
        / kPercentScale + currentTime;
    unsigned int limit = currentTime + kMaximumUpdateAdvance;
    if (progress >= limit)
        progress = limit;
    if (progress >= sampledTime)
        progress = sampledTime;
    unsigned int end = tickEnd;
    if (end < progress)
        progress = end;
    currentTime = progress;
    lastTime = sampledTime;

    unsigned int targetTime = gameTime;
    if (!paused)
    {
        targetTime = ((gameTimeTickEnd - gameTimeTickStart) * (progress - tickStart))
            / (end - tickStart) + gameTimeTickStart;
        if (targetTime < gameTimeTickStart)
            targetTime = gameTimeTickStart;
        else if (targetTime > gameTimeTickEnd - 1u)
            targetTime = gameTimeTickEnd - 1u;
    }
    if (targetTime >= gameTime && !paused && (!g_tickLimit || tickCount <= g_tickLimit))
        AdvanceTo(targetTime);
}

void GameTime::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "GameTime");
    stream->SerializeLong(&gameSpeed, "speed");
    SerializeTickTime(stream, gameTime, "gametime");
    SerializeTickTime(stream, gameTimeTickStart, "gametimetickstart");
    SerializeTickTime(stream, gameTimeTickEnd, "gametimetickend");
    unsigned int duration;
    if (stream->loading == 1)
    {
        SerializeTickTime(stream, duration, "ticksize");
        tickStart = 0;
        tickEnd = duration;
        unsigned int elapsed = CalculateElapsedTickTime(gameTime, gameTimeTickStart, gameTimeTickEnd, duration);
        unsigned int now = g_keyboardInput->GetEventStamp();
        lastTime = now;
        currentTime = now;
        tickStart = now - elapsed;
        tickEnd = now - elapsed + duration;
        paused = 1;
    }
    else
    {
        duration = tickEnd - tickStart;
        SerializeTickTime(stream, duration, "ticksize");
    }
}

// Kept out of line: callers in this module must see it as an ordinary call.
__declspec(noinline) const char* GameTime::Dump(CFile* output)
{
    char buffer[1024];
    int length = sprintf(buffer,
        "\n[GAMETIME]\ngamespeed = %d\ngametime = %08x\ngametimetickstart = %08x\ngametimetickend = %08x\npaused = %d\n",
        gameSpeed, gameTime, gameTimeTickStart, gameTimeTickEnd, paused);
    return output->Write(buffer, length, nullptr);
}

int GameTime::BeginTick(int duration, int adjustment)
{
    ++tickCount;
    unsigned int now = lastTime;
    if (now - currentTime > kTickResynchronizationDelay)
    {
        tickStart = now;
        currentTime = now;
    }
    else
    {
        tickStart = tickEnd;
    }
    unsigned int tickDuration = static_cast<unsigned int>(duration);
    tickEnd = tickDuration + static_cast<unsigned int>(adjustment) + tickStart;
    unsigned int returnValue = tickDuration;
    if (!paused)
    {
        unsigned int scaledDuration = static_cast<unsigned int>(gameSpeed) * tickDuration;
        unsigned int previousEnd = gameTimeTickEnd;
        returnValue = scaledDuration * kBeginTickReturnMultiplier;
        gameTimeTickStart = previousEnd;
        gameTimeTickEnd = previousEnd + scaledDuration / kMillisecondsPerSecond;
    }
    return static_cast<int>(returnValue);
}

int GameTime::IsTickLimitExceeded()
{
    return g_tickLimit != 0 && g_tickLimit < tickCount;
}
