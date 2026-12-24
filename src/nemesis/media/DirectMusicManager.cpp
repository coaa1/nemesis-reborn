#include "media/DirectMusicManager.h"

#include "base/Logger.h"
#include "game/ScriptAI.h"
#include "media/DirectMusicPlayer.h"
#include "media/DirectMusicSegment.h"

namespace
{
constexpr int kChannelCount = 100;
constexpr DWORD kNotificationWaitMilliseconds = 100;
constexpr DWORD kShutdownPollMilliseconds = 50;
constexpr DWORD kAllAudioFeatures = 0x3f;

enum SegmentNotification : DWORD
{
    kSegmentStarted,
    kSegmentEnded,
    kSegmentAlmostEnded,
    kSegmentLooped,
    kSegmentAborted
};

struct FlatNotificationMessage
{
    DWORD size;
    LONGLONG referenceTime;
    long musicTime;
    DWORD flags;
    DWORD performanceChannel;
    DWORD virtualTrackId;
    void* tool;
    void* graph;
    DWORD type;
    DWORD voiceId;
    DWORD groupId;
    void* segmentState;
    GUID notificationType;
    DWORD notification;
};

struct ComObject
{
    virtual HRESULT __stdcall QueryInterface(const GUID& interfaceId, void** object) = 0;
    virtual ULONG __stdcall AddRef() = 0;
    virtual ULONG __stdcall Release() = 0;
};

// The leading part of IDirectMusicPerformance8; methods that are not called here only keep their place.
struct PartialMusicPerformance : ComObject
{
    virtual void __stdcall Init() = 0;
    virtual void __stdcall PlaySegment() = 0;
    virtual HRESULT __stdcall Stop(void* segment, void* segmentState, long musicTime, DWORD flags) = 0;
    virtual void __stdcall GetSegmentState() = 0;
    virtual void __stdcall SetPrepareTime() = 0;
    virtual void __stdcall GetPrepareTime() = 0;
    virtual void __stdcall SetBumperLength() = 0;
    virtual void __stdcall GetBumperLength() = 0;
    virtual void __stdcall SendPMsg() = 0;
    virtual void __stdcall MusicToReferenceTime() = 0;
    virtual void __stdcall ReferenceToMusicTime() = 0;
    virtual void __stdcall IsPlaying() = 0;
    virtual void __stdcall GetTime() = 0;
    virtual void __stdcall AllocPMsg() = 0;
    virtual HRESULT __stdcall FreePMsg(FlatNotificationMessage* message) = 0;
    virtual void __stdcall GetGraph() = 0;
    virtual void __stdcall SetGraph() = 0;
    virtual HRESULT __stdcall SetNotificationHandle(HANDLE event, LONGLONG minimumTime) = 0;
    virtual HRESULT __stdcall GetNotificationPMsg(FlatNotificationMessage** message) = 0;
    virtual HRESULT __stdcall AddNotificationType(const GUID& notificationType) = 0;
    virtual void __stdcall RemoveNotificationType() = 0;
    virtual void __stdcall AddPort() = 0;
    virtual void __stdcall RemovePort() = 0;
    virtual void __stdcall AssignPChannelBlock() = 0;
    virtual void __stdcall AssignPChannel() = 0;
    virtual void __stdcall PChannelInfo() = 0;
    virtual void __stdcall DownloadInstrument() = 0;
    virtual void __stdcall Invalidate() = 0;
    virtual void __stdcall GetParam() = 0;
    virtual void __stdcall SetParam() = 0;
    virtual void __stdcall GetGlobalParam() = 0;
    virtual void __stdcall SetGlobalParam() = 0;
    virtual void __stdcall GetLatencyTime() = 0;
    virtual void __stdcall GetQueueTime() = 0;
    virtual void __stdcall AdjustTime() = 0;
    virtual HRESULT __stdcall CloseDown() = 0;
    virtual void __stdcall GetResolvedTime() = 0;
    virtual void __stdcall MIDIToMusic() = 0;
    virtual void __stdcall MusicToMIDI() = 0;
    virtual void __stdcall TimeToRhythm() = 0;
    virtual void __stdcall RhythmToTime() = 0;
    virtual HRESULT __stdcall InitAudio(void** directMusic, void** directSound, HWND window, DWORD defaultPathType,
                                        DWORD channelCount, DWORD features, void* audioParameters) = 0;
};

PartialMusicPerformance* PerformanceOf(const DirectMusicManager* manager)
{
    return static_cast<PartialMusicPerformance*>(manager->performance);
}

void ReleaseInterface(void*& object)
{
    if (object)
    {
        static_cast<ComObject*>(object)->Release();
        object = nullptr;
    }
}

Logger* SharedLogger()
{
    if (!g_logger)
        g_logger = new Logger();
    return g_logger;
}

char* ReportDirectMusicError(HRESULT status, int line)
{
    char* errorText = const_cast<char*>(DXGetErrorString8A(status));
    if (SharedLogger()->reportInvalidThread)
    {
        LogFormatted(SharedLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "%s (%d) : DirectMusic error %s",
                                           "C:\\projects\\rtc1\\hmvm\\ds8.cpp", line, errorText);
    }
    return errorText;
}

void DispatchSegmentNotification(const FlatNotificationMessage& message)
{
    if (message.notificationType != g_segmentNotificationGuid || message.notification > kSegmentAborted)
        return;

    DirectMusicManager* manager = g_directMusicSystem;
    DirectMusicPlayer* channel;
    MusicSegment* segment;
    ResolveDirectMusicSegmentPlayback(message.segmentState, &channel, &segment);
    manager->HandleKeyEvent(message.notification, channel, segment);
    if (channel && channel->currentSegment == segment && message.notification == kSegmentEnded)
        channel->ReleaseSegment(segment);
}

// The DirectMusic SDK headers are not available, so the interfaces are described here in their binary order.
struct PlaybackComObject
{
    virtual HRESULT WINAPI QueryInterface(REFIID interfaceId, void** object) = 0;
    virtual ULONG WINAPI AddRef() = 0;
    virtual ULONG WINAPI Release() = 0;
};

struct MusicSegmentState : PlaybackComObject
{
    virtual HRESULT WINAPI GetRepeats(DWORD* repeats) = 0;
    virtual HRESULT WINAPI GetSegment(PlaybackComObject** segment) = 0;
};

struct PlaybackMusicPerformance : PlaybackComObject
{
    virtual HRESULT WINAPI Init(void** music, void* directSound, HWND window) = 0;
    virtual HRESULT WINAPI PlaySegment(void* segment, DWORD flags, __int64 startTime, void** segmentState) = 0;
    virtual HRESULT WINAPI Stop(void* segment, void* segmentState, long musicTime, DWORD flags) = 0;
    virtual HRESULT WINAPI GetSegmentState(void** segmentState, long musicTime) = 0;
    virtual HRESULT WINAPI SetPrepareTime(DWORD milliseconds) = 0;
    virtual HRESULT WINAPI GetPrepareTime(DWORD* milliseconds) = 0;
    virtual HRESULT WINAPI SetBumperLength(DWORD milliseconds) = 0;
    virtual HRESULT WINAPI GetBumperLength(DWORD* milliseconds) = 0;
    virtual HRESULT WINAPI SendPMsg(void* message) = 0;
    virtual HRESULT WINAPI MusicToReferenceTime(long musicTime, __int64* referenceTime) = 0;
    virtual HRESULT WINAPI ReferenceToMusicTime(__int64 referenceTime, long* musicTime) = 0;
    virtual HRESULT WINAPI IsPlaying(void* segment, void* segmentState) = 0;
    virtual HRESULT WINAPI GetTime(__int64* referenceTime, long* musicTime) = 0;
    virtual HRESULT WINAPI AllocPMsg(ULONG size, void** message) = 0;
    virtual HRESULT WINAPI FreePMsg(void* message) = 0;
    virtual HRESULT WINAPI GetGraph(void** graph) = 0;
    virtual HRESULT WINAPI SetGraph(void* graph) = 0;
    virtual HRESULT WINAPI SetNotificationHandle(HANDLE event, __int64 minimumTime) = 0;
    virtual HRESULT WINAPI GetNotificationPMsg(void** message) = 0;
    virtual HRESULT WINAPI AddNotificationType(REFGUID notificationType) = 0;
    virtual HRESULT WINAPI RemoveNotificationType(REFGUID notificationType) = 0;
    virtual HRESULT WINAPI AddPort(void* port) = 0;
    virtual HRESULT WINAPI RemovePort(void* port) = 0;
    virtual HRESULT WINAPI AssignPChannelBlock(DWORD block, void* port, DWORD group) = 0;
    virtual HRESULT WINAPI AssignPChannel(DWORD channel, void* port, DWORD group, DWORD midiChannel) = 0;
    virtual HRESULT WINAPI PChannelInfo(DWORD channel, void** port, DWORD* group, DWORD* midiChannel) = 0;
    virtual HRESULT WINAPI DownloadInstrument(void* instrument, DWORD channel, void** downloaded, void* noteRanges,
                                              DWORD noteRangeCount, void** port, DWORD* group, DWORD* midiChannel) = 0;
    virtual HRESULT WINAPI Invalidate(long musicTime, DWORD flags) = 0;
    virtual HRESULT WINAPI GetParam(REFGUID type, DWORD group, DWORD index, long time, long* next, void* param) = 0;
    virtual HRESULT WINAPI SetParam(REFGUID type, DWORD group, DWORD index, long time, void* param) = 0;
    virtual HRESULT WINAPI GetGlobalParam(REFGUID type, void* param, DWORD size) = 0;
    virtual HRESULT WINAPI SetGlobalParam(REFGUID type, void* param, DWORD size) = 0;
    virtual HRESULT WINAPI GetLatencyTime(__int64* referenceTime) = 0;
    virtual HRESULT WINAPI GetQueueTime(__int64* referenceTime) = 0;
    virtual HRESULT WINAPI AdjustTime(__int64 amount) = 0;
    virtual HRESULT WINAPI CloseDown() = 0;
    virtual HRESULT WINAPI GetResolvedTime(__int64 time, __int64* resolvedTime, DWORD flags) = 0;
    virtual HRESULT WINAPI MIDIToMusic(BYTE midiValue, void* chord, BYTE playMode, BYTE chordLevel, WORD* value) = 0;
    virtual HRESULT WINAPI MusicToMIDI(WORD value, void* chord, BYTE playMode, BYTE chordLevel, BYTE* midiValue) = 0;
    virtual HRESULT WINAPI TimeToRhythm(long time, void* signature, WORD* measure, BYTE* beat, BYTE* grid,
                                        short* offset) = 0;
    virtual HRESULT WINAPI RhythmToTime(WORD measure, BYTE beat, BYTE grid, short offset, void* signature,
                                        long* time) = 0;
    virtual HRESULT WINAPI InitAudio(void** music, void** directSound, HWND window, DWORD defaultPathType,
                                     DWORD channelCount, DWORD flags, void* audioParameters) = 0;
    virtual HRESULT WINAPI PlaySegmentEx(void* source, WCHAR* segmentName, void* transition, DWORD flags,
                                         __int64 startTime, void** segmentState, void* from, void* audioPath) = 0;
    virtual HRESULT WINAPI StopEx(void* object, __int64 stopTime, DWORD flags) = 0;
    virtual HRESULT WINAPI ClonePMsg(void* source, void** copy) = 0;
    virtual HRESULT WINAPI CreateAudioPath(void* configuration, BOOL activate, void** audioPath) = 0;
    virtual HRESULT WINAPI CreateStandardAudioPath(DWORD type, DWORD channelCount, BOOL activate,
                                                   void** audioPath) = 0;
};

const HRESULT kMusicObjectNotFound = 0x88781161;
const unsigned short kPlaybackCodeBias = 30000;

class ScopedMusicLock
{
public:
    ScopedMusicLock()
    {
        g_criticalSection.Enter();
    }
    ~ScopedMusicLock()
    {
        g_criticalSection.Leave();
    }

private:
    ScopedMusicLock(const ScopedMusicLock&);
    ScopedMusicLock& operator=(const ScopedMusicLock&);
};

PlaybackMusicPerformance* GetPerformance(const DirectMusicManager* manager)
{
    return static_cast<PlaybackMusicPerformance*>(manager->performance);
}

Logger* AcquireLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void LogMusicErrorText(const char* errorText, int line)
{
    LogFormattedWithContinuationPrefix(GetLogger(), "%s (%d) : DirectMusic error %s",
                                       "C:\\projects\\rtc1\\hmvm\\ds8.cpp", line, errorText);
}

void LogMusicError(const Logger* logger, const char* errorText, int line)
{
    if (logger->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogMusicErrorText(errorText, line);
    }
}

char* OpenAudioPath(DirectMusicPlayer* channel, unsigned int channelId)
{
    ScopedMusicLock lock;
    unsigned short pathType = static_cast<unsigned short>(channel->SelectPlaybackCodeForCategory(channelId));
    if (pathType >= kPlaybackCodeBias)
    {
        pathType -= kPlaybackCodeBias;
    }

    void* audioPath = nullptr;
    HRESULT status = GetPerformance(g_directMusicSystem)->CreateStandardAudioPath(pathType, 1, TRUE, &audioPath);
    if (FAILED(status))
    {
        char* errorText = const_cast<char*>(DXGetErrorString8A(status));
        LogMusicError(GetLogger(), errorText, 227);
        return errorText;
    }

    channel->channelId = static_cast<unsigned short>(channelId);
    channel->audioPath = audioPath;
    return nullptr;
}

MusicSegment* FindPlayback(const DirectMusicPlayer* channel, const void* segment)
{
    ScopedMusicLock lock;
    MusicSegment* playback = channel->currentSegment;
    return playback && playback->segment == segment ? playback : nullptr;
}

void DiscardPlayback(DirectMusicPlayer* channel)
{
    MusicSegment* playback = channel->currentSegment;
    ScopedMusicLock lock;
    delete playback;
    channel->currentSegment = nullptr;
}

void ReleasePlayback(DirectMusicPlayer* channel)
{
    ScopedMusicLock lock;
    while (channel->currentSegment)
    {
        if (channel->ReleaseSegment(channel->currentSegment))
        {
            DiscardPlayback(channel);
        }
    }
}

constexpr int kPlaybackChannelCount = 100;

class ScopedChannelSearchLock
{
public:
    ScopedChannelSearchLock()
    {
        g_criticalSection.Enter();
    }

