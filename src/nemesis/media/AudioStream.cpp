#include "media/AudioStream.h"

#include "base/Logger.h"
#include "base/Memory.h"
#include "media/OggVorbisFile.h"
#include "platform/CriticalSection.h"
#include "resource/File.h"

#include <new>

namespace
{
void OpenAdapterFile(FileStreamAdapter& adapter, const char* fileName, unsigned int mode)
{
    adapter.referenceCount = 0;
    adapter.fileName[0] = '\0';
    adapter.position = 0;
    adapter.openMode = 0;
    adapter.backingStream = new DelegatingFileStream;
    if (!adapter.backingStream->OpenFileAndStoreResult(fileName, mode))
    {
        delete adapter.backingStream;
        adapter.backingStream = nullptr;
    }
    adapter.openMode = mode;
    strcpy(adapter.fileName, fileName);
}

enum
{
    StreamSeekFromBeginning = 0
};

enum SeekOrigin
{
    SeekFromBeginning = 0,
    SeekFromCurrentPosition = 1
};

struct TransferBuffer
{
    explicit TransferBuffer(unsigned int size) : data(malloc(size))
    {
    }

    ~TransferBuffer()
    {
        free(data);
    }

    void* data;
};

constexpr int CurrentVorbisLink = -1;
constexpr int AllVorbisLinks = -1;
constexpr unsigned int PcmBitsPerSample = 16;
constexpr unsigned int PcmBytesPerSample = PcmBitsPerSample / 8;
constexpr unsigned int PcmFormatChunkSize = 16;
constexpr unsigned int PcmRiffChunkPrefixBytes = 8;
constexpr unsigned int RiffPayloadOverhead = sizeof(PcmWaveHeader) - PcmRiffChunkPrefixBytes;

class AudioDecoderLockGuard
{
public:
    AudioDecoderLockGuard(const AudioDecoderLockGuard&) = delete;
    AudioDecoderLockGuard& operator=(const AudioDecoderLockGuard&) = delete;

    AudioDecoderLockGuard()
    {
        g_audioDecoderLock.Enter();
    }

    ~AudioDecoderLockGuard()
    {
        g_audioDecoderLock.Leave();
    }
};

void FillPcmWaveHeader(PcmWaveHeader& header, const vorbis_info& info,
                             unsigned int bytesPerFrame, unsigned int dataSize)
{
    CopyMemory(header.riffSignature, "RIFF", sizeof(header.riffSignature));
    header.riffChunkSize = dataSize + RiffPayloadOverhead;
    CopyMemory(header.formatAndDataHeaders.waveSignature, "WAVE", sizeof(header.formatAndDataHeaders.waveSignature));
    CopyMemory(header.formatAndDataHeaders.formatSignature, "fmt ", sizeof(header.formatAndDataHeaders.formatSignature));
    header.formatAndDataHeaders.formatChunkSize = PcmFormatChunkSize;
    header.formatAndDataHeaders.formatTag = WAVE_FORMAT_PCM;
    header.formatAndDataHeaders.channels = static_cast<unsigned short>(info.channels);
    header.formatAndDataHeaders.bitsPerSample = PcmBitsPerSample;
    header.formatAndDataHeaders.sampleRate = info.sampleRate;
    header.formatAndDataHeaders.blockAlign = static_cast<unsigned short>(bytesPerFrame);
    header.formatAndDataHeaders.bytesPerSecond = bytesPerFrame * info.sampleRate;
    CopyMemory(header.formatAndDataHeaders.dataSignature, "data", sizeof(header.formatAndDataHeaders.dataSignature));
    header.formatAndDataHeaders.dataSize = dataSize;
}

constexpr unsigned int WaveHeaderSize = 44;
constexpr unsigned int RiffChunkPrefixSize = 8;
constexpr int PcmSampleBytes = 2;

enum
{
    SeekFromStart = 0,
    SeekFromCurrent = 1,
    SeekFromEnd = 2
};

class WaveFileOwner
{
public:
    explicit WaveFileOwner(VorbisWaveFile* value) : file(value)
    {
    }

    ~WaveFileOwner()
    {
        delete file;
    }

    VorbisWaveFile* Release()
    {
        VorbisWaveFile* releasedFile = file;
        file = nullptr;
        return releasedFile;
    }

    VorbisWaveFile* volatile file;
};

class AudioDecoderGuard
{
public:
    AudioDecoderGuard()
    {
        g_audioDecoderLock.Enter();
    }

