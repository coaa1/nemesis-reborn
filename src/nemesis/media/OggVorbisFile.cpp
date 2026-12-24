#include "media/OggVorbisFile.h"

#include "game/ScriptGaika.h"
#include "platform/CRuntime.h"
#include "platform/Win32.h"

namespace
{
enum
{
    VorbisReadChunkSize = 8500,
    VorbisReadError = -128,
    VorbisFault = -129,
    VorbisInvalidArgument = -131,
    VorbisNotVorbis = -132,
    VorbisBadHeader = -133,
    VorbisPartOpen = 1,
    VorbisOpened = 2,
    VorbisStreamSet = 3,
    VorbisHeaderCount = 3,
    VorbisNoPage = -1,
    VorbisEndOfFile = -2,
    VorbisUnboundedSearch = -1,
    VorbisUnknownPcmLength = -1,
    OggPacketHole = -1
};

int AddWithWrap(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int SubtractWithWrap(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int ReadVorbisHeaderPackets(OggVorbisFile* file, vorbis_info* info,
                                  vorbis_comment* comments, ogg_page* page)
{
    ogg_packet packet;
    int completedHeaders = 0;
    for (;;)
    {
        ogg_stream_pagein(&file->streamState, page);
        for (;;)
        {
            const int status = ogg_stream_packetout(&file->streamState, &packet);
            if (status == 0)
                break;
            if (status == OggPacketHole)
                return VorbisBadHeader;
            const int error = vorbis_synthesis_headerin(info, comments, &packet);
            if (error != 0)
                return error;
            if (++completedHeaders == VorbisHeaderCount)
                return 0;
        }
        if (Vorbis_GetNextPage(file, page, VorbisReadChunkSize) < 0)
            return VorbisBadHeader;
    }
}

enum VorbisReadyState
{
    VorbisReadyStatePartOpen = 1,
    VorbisReadyStateOpened = 2,
    VorbisReadyStateStreamSet = 3,
    VorbisDecodeReady = 4
};

enum VorbisStatus
{
    VorbisHole = -3,
    VorbisBadLink = -137
};

const int BitsPerByte = 8;
const int UnboundedPageSearch = -1;

int OverlapSamples(int previousBlockSize, int blockSize)
{
    return static_cast<int>(static_cast<unsigned int>(previousBlockSize) +
                            static_cast<unsigned int>(blockSize)) >> 2;
}

// Copies whole words first, then the remaining bytes, like the inlined copy of the original.
void CopyBlockBytes(void* destination, const void* source, unsigned int size)
{
    unsigned char* output = static_cast<unsigned char*>(destination);
    const unsigned char* input = static_cast<const unsigned char*>(source);
    for (unsigned int word = 0; word < size / sizeof(unsigned int); ++word)
    {
        unsigned int value;
        memcpy(&value, input, sizeof(value));
        memcpy(output, &value, sizeof(value));
        input += sizeof(value);
        output += sizeof(value);
    }
    for (unsigned int byte = 0; byte < size % sizeof(unsigned int); ++byte)
    {
        *output++ = *input++;
    }
}

enum
{
    VorbisInitialized = 4
};

enum VorbisError
{
    VorbisErrorEndOfFile = -2,
    VorbisErrorReadFailed = -128,
    VorbisDecodeFault = -129,
    VorbisDecodeInvalidArgument = -131,
    VorbisNotSeekable = -138
};

const int VorbisSeekChunkSize = 8500;
const int VorbisSeekInterpolationDistance = 44100;

int FailPcmSeek(OggVorbisFile* file, int error)
{
    file->pcmOffset = -1;
    Vorbis_ClearDecodeState(file);
    return error;
}

struct ScratchOggStream
{
    ogg_stream_state streamState{};

    bool needsClear = true;

    void Clear()
    {
        ogg_stream_clear(&streamState);
        needsClear = false;
    }

    ~ScratchOggStream()
    {
        if (needsClear)
            ogg_stream_clear(&streamState);
    }
};

int SeekToPacketBeforeSample(OggVorbisFile& file, __int64 samplePosition)
{
    int previousBlockSize = 0;
    int seekStatus = Vorbis_PcmSeekPage(&file, samplePosition);
    if (seekStatus < 0)
        return seekStatus;

    ogg_page page;
    ogg_packet packet;
    for (;;)
    {
        int packetStatus = ogg_stream_packetpeek(&file.streamState, &packet);
        if (packetStatus > 0)
        {
            int blockSize = vorbis_packet_blocksize(&file.linkInfo[file.currentLink], &packet);
            if (previousBlockSize != 0)
                file.pcmOffset += OverlapSamples(previousBlockSize, blockSize);

            int nextBlockSize = vorbis_info_blocksize(file.linkInfo, 1);
            if (file.pcmOffset + OverlapSamples(nextBlockSize, blockSize) >= samplePosition)
                break;

            ogg_stream_packetout(&file.streamState, nullptr);
            if (packet.granulePosition >= 0)
            {
                file.pcmOffset = packet.granulePosition;
                for (int link = 0; link < file.currentLink; ++link)
                    file.pcmOffset += file.pcmLengths[link];
            }
            previousBlockSize = blockSize;
            continue;
        }

        if (packetStatus < 0 && packetStatus != VorbisHole)
            break;
        if (Vorbis_GetNextPage(&file, &page, -1) < 0)
            break;

        int serialNumber = ogg_page_serialno(&page);
        if (file.currentSerialNumber != static_cast<unsigned int>(serialNumber))
            Vorbis_ClearDecodeState(&file);

        if (file.readyState < VorbisStreamSet)
        {
            serialNumber = ogg_page_serialno(&page);
            file.currentSerialNumber = serialNumber;
            int link = 0;
            for (; link < file.linkCount; ++link)
            {
                if (file.serialNumbers[link] == serialNumber)
                    break;
            }
            if (link == file.linkCount)
                return VorbisBadLink;

            file.currentLink = link;
            ogg_stream_init(&file.streamState, serialNumber);
            ogg_stream_reset(&file.streamState);
            file.readyState = VorbisStreamSet;
            previousBlockSize = 0;
        }
        ogg_stream_pagein(&file.streamState, &page);
    }

    return 0;
}

enum
{
    VorbisNeedsData = 0,
    VorbisEndOfInput = -2,
    UnknownGranulePosition = -1,
    CurrentVorbisLink = -1,
    AllVorbisLinks = -1,
    LongVorbisBlock = 1,
    BlockOverlapShift = 2
};

enum PcmFormat
{
    Pcm8SampleBytes = 1,
    Pcm8Minimum = -128,
    Pcm8Maximum = 127,
    Pcm8UnsignedBias = 128,
    Pcm16Minimum = -32768,
    Pcm16Maximum = 32767,
    Pcm16UnsignedBias = 32768
};

int RoundPcmSample(double value)
{
    const double roundingBias = 6755399441055744.0;
    const double inputLimit = 4294967296.0;
    const double minimumInteger = -2147483648.0;
    const double integerLimit = 2147483648.0;
    if (!(value >= -inputLimit && value <= inputLimit))
        return static_cast<int>(minimumInteger);

    volatile double biased = value + roundingBias;
    const double rounded = biased - roundingBias;
    if (rounded < minimumInteger || rounded >= integerLimit)
        return static_cast<int>(minimumInteger);
    return static_cast<int>(rounded);
}

int ConvertPcmSample(float sample, float scale, int minimum, int maximum)
{
    volatile double scaled = static_cast<double>(sample) * scale;
    const int value = RoundPcmSample(scaled);
    if (value > maximum)
        return maximum;
    if (value < minimum)
        return minimum;
    return value;
}

int DecodeBufferedPacket(OggVorbisFile& file)
{
    ogg_packet packet;
    for (;;)
    {
        const int packetStatus = ogg_stream_packetout(&file.streamState, &packet);
        if (packetStatus == OggPacketHole)
            return VorbisHole;
        if (packetStatus <= 0)
            return VorbisNeedsData;

        __int64 position = packet.granulePosition;
        if (vorbis_synthesis(&file.block, &packet) != 0)
            continue;

        const int bufferedBefore = vorbis_synthesis_pcmout(&file.dspState, nullptr);
        vorbis_synthesis_blockin(&file.dspState, &file.block);
        const int bufferedAfter = vorbis_synthesis_pcmout(&file.dspState, nullptr);
        file.sampleTrack += static_cast<double>(static_cast<int>(static_cast<unsigned int>(bufferedAfter) -
                                                                 static_cast<unsigned int>(bufferedBefore)));
        file.bitTrack += static_cast<double>(static_cast<int>(static_cast<unsigned int>(packet.bytes) *
                                                              BitsPerByte));
        if (position != UnknownGranulePosition && !packet.endOfStream)
        {
            const int precedingLinks = file.seekable ? file.currentLink : 0;
            position -= vorbis_synthesis_pcmout(&file.dspState, nullptr);
            for (int link = 0; link < precedingLinks; ++link)
                position += file.pcmLengths[link];
            file.pcmOffset = position;
        }
        return 1;
    }
}

bool SelectSeekableLink(OggVorbisFile& file, ogg_page& page)
{
    const int serialNumber = ogg_page_serialno(&page);
    file.currentSerialNumber = serialNumber;
    int link = 0;
    while (link < file.linkCount && file.serialNumbers[link] != serialNumber)
        ++link;
    if (link == file.linkCount)
        return false;

    file.currentLink = link;
    ogg_stream_init(&file.streamState, serialNumber);
    ogg_stream_reset(&file.streamState);
    file.readyState = VorbisStreamSet;
    return true;
}
}

__declspec(noinline) int Vorbis_Clear(OggVorbisFile* file)
{
    if (!file)
        return 0;

    vorbis_block_clear(&file->block);
    vorbis_dsp_clear(&file->dspState);
    ogg_stream_clear(&file->streamState);
    if (file->linkInfo && file->linkCount != 0)
    {
        for (int link = 0; link < file->linkCount; ++link)
        {
            vorbis_info_clear(&file->linkInfo[link]);
            vorbis_comment_clear(&file->linkComments[link]);
        }
        free(file->linkInfo);
        free(file->linkComments);
    }
    if (file->dataOffsets)
        free(file->dataOffsets);
    if (file->pcmLengths)
        free(file->pcmLengths);
    if (file->serialNumbers)
        free(file->serialNumbers);
    if (file->linkOffsets)
        free(file->linkOffsets);
    ogg_sync_clear(&file->syncState);
    if (file->dataSource)
        file->closeCallback(file->dataSource);
    *file = OggVorbisFile();
    return 0;
}

__declspec(noinline) void Vorbis_OpenCallbacks(
    void* source, OggVorbisFile* file, const void* initialData, unsigned int initialSize,
    unsigned int (__cdecl *readCallback)(void*, unsigned int, unsigned int, void*),
    int (__cdecl *seekCallback)(void*, __int64, int),
    int (__cdecl *closeCallback)(void*), int (__cdecl *tellCallback)(void*))
{
    if (Vorbis_OpenStageOne(source, file, initialData, initialSize,
                           readCallback, seekCallback, closeCallback, tellCallback) == 0)
        Vorbis_OpenStageTwo(file);
}

int Vorbis_OpenStageOne(
    void* source, OggVorbisFile* file, const void* initialData, unsigned int initialSize,
    unsigned int (__cdecl *readCallback)(void*, unsigned int, unsigned int, void*),
    int (__cdecl *seekCallback)(void*, __int64, int),
    int (__cdecl *closeCallback)(void*), int (__cdecl *tellCallback)(void*))
{
    const int seekStatus = source ? seekCallback(source, 0, SEEK_CUR) : -1;
    memset(file, 0, sizeof(*file));
    file->readCallback = readCallback;
    file->seekCallback = seekCallback;
    file->dataSource = source;
    file->closeCallback = closeCallback;
    file->tellCallback = tellCallback;
    ogg_sync_init(&file->syncState);
    if (initialData)
    {
        char* buffer = ogg_sync_buffer(&file->syncState, initialSize);
        CopyBlockBytes(buffer, initialData, initialSize);
        ogg_sync_wrote(&file->syncState, initialSize);
    }
    if (seekStatus != -1)
        file->seekable = 1;
    file->linkCount = 1;
    file->linkInfo = static_cast<vorbis_info*>(calloc(1, sizeof(vorbis_info)));
    file->linkComments = static_cast<vorbis_comment*>(calloc(file->linkCount, sizeof(vorbis_comment)));
    const int status = Vorbis_FetchHeaders(file, file->linkInfo, file->linkComments,
                                         &file->currentSerialNumber, nullptr);
    if (status < 0)
    {
        file->dataSource = nullptr;
        Vorbis_Clear(file);
        return status;
    }
    if (file->readyState < VorbisReadyStatePartOpen)
        file->readyState = VorbisReadyStatePartOpen;
    return status;
}

__declspec(noinline) int Vorbis_FetchHeaders(OggVorbisFile* file, vorbis_info* info, vorbis_comment* comments,
                                          unsigned int* serialNumber, ogg_page* page)
{
    ogg_page localPage;
    if (!page)
    {
        const int status = Vorbis_GetNextPage(file, &localPage, VorbisReadChunkSize);
        if (status == VorbisReadError)
            return VorbisReadError;
        if (status < 0)
            return VorbisNotVorbis;
        page = &localPage;
    }
    if (serialNumber)
        *serialNumber = ogg_page_serialno(page);
    ogg_stream_init(&file->streamState, ogg_page_serialno(page));
    file->readyState = VorbisStreamSet;
    vorbis_info_init(info);
    vorbis_comment_init(comments);
    const int error = ReadVorbisHeaderPackets(file, info, comments, page);
    if (error == 0)
        return 0;
    vorbis_info_clear(info);
    vorbis_comment_clear(comments);
    ogg_stream_clear(&file->streamState);
    file->readyState = VorbisOpened;
    return error;
}

__declspec(noinline) int Vorbis_GetNextPage(OggVorbisFile* file, ogg_page* page, int boundary)
{
    if (boundary > 0)
        boundary = AddWithWrap(boundary, static_cast<int>(file->offset));
    for (;;)
    {
        if (boundary > 0 && file->offset >= boundary)
            return VorbisNoPage;
        const int amount = ogg_sync_pageseek(&file->syncState, page);
        if (amount < 0)
        {
            file->offset -= amount;
            continue;
        }
        if (amount > 0)
        {
            const int pageOffset = static_cast<int>(file->offset);
            file->offset += amount;
            return pageOffset;
        }
        if (boundary == 0)
            return -1;
        const int status = Vorbis_ReadMoreData(file);
        if (status == 0)
            return VorbisEndOfFile;
        if (status < 0)
            return VorbisReadError;
    }
}

__declspec(noinline) int Vorbis_ReadMoreData(OggVorbisFile* file)
{
    if (!file->dataSource)
        return 0;
    void* buffer = ogg_sync_buffer(&file->syncState, VorbisReadChunkSize);
    const int bytesRead = file->readCallback(buffer, 1, VorbisReadChunkSize, file->dataSource);
    if (bytesRead > 0)
        ogg_sync_wrote(&file->syncState, bytesRead);
    return bytesRead;
}

__declspec(noinline) int Vorbis_OpenStageTwo(OggVorbisFile* file)
{
    if (file->readyState < VorbisOpened)
        file->readyState = VorbisOpened;
    if (!file->seekable)
        return 0;
    const int status = Vorbis_OpenSeekable(file);
    if (status != 0)
    {
        file->dataSource = nullptr;
        Vorbis_Clear(file);
    }
    return status;
}

__declspec(noinline) int Vorbis_OpenSeekable(OggVorbisFile* file)
{
    ogg_page page;
    const int serialNumber = file->currentSerialNumber;
    const int initialDataOffset = static_cast<int>(file->offset);
    file->seekCallback(file->dataSource, 0, SEEK_END);
    file->endOffset = file->tellCallback(file->dataSource);
    file->offset = file->endOffset;
    const int lastPageOffset = Vorbis_GetPreviousPage(file, &page);
    if (lastPageOffset < 0)
    {
        Vorbis_Clear(file);
        return lastPageOffset;
    }
    const bool sameStream = ogg_page_serialno(&page) == serialNumber;
    const int status = Vorbis_BisectForwardSerialNumber(
        file, 0, sameStream ? lastPageOffset : 0,
        AddWithWrap(lastPageOffset, 1), serialNumber, 0);
    if (sameStream ? status != 0 : status < 0)
    {
        Vorbis_Clear(file);
        return VorbisReadError;
    }
    Vorbis_PrefetchAllHeaders(file, initialDataOffset);
    return Vorbis_RawSeek(file, 0);
}

__declspec(noinline) int Vorbis_GetPreviousPage(OggVorbisFile* file, ogg_page* page)
{
    unsigned int blockStart = static_cast<unsigned int>(file->offset);
    int lastPageOffset = VorbisNoPage;
    for (;;)
    {
        blockStart -= VorbisReadChunkSize;
        if (static_cast<int>(blockStart) < 0)
            blockStart = 0;
        Vorbis_SeekSource(file, static_cast<int>(blockStart));
        const int blockEnd = static_cast<int>(blockStart + VorbisReadChunkSize);
        while (file->offset < blockEnd)
        {
            const int boundary = static_cast<int>(
                blockStart - static_cast<unsigned int>(file->offset) + VorbisReadChunkSize);
            const int pageOffset = Vorbis_GetNextPage(file, page, boundary);
            if (pageOffset == VorbisReadError)
                return VorbisReadError;
            if (pageOffset < 0)
                break;
            lastPageOffset = pageOffset;
        }
        if (lastPageOffset != VorbisNoPage)
        {
            Vorbis_SeekSource(file, lastPageOffset);
            return Vorbis_GetNextPage(file, page, VorbisReadChunkSize) < 0 ? VorbisFault : lastPageOffset;
        }
    }
}

__declspec(noinline) void Vorbis_SeekSource(OggVorbisFile* file, int offset)
{
    if (!file->dataSource)
        return;
    file->seekCallback(file->dataSource, offset, SEEK_SET);
    file->offset = offset;
    ogg_sync_reset(&file->syncState);
}

__declspec(noinline) int Vorbis_BisectForwardSerialNumber(OggVorbisFile* file, int begin, int searched,
                                   int end, int serialNumber, int linkIndex)
{
    int upper = end;
    int nextBoundary = end;
    ogg_page page;
    while (searched < upper)
    {
        int probe = searched;
        if (SubtractWithWrap(upper, searched) >=
            VorbisReadChunkSize)
            probe = AddWithWrap(upper, searched) / 2;
        Vorbis_SeekSource(file, probe);
        const int pageOffset = Vorbis_GetNextPage(file, &page, VorbisUnboundedSearch);
        if (pageOffset == VorbisReadError)
            return VorbisReadError;
        if (pageOffset < 0 || ogg_page_serialno(&page) != serialNumber)
        {
            upper = probe;
            if (pageOffset >= 0)
                nextBoundary = pageOffset;
        }
        else
        {
            searched = AddWithWrap(AddWithWrap(pageOffset, page.headerLength), page.bodyLength);
        }
    }
    Vorbis_SeekSource(file, nextBoundary);
    const int pageOffset = Vorbis_GetNextPage(file, &page, VorbisUnboundedSearch);
    if (pageOffset == VorbisReadError)
        return VorbisReadError;
    if (searched < end && pageOffset >= 0)
    {
        const int nextIndex = AddWithWrap(linkIndex, 1);
        const int nextSerialNumber = ogg_page_serialno(&page);
        if (Vorbis_BisectForwardSerialNumber(file, nextBoundary, static_cast<int>(file->offset),
                                           end, nextSerialNumber, nextIndex) == VorbisReadError)
            return VorbisReadError;
    }
    else
    {
        file->linkCount = static_cast<int>(static_cast<unsigned int>(linkIndex) + 1);
        file->linkOffsets = static_cast<__int64*>(malloc(
            static_cast<unsigned int>(linkIndex) * sizeof(__int64) + 2 * sizeof(__int64)));
        file->linkOffsets[file->linkCount] = searched;
    }
    file->linkOffsets[linkIndex] = begin;
    return 0;
}

__declspec(noinline) void Vorbis_PrefetchAllHeaders(OggVorbisFile* file, int initialDataOffset)
{
    ogg_page page;
    file->linkInfo = static_cast<vorbis_info*>(
        realloc(file->linkInfo, static_cast<unsigned int>(file->linkCount) * sizeof(vorbis_info)));
    file->linkComments = static_cast<vorbis_comment*>(
        realloc(file->linkComments, static_cast<unsigned int>(file->linkCount) * sizeof(vorbis_comment)));
    file->dataOffsets = static_cast<__int64*>(malloc(static_cast<unsigned int>(file->linkCount) * sizeof(__int64)));
    file->pcmLengths = static_cast<__int64*>(malloc(static_cast<unsigned int>(file->linkCount) * sizeof(__int64)));
    file->serialNumbers = static_cast<int*>(malloc(static_cast<unsigned int>(file->linkCount) * sizeof(int)));
    for (int link = 0; link < file->linkCount; ++link)
    {
        if (link == 0)
            file->dataOffsets[link] = initialDataOffset;
        else
        {
            Vorbis_SeekSource(file, static_cast<int>(file->linkOffsets[link]));
            if (Vorbis_FetchHeaders(file, &file->linkInfo[link], &file->linkComments[link], nullptr, nullptr) < 0)
                file->dataOffsets[link] = VorbisNoPage;
            else
            {
                file->dataOffsets[link] = file->offset;
                ogg_stream_clear(&file->streamState);
            }
        }
        Vorbis_SeekSource(file, static_cast<int>(file->linkOffsets[link + 1]));
        bool found = false;
        int pageOffset;
        while ((pageOffset = Vorbis_GetPreviousPage(file, &page)) >= 0)
        {
            if (ogg_page_granulepos(&page) != VorbisUnknownPcmLength)
            {
                file->serialNumbers[link] = ogg_page_serialno(&page);
                file->pcmLengths[link] = ogg_page_granulepos(&page);
                found = true;
                break;
            }
            file->offset = pageOffset;
        }
        if (!found)
        {
            vorbis_info_clear(&file->linkInfo[link]);
            vorbis_comment_clear(&file->linkComments[link]);
        }
    }
}

__declspec(noinline) __int64 Vorbis_GetPcmTotal(OggVorbisFile* file, int linkIndex)
{
    if (file->readyState < VorbisOpened || !file->seekable || linkIndex >= file->linkCount)
        return VorbisInvalidArgument;
    if (linkIndex >= 0)
        return file->pcmLengths[linkIndex];
    unsigned __int64 total = 0;
    for (int link = 0; link < file->linkCount; ++link)
        total += static_cast<unsigned __int64>(Vorbis_GetPcmTotal(file, link));
    return static_cast<__int64>(total);
}

int Vorbis_RawSeek(OggVorbisFile* file, int byteOffset)
{
    if (file->readyState < VorbisReadyStateOpened)
        return VorbisDecodeInvalidArgument;
    if (!file->seekable)
        return VorbisNotSeekable;
    if (byteOffset < 0 || static_cast<__int64>(byteOffset) > file->linkOffsets[file->linkCount])
        return VorbisDecodeInvalidArgument;

    file->pcmOffset = -1;
    Vorbis_ClearDecodeState(file);
    Vorbis_SeekSource(file, byteOffset);

    int blockSize = 0;
    bool endOfStream = false;
    int previousBlockSize = 0;
    int accumulatedSamples = 0;
    ScratchOggStream scratch;
    ogg_page page;
    ogg_packet packet;

    for (;;)
    {
        while (file->readyState == VorbisReadyStateStreamSet && ogg_stream_packetout(&scratch.streamState, &packet) > 0)
        {
            vorbis_info* info = &file->linkInfo[file->currentLink];
            if (info->codecSetup)
                blockSize = vorbis_packet_blocksize(info, &packet);

            if (endOfStream)
                ogg_stream_packetout(&file->streamState, nullptr);
            else if (previousBlockSize)
                accumulatedSamples += OverlapSamples(previousBlockSize, blockSize);

            if (packet.granulePosition != -1)
            {
                __int64 position = packet.granulePosition;
                for (int link = 0; link < file->currentLink; ++link)
                    position += file->pcmLengths[link];
                file->pcmOffset = position - accumulatedSamples;
                return 0;
            }
            previousBlockSize = blockSize;
        }

        if (previousBlockSize)
        {
            file->pcmOffset = -1;
            return 0;
        }
        if (Vorbis_GetNextPage(file, &page, -1) < 0)
        {
            file->pcmOffset = Vorbis_GetPcmTotal(file, -1);
            return 0;
        }
        if (file->readyState == VorbisReadyStateStreamSet &&
            file->currentSerialNumber != static_cast<unsigned int>(ogg_page_serialno(&page)))
        {
            Vorbis_ClearDecodeState(file);
            ogg_stream_clear(&scratch.streamState);
        }
        if (file->readyState < VorbisReadyStateStreamSet)
        {
            int serialNumber = ogg_page_serialno(&page);
            file->currentSerialNumber = serialNumber;
            int link = 0;
            for (; link < file->linkCount; ++link)
            {
                if (file->serialNumbers[link] == serialNumber)
                    break;
            }
            if (link == file->linkCount)
            {
                file->pcmOffset = -1;
                scratch.Clear();
                Vorbis_ClearDecodeState(file);
                return VorbisBadLink;
            }
            file->currentLink = link;
            ogg_stream_init(&file->streamState, serialNumber);
            ogg_stream_reset(&file->streamState);
            ogg_stream_init(&scratch.streamState, file->currentSerialNumber);
            ogg_stream_reset(&scratch.streamState);
            file->readyState = VorbisReadyStateStreamSet;
        }
        ogg_stream_pagein(&file->streamState, &page);
        ogg_stream_pagein(&scratch.streamState, &page);
        endOfStream = ogg_page_eos(&page) != 0;
    }
}

__declspec(noinline) void Vorbis_ClearDecodeState(OggVorbisFile* file)
{
    ogg_stream_clear(&file->streamState);
    vorbis_dsp_clear(&file->dspState);
    vorbis_block_clear(&file->block);
    file->readyState = VorbisReadyStateOpened;
    file->bitTrack = 0;
    file->sampleTrack = 0;
}

int Vorbis_PcmSeekPage(OggVorbisFile* file, __int64 samplePosition)
{
    __int64 pcmBase = Vorbis_GetPcmTotal(file, -1);
    if (file->readyState < VorbisReadyStateOpened)
        return VorbisDecodeInvalidArgument;
    if (!file->seekable)
        return VorbisNotSeekable;
    if (samplePosition < 0 || samplePosition > pcmBase)
        return VorbisDecodeInvalidArgument;

    int link = file->linkCount - 1;
    for (; link >= 0; --link)
    {
        pcmBase -= file->pcmLengths[link];
        if (samplePosition >= pcmBase)
            break;
    }

    __int64 relativePosition = samplePosition - pcmBase;
    int upper = static_cast<int>(file->linkOffsets[link + 1]);
    int lower = static_cast<int>(file->linkOffsets[link]);
    int bestPage = lower;
    __int64 lowerGranule = 0;
    __int64 upperGranule = file->pcmLengths[link];
    ogg_page probe;

    while (lower < upper)
    {
        int position = lower;
        int span = upper - lower;
        if (span >= VorbisSeekChunkSize)
        {
            position = lower + static_cast<int>((relativePosition - lowerGranule) * span /
                                                (upperGranule - lowerGranule)) - VorbisSeekChunkSize;
            if (position <= lower)
                position = lower + 1;
        }
        Vorbis_SeekSource(file, position);
        bool interpolate = false;
        while (lower < upper)
        {
            int pageOffset = Vorbis_GetNextPage(file, &probe, upper - position);
            if (pageOffset == VorbisErrorReadFailed)
                return FailPcmSeek(file, pageOffset);
            if (pageOffset < 0)
            {
                if (position <= lower + 1)
                    break;
                if (position == 0)
                    return FailPcmSeek(file, pageOffset);
                position -= VorbisSeekChunkSize;
                if (position <= lower)
                    position = lower + 1;
                Vorbis_SeekSource(file, position);
                continue;
            }

            __int64 granule = ogg_page_granulepos(&probe);
            int comparisonHigh = static_cast<int>(static_cast<unsigned int>(lowerGranule));
            int granuleHigh = static_cast<int>(static_cast<unsigned __int64>(granule) >> 32);
            bool before = granuleHigh < comparisonHigh ||
                (granuleHigh == comparisonHigh &&
                 static_cast<unsigned int>(granule) < static_cast<unsigned int>(relativePosition));
            if (before)
            {
                lower = static_cast<int>(file->offset);
                lowerGranule = granule;
                bestPage = pageOffset;
                if (relativePosition - static_cast<__int64>(lower) > VorbisSeekInterpolationDistance)
                {
                    interpolate = true;
                    break;
                }
                position = lower;
            }
            else
            {
                if (position <= lower + 1)
                    break;
                if (static_cast<__int64>(upper) == file->offset)
                {
                    upper = pageOffset;
                    position -= VorbisSeekChunkSize;
                    if (position <= lower)
                        position = lower + 1;
                    Vorbis_SeekSource(file, position);
                }
                else
                {
                    upper = pageOffset;
                    upperGranule = granule;
                    interpolate = true;
                    break;
                }
            }
        }
        if (!interpolate)
            break;
    }

    Vorbis_ClearDecodeState(file);
    Vorbis_SeekSource(file, bestPage);
    ogg_page page;
    if (Vorbis_GetNextPage(file, &page, -1) < 0)
        return VorbisErrorEndOfFile;

    int serialNumber = ogg_page_serialno(&page);
    file->currentSerialNumber = serialNumber;
    file->currentLink = link;
    ogg_stream_init(&file->streamState, serialNumber);
    ogg_stream_reset(&file->streamState);
    file->readyState = VorbisReadyStateStreamSet;
    ogg_stream_pagein(&file->streamState, &page);
    ogg_packet packet;

    for (;;)
    {
        int packetStatus = ogg_stream_packetpeek(&file->streamState, &packet);
        if (packetStatus == 0)
        {
            for (;;)
            {
                int pageOffset = Vorbis_GetPreviousPage(file, &page);
                if (pageOffset < 0)
                    return FailPcmSeek(file, pageOffset);
                if (ogg_page_granulepos(&page) > -1 || ogg_page_continued(&page) == 0)
                    return Vorbis_RawSeek(file, pageOffset);
                file->offset = pageOffset;
            }
        }
        if (packetStatus < 0)
            return FailPcmSeek(file, packetStatus);
        if (packet.granulePosition != -1)
        {
            file->pcmOffset = pcmBase + packet.granulePosition;
            if (file->pcmOffset <= samplePosition && samplePosition <= Vorbis_GetPcmTotal(file, -1))
                return 0;
            return FailPcmSeek(file, VorbisDecodeFault);
        }
        ogg_stream_packetout(&file->streamState, nullptr);
    }
}

// Compiler gap: not proven equal to the original (different: 259 of 260 trials agree. First difference: call #8 to 006f4f20: ecx is 0xffffffff in the original, 0x5a73dd5f in the rebuilt). The game runs the original machine code for this function.
int Vorbis_PcmSeek(OggVorbisFile& file, __int64 samplePosition)
{
    int seekStatus = SeekToPacketBeforeSample(file, samplePosition);
    if (seekStatus < 0)
        return seekStatus;

    Vorbis_MakeDecodeReady(&file);
    float** pcm = nullptr;
    while (file.pcmOffset < samplePosition)
    {
        int remaining = static_cast<int>(static_cast<unsigned int>(samplePosition) -
                                         static_cast<unsigned int>(file.pcmOffset));
        int consumed = vorbis_synthesis_pcmout(&file.dspState, &pcm);
        if (consumed > remaining)
            consumed = remaining;

        vorbis_synthesis_read(&file.dspState, consumed);
        file.pcmOffset += consumed;
        if (consumed < remaining && file.ProcessPacket(1) <= 0)
            file.pcmOffset = Vorbis_GetPcmTotal(&file, -1);
    }
    return 0;
}

__declspec(noinline) void Vorbis_MakeDecodeReady(OggVorbisFile* file)
{
    if (file->readyState != VorbisReadyStateStreamSet)
        return;

    vorbis_info* info = file->linkInfo;
    if (file->seekable)
        info = &file->linkInfo[file->currentLink];
    vorbis_synthesis_init(&file->dspState, info);
    vorbis_block_init(&file->dspState, &file->block);
    file->readyState = VorbisInitialized;
}

int __cdecl OggVorbisFile::ProcessPacket(int readMore, ...)
{
    ogg_page page;
    for (;;)
    {
        if (readyState == VorbisDecodeReady)
        {
            const int packetStatus = DecodeBufferedPacket(*this);
            if (packetStatus != VorbisNeedsData)
                return packetStatus;
        }

        if (readyState >= VorbisOpened)
        {
            if (!readMore)
                return VorbisNeedsData;
            if (Vorbis_GetNextPage(this, &page, UnboundedPageSearch) < 0)
                return VorbisEndOfInput;

            bitTrack += static_cast<double>(static_cast<int>(static_cast<unsigned int>(page.headerLength) *
                                                             BitsPerByte));
            if (readyState == VorbisDecodeReady)
            {
                const int serialNumber = ogg_page_serialno(&page);
                if (currentSerialNumber != static_cast<unsigned int>(serialNumber))
                {
                    Vorbis_ClearDecodeState(this);
                    if (!seekable)
                    {
                        vorbis_info_clear(linkInfo);
                        vorbis_comment_clear(linkComments);
                    }
                }
            }
        }

        if (readyState != VorbisDecodeReady)
        {
            if (readyState < VorbisStreamSet)
            {
                if (!seekable)
                {
                    const int headerStatus = Vorbis_FetchHeaders(this, linkInfo, linkComments,
                        &currentSerialNumber, &page);
                    if (headerStatus != 0)
                        return headerStatus;
                    ++currentLink;
                }
                else if (!SelectSeekableLink(*this, page))
                {
                    return VorbisBadLink;
                }
            }
            Vorbis_MakeDecodeReady(this);
        }
        ogg_stream_pagein(&streamState, &page);
    }
}

vorbis_info* Vorbis_GetInfo(const OggVorbisFile* file, int link)
{
    if (!file->seekable)
        return file->linkInfo;
    if (link < 0)
    {
        if (file->readyState < VorbisReadyStateStreamSet)
            return file->linkInfo;
        link = file->currentLink;
    }
    else if (link >= file->linkCount)
    {
        return nullptr;
    }
    return &file->linkInfo[link];
}

int Vorbis_Read(OggVorbisFile& file, unsigned char* output, int capacity, int bigEndian,
    int sampleBytes, int signedSamples, int* section)
{
    const int nativeEndian = Script_GAIKA_ID();
    if (file.readyState < VorbisOpened)
        return VorbisInvalidArgument;

    float** pcm;
    int frames;
    for (;;)
    {
        if (file.readyState >= VorbisStreamSet)
        {
            frames = vorbis_synthesis_pcmout(&file.dspState, &pcm);
            if (frames != 0)
                break;
        }

        const int packetResult = file.ProcessPacket(1);
        if (packetResult == VorbisEndOfInput)
            return 0;
        if (packetResult <= 0)
            return packetResult;
    }
    if (frames < 0)
        return frames;

    const int channels = Vorbis_GetInfo(&file, CurrentVorbisLink)->channels;
    const int frameBytes = channels * sampleBytes;
    const int availableFrames = capacity / frameBytes;
    if (frames > availableFrames)
        frames = availableFrames;

    if (sampleBytes == Pcm8SampleBytes)
    {
        const int bias = signedSamples ? 0 : Pcm8UnsignedBias;
        for (int frame = 0; frame < frames; ++frame)
        {
            for (int channel = 0; channel < channels; ++channel)
            {
                const int value = ConvertPcmSample(pcm[channel][frame], g_vorbisPcm8Scale,
                    Pcm8Minimum, Pcm8Maximum);
                *output++ = static_cast<unsigned char>(value + bias);
            }
        }
    }
    else
    {
        const int bias = signedSamples ? 0 : Pcm16UnsignedBias;
        if (nativeEndian == bigEndian)
        {
            for (int channel = 0; channel < channels; ++channel)
            {
                const float* samples = pcm[channel];
                unsigned short* destination = reinterpret_cast<unsigned short*>(output) + channel;
                for (int frame = 0; frame < frames; ++frame)
                {
                    const int value = ConvertPcmSample(samples[frame], g_vorbisPcm16Scale,
                        Pcm16Minimum, Pcm16Maximum);
                    *destination = static_cast<unsigned short>(value + bias);
                    destination += channels;
                }
            }
        }
        else
        {
            for (int frame = 0; frame < frames; ++frame)
            {
                for (int channel = 0; channel < channels; ++channel)
                {
                    const int value = ConvertPcmSample(pcm[channel][frame], g_vorbisPcm16Scale,
                        Pcm16Minimum, Pcm16Maximum) + bias;
                    if (bigEndian)
                    {
                        *output++ = static_cast<unsigned char>(value >> BitsPerByte);
                        *output++ = static_cast<unsigned char>(value);
                    }
                    else
                    {
                        *output++ = static_cast<unsigned char>(value);
                        *output++ = static_cast<unsigned char>(value >> BitsPerByte);
                    }
                }
            }
        }
    }

    vorbis_synthesis_read(&file.dspState, frames);
    file.pcmOffset += frames;
    if (section)
        *section = file.currentLink;
    return frameBytes * frames;
}
