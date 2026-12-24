#include "media/DirectMusicPlayer.h"

#include "base/Logger.h"
#include "game/ScriptAI.h"
#include "media/AudioStream.h"
#include "media/DirectMusicManager.h"
#include "media/DirectMusicSegment.h"

namespace
{
constexpr unsigned int kLoopSegmentFlag = 0x80000000u;

// Holds the engine-wide critical section for the lifetime of a scope.
class MusicLock
{
public:
    MusicLock()
    {
        g_criticalSection.Enter();
    }
    ~MusicLock()
    {
        g_criticalSection.Leave();
    }

private:
    MusicLock(const MusicLock&);
    MusicLock& operator=(const MusicLock&);
};

Logger* EnsureLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kSecondarySegmentFlag = 0x80;
const unsigned int kAllPerformanceChannels = 0xfffffffb;
const unsigned int kPathBufferStage = 0x6000;

// The DirectMusic interfaces as far as they are used here: methods that are never called only keep their place.
struct ComObject
{
    virtual HRESULT __stdcall QueryInterface(const GUID& interfaceId, void** object) = 0;
    virtual unsigned long __stdcall AddRef() = 0;
    virtual unsigned long __stdcall Release() = 0;
};

struct SoundBufferInterface : ComObject
{
    virtual void __stdcall GetCaps() = 0;
    virtual void __stdcall GetCurrentPosition() = 0;
    virtual void __stdcall GetFormat() = 0;
    virtual void __stdcall GetVolume() = 0;
    virtual void __stdcall GetPan() = 0;
    virtual void __stdcall GetFrequency() = 0;
    virtual void __stdcall GetStatus() = 0;
    virtual void __stdcall Initialize() = 0;
    virtual void __stdcall Lock() = 0;
    virtual void __stdcall Play() = 0;
    virtual void __stdcall SetCurrentPosition() = 0;
    virtual void __stdcall SetFormat() = 0;
    virtual void __stdcall SetVolume() = 0;
    virtual HRESULT __stdcall SetPan(long pan) = 0;
};

struct AudioPathObjectLookupInterface : ComObject
{
    virtual HRESULT __stdcall GetObjectInPath(unsigned long performanceChannel, unsigned long stage,
        unsigned long bufferIndex, const GUID& classId, unsigned long objectIndex, const GUID& interfaceId,
        void** object) = 0;
};

struct MusicLoaderInterface : ComObject
{
    virtual void __stdcall LoadObject() = 0;
    virtual void __stdcall DescribeObject() = 0;
    virtual void __stdcall SetSearchDirectory() = 0;
    virtual void __stdcall ScanDirectory() = 0;
    virtual void __stdcall CacheObject() = 0;
    virtual void __stdcall ReleaseObject() = 0;
    virtual void __stdcall ClearCache() = 0;
    virtual void __stdcall EnableCache() = 0;
    virtual void __stdcall EnumObject() = 0;
    virtual void __stdcall CollectGarbage() = 0;
    virtual HRESULT __stdcall ReleaseObjectByUnknown(ComObject* object) = 0;
};

struct MusicPerformanceInterface : ComObject
{
    virtual void __stdcall Init() = 0;
    virtual void __stdcall PlaySegment() = 0;
    virtual void __stdcall Stop() = 0;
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
    virtual void __stdcall FreePMsg() = 0;
    virtual void __stdcall GetGraph() = 0;
    virtual void __stdcall SetGraph() = 0;
    virtual void __stdcall SetNotificationHandle() = 0;
    virtual void __stdcall GetNotificationPMsg() = 0;
    virtual void __stdcall AddNotificationType() = 0;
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
    virtual void __stdcall CloseDown() = 0;
    virtual void __stdcall GetResolvedTime() = 0;
    virtual void __stdcall MIDIToMusic() = 0;
    virtual void __stdcall MusicToMIDI() = 0;
    virtual void __stdcall TimeToRhythm() = 0;
    virtual void __stdcall RhythmToTime() = 0;
    virtual void __stdcall InitAudio() = 0;
    virtual HRESULT __stdcall PlaySegmentEx(ComObject* source, wchar_t* segmentName, ComObject* transition,
        unsigned long flags, __int64 startTime, ComObject** segmentState, ComObject* replacedSource,
        ComObject* audioPath) = 0;
};

char* GetErrorText(HRESULT status)
{
    return const_cast<char*>(DXGetErrorString8A(status));
}

void LogErrorText(Logger* logger, int line, const char* error)
{
    LogFormattedWithContinuationPrefix(logger, "%s (%d) : DirectMusic error %s",
        "C:\\projects\\rtc1\\hmvm\\ds8.cpp", line, error);
}

// Logs a failed DirectMusic call and returns its error text.
char* ReportDirectMusicError(HRESULT status, int line)
{
    char* error = GetErrorText(status);
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureLogger(), "\r\n ");
        LogErrorText(EnsureLogger(), line, error);
    }
    return error;
}

