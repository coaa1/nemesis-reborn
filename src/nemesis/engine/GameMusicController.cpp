#include "engine/GameMusicController.h"

#include "base/Logger.h"
#include "editor/ConversationEditor.h"
#include "engine/ThreadManager.h"
#include "game/GameMusicController.h"
#include "game/GameSoundManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjectLists.h"
#include "platform/DirectoryEnumerator.h"
#include "ui/SelectionController.h"

#include "stl/string.h"

namespace
{
const unsigned int musicPollingThreadId = 60;
const unsigned int invalidThreadId = 0x12345678;
const unsigned int musicPollingDelay = 2000;
const unsigned int playbackStartThreshold = 100;

Logger* EnsureMusicLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum
{
    kPlaybackThreadId = 60
};
}

GameMusicController::GameMusicController()
    : CVXThreadable(g_game->threadManagers[2], 0, 0)
{
    DialogFileSearch search;
    if (g_findFirst(&search, kMusicDirectoryPrefix) == nullptr)
    {
        do
        {
            if (search.filename[0] != '_')
            {
                const stl::string filename(search.filename);
                musicFiles.push_back(kMusicDirectoryPrefix + filename);
            }
        } while (g_findNext(&search) == nullptr);
    }
    currentTrackIndex = -1;
}

void GameMusicController::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == musicPollingThreadId)
    {
        PollPlayback(thread);
        return;
    }
    if (thread->id != invalidThreadId || !EnsureMusicLogger()->reportInvalidThread)
    {
        return;
    }
    LogFormatted(EnsureMusicLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(EnsureMusicLogger(), "Invalid thread ID: %d", thread->id);
}

// Compiler gap: not proven equal to the original (different: 88 of 193 trials agree. First difference: return value: original 0x10000300, rebuilt 0x5955555). The game runs the original machine code for this function.
void GameMusicController::InitializeThreads()
{
    CVXThreadable::InitializeThreads();
    if (g_soundManager->musicEnabled == 0)
    {
        return;
    }
    const int trackCount = static_cast<int>(musicFiles.size());
    if (trackCount == 0 || g_editorMode != 0)
    {
        return;
    }
    ScheduleThread(kPlaybackThreadId, 0);
}

void GameMusicController::PollPlayback(ThreadRecord* thread)
{
    if (static_cast<short>(g_soundManager->CountOccupiedSoundEntriesByType(1)) == 0 &&
        g_game->commandTime > playbackStartThreshold)
    {
        PlayRandomSound();
    }
    ScheduleThread(musicPollingThreadId, musicPollingDelay);
}

int GameMusicController::PlayRandomSound()
{
    const int trackCount = static_cast<int>(musicFiles.size());
    if (trackCount == 0)
    {
        return 0;
    }
    if (trackCount == 1)
    {
        PlayPlaylistSound(musicFiles[0]);
        return 0;
    }
    int selectedIndex;
    do
    {
        selectedIndex = g_game->randomGenerators[1].NextInt(0, static_cast<int>(musicFiles.size()) - 1);
    } while (selectedIndex == currentTrackIndex);
    PlayPlaylistSound(musicFiles[selectedIndex]);
    currentTrackIndex = selectedIndex;
    return 0;
}
