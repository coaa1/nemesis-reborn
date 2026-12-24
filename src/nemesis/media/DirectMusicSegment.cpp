#include "media/DirectMusicSegment.h"

#include "base/Logger.h"
#include "game/ScriptAI.h"
#include "media/AudioStream.h"
#include "media/DirectMusicManager.h"
#include "media/DirectMusicPlayer.h"

namespace
{
const char kSourceFile[] = "C:\\projects\\rtc1\\hmvm\\ds8.cpp";
const unsigned int kExtensionLength = 4;
const unsigned int kVorbisOpenMode = 0x41;
const unsigned int kWaveOpenMode = 0xc1;
const unsigned int kDescriptionHasClass = 0x2;
const unsigned int kDescriptionHasStream = 0x800;

// The COM interfaces below follow the DirectMusic 8 SDK, which current Windows headers no longer ship.
struct ComInterface
{
    virtual HRESULT __stdcall QueryInterface(const GUID& interfaceId, void** result) = 0;
    virtual ULONG __stdcall AddRef() = 0;
    virtual ULONG __stdcall Release() = 0;
};

struct SegmentInterface : ComInterface
{
    virtual HRESULT __stdcall GetLength(long* length) = 0;
    virtual HRESULT __stdcall SetLength(long length) = 0;
    virtual HRESULT __stdcall GetRepeats(DWORD* repeats) = 0;
    virtual HRESULT __stdcall SetRepeats(DWORD repeats) = 0;
    virtual HRESULT __stdcall GetDefaultResolution(DWORD* resolution) = 0;
    virtual HRESULT __stdcall SetDefaultResolution(DWORD resolution) = 0;
    virtual HRESULT __stdcall GetTrack(const GUID& type, DWORD groups, DWORD index, void** track) = 0;
    virtual HRESULT __stdcall GetTrackGroup(void* track, DWORD* groups) = 0;
    virtual HRESULT __stdcall InsertTrack(void* track, DWORD groups) = 0;
    virtual HRESULT __stdcall RemoveTrack(void* track) = 0;
    virtual HRESULT __stdcall InitPlay(void** state, void* performance, DWORD flags) = 0;
    virtual HRESULT __stdcall GetGraph(void** graph) = 0;
    virtual HRESULT __stdcall SetGraph(void* graph) = 0;
    virtual HRESULT __stdcall AddNotificationType(const GUID& type) = 0;
    virtual HRESULT __stdcall RemoveNotificationType(const GUID& type) = 0;
    virtual HRESULT __stdcall GetParam(const GUID& type, DWORD groups, DWORD index, long time, long* next,
                                       void* param) = 0;
    virtual HRESULT __stdcall SetParam(const GUID& type, DWORD groups, DWORD index, long time, void* param) = 0;
    virtual HRESULT __stdcall Clone(long start, long end, void** segment) = 0;
    virtual HRESULT __stdcall SetStartPoint(long start) = 0;
    virtual HRESULT __stdcall GetStartPoint(long* start) = 0;
    virtual HRESULT __stdcall SetLoopPoints(long start, long end) = 0;
    virtual HRESULT __stdcall GetLoopPoints(long* start, long* end) = 0;
    virtual HRESULT __stdcall SetPChannelsUsed(DWORD count, DWORD* channels) = 0;
    virtual HRESULT __stdcall SetTrackConfig(const GUID& type, DWORD groups, DWORD index, DWORD flagsOn,
                                             DWORD flagsOff) = 0;
    virtual HRESULT __stdcall GetAudioPathConfig(void** config) = 0;
    virtual HRESULT __stdcall Compose(long time, void* from, void* to, void** composed) = 0;
    virtual HRESULT __stdcall Download(void* audioPath) = 0;
    virtual HRESULT __stdcall Unload(void* audioPath) = 0;
};

struct ObjectDescription
{
    DWORD size;
    DWORD validFields;
    GUID objectId;
    DWORD classId[4];
    FILETIME date;
    DWORD version[2];
    wchar_t name[64];
    wchar_t category[64];
    wchar_t fileName[MAX_PATH];
    __int64 memoryLength;
    void* memoryData;
    ComInterface* stream;
};

struct LoaderInterface : ComInterface
{
    virtual HRESULT __stdcall LoadObject(ObjectDescription* description, const GUID& interfaceId, void** result) = 0;
};

bool HasExtension(const char* filename, const char* extension)
{
    return _stricmp(filename + strlen(filename) - kExtensionLength, extension) == 0;
}

// The error texts are constants of the DirectX library; callers only read them.
char* DescribeError(HRESULT status)
{
    return const_cast<char*>(DXGetErrorString8A(status));
}

Logger* EnsureLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

void LogDirectMusicError(const char* error, int line)
{
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureLogger(), "%s (%d) : DirectMusic error %s", kSourceFile, line, error);
    }
}

void LogUnopenedStream(const char* filename)
{
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureLogger(), "DirectMusic error: Cannot create stream: %s", filename);
    }
}

void LogStreamError(const char* error, int line)
{
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "%s (%d) : DirectMusic error %s", kSourceFile, line, error);
    }
}