    ~AudioDecoderGuard()
    {
        g_audioDecoderLock.Leave();
    }
};
}

unsigned int ComStream::AddRef(ComStream* stream)
{
    return ++stream->referenceCount;
}

unsigned int ComStream::Release(ComStream* stream)
{
    const unsigned int remaining = --stream->referenceCount;
    if (remaining == 0)
    {
        delete stream;
    }
    return remaining;
}

int ComStream::Read(ComStream* stream, void* buffer, unsigned int byteCount, unsigned int* bytesRead)
{
    stream->SeekBackingStream(stream->position, SeekFromBeginning);
    const int status = stream->ReadData(buffer, byteCount, bytesRead);
    stream->position = stream->SeekBackingStream(0, SeekFromCurrentPosition);
    return status < 0 ? E_FAIL : S_OK;
}

int ComStream::Write(ComStream* stream, const void* buffer, unsigned int byteCount, unsigned int* bytesWritten)
{
    stream->SeekBackingStream(stream->position, SeekFromBeginning);
    const int status = stream->WriteData(buffer, byteCount, bytesWritten);
    stream->position = stream->SeekBackingStream(0, SeekFromCurrentPosition);
    return status < 0 ? E_FAIL : S_OK;
}

int ComStream::Seek(ComStream* stream, long long offset, unsigned int origin, unsigned long long* newPosition)
{
    stream->position = stream->SeekBackingStream(static_cast<int>(offset), origin);
    if (newPosition)
    {
        *newPosition = static_cast<unsigned int>(stream->position);
    }
    return S_OK;
}

void ComStream::SetSize(ComStream* stream, unsigned long long newSize)
{
    stream->position = stream->SeekBackingStream(static_cast<int>(newSize), SeekFromBeginning);
    stream->QueryBackingStreamStatus();
}

unsigned int ComStream::CopyTo(ComStream* stream, ComStream* destination, unsigned long long byteCount,
    unsigned long long* bytesRead, unsigned long long* bytesWritten)
{
    const unsigned int bufferSize = static_cast<unsigned int>(byteCount);
    TransferBuffer buffer(bufferSize);
    stream->Read(stream, buffer.data, bufferSize, reinterpret_cast<unsigned int*>(bytesRead));
    return destination->Write(destination, buffer.data, bufferSize, reinterpret_cast<unsigned int*>(bytesWritten));
}

int ComStream::Stat(ComStream* stream, void* output, unsigned int flags)
{
    const unsigned int size = stream->GetBackingStreamResult();
    STATSTG* info = static_cast<STATSTG*>(output);
    memset(info, 0, sizeof(STATSTG));
    if (flags != STATFLAG_NONAME)
    {
        // The buffer is sized from the second character on, as the game always did.
        info->pwcsName = static_cast<LPOLESTR>(CoTaskMemAlloc(strlen(stream->fileName + 1) * sizeof(WCHAR)));
        mbstowcs(info->pwcsName, stream->fileName, strlen(stream->fileName) + 1);
    }
    info->cbSize.LowPart = size;
    info->type = STGTY_STREAM;
    info->cbSize.HighPart = 0;
    return S_OK;
}

FileStreamAdapter::FileStreamAdapter(const char* fileName, unsigned int mode)
{
    OpenAdapterFile(*this, fileName, mode);
}

int FileStreamAdapter::IsOpen()
{
    return backingStream != nullptr;
}

int FileStreamAdapter::Clone(FileStreamAdapter* source, FileStreamAdapter** result)
{
    FileStreamAdapter* clone = new FileStreamAdapter(*source, OpenAdapterFile);
    clone->AddRef(clone);
    unsigned long long newPosition;
    clone->Seek(clone, source->position, StreamSeekFromBeginning, &newPosition);
    *result = clone;
    return S_OK;
}

int FileStreamAdapter::ReadData(void* buffer, unsigned int byteCount, unsigned int* bytesRead)
{
    return backingStream->TestTargetFirstTernaryCallForZero(buffer, byteCount, bytesRead) ? S_OK : E_FAIL;
}

int FileStreamAdapter::WriteData(const void* buffer, unsigned int byteCount, unsigned int* bytesWritten)
{
    return backingStream->Write(buffer, byteCount, bytesWritten) ? S_OK : E_FAIL;
}

int FileStreamAdapter::SeekBackingStream(int offset, int origin)
{
    backingStream->Seek(offset, origin);
    return S_OK;
}