    ~ScopedChannelSearchLock()
    {
        g_criticalSection.Leave();
    }

    ScopedChannelSearchLock(const ScopedChannelSearchLock&) = delete;
    ScopedChannelSearchLock& operator=(const ScopedChannelSearchLock&) = delete;
};

enum
{
    SEGMENT_STARTED = 0,
    SEGMENT_ENDED = 1,
    SEGMENT_ALMOST_ENDED = 2,
    SEGMENT_LOOPED = 3,
    SEGMENT_ABORTED = 4
};

// Current Windows SDKs no longer ship the DirectMusic headers, so the parts used here are declared locally.
struct PerformanceMessage
{
    DWORD size;
    LONGLONG referenceTime;
    LONG musicTime;
    DWORD flags;
    DWORD performanceChannel;
    DWORD virtualTrackId;
    IUnknown* tool;
    IUnknown* graph;
    DWORD type;
    DWORD voiceId;
    DWORD groupId;
    IUnknown* user;
};

struct DerivedNotificationMessage : PerformanceMessage
{
    GUID notificationType;
    DWORD notification;
};

struct DirectMusicPerformance : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Init(IUnknown** directMusic, IUnknown* directSound, HWND window) = 0;
    virtual HRESULT STDMETHODCALLTYPE PlaySegment(IUnknown* segment, DWORD flags, LONGLONG startTime,
                                                  IUnknown** segmentState) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop(IUnknown* segment, IUnknown* segmentState, LONG time, DWORD flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSegmentState(IUnknown** segmentState, LONG time) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPrepareTime(DWORD milliseconds) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPrepareTime(DWORD* milliseconds) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBumperLength(DWORD milliseconds) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBumperLength(DWORD* milliseconds) = 0;
    virtual HRESULT STDMETHODCALLTYPE SendPMsg(PerformanceMessage* message) = 0;
    virtual HRESULT STDMETHODCALLTYPE MusicToReferenceTime(LONG musicTime, LONGLONG* referenceTime) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReferenceToMusicTime(LONGLONG referenceTime, LONG* musicTime) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsPlaying(IUnknown* segment, IUnknown* segmentState) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTime(LONGLONG* referenceTime, LONG* musicTime) = 0;
    virtual HRESULT STDMETHODCALLTYPE AllocPMsg(ULONG size, PerformanceMessage** message) = 0;
    virtual HRESULT STDMETHODCALLTYPE FreePMsg(PerformanceMessage* message) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGraph(IUnknown** graph) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetGraph(IUnknown* graph) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetNotificationHandle(HANDLE notificationEvent, LONGLONG minimumTime) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNotificationPMsg(DerivedNotificationMessage** message) = 0;
};

DirectMusicPerformance* GetPerformance()
{
    return static_cast<DirectMusicPerformance*>(g_directMusicSystem->performance);
}

void DispatchSegmentNotification(const DerivedNotificationMessage& message)
{
    if (message.notificationType != g_segmentNotificationGuid || message.notification > SEGMENT_ABORTED)
        return;

    DirectMusicPlayer* channel;
    MusicSegment* segment;
    ResolveDirectMusicSegmentPlayback(message.user, &channel, &segment);
    g_directMusicSystem->HandleKeyEvent(message.notification, channel, segment);

    if (channel && channel->currentSegment == segment && message.notification == SEGMENT_ENDED)
        channel->ReleaseSegment(segment);
}
}

