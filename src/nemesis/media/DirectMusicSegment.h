#pragma once

class DirectMusicPlayer;

#pragma pack(push, 2)
// Owns a DirectMusic segment and manages loading, downloading, unloading, and looping.
class MusicSegment
{
public:
    virtual ~MusicSegment();
    virtual char* LoadDirectMusicSegment(const char* filename);
    virtual char* DownloadDirectMusicSegment(DirectMusicPlayer* player);
    virtual char* UnloadDirectMusicSegment(DirectMusicPlayer* player);
    virtual const char* SetDirectMusicSegmentLooping(int enable);
    MusicSegment();

    void* segment;
    void* playbackState;
    unsigned int auxiliaryState;
    char filename[250];
};
#pragma pack(pop)

extern const unsigned int kDirectMusicSegmentClassIdData1;
extern const unsigned int kDirectMusicSegmentClassIdData2AndData3;
extern const unsigned int kDirectMusicSegmentClassIdData4LeadingBytes;
extern const unsigned int kDirectMusicSegmentClassIdData4TrailingBytes;