// Fetches the sound buffer at the end of an audio path; returns the error text on failure.
char* GetPathBuffer(void* audioPath, SoundBufferInterface** buffer)
{
    MusicLock lock;
    HRESULT status = static_cast<AudioPathObjectLookupInterface*>(audioPath)->GetObjectInPath(kAllPerformanceChannels,
        kPathBufferStage, 0, kNullMusicObjectClassId, 0, kDirectSoundBuffer8InterfaceId,
        reinterpret_cast<void**>(buffer));
    if (status >= 0)
    {
        return nullptr;
    }

    char* error = GetErrorText(status);
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogErrorText(GetLogger(), 417, error);
    }
    return error;
}

const int LINE_SET_VOLUME_ERROR = 439;

// The Windows SDK no longer ships dmusici.h, so the COM interface of the audio path is spelled out here.
struct AudioPathInterface
{
    virtual HRESULT __stdcall QueryInterface(const GUID& interfaceId, void** object) = 0;
    virtual ULONG __stdcall AddRef() = 0;
    virtual ULONG __stdcall Release() = 0;
    virtual HRESULT __stdcall GetObjectInPath(DWORD channel, DWORD stage, DWORD buffer, const GUID& objectClass,
                                              DWORD index, const GUID& interfaceId, void** object) = 0;
    virtual HRESULT __stdcall Activate(BOOL activate) = 0;
    virtual HRESULT __stdcall SetVolume(long volume, DWORD duration) = 0;
};

Logger* GetLoggerInline()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

void LogMusicError(int line, const char* error)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), "%s (%d) : DirectMusic error %s",
                                           "C:\\projects\\rtc1\\hmvm\\ds8.cpp", line, error);
    }
}
}

DirectMusicPlayer::DirectMusicPlayer()
    : audioPath(nullptr), currentSegment(nullptr), channelId(0)
{
}

DirectMusicPlayer::~DirectMusicPlayer()
{
    MusicLock lock;
    if (!audioPath)
    {
        return;
    }

    while (currentSegment && !ReleaseSegment(currentSegment))
    {
    }
    static_cast<ComObject*>(audioPath)->Release();
}

char* DirectMusicPlayer::PlaySegment(MusicSegment* segment, unsigned int flags)
{
    MusicLock lock;
    // The download reports an error text, yet it is judged as a status code.
    HRESULT status = reinterpret_cast<HRESULT>(segment->DownloadDirectMusicSegment(this));
    if (status < 0)
    {
        char* error = GetErrorText(status);
        if (EnsureLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureLogger(), "\r\n ");
            LogErrorText(GetLogger(), 336, error);
        }
        return error;
    }

    if (flags & kLoopSegmentFlag)
    {
        segment->SetDirectMusicSegmentLooping(1);
    }

    ComObject* segmentState = nullptr;
    ComObject* path = static_cast<ComObject*>(audioPath);
    status = static_cast<MusicPerformanceInterface*>(g_directMusicSystem->performance)->PlaySegmentEx(
        static_cast<ComObject*>(segment->segment), nullptr, nullptr, flags ^ kSecondarySegmentFlag, 0,
        &segmentState, path, path);
    if (status < 0)
    {
        segment->UnloadDirectMusicSegment(this);
        return ReportDirectMusicError(status, 347);
    }

    segmentState->QueryInterface(kDirectMusicSegmentState8InterfaceId, &segment->playbackState);
    segmentState->Release();

    MusicLock assignmentLock;
    currentSegment = segment;
    return nullptr;
}

__declspec(noinline) char* DirectMusicPlayer::ReleaseSegment(MusicSegment* segment)
{
    MusicLock lock;
    if (!segment)
    {
        return nullptr;
    }

    ComObject* cachedSegment;
    static_cast<ComObject*>(segment->segment)->QueryInterface(kComUnknownInterfaceId,
        reinterpret_cast<void**>(&cachedSegment));
    HRESULT status =
        static_cast<MusicLoaderInterface*>(g_directMusicSystem->loader)->ReleaseObjectByUnknown(cachedSegment);

    char* unloadError = segment->UnloadDirectMusicSegment(this);
    if (!unloadError)
    {
        MusicLock deletionLock;
        delete segment;
        currentSegment = nullptr;
    }

    return status < 0 ? ReportDirectMusicError(status, 379) : unloadError;
}

char* DirectMusicPlayer::SetPan(int pan)
{
    MusicLock lock;
    SoundBufferInterface* buffer = nullptr;
    char* bufferError = GetPathBuffer(audioPath, &buffer);
    if (bufferError)
    {
        return bufferError;
    }

    HRESULT status = buffer->SetPan(pan);
    buffer->Release();
    return status < 0 ? ReportDirectMusicError(status, 432) : nullptr;
}

char* DirectMusicPlayer::SetVolume(int volume)
{
    const DWORD IMMEDIATELY = 0;

    MusicLock lock;
    HRESULT status = static_cast<AudioPathInterface*>(audioPath)->SetVolume(volume, IMMEDIATELY);
    if (SUCCEEDED(status))
    {
        return 0;
    }

    char* error = const_cast<char*>(DXGetErrorString8A(status));
    LogMusicError(LINE_SET_VOLUME_ERROR, error);
    return error;
}

unsigned int DirectMusicPlayer::SelectPlaybackCodeForCategory(unsigned short category)
{
    return category;
}