int FileStreamAdapter::QueryBackingStreamStatus()
{
    return backingStream->TruncateAtPosition() ? S_OK : E_FAIL;
}

int FileStreamAdapter::GetBackingStreamResult()
{
    return backingStream->GetSize();
}

VorbisWaveFile::VorbisWaveFile(const char* path, unsigned int mode)
{
    AudioDecoderLockGuard lock;
    openMode = mode;
    referenceCount = 0;
    strcpy(filename, path);

    stream = new DelegatingFileStream;
    if (!stream->OpenFileAndStoreResult(path, mode))
    {
        delete stream;
        stream = nullptr;
        return;
    }

    if (Vorbis_OpenCallbacks(stream, &decoder, nullptr, 0,
                            ReadDecoderInput, SeekDecoderInput, CloseDecoderInput,
                            InvokeObjectVirtualWithoutArguments) != 0)
    {
        stream = nullptr;
        return;
    }

    vorbis_info* info = Vorbis_GetInfo(&decoder, CurrentVorbisLink);
    const __int64 totalFrames = Vorbis_GetPcmTotal(&decoder, AllVorbisLinks);
    if (totalFrames < 0 || !info)
    {
        Vorbis_Clear(&decoder);
        stream = nullptr;
        return;
    }

    bytesPerFrame = static_cast<unsigned int>(info->channels) * PcmBytesPerSample;
    frameCount = static_cast<unsigned int>(totalFrames);
    const unsigned int dataSize = bytesPerFrame * frameCount;
    position = 0;

    FillPcmWaveHeader(waveHeader, *info, bytesPerFrame, dataSize);
}

unsigned int VorbisWaveFile::Write(unsigned int streamContext, unsigned int sourceAddress,
                                  unsigned int byteCount, unsigned int bytesWrittenAddress)
{
    return E_FAIL;
}

unsigned int VorbisWaveFile::SetSize(VorbisWaveFile* file, unsigned int sizeLow, unsigned int sizeHigh)
{
    return E_FAIL;
}

unsigned int ComStream::Commit(ComStream* stream, unsigned int flags)
{
    return E_FAIL;
}

unsigned int ComStream::Revert(ComStream* stream)
{
    return E_FAIL;
}

unsigned int ComStream::LockRegion(ComStream* stream, unsigned long long offset, unsigned long long byteCount,
                                   unsigned int lockType)
{
    return E_FAIL;
}

int VorbisWaveFile::IsOpen()
{
    return stream != nullptr;
}

long ComStream::QueryInterface(ComStream* stream, const void* requestedId, void** result)
{
    *result = nullptr;
    if (memcmp(requestedId, kStreamInterfaceId, sizeof(kStreamInterfaceId)) == 0 ||
        memcmp(requestedId, &kComUnknownInterfaceId, sizeof(kComUnknownInterfaceId)) == 0)
    {
        *result = stream;
        stream->AddRef(stream);
        return S_OK;
    }
    return E_NOINTERFACE;
}

unsigned int VorbisWaveFile::AddRef(VorbisWaveFile* file)
{
    AudioDecoderGuard lock;
    return ++file->referenceCount;
}

unsigned int VorbisWaveFile::Release(VorbisWaveFile* file)
{
    AudioDecoderGuard lock;
    unsigned int remaining = --file->referenceCount;
    if (remaining == 0)
    {
        delete file;
    }
    return remaining;
}

HRESULT VorbisWaveFile::Read(VorbisWaveFile* file, void* destination, unsigned int count, unsigned int* bytesRead)
{
    AudioDecoderGuard lock;
    if (!file->stream)
    {
        DebugPrintf("Bug\n");
    }

    unsigned int startPosition = file->position;
    unsigned int size = file->GetSize();
    if (startPosition >= size)
    {
        if (bytesRead)
        {
            *bytesRead = 0;
        }
        return E_FAIL;
    }

    unsigned char* output = static_cast<unsigned char*>(destination);
    unsigned int completed = 0;
    if (startPosition < WaveHeaderSize)
    {
        completed = WaveHeaderSize - startPosition;
        const unsigned char* headerBytes = reinterpret_cast<const unsigned char*>(&file->waveHeader);
        if (count < completed)
        {
            CopyMemory(output, headerBytes + startPosition, count);
            file->position += count;
            if (bytesRead)
            {
                *bytesRead = count;
            }
            return S_OK;
        }
        CopyMemory(output, headerBytes + startPosition, completed);
        file->position = WaveHeaderSize;
    }

    int section;
    while (completed < count)
    {
        int received = Vorbis_Read(file->decoder, output + completed, count - completed, 0, PcmSampleBytes, 1, &section);
        if (received <= 0)
        {
            break;
        }
        completed += received;
        file->position += received;
    }

    if (bytesRead)
    {
        *bytesRead = completed;
    }
    if (completed != count)
    {
        DebugPrintf("BUg\n");
    }
    return completed == count ? S_OK : E_FAIL;
}

