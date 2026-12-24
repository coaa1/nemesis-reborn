#include "game/PlayerScripts.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/GlobalSpellsVisible.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/StatusVisible.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int kPlayerCount = 16;
const int kScriptsPerPlayer = 8;
const unsigned int kStatusRefreshThread = 64;
const unsigned int kInvalidThreadSentinel = 0x12345678;

Logger* GetPlayerScriptLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kPlayerScriptCallInterval = 100;
constexpr unsigned int kStatusRefreshInterval = 1000;
constexpr int kScoreModeCount = 5;

stl::vector<PlayerStatusEntry>& StatusesForPlayer(CVXTeamStatus& teamStatus, int player)
{
    stl::vector<PlayerStatusEntry>* statuses[kPlayerCount] =
    {
        &teamStatus.playerStatuses, &teamStatus.player1Statuses,
        &teamStatus.player2Statuses, &teamStatus.player3Statuses,
        &teamStatus.player4Statuses, &teamStatus.player5Statuses,
        &teamStatus.player6Statuses, &teamStatus.player7Statuses,
        &teamStatus.player8Statuses, &teamStatus.player9Statuses,
        &teamStatus.player10Statuses, &teamStatus.player11Statuses,
        &teamStatus.player12Statuses, &teamStatus.player13Statuses,
        &teamStatus.player14Statuses, &teamStatus.player15Statuses
    };
    return *statuses[player];
}
}

void* CreatePlayerRecordVectorSet()
{
    return new CVXTeamStatus(0);
}