// Returns whether the file could be opened; the stream object may exist even if it could not.
bool OpenMusicStream(const char* filename, ComInterface*& stream)
{
    stream = nullptr;
    if (HasExtension(filename, ".ogg"))
    {
        VorbisWaveFile* vorbisFile = new VorbisWaveFile(filename, kVorbisOpenMode);
        stream = reinterpret_cast<ComInterface*>(vorbisFile);
        return vorbisFile->IsOpen() != 0;
    }
    if (HasExtension(filename, ".wav"))
    {
        FileStreamAdapter* waveFile = new FileStreamAdapter(filename, kWaveOpenMode);
        stream = reinterpret_cast<ComInterface*>(waveFile);
        return waveFile->IsOpen() != 0;
    }
    return false;
}

HRESULT LoadSegmentFromStream(ComInterface* stream, void** segment)
{
    ObjectDescription description = {};
    description.size = sizeof(description);
    description.validFields = kDescriptionHasClass | kDescriptionHasStream;
    description.classId[0] = kDirectMusicSegmentClassIdData1;
    description.classId[1] = kDirectMusicSegmentClassIdData2AndData3;
    description.classId[2] = kDirectMusicSegmentClassIdData4LeadingBytes;
    description.classId[3] = kDirectMusicSegmentClassIdData4TrailingBytes;
    description.stream = stream;

    LoaderInterface* loader = static_cast<LoaderInterface*>(g_directMusicSystem->loader);
    const HRESULT status = loader->LoadObject(&description, kDirectMusicSegment8InterfaceId, segment);
    if (SUCCEEDED(status))
    {
        return status;
    }
    loader = static_cast<LoaderInterface*>(g_directMusicSystem->loader);
    return loader->LoadObject(&description, kDirectMusicSegment8InterfaceId, segment);
}

const DWORD kRepeatForever = 0xFFFFFFFF;

// The leading methods of the DirectMusic segment COM interface, up to the one that sets the repeat count.
struct RepeatableMusicSegment
{
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(const GUID& interfaceId, void** object) = 0;
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLength(long* length) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLength(long length) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRepeats(DWORD* repeats) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetRepeats(DWORD repeats) = 0;
};

void LogSegmentLoopingError(const char* error, int line)
{
    if (!EnsureLogger()->reportInvalidThread)
        return;

    LogFormatted(EnsureLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(EnsureLogger(), "%s (%d) : DirectMusic error %s",
                                       "C:\\projects\\rtc1\\hmvm\\ds8.cpp", line, error);
}
}

MusicSegment::MusicSegment() : segment(nullptr), playbackState(nullptr), auxiliaryState(0)
{
    filename[0] = '\0';
}

char* MusicSegment::LoadDirectMusicSegment(const char* filename)
{
    g_criticalSection.Enter();

    ComInterface* stream;
    if (!OpenMusicStream(filename, stream))
    {
        LogUnopenedStream(filename);
        delete stream;
        char* error = DescribeError(E_FAIL);
        LogStreamError(error, 133);
        g_criticalSection.Leave();
        return error;
    }

    stream->AddRef();
    void* loadedSegment = nullptr;
    const HRESULT status = LoadSegmentFromStream(stream, &loadedSegment);
    stream->Release();
    if (FAILED(status))
    {
        char* error = DescribeError(status);
        LogDirectMusicError(error, 161);
        g_criticalSection.Leave();
        return error;
    }

    segment = loadedSegment;
    strcpy(this->filename, filename);
    g_criticalSection.Leave();
    return nullptr;
}

MusicSegment::~MusicSegment()
{
    g_criticalSection.Enter();
    if (playbackState)
    {
        static_cast<ComInterface*>(playbackState)->Release();
    }
    if (segment)
    {
        static_cast<ComInterface*>(segment)->Release();
    }
    g_criticalSection.Leave();
}

char* MusicSegment::DownloadDirectMusicSegment(DirectMusicPlayer* player)
{
    g_criticalSection.Enter();
    const HRESULT status = static_cast<SegmentInterface*>(segment)->Download(player->audioPath);
    char* error = nullptr;
    if (FAILED(status))
    {
        error = DescribeError(status);
        LogDirectMusicError(error, 187);
    }
    g_criticalSection.Leave();
    return error;
}

char* MusicSegment::UnloadDirectMusicSegment(DirectMusicPlayer* player)
{
    g_criticalSection.Enter();
    const HRESULT status = static_cast<SegmentInterface*>(segment)->Unload(player->audioPath);
    char* error = nullptr;
    if (FAILED(status))
    {
        error = DescribeError(status);
        LogDirectMusicError(error, 197);
    }
    g_criticalSection.Leave();
    return error;
}

__declspec(noinline) const char* MusicSegment::SetDirectMusicSegmentLooping(int enable)
{
    g_criticalSection.Enter();

    const char* error = nullptr;
    RepeatableMusicSegment* repeatable = static_cast<RepeatableMusicSegment*>(segment);
    const HRESULT status = repeatable->SetRepeats(enable ? kRepeatForever : 0);
    if (FAILED(status))
    {
        error = DXGetErrorString8A(status);
        LogSegmentLoopingError(error, 204);
    }

    g_criticalSection.Leave();
    return error;
}
