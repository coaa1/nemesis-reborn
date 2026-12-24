#pragma once
#include "media/DirectMusicPlayer.h"
#include "media/DirectMusicSegment.h"
#include "platform/CriticalSection.h"
#include "platform/Win32.h"

class CountedCriticalSection;
class DirectMusicManager;
class DirectMusicPlayer;
class MusicSegment;

#pragma pack(push, 2)
// DirectMusic owner with COM interfaces, notification worker, and channel registry.
class DirectMusicManager
{
public:
    virtual ~DirectMusicManager();
    virtual DirectMusicPlayer* CreateDirectMusicChannel(unsigned int unused);
    virtual char* CreateChannels(unsigned int channelId, unsigned short count);
    virtual DirectMusicPlayer* FindIdleChannel(short channelId);
    virtual DirectMusicPlayer* FindChannelBySegment(void* segment);
    virtual void StopChannel(int index);
    virtual void StopChannelsById(short channelId);
    virtual void HandleKeyEvent(int notification, DirectMusicPlayer* channel, MusicSegment* segment);
    DirectMusicManager();
    char* Initialize();

    void* performance;
    void* loader;
    void* notificationEvent;
    void* notificationThread;
    DirectMusicPlayer* channels[101];
    bool notificationThreadRunning;
    bool stopNotificationThread;
};

// Packed polymorphic channel holding audio path, playback pointer, and identifier.
class DirectMusicChannel
{
public:

    void** virtualTable;
    void* audioPath;
    void* playback;
    unsigned short channelId;
};
#pragma pack(pop)

unsigned long __stdcall DirectMusicNotificationThread(void* unused);
void ResolveDirectMusicSegmentPlayback(void* object, DirectMusicPlayer** channelOut, MusicSegment** playbackOut);

extern const GUID kDirectMusicSegmentState8InterfaceId;
extern const GUID kDirectMusicSegment8InterfaceId;
extern const GUID kDirectMusicPerformance8InterfaceId;
extern const GUID kDirectMusicLoader8InterfaceId;
extern GUID g_segmentNotificationGuid;
extern const GUID kDirectMusicLoaderClassId;
extern const GUID kDirectMusicPerformanceClassId;
extern CountedCriticalSection g_criticalSection;
extern DirectMusicManager* g_directMusicSystem;
