#pragma once
#include "platform/CRuntime.h"

class DelegatingFileStream;
struct OggVorbisFile;
struct ogg_page;
struct ogg_stream_state;
struct ogg_sync_state;
struct vorbis_block;
struct vorbis_comment;
struct vorbis_dsp_state;
struct vorbis_info;

#pragma pack(push, 2)
// Ogg page synchronization buffer state.
struct ogg_sync_state
{

    unsigned char* data;
    int storage;
    int fill;
    int returned;
    int unsynced;
    int headerbytes;
    int bodybytes;
};

// Ogg logical stream packet assembly state.
struct ogg_stream_state
{

    unsigned char* body_data;
    long body_storage;
    long body_fill;
    long body_returned;
    int* lacing_vals;
    __int64* granule_vals;
    long lacing_storage;
    long lacing_fill;
    long lacing_packet;
    long lacing_returned;
    unsigned char header[282];
    int header_fill;
    int e_o_s;
    int b_o_s;
    long serialno;
    long pageno;
    __int64 packetno;
    __int64 granulepos;
};

// Vorbis synthesis state.
struct vorbis_dsp_state
{

    int analysisp;
    vorbis_info* vi;
    float** pcm;
    float** pcmret;
    int pcm_storage;
    int pcm_current;
    int pcm_returned;
    int preextrapolate;
    int eofflag;
    long lW;
    long W;
    long nW;
    long centerW;
    __int64 granulepos;
    __int64 sequence;
    __int64 glue_bits;
    __int64 time_bits;
    __int64 floor_bits;
    __int64 res_bits;
    void* backend_state;
};

// Vorbis synthesis block.
struct vorbis_block
{

    float** pcm;
    long opb_endbyte;
    int opb_endbit;
    unsigned char* opb_buffer;
    unsigned char* opb_ptr;
    long opb_storage;
    long lW;
    long W;
    long nW;
    int pcmend;
    int mode;
    int eofflag;
    __int64 granulepos;
    __int64 sequence;
    vorbis_dsp_state* vd;
    void* localstore;
    long localtop;
    long localalloc;
    long totaluse;
    void* reap;
    long glue_bits;
    long time_bits;
    long floor_bits;
    long res_bits;
    void* internal;
};

// Callback-driven Ogg Vorbis decoder with chained-stream metadata; matches [Xiph](https://raw.githubusercontent.com/xiph/vorbis/v1.0.1/lib/vorbisfile.c).
struct OggVorbisFile
{
    int ProcessPacket(int readMore, ...);

    void* dataSource;
    int seekable;
    __int64 offset;
    __int64 endOffset;
    ogg_sync_state syncState;
    int linkCount;
    __int64* linkOffsets;
    __int64* dataOffsets;
    int* serialNumbers;
    __int64* pcmLengths;
    vorbis_info* linkInfo;
    vorbis_comment* linkComments;
    __int64 pcmOffset;
    int readyState;
    unsigned int currentSerialNumber;
    int currentLink;
    double bitTrack;
    double sampleTrack;
    ogg_stream_state streamState;
    vorbis_dsp_state dspState;
    vorbis_block block;
    unsigned int (__cdecl *readCallback)(void*, unsigned int, unsigned int, void*);
    int (__cdecl *seekCallback)(void*, __int64, int);
    int (__cdecl *closeCallback)(void*);
    int (__cdecl *tellCallback)(void*);
};

// Ogg page header and body buffers.
struct OggPage
{

    unsigned char* header;
    int headerLength;
    unsigned char* body;
    int bodyLength;
};

// Vorbis logical stream format and codec setup.
struct vorbis_info
{

    int version;
    int channels;
    unsigned int sampleRate;
    long bitrateUpper;
    long bitrateNominal;
    long bitrateLower;
    unsigned char reserved[4];   // libvorbis bitrate_window; cleared with the object by vorbis_info_init 006fba10, never used otherwise
    void* codecSetup;
};

// Vorbis stream comments.
struct vorbis_comment
{

    char** user_comments;
    int* comment_lengths;
    int comments;
    char* vendor;
};

// Ogg page header and body views.
struct ogg_page
{

    unsigned char* header;
    int headerLength;
    unsigned char* body;
    int bodyLength;
};

// Ogg packet data and granule metadata.
struct ogg_packet
{

    unsigned char* data;
    int bytes;
    int beginningOfStream;
    int endOfStream;
    __int64 granulePosition;
    __int64 packetNumber;
};
#pragma pack(pop)

int Vorbis_Clear(OggVorbisFile* file);
int Vorbis_OpenCallbacks(DelegatingFileStream* source, OggVorbisFile* file, const void* initialData, unsigned int initialSize, unsigned int (__cdecl *readCallback)(void*, unsigned int, unsigned int, DelegatingFileStream*), void (__cdecl *seekCallback)(DelegatingFileStream*, unsigned int, unsigned int, unsigned int), int (__cdecl *closeCallback)(DelegatingFileStream*), void (__cdecl *tellCallback)(DelegatingFileStream*));
int Vorbis_OpenStageOne(void* source, OggVorbisFile* file, const void* initialData, unsigned int initialSize, unsigned int (__cdecl *readCallback)(void*, unsigned int, unsigned int, void*), int (__cdecl *seekCallback)(void*, __int64, int), int (__cdecl *closeCallback)(void*), int (__cdecl *tellCallback)(void*));
int Vorbis_FetchHeaders(OggVorbisFile* file, vorbis_info* info, vorbis_comment* comments, unsigned int* serialNumber, ogg_page* page);
int Vorbis_GetNextPage(OggVorbisFile* file, ogg_page* page, int boundary);
int Vorbis_ReadMoreData(OggVorbisFile* file);
int Vorbis_OpenStageTwo(OggVorbisFile* file);
int Vorbis_OpenSeekable(OggVorbisFile* file);
int Vorbis_GetPreviousPage(OggVorbisFile* file, ogg_page* page);
void Vorbis_SeekSource(OggVorbisFile* file, int offset);
int Vorbis_BisectForwardSerialNumber(OggVorbisFile* file, int begin, int searched, int end, int serialNumber, int linkIndex);
void Vorbis_PrefetchAllHeaders(OggVorbisFile* file, int initialDataOffset);
__int64 Vorbis_GetPcmTotal(OggVorbisFile* file, int linkIndex);
int Vorbis_RawSeek(OggVorbisFile* file, int byteOffset);
void Vorbis_ClearDecodeState(OggVorbisFile* file);
int Vorbis_PcmSeekPage(OggVorbisFile* file, __int64 samplePosition);
int Vorbis_PcmSeek(OggVorbisFile& file, __int64 samplePosition);
void Vorbis_MakeDecodeReady(OggVorbisFile* file);
vorbis_info* Vorbis_GetInfo(const OggVorbisFile* file, int link);
int Vorbis_Read(OggVorbisFile& file, unsigned char* output, int capacity, int bigEndian, int sampleBytes, int signedSamples, int* section);

extern float g_vorbisPcm16Scale;
extern float g_vorbisPcm8Scale;
