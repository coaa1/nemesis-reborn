#pragma once
#include "media/OggVorbisFile.h"
#include "platform/CriticalSection.h"
#include "resource/File.h"
#include "platform/Win32.h"

class CountedCriticalSection;
class DelegatingFileStream;
class FileStreamAdapter;
struct OggVorbisFile;
struct PcmFormatAndDataHeaders;
struct PcmWaveHeader;

#pragma pack(push, 2)
// Defines the COM stream interface implemented by the file stream adapter.
class ComStream
{
public:
    virtual long QueryInterface(ComStream* stream, const void* requestedId, void** result);
    virtual unsigned int AddRef(ComStream* stream);
    virtual unsigned int Release(ComStream* stream);
    virtual int Read(ComStream* stream, void* buffer, unsigned int byteCount, unsigned int* bytesRead);
    virtual int Write(ComStream* stream, const void* buffer, unsigned int byteCount, unsigned int* bytesWritten);
    virtual int Seek(ComStream* stream, long long offset, unsigned int origin, unsigned long long* newPosition);
    virtual void SetSize(ComStream* stream, unsigned long long newSize);
    virtual unsigned int CopyTo(ComStream* stream, ComStream* destination, unsigned long long byteCount, unsigned long long* bytesRead, unsigned long long* bytesWritten);
    virtual unsigned int Commit(ComStream* stream, unsigned int flags);
    virtual unsigned int Revert(ComStream* stream);
    virtual unsigned int LockRegion(ComStream* stream, unsigned long long offset, unsigned long long byteCount, unsigned int lockType);
    virtual unsigned int UnlockRegion(unsigned int argument1, unsigned int argument2, unsigned int argument3, unsigned int argument4, unsigned int argument5, unsigned int argument6);
    virtual int Stat(ComStream* stream, void* output, unsigned int flags);
    virtual int Clone(FileStreamAdapter* source, FileStreamAdapter** result) = 0;
    virtual ~ComStream();
    virtual int ReadData(void* buffer, unsigned int byteCount, unsigned int* bytesRead) = 0;
    virtual int WriteData(const void* buffer, unsigned int byteCount, unsigned int* bytesWritten) = 0;
    virtual int SeekBackingStream(int offset, int origin) = 0;
    virtual int QueryBackingStreamStatus() = 0;
    virtual int GetBackingStreamResult() = 0;
    virtual int IsOpen() = 0;

    unsigned int referenceCount;
    char fileName[260];
    int position;
};

// Reference-counted IStream adapter owning a separately opened backing file stream.
class FileStreamAdapter : public ComStream
{
public:
    virtual int Clone(FileStreamAdapter* source, FileStreamAdapter** result);
    virtual ~FileStreamAdapter();
    virtual int ReadData(void* buffer, unsigned int byteCount, unsigned int* bytesRead);
    virtual int WriteData(const void* buffer, unsigned int byteCount, unsigned int* bytesWritten);
    virtual int SeekBackingStream(int offset, int origin);
    virtual int QueryBackingStreamStatus();
    virtual int GetBackingStreamResult();
    virtual int IsOpen();
    FileStreamAdapter(const char* fileName, unsigned int mode);
    FileStreamAdapter() {}
    template<class Initializer>
    FileStreamAdapter(const FileStreamAdapter& source, Initializer initialize)
    {
        initialize(*this, source.fileName, source.openMode);
    }

    unsigned int openMode;
    DelegatingFileStream* backingStream;
};

// PCM wave format fields and data chunk header following the RIFF chunk length.
struct PcmFormatAndDataHeaders
{

    unsigned char waveSignature[4];
    unsigned char formatSignature[4];
    unsigned int formatChunkSize;
    unsigned short formatTag;
    unsigned short channels;
    unsigned int sampleRate;
    unsigned int bytesPerSecond;
    unsigned short blockAlign;
    unsigned short bitsPerSample;
    unsigned char dataSignature[4];
    unsigned int dataSize;
};

// Serialized PCM wave header containing the RIFF chunk length and format and data headers.
struct PcmWaveHeader
{

    unsigned char riffSignature[4];
    unsigned int riffChunkSize;
    PcmFormatAndDataHeaders formatAndDataHeaders;
};

// Packed callback-based audio decoder exposing synthesized sixteen-bit PCM WAV data.
class VorbisWaveFile
{
public:
    virtual long QueryInterface(void* object, const void* requestedId, void** result);
    virtual unsigned int AddRef(VorbisWaveFile* file);
    virtual unsigned int Release(VorbisWaveFile* file);
    virtual HRESULT Read(VorbisWaveFile* file, void* destination, unsigned int count, unsigned int* bytesRead);
    virtual unsigned int Write(unsigned int streamContext, unsigned int sourceAddress, unsigned int byteCount, unsigned int bytesWrittenAddress);
    virtual HRESULT Seek(VorbisWaveFile* file, unsigned int offset, unsigned int offsetHigh, unsigned int origin, unsigned int* newPosition);
    virtual unsigned int SetSize(VorbisWaveFile* file, unsigned int sizeLow, unsigned int sizeHigh);
    virtual unsigned int CopyTo(unsigned int argument1, unsigned int argument2, unsigned int argument3, unsigned int argument4, unsigned int argument5, unsigned int argument6);
    virtual unsigned int Commit(unsigned int stream, unsigned int flags);
    virtual unsigned int Revert(unsigned int argument);
    virtual unsigned int LockRegion(unsigned int argument1, unsigned int argument2, unsigned int argument3, unsigned int argument4, unsigned int argument5, unsigned int argument6);
    virtual unsigned int UnlockRegion(unsigned int argument1, unsigned int argument2, unsigned int argument3, unsigned int argument4, unsigned int argument5, unsigned int argument6);
    virtual HRESULT Stat(VorbisWaveFile* file, void* info, unsigned int flags);
    virtual HRESULT Clone(VorbisWaveFile* file, VorbisWaveFile** result);
    virtual ~VorbisWaveFile();
    virtual unsigned int GetSize();
    virtual int IsOpen();
    VorbisWaveFile(const char* filename, unsigned int openMode);

    DelegatingFileStream* stream;
    unsigned int referenceCount;
    char filename[260];
    unsigned int openMode;
    OggVorbisFile decoder;
    PcmWaveHeader waveHeader;
    unsigned int position;
    unsigned int bytesPerFrame;
    unsigned int frameCount;
};

// Packed reference-counted stream exposing decoded audio with a synthetic wave header.
class DecodedWaveStream
{
public:

    void** virtualTable;
    DelegatingFileStream* stream;
    unsigned int referenceCount;
    char filePath[260];
    unsigned int openMode;
    unsigned char decoderState[702];
    unsigned char waveHeader[44];
    unsigned int position;
    unsigned int bytesPerFrame;
    unsigned int frameCount;
};
#pragma pack(pop)

unsigned int ReadDecoderInput(void* buffer, unsigned int elementSize, unsigned int elementCount, DelegatingFileStream* stream);
void SeekDecoderInput(DelegatingFileStream* stream, unsigned int offset, unsigned int offsetHigh, unsigned int origin);
int CloseDecoderInput(DelegatingFileStream* stream);
void InvokeObjectVirtualWithoutArguments(DelegatingFileStream* stream);
void InitializeAudioDecoderSynchronization();
void DestroyAudioDecoderSynchronization();

extern const GUID kComUnknownInterfaceId;
extern const unsigned int kStreamInterfaceId[4];
extern CountedCriticalSection g_audioDecoderLock;