void CVXTeamStatus::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kStatusRefreshThread)
    {
        RefreshDisplayThread(thread);
    }
    else if (thread->id == kInvalidThreadSentinel && GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void* CreatePlayerScripts()
{
    return new CVXPlayerScripts(0);
}

const char* CVXPlayerScripts::GetClassName()
{
    return g_cvxPlayerScriptsClassName;
}

void* CVXPlayerScripts::CastTo(const char* className)
{
    if (className == g_cvxPlayerScriptsClassName)
    {
        return this;
    }
    return CVXScriptable::CastTo(className);
}

CVXPlayerScripts::CVXPlayerScripts()
    : CVXScriptable(g_game->threadManagers[0], 1, 1, 1)
{
}

CVXPlayerScripts::~CVXPlayerScripts()
{
}

void CVXPlayerScripts::Persist(CVXPersistStream* stream)
{
    for (auto& scriptName : playerScripts)
        stream->SerializeString(&scriptName, "playerscript");
    CVXScriptable::Persist(stream);
}

void CVXPlayerScripts::StartPlayerScript(int playerIndex, const char* scriptName)
{
    const int firstSlot = playerIndex * kScriptsPerPlayer;
    for (int offset = 0; offset < kScriptsPerPlayer; ++offset)
    {
        if (playerScripts[firstSlot + offset] != scriptName)
            continue;

        if (GetPlayerScriptLogger()->reportInvalidThread)
        {
            LogFormatted(GetPlayerScriptLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetPlayerScriptLogger(), "Trying to start a player script for the second time");
        }
        return;
    }

    for (int offset = 0; offset < kScriptsPerPlayer; ++offset)
    {
        const int slot = firstSlot + offset;
        if (!playerScripts[slot].empty())
            continue;

        if (g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int player", 0))
        {
            if (GetPlayerScriptLogger()->reportInvalidThread)
            {
                LogFormatted(GetPlayerScriptLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(
                    GetPlayerScriptLogger(), "Error compiling player script %s", scriptName);
            }
            return;
        }

        ::ScheduleScriptCall(this, slot, scriptName, 0, kPlayerScriptCallInterval, playerIndex + 1);
        playerScripts[slot] = scriptName;
        return;
    }

    if (GetPlayerScriptLogger()->reportInvalidThread)
    {
        LogFormatted(GetPlayerScriptLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(
            GetPlayerScriptLogger(), "No free slot for running script %s for player %d", scriptName, playerIndex);
    }
}

void CVXPlayerScripts::OnScriptFinished(int scriptId, unsigned int result)
{
    playerScripts[scriptId] = "";
}

const char* CVXTeamStatus::GetClassName()
{
    return g_cvxTeamStatusClassName;
}

void* CVXTeamStatus::CastTo(const char* className)
{
    if (className == g_cvxTeamStatusClassName)
    {
        return this;
    }
    return CVXThreadable::CastTo(className);
}

CVXTeamStatus::CVXTeamStatus()
    : CVXThreadable(g_game->threadManagers[0], 0, 1)
{
    scoreDisplay = new CVXScoreVisible(this);
    statusDisplay = new CVXStatusVisible(this);
    scoreDisplay->SetHiddenState(1);
    statusDisplay->SetHiddenState(1);
    scoremode = 0;
    status_only = 0;
    for (int tableIndex = 0; tableIndex < kPlayerCount + 1; ++tableIndex)
    {
        g_announcementTables[tableIndex].Reset();
    }
}

CVXTeamStatus::~CVXTeamStatus()
{
    if (scoreDisplay)
    {
        delete scoreDisplay;
        scoreDisplay = nullptr;
    }
    if (statusDisplay)
    {
        delete statusDisplay;
        statusDisplay = nullptr;
    }
    DeleteThread(kStatusRefreshThread);
}

void CVXTeamStatus::Initialize()
{
    InitializeThreads();
    ScheduleThread(kStatusRefreshThread, 0);
    RefreshDisplay(1);
}

void CVXTeamStatus::RefreshDisplay(int refreshGlobalSpells)
{
    statusDisplay->SetHiddenState(0);
    Rect32 bounds = statusDisplay->updateBounds;
    g_mapView->InvalidateRectangle(&bounds);

    if (g_game->savedGameActionsEnabled == 0)
    {
        bounds = scoreDisplay->updateBounds;
        g_mapView->InvalidateRectangle(&bounds);
        if (scoremode == 0)
        {
            statusDisplay->showDetails = 0;
            scoreDisplay->SetHiddenState(1);
        }
        else
        {
            statusDisplay->showDetails = 1;
            scoreDisplay->SetHiddenState(status_only != 0);
        }
    }
    else
    {
        scoreDisplay->SetHiddenState(1);
        statusDisplay->showDetails = 0;
    }

    statusDisplay->UpdateLayout();
    scoreDisplay->UpdateLayout();
    if (scoreDisplay->hidden == 0)
    {
        bounds = scoreDisplay->updateBounds;
        g_mapView->InvalidateRectangle(&bounds);
    }
    bounds = statusDisplay->updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    if (refreshGlobalSpells != 0)
        RefreshGlobalSpellsDisplay();
}

ThreadRecord* CVXTeamStatus::RefreshDisplayThread(ThreadRecord* thread)
{
    RefreshDisplay(1);
    return RescheduleThread(thread, kStatusRefreshInterval);
}

void CVXTeamStatus::SetPlayerStatus(int player, int index, const char* text, int important)
{
    if (player < 0 || player >= kPlayerCount || index < 0)
        return;

    auto& statuses = StatusesForPlayer(*this, player);
    if (static_cast<int>(statuses.size()) <= index)
        statuses.resize(static_cast<unsigned int>(index) + 1, PlayerStatusEntry{"", 0});
    statuses[index].text = text;
    statuses[index].important = important != 0;
}

void CVXTeamStatus::SetPlayerStatusImportant(int player, int index, int important)
{
    if (player < 0 || player >= kPlayerCount || index < 0)
        return;

    auto& statuses = GetPlayerStatuses(player);
    if (static_cast<int>(statuses.size()) <= index)
    {
        PlayerStatusEntry emptyStatus{stl::string(kEmptyTextLiteral), 0};
        statuses.resize(static_cast<unsigned int>(index) + 1, emptyStatus);
    }
    statuses[index].important = important != 0;
}

void CVXTeamStatus::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "teamstatus");
    CVXThreadable::Persist(stream);
    stream->SerializeLong(&scoremode, "scoremode");
    for (auto& announcements : g_announcementTables)
        announcements.Persist(stream);
    stream->SerializeUnsignedInt(&status_only, "status_only");

    if (stream->loading == 1)
    {
        scoreDisplay = new CVXScoreVisible(this);
        statusDisplay = new CVXStatusVisible(this);
        RefreshDisplay(1);
    }

    for (int player = 0; player < kPlayerCount; ++player)
    {
        auto& statuses = StatusesForPlayer(*this, player);
        int count = static_cast<int>(statuses.size());
        stream->SerializeLong(&count, "size");
        if (stream->loading != 0)
        {
            statuses.clear();
            statuses.resize(static_cast<unsigned int>(count), PlayerStatusEntry{"", 0});
        }

        for (int index = static_cast<int>(statuses.size()) - 1; index >= 0; --index)
        {
            auto& status = statuses[index];
            stream->SerializeUnsignedInt(&status.important, "important");
            stream->SerializeString(&status.text, "status");
        }
    }
}

unsigned short CVXTeamStatus::GetStatusDisplayHeight()
{
    if (!statusDisplay || statusDisplay->hidden != 0)
        return 0;

    const Rect32 bounds = statusDisplay->updateBounds;
    return static_cast<unsigned short>(
        static_cast<unsigned int>(bounds.bottom) - static_cast<unsigned int>(bounds.top) + 1u);
}

void CVXTeamStatus::PreviousScoreMode()
{
    RefreshDisplay(1);
    if (status_only != 0)
        scoremode = scoremode == 0;
    else
        scoremode = static_cast<int>(static_cast<unsigned int>(scoremode) - 1u) % kScoreModeCount;
    RefreshDisplay(1);
}

void CVXTeamStatus::NextScoreMode()
{
    RefreshDisplay(1);
    if (status_only != 0)
        scoremode = scoremode == 0;
    else
        scoremode = static_cast<int>(static_cast<unsigned int>(scoremode) + 1u) % kScoreModeCount;
    RefreshDisplay(1);
}

void CVXTeamStatus::ToggleStatusOnly()
{
    RefreshDisplay(1);
    status_only = status_only == 0;
    RefreshDisplay(1);
}

void CVXTeamStatus::DrawZoomMapStatusOverlay(void* surface, Point32 position)
{
    CVXStatusVisible* display = statusDisplay;
    position.x += display->x - g_mapView->viewport.left;
    position.y += display->y - g_mapView->viewport.top;
    display->DrawStatusText(surface, &position);
}

void CVXTeamStatus::DrawZoomMapScoreOverlay(void* surface, Point32 position)
{
    CVXScoreVisible* display = scoreDisplay;
    position.x += display->x - g_mapView->viewport.left;
    position.y += display->y - g_mapView->viewport.top;
    display->DrawScores(surface, &position);
}