HRESULT VorbisWaveFile::Seek(VorbisWaveFile* file, unsigned int offset, unsigned int offsetHigh, unsigned int origin,
                            unsigned int* newPosition)
{
    AudioDecoderGuard lock;
    if (!file->stream)
    {
        DebugPrintf("Bug\n");
    }

    unsigned int targetPosition = offset;
    switch (origin)
    {
    case SeekFromStart:
        break;
    case SeekFromCurrent:
        targetPosition += file->position;
        break;
    case SeekFromEnd:
        targetPosition = file->GetSize() - offset;
        break;
    default:
        return E_FAIL;
    }

    if (targetPosition < WaveHeaderSize)
    {
        if (Vorbis_PcmSeek(file->decoder, 0) != 0)
        {
            return E_FAIL;
        }
    }
    else
    {
        unsigned int frame = (targetPosition - WaveHeaderSize) / file->bytesPerFrame;
        if (frame > file->frameCount)
        {
            return E_FAIL;
        }
        if (frame < file->frameCount && Vorbis_PcmSeek(file->decoder, frame) != 0)
        {
            return E_FAIL;
        }
    }

    file->position = targetPosition;
    if (newPosition)
    {
        newPosition[0] = targetPosition;
        newPosition[1] = 0;
    }
    return S_OK;
}

HRESULT VorbisWaveFile::Stat(VorbisWaveFile* file, void* info, unsigned int flags)
{
    STATSTG* statistics = static_cast<STATSTG*>(info);
    memset(statistics, 0, sizeof(STATSTG));
    if (flags != STATFLAG_NONAME)
    {
        // The buffer is sized from the second character on, as the game always did.
        statistics->pwcsName = static_cast<LPOLESTR>(CoTaskMemAlloc(strlen(file->filename + 1) * sizeof(WCHAR)));
        mbstowcs(statistics->pwcsName, file->filename, strlen(file->filename) + 1);
    }
    statistics->type = STGTY_STREAM;
    statistics->cbSize.LowPart = file->GetSize();
    statistics->cbSize.HighPart = 0;
    return S_OK;
}

HRESULT VorbisWaveFile::Clone(VorbisWaveFile* file, VorbisWaveFile** result)
{
    AudioDecoderGuard lock;
    *result = nullptr;
    if (!file->IsOpen())
    {
        return E_FAIL;
    }

    WaveFileOwner copy(new VorbisWaveFile(file->filename, file->openMode));
    if (copy.file->IsOpen() && copy.file->Seek(copy.file, file->position, 0, SeekFromStart, nullptr) >= 0)
    {
        copy.file->AddRef(copy.file);
        *result = copy.Release();
        return S_OK;
    }
    return E_FAIL;
}

unsigned int VorbisWaveFile::GetSize()
{
    return waveHeader.riffChunkSize + RiffChunkPrefixSize;
}

unsigned int ReadDecoderInput(void* buffer, unsigned int elementSize, unsigned int elementCount,
                             DelegatingFileStream* stream)
{
    unsigned int bytesRead;
    stream->TestTargetFirstTernaryCallForZero(buffer, elementSize * elementCount, &bytesRead);
    return bytesRead / elementSize;
}

void SeekDecoderInput(DelegatingFileStream* stream, unsigned int offset, unsigned int offsetHigh, unsigned int origin)
{
    stream->Seek(static_cast<int>(offset), origin);
}

int CloseDecoderInput(DelegatingFileStream* stream)
{
    delete stream;
    return 0;
}

void InvokeObjectVirtualWithoutArguments(DelegatingFileStream* stream)
{
    stream->GetPosition();
}

void InitializeAudioDecoderSynchronization()
{
    new (&g_audioDecoderLock) CountedCriticalSection;
    atexit(DestroyAudioDecoderSynchronization);
}

void DestroyAudioDecoderSynchronization()
{
    g_audioDecoderLock.~CountedCriticalSection();
}
