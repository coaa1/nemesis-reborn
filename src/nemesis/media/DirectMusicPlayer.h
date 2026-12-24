#pragma once
#include "media/DirectMusicSegment.h"
#include "platform/Win32.h"

class MusicSegment;

#pragma pack(push, 2)
// Polymorphic audio-path owner retaining the current segment and a trailing word.
class DirectMusicPlayer
{
public:
    virtual ~DirectMusicPlayer();
    virtual unsigned int SelectPlaybackCodeForCategory(unsigned short category);
    DirectMusicPlayer();
    char* PlaySegment(MusicSegment* segment, unsigned int flags);
    char* ReleaseSegment(MusicSegment* segment);
    char* SetPan(int pan);
    char* SetVolume(int volume);

    void* audioPath;
    MusicSegment* currentSegment;
    unsigned short channelId;
};
#pragma pack(pop)

extern const GUID kDirectSoundBuffer8InterfaceId;
extern const GUID kNullMusicObjectClassId;
