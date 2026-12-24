#pragma once
#include "platform/Win32.h"



#pragma pack(push, 2)
// Packed polymorphic movie wrapper owning video-window and media-control COM interfaces.
class DirectShowMoviePlayer
{
public:
    virtual ~DirectShowMoviePlayer();
    virtual bool Run(bool waitForState);
    virtual bool Pause(bool waitForState);
    virtual bool Stop(bool waitForState);
    virtual bool IsRunning(unsigned int timeout);
    virtual bool IsPaused(unsigned int timeout);
    virtual bool IsStopped(unsigned int timeout);
    virtual bool HasReachedStopTime();
    DirectShowMoviePlayer() : videoWindow(nullptr), mediaControl(nullptr), ready(false)
    {
    }

    void* videoWindow;
    void* mediaControl;
    bool ready;
};

// Packed polymorphic movie player owning video-window and media-control COM interfaces.
struct MoviePlayer
{

    void** virtualTable;
    void* videoWindow;
    void* mediaControl;
    bool ready;
};
#pragma pack(pop)

extern GUID g_iidMediaPosition;