DirectMusicManager::DirectMusicManager()
    : performance(nullptr), loader(nullptr), notificationEvent(nullptr), notificationThread(nullptr), channels(),
      notificationThreadRunning(false), stopNotificationThread(false)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_directMusicSystem = this;
}

DirectMusicManager::~DirectMusicManager()
{
    g_criticalSection.Enter();
    for (int i = 0; i < kChannelCount; ++i)
    {
        delete channels[i];
        channels[i] = nullptr;
    }
    if (performance)
        PerformanceOf(this)->Stop(nullptr, nullptr, 0, 0);
    g_criticalSection.Leave();

    while (notificationThreadRunning)
    {
        stopNotificationThread = true;
        Sleep(kShutdownPollMilliseconds);
    }

    g_criticalSection.Enter();
    if (performance)
    {
        PerformanceOf(this)->SetNotificationHandle(nullptr, 0);
        PerformanceOf(this)->CloseDown();
        ReleaseInterface(performance);
    }
    ReleaseInterface(loader);
    if (notificationEvent)
    {
        CloseHandle(notificationEvent);
        notificationEvent = nullptr;
    }
    g_criticalSection.Leave();

    CoUninitialize();
    g_directMusicSystem = nullptr;
}

char* DirectMusicManager::Initialize()
{
    g_criticalSection.Enter();

    int failedLine = 0x303;
    HRESULT status = CoCreateInstance(kDirectMusicLoaderClassId, nullptr, CLSCTX_INPROC,
                                      kDirectMusicLoader8InterfaceId, &loader);
    if (SUCCEEDED(status))
    {
        failedLine = 0x30a;
        status = CoCreateInstance(kDirectMusicPerformanceClassId, nullptr, CLSCTX_INPROC,
                                  kDirectMusicPerformance8InterfaceId, &performance);
        if (FAILED(status))
            ReleaseInterface(loader);
    }
    if (SUCCEEDED(status))
    {
        failedLine = 0x318;
        status = PerformanceOf(this)->InitAudio(nullptr, nullptr, nullptr, 0, 0, kAllAudioFeatures, nullptr);
        if (SUCCEEDED(status))
        {
            failedLine = 0x325;
            const GUID notificationType = g_segmentNotificationGuid;
            PerformanceOf(this)->AddNotificationType(notificationType);
            notificationEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
            status = PerformanceOf(this)->SetNotificationHandle(notificationEvent, 0);
        }
        if (FAILED(status))
        {
            ReleaseInterface(loader);
            ReleaseInterface(performance);
        }
    }

    char* errorText = nullptr;
    if (SUCCEEDED(status))
    {
        DWORD threadId;
        notificationThread = CreateThread(nullptr, 0, DirectMusicNotificationThread, nullptr, 0, &threadId);
    }
    else
    {
        errorText = ReportDirectMusicError(status, failedLine);
    }
    g_criticalSection.Leave();
    return errorText;
}

