#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "engine/ThreadManager.h"

struct ThreadRecord;

#pragma pack(push, 2)
class GameMusicController : public CVXThreadable
{
public:
    virtual ~GameMusicController();
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void InitializeThreads();
    virtual void PollPlayback(ThreadRecord* thread);
    GameMusicController();
    int PlayRandomSound();

    stl::vector<stl::string> musicFiles;
    int currentTrackIndex;
};
#pragma pack(pop)

extern const char kMusicDirectoryPrefix[7];
