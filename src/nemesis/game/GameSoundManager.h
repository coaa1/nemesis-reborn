#pragma once
#include "stl/string.h"
#include "media/DirectMusicManager.h"
#include "media/DirectMusicPlayer.h"
#include "media/DirectMusicSegment.h"

class DirectMusicPlayer;
class MusicSegment;
struct SoundCategoryEntry;
struct SoundChoice;
class SoundEntity;
struct SoundPlaybackRecord;
struct SoundPriorityEntry;
struct XmlElement;

#pragma pack(push, 2)
// Sound filename buffer paired with a sixteen-bit selection weight.
struct SoundChoice
{

    char file[200];
    unsigned short weight;
};

// Polymorphic sound definition owning metadata and weighted sound file choices.
class SoundEntity
{
public:
    virtual ~SoundEntity();
    char* SelectSoundFile();
    SoundEntity() : priority(static_cast<unsigned short>(-1)), soundCount(0), sounds(nullptr), type(0), lastSoundIndex(static_cast<unsigned short>(-1))
    {
        name[0] = 0;
        description[0] = 0;
    }

    char name[200];
    char description[200];
    unsigned short priority;
    unsigned short soundCount;
    SoundChoice* sounds;
    unsigned short type;
    unsigned short lastSoundIndex;
};

// Provisional DirectMusicManager derivative owning sound definitions, category settings, and spatial playback controls.
class GameSoundManager : public DirectMusicManager
{
public:
    virtual /* void */ ~GameSoundManager();
    virtual DirectMusicPlayer* CreateDirectMusicChannel(unsigned int unused);
    virtual void HandleKeyEvent(int notification, DirectMusicPlayer* channel, MusicSegment* segment);
    virtual int CountOccupiedSoundEntriesByType(short type);
    virtual void SetSoundCategoryVolume(unsigned int category, int volume);
    GameSoundManager();
    void SetCategoryVolume(unsigned int category, unsigned short volume);
    void SetCategoryEnabled(unsigned short category, int enabled);
    void SetReverseSpeakers(int reverseSpeakers);
    const char* PlaySound(const char* name, unsigned int priority, unsigned int category, int x, int y, unsigned int flags, unsigned int volume);
    int CalculateSpatialAudio(int x, int y, int* attenuation, int* pan);
    void UpdateChannelVolumesAndPanning();
    unsigned int SelectPlaybackChannel(int unusedPriority, short category, int allowExisting);
    void LoadSoundDefinitions();
    short ParseSoundPriority(const char* text);
    void StopAllSoundSlots();

    unsigned int soundDefinitionCount;
    SoundEntity** soundDefinitions;
    unsigned short channelCount;
    int reverseSpeakers;
    int musicEnabled;
    unsigned short categoryVolumes[20];
    int categoryEnabled[20];
};

// A playback binding containing the low word of an object handle.
struct SoundPlaybackRecord
{

    unsigned short objectId;
};

// Extends a music segment with sound playback selection, looping state, and playback-record binding.
class SoundPlaybackSegment : public MusicSegment
{
public:
    virtual ~SoundPlaybackSegment();
    virtual const char* SetDirectMusicSegmentLooping(int enable);
    virtual void StorePlaybackSelectionAndArgument(int selection, unsigned int argument);
    virtual void StorePlaybackMiddleWord(unsigned short word);
    virtual void StorePlaybackTrailingWord(unsigned short word);
    virtual void BindPlaybackRecordAndApplyResolvedPair(SoundPlaybackRecord* record);
    virtual void StorePlaybackLeadingWord(unsigned short word);
    SoundPlaybackSegment() : hasPosition(false), x(0), y(0), channelIndex(static_cast<unsigned short>(-1)), priority(static_cast<unsigned short>(-1)), category(0)
    {
    }
    SoundPlaybackSegment(const char* filename, bool& loaded) : SoundPlaybackSegment()
    {
        loaded = !LoadDirectMusicSegment(filename);
    }

    int hasPosition;
    int x;
    unsigned int y;
    SoundPlaybackRecord* playbackRecord;
    unsigned short channelIndex;
    unsigned short priority;
    unsigned short category;
    unsigned int loopingArgument;
};

// Provisional DirectMusicPlayer derivative identified by vtable 00740404.
class GameMusicPlayer : public DirectMusicPlayer
{
public:
    virtual ~GameMusicPlayer();
    virtual unsigned int SelectPlaybackCodeForCategory(unsigned short category);
    GameMusicPlayer()
    {
    }
};

// A named sound priority value.
struct SoundPriorityEntry
{

    short value;
    const char* name;
};

// A named sound category and its configured channel count.
struct SoundCategoryEntry
{

    unsigned short id;
    const char* name;
    unsigned short channelCount;
};

// Sound names indexed by an object's animation number.
struct AnimationSoundTable
{
    const stl::string& operator[](unsigned int animation) const
    {
        switch (animation)
        {
        case 0: return animations[0];
        case 1: return animations[1];
        case 2: return animations[2];
        case 3: return animations[3];
        case 4: return animations[4];
        case 5: return animations[5];
        case 6: return animations[6];
        case 7: return animations[7];
        case 8: return animations[8];
        case 9: return animations[9];
        case 10: return animations[10];
        case 11: return animations[11];
        case 12: return animations[12];
        case 13: return animations[13];
        case 14: return animations[14];
        case 15: return animations[15];
        case 16: return animations[16];
        case 17: return animations[17];
        case 18: return animations[18];
        case 19: return animations[19];
        case 20: return animations[20];
        case 21: return animations[21];
        case 22: return animations[22];
        case 23: return animations[23];
        case 24: return animations[24];
        case 25: return animations[25];
        case 26: return animations[26];
        default: return animations[27];
        }
    }

    stl::string animations[28];
};
#pragma pack(pop)

unsigned int __stdcall ParseSoundCategory(const char* text);
const char* LoadSoundEntity(const char* input, SoundEntity** output);
int ParseSoundEntityElement(unsigned int unused, XmlElement* element, int opening);

extern SoundPriorityEntry g_soundPriorities[];
extern SoundCategoryEntry g_soundCategoryTable[];
extern const char* const kUnsupportedSoundExtensionError;
extern const char* const kSoundCreationFailureError;
extern unsigned short g_soundPriorityCount;
extern unsigned short g_soundCategoryCount;
extern SoundChoice g_loadingSoundChoices[];
extern SoundEntity* g_loadingSoundEntity;
extern unsigned short g_loadingSoundCount;