DirectMusicPlayer* DirectMusicManager::CreateDirectMusicChannel(unsigned int unused)
{
    return new DirectMusicPlayer;
}

char* DirectMusicManager::CreateChannels(unsigned int channelId, unsigned short count)
{
    ScopedMusicLock lock;
    unsigned short firstFree = 0;
    while (channels[firstFree])
    {
        ++firstFree;
    }

    for (unsigned short created = 0; created < count; ++created)
    {
        DirectMusicPlayer* channel = CreateDirectMusicChannel(channelId);
        if (char* errorText = OpenAudioPath(channel, channelId))
        {
            delete channel;
            if (AcquireLogger()->reportInvalidThread)
            {
                LogFormatted(AcquireLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(AcquireLogger(), "DirectMusic: Error creating channel");
            }
            return errorText;
        }
        channels[firstFree + created] = channel;
    }
    return nullptr;
}

DirectMusicPlayer* DirectMusicManager::FindIdleChannel(short channelId)
{
    ScopedChannelSearchLock lock;
    for (int index = 0; channels[index]; ++index)
    {
        DirectMusicPlayer* channel = channels[index];
        if (channel->channelId == static_cast<unsigned short>(channelId) && !channel->currentSegment)
        {
            return channel;
        }
    }
    return nullptr;
}

DirectMusicPlayer* DirectMusicManager::FindChannelBySegment(void* segment)
{
    ScopedChannelSearchLock lock;
    for (int index = 0; channels[index]; ++index)
    {
        DirectMusicPlayer* channel = channels[index];
        bool matches;
        {
            ScopedChannelSearchLock playbackLock;
            MusicSegment* playback = channel->currentSegment;
            matches = playback && playback->segment == segment;
        }
        if (matches)
        {
            return channels[index];
        }
    }
    return nullptr;
}

unsigned long __stdcall DirectMusicNotificationThread(void* unused)
{
    g_directMusicSystem->notificationThreadRunning = true;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    while (!g_directMusicSystem->stopNotificationThread)
    {
        WaitForSingleObject(g_directMusicSystem->notificationEvent, kNotificationWaitMilliseconds);
        DerivedNotificationMessage* message;
        while (GetPerformance()->GetNotificationPMsg(&message) == S_OK)
        {
            g_criticalSection.Enter();
            DispatchSegmentNotification(*message);
            GetPerformance()->FreePMsg(message);
            g_criticalSection.Leave();
        }
    }
    CoUninitialize();
    g_directMusicSystem->notificationThreadRunning = false;
    return 0;
}

void ResolveDirectMusicSegmentPlayback(void* object, DirectMusicPlayer** channelOut, MusicSegment** playbackOut)
{
    ScopedMusicLock lock;
    if (channelOut)
    {
        *channelOut = nullptr;
    }
    if (playbackOut)
    {
        *playbackOut = nullptr;
    }
    if (!object)
    {
        return;
    }

    MusicSegmentState* segmentState = nullptr;
    HRESULT status = static_cast<PlaybackComObject*>(object)->QueryInterface(kDirectMusicSegmentState8InterfaceId,
                                                                     reinterpret_cast<void**>(&segmentState));
    if (FAILED(status))
    {
        const char* errorText = DXGetErrorString8A(status);
        LogMusicError(AcquireLogger(), errorText, 911);
        return;
    }

    PlaybackComObject* stateSegment = nullptr;
    status = segmentState->GetSegment(&stateSegment);
    if (FAILED(status))
    {
        const char* errorText = DXGetErrorString8A(status);
        LogMusicError(AcquireLogger(), errorText, 919);
        if (status == kMusicObjectNotFound && segmentState)
        {
            segmentState->Release();
        }
        return;
    }

    PlaybackComObject* segment = nullptr;
    status = stateSegment->QueryInterface(kDirectMusicSegment8InterfaceId, reinterpret_cast<void**>(&segment));
    if (FAILED(status))
    {
        const char* errorText = DXGetErrorString8A(status);
        if (AcquireLogger()->reportInvalidThread)
        {
            LogFormatted(AcquireLogger(), "\r\n ");
            LogMusicErrorText(errorText, 932);
        }
        return;
    }

    segmentState->Release();
    stateSegment->Release();
    segment->Release();

    // From here on the segment is only a key to compare with, never dereferenced.
    DirectMusicPlayer* channel = g_directMusicSystem->FindChannelBySegment(segment);
    MusicSegment* playback = channel ? FindPlayback(channel, segment) : nullptr;
    if (!playback)
    {
        return;
    }
    if (channelOut)
    {
        *channelOut = channel;
    }
    if (playbackOut)
    {
        *playbackOut = playback;
    }
}

void DirectMusicManager::StopChannel(int index)
{
    ScopedMusicLock lock;
    DirectMusicPlayer* channel = channels[index];
    if (!channel || !channel->currentSegment)
    {
        return;
    }

    MusicSegment* playback = channel->currentSegment;
    GetPerformance(this)->Stop(playback->segment, playback->playbackState, 0, 0);
    ReleasePlayback(channels[index]);
}

void DirectMusicManager::StopChannelsById(short channelId)
{
    ScopedChannelSearchLock lock;
    for (int index = 0; index < kPlaybackChannelCount; ++index)
    {
        DirectMusicPlayer* channel = channels[index];
        if (channel && channel->channelId == static_cast<unsigned short>(channelId))
        {
            StopChannel(index);
        }
    }
}
