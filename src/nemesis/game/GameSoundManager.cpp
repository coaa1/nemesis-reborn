#include "game/GameSoundManager.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "media/DirectMusicManager.h"
#include "media/DirectMusicPlayer.h"
#include "media/DirectMusicSegment.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IniConfiguration.h"
#include "resource/XmlParser.h"
#include "ui/AmbientSoundController.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum
{
    SoundCategoryCount = 20,
    DefaultChannelCount = 16,
    MinimumChannelCount = 8,
    MaximumChannelCount = 32,
    FullCategoryVolume = 100,
    ConfigurationSectionIndexSize = 32,
    ConfigurationEntryIndexSize = 128
};

Logger* GetSoundLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

IniRecord* SoundChannelRecordFromWord(unsigned int recordWord)
{
    return reinterpret_cast<IniRecord*>(recordWord);
}

enum
{
    SoundSlotCount = 101,
    FullSoundWeight = 100,
    SoundXmlBufferCapacity = 2048,
    SoundTextCapacity = 200,
    UnrecognizedSoundPriority = -1,
    CategoryOne = 1,
    CategoryOnePlaybackCode = 30001,
    OtherCategoryPlaybackCode = 30008
};

const unsigned int SoundCategoryComparisonMask = 0xffff0000u;
constexpr unsigned short kNoChannel = 0xffff;
constexpr unsigned int kRetainCategoryOneChannel = 0x100;
constexpr unsigned int kLoopSound = 0x80000000;
constexpr unsigned int kCategoryOnePlaybackFlag = 0x80;
constexpr int kSilenceAttenuation = -6000;
constexpr int kMaximumPan = 10000;
constexpr int kFullVolume = 100;
constexpr int kAttenuationDistanceOffset = 500;
constexpr int kAttenuationDistanceRange = 1200;
constexpr unsigned short kRetainedPlaybackCategory = 1;
constexpr unsigned short kAmbientCategory = 2;
constexpr unsigned short kEnvironmentalCategory = 8;
constexpr unsigned short kAdditionalReusableCategory = 9;
constexpr unsigned int kUpperWordMask = 0xffff0000u;
constexpr unsigned int kSpatialChannelCount = 64;
constexpr unsigned int kSoundDefinitionCapacity = 1000;

bool ReusesCategoryChannel(unsigned short category, bool includeCategoryNine)
{
    return category == kRetainedPlaybackCategory || category == kAmbientCategory ||
        category == kEnvironmentalCategory || (includeCategoryNine && category == kAdditionalReusableCategory);
}

int WrappedAdd(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int WrappedSubtract(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int WrappedMultiply(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) * static_cast<unsigned int>(right));
}

enum SegmentNotification : DWORD
{
    kSegmentStarted,
    kSegmentEnded,
    kSegmentAlmostEnded,
    kSegmentLooped,
    kSegmentAborted
};

const unsigned int kSoundTextCapacity = 200;

enum EntityAttribute
{
    kEntityDescription,
    kEntityPriority,
    kEntityType,
    kEntityAttributeCount
};

// The attributes of an entity element, in the order they are written.
const char* const kEntityAttributeNames[kEntityAttributeCount] = {"description", "priority", "type"};

// Walks an element's attributes; a matched attribute is consumed and the next one becomes current.
class XmlAttributeReader
{
public:
    explicit XmlAttributeReader(const XmlElement* element) : element(element), index(0), consumed(false)
    {
    }

    bool HasMore() const
    {
        return index < element->attributeCount;
    }

    // Consumes the current attribute if it has this name.
    bool Take(const char* name, const char*& value)
    {
        if (!HasMore() || _stricmp(element->attributes[index].name, name) != 0)
        {
            return false;
        }
        value = element->attributes[index].value;
        ++index;
        consumed = true;
        return true;
    }

    void SkipUnknown()
    {
        if (!consumed)
        {
            ++index;
        }
        consumed = false;
    }

private:
    const XmlElement* element;
    unsigned int index;
    bool consumed;
};
}

GameSoundManager::GameSoundManager()
    : DirectMusicManager(), soundDefinitionCount(0), soundDefinitions(nullptr), channelCount(0), reverseSpeakers(0)
{
    g_soundPriorityCount = 0;
    while (*g_soundPriorities[g_soundPriorityCount].name)
        ++g_soundPriorityCount;
    g_soundCategoryCount = 0;
    while (*g_soundCategoryTable[g_soundCategoryCount].name)
        ++g_soundCategoryCount;

    IniFile configuration(ConfigurationSectionIndexSize, ConfigurationEntryIndexSize, g_memoryPointerPool, 0);
    if (configuration.LoadFromFile("Config.ini"))
    {
        if (GetSoundLogger()->reportInvalidThread)
        {
            LogFormatted(GetSoundLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetSoundLogger(),
                "Sound Manager can not read Configuration settings");
        }
        return;
    }

    IniConfiguration* settings = configuration.GetConfiguration();
    int value = 1;
    settings->ReadInteger("SoundConfig", "Sound", &value);
    if (!value || DirectMusicManager::Initialize())
        return;

    value = 1;
    settings->ReadInteger("SoundConfig", "Music", &value);
    musicEnabled = value != 0;
    value = DefaultChannelCount;
    settings->ReadInteger("SoundConfig", "ChannelsNumber", &value);
    channelCount = static_cast<unsigned short>(
        stl::max<int>(MinimumChannelCount, stl::min<int>(MaximumChannelCount, value)));
    value = 0;
    settings->ReadInteger("SoundConfig", "ReverseSpeakers", &value);
    reverseSpeakers = value != 0;

    unsigned int totalChannels = 0;
    int configuredChannels;
    for (IniRecord* entry = SoundChannelRecordFromWord(settings->FindSectionResultWord("SoundChannels"));
         entry; entry = SoundChannelRecordFromWord(ReadOptionalRecordLeadingWord(entry)))
    {
        const char* name = GetOptionalRecordKeyMember(entry);
        for (unsigned int index = 0; index < g_soundCategoryCount; ++index)
        {
            SoundCategoryEntry& category = g_soundCategoryTable[index];
            if (_stricmp(category.name, name) != 0)
                continue;
            settings->ReadInteger("SoundChannels", category.name, &configuredChannels);
            category.channelCount = static_cast<unsigned short>(configuredChannels);
            DirectMusicManager::CreateChannels(category.id, category.channelCount);
            totalChannels += category.channelCount;
            break;
        }
    }
    channelCount = static_cast<unsigned short>(totalChannels);
    LoadSoundDefinitions();
    stl::fill(categoryVolumes, categoryVolumes + SoundCategoryCount, FullCategoryVolume);
    stl::fill(categoryEnabled, categoryEnabled + SoundCategoryCount, 1);
}

// Compiler gap: not proven equal to the original (different: 123 of 269 trials agree. First difference: the original pops 4 bytes of arguments on return, the rebuilt 0). The game runs the original machine code for this function.
GameSoundManager::~GameSoundManager()
{
    if (soundDefinitions)
    {
        for (unsigned int index = 0; index < soundDefinitionCount; ++index)
        {
            delete soundDefinitions[index];
        }
        GetMemoryPool()->Free(soundDefinitions);
    }
}

void GameSoundManager::SetCategoryVolume(unsigned int category, unsigned short volume)
{
    categoryVolumes[static_cast<unsigned short>(category)] = volume;
}

void GameSoundManager::SetCategoryEnabled(unsigned short category, int enabled)
{
    categoryEnabled[category] = enabled != 0;
    if (enabled)
        return;
    for (int index = 0; index < SoundSlotCount; ++index)
    {
        if (channels[index] && channels[index]->channelId == category)
            StopChannel(index);
    }
}

void GameSoundManager::SetReverseSpeakers(int reversed)
{
    reverseSpeakers = reversed;
    UpdateChannelVolumesAndPanning();
}

const char* GameSoundManager::PlaySound(const char* name, unsigned int priority, unsigned int category,
    int x, int y, unsigned int flags, unsigned int volume)
{
    if (!soundDefinitions || !categoryEnabled[static_cast<unsigned short>(category)])
        return nullptr;

    const char* filename = name;
    char extension[12];
    char baseName[196];
    _splitpath(name, nullptr, nullptr, baseName, extension);

    if (!extension[0] || _stricmp(extension, ".xml") == 0)
    {
        for (unsigned int index = 0; index < soundDefinitionCount; ++index)
        {
            SoundEntity* definition = soundDefinitions[index];
            if (_stricmp(definition->name, baseName) != 0)
                continue;
            if (definition)
            {
                if (static_cast<unsigned short>(priority) == 0)
                    priority |= definition->priority;
                if (static_cast<unsigned short>(category) == 0)
                    category |= definition->type;

                unsigned short categoryId = static_cast<unsigned short>(category);
                if (categoryId != kRetainedPlaybackCategory || !(flags & kRetainCategoryOneChannel))
                {
                    if (static_cast<unsigned short>(SelectPlaybackChannel(priority, category,
                        ReusesCategoryChannel(categoryId, true))) == kNoChannel)
                        return nullptr;
                }
                filename = definition->SelectSoundFile();
            }
            break;
        }
        if (!filename)
            return nullptr;
        _splitpath(filename, nullptr, nullptr, nullptr, extension);
    }

    if (!categoryEnabled[static_cast<unsigned short>(category)])
        return nullptr;

    unsigned int channelIndex;
    unsigned short categoryId = static_cast<unsigned short>(category);
    if (categoryId == kRetainedPlaybackCategory && (flags & kRetainCategoryOneChannel))
    {
        channelIndex = 0;
        while (channels[static_cast<unsigned short>(channelIndex)] &&
            channels[static_cast<unsigned short>(channelIndex)]->channelId != kRetainedPlaybackCategory)
            ++channelIndex;
        if (!channels[static_cast<unsigned short>(channelIndex)])
            return nullptr;
    }
    else
    {
        channelIndex = SelectPlaybackChannel(priority, category, ReusesCategoryChannel(categoryId, false));
        if (static_cast<unsigned short>(channelIndex) == kNoChannel)
            return nullptr;
    }

    int attenuation = 0;
    int pan = 0;
    if (x != -1 && !CalculateSpatialAudio(x, y, &attenuation, &pan) && !(flags & kLoopSound))
        return nullptr;

    attenuation = (attenuation - kSilenceAttenuation) * static_cast<unsigned short>(volume) / kFullVolume;
    attenuation = attenuation * categoryVolumes[static_cast<unsigned short>(category)] / kFullVolume
        + kSilenceAttenuation;

    if (_stricmp(extension, ".wav") && _stricmp(extension, ".ogg"))
        return kUnsupportedSoundExtensionError;

    bool loaded = false;
    SoundPlaybackSegment* sound = new SoundPlaybackSegment(filename, loaded);
    if (loaded)
    {
        DirectMusicPlayer* channel = channels[static_cast<unsigned short>(channelIndex)];
        if (!channel)
        {
            delete sound;
            return g_variantSelectionError;
        }
        sound->StorePlaybackLeadingWord(static_cast<unsigned short>(channelIndex));
        sound->StorePlaybackSelectionAndArgument(x, y);
        sound->StorePlaybackMiddleWord(static_cast<unsigned short>(priority));
        sound->StorePlaybackTrailingWord(static_cast<unsigned short>(category));
        sound->SetDirectMusicSegmentLooping(flags >> 31);
        channel->SetVolume(attenuation);
        channel->SetPan(pan);
        const char* error = channel->PlaySegment(sound,
            flags | (categoryId == kRetainedPlaybackCategory ? kCategoryOnePlaybackFlag : 0));
        if (!error)
            return nullptr;
        delete sound;
        return error;
    }

    if (GetSoundLogger()->reportInvalidThread)
    {
        LogFormatted(GetSoundLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSoundLogger(), "Error creating sound: %s", filename);
    }
    delete sound;
    return kSoundCreationFailureError;
}

int GameSoundManager::CalculateSpatialAudio(int x, int y, int* attenuation, int* pan)
{
    MapView* view = g_mapView;
    if (!view || static_cast<unsigned int>(view->viewport.right) - static_cast<unsigned int>(view->viewport.left)
        == 0xffffffffu)
    {
        *attenuation = 0;
        *pan = 0;
        return 1;
    }

    Rect32 bounds;
    view->UnprojectTerrainBounds(&bounds, view->viewport.left, view->viewport.top,
        view->viewport.right, view->viewport.bottom);

    if (x >= bounds.left && x <= bounds.right && y >= bounds.top && y <= bounds.bottom)
    {
        *attenuation = 0;
    }
    else
    {
        int centerX = WrappedAdd(bounds.left, bounds.right) / 2;
        int centerY = WrappedAdd(bounds.top, bounds.bottom) / 2;
        int distanceX = WrappedSubtract(centerX, x);
        int distanceY = WrappedSubtract(centerY, y);
        if (distanceX < 0)
            distanceX = WrappedSubtract(x, centerX);
        if (distanceY < 0)
            distanceY = WrappedSubtract(y, centerY);
        int distance = distanceX > distanceY ? distanceX : distanceY;
        int offset = WrappedSubtract(distance, kAttenuationDistanceOffset);
        *attenuation = offset > kAttenuationDistanceRange ? kSilenceAttenuation
            : WrappedMultiply(WrappedSubtract(kAttenuationDistanceRange, offset), -kSilenceAttenuation)
                / kAttenuationDistanceRange + kSilenceAttenuation;
    }

    view = g_mapView;
    int left = view->viewport.left;
    if (x > left && x < view->viewport.right)
    {
        *pan = 0;
    }
    else
    {
        int edge = x < left ? left : view->viewport.right;
        int scaled = WrappedMultiply(WrappedSubtract(edge, x), kMaximumPan);
        constexpr int kPanDistanceScale = 1000;
        int value = static_cast<int>(static_cast<long long>(scaled) / kPanDistanceScale);
        *pan = value;
        if (value < -kMaximumPan)
            value = -kMaximumPan;
        else if (value > kMaximumPan)
            value = kMaximumPan;
        *pan = value;
    }
    if (!reverseSpeakers)
        *pan = -*pan;
    return 1;
}

void GameSoundManager::UpdateChannelVolumesAndPanning()
{
    int attenuation;
    int pan;
    for (unsigned int index = 0; index < kSpatialChannelCount; ++index)
    {
        DirectMusicPlayer* channel = channels[index];
        if (!channel || !channel->currentSegment)
            continue;
        SoundPlaybackSegment* sound = static_cast<SoundPlaybackSegment*>(channel->currentSegment);
        if (!sound->hasPosition)
        {
            int volume = categoryVolumes[channel->channelId] * -kSilenceAttenuation / kFullVolume
                + kSilenceAttenuation;
            channel->SetVolume(volume);
            continue;
        }
        CalculateSpatialAudio(sound->x, sound->y, &attenuation, &pan);
        attenuation = WrappedAdd(attenuation, -kSilenceAttenuation);
        channel = channels[index];
        attenuation = WrappedMultiply(categoryVolumes[channel->channelId], attenuation) / kFullVolume
            + kSilenceAttenuation;
        channel->SetVolume(attenuation);
        channels[index]->SetPan(pan);
    }
}

unsigned int GameSoundManager::SelectPlaybackChannel(int unusedPriority, short category, int allowExisting)
{
    if (category != 0)
    {
        const SoundCategoryEntry* rule = nullptr;
        for (unsigned int index = 0; index < g_soundCategoryCount; ++index)
        {
            if (g_soundCategoryTable[index].id == static_cast<unsigned short>(category))
            {
                rule = &g_soundCategoryTable[index];
                break;
            }
        }
        if (rule)
        {
            unsigned short activeCount = 0;
            unsigned int lastMatch = kNoChannel;
            for (unsigned int index = 0; index < channelCount; ++index)
            {
                DirectMusicPlayer* channel = channels[index];
                if (channel && channel->channelId == static_cast<unsigned short>(category))
                {
                    lastMatch = index;
                    if (channel->currentSegment)
                        ++activeCount;
                }
            }
            if (activeCount >= rule->channelCount)
                return allowExisting ? lastMatch : (lastMatch & kUpperWordMask) | kNoChannel;
        }
    }

    unsigned int index = 0;
    while (channels[index] &&
        (channels[index]->channelId != static_cast<unsigned short>(category) || channels[index]->currentSegment))
        ++index;
    if (!channels[index])
        index |= kNoChannel;
    return index;
}

void GameSoundManager::LoadSoundDefinitions()
{
    soundDefinitionCount = 0;
    soundDefinitions = static_cast<SoundEntity**>(
        GetMemoryPool()->Allocate(kSoundDefinitionCapacity * sizeof(SoundEntity*)));
    SoundEntity* entity;
    DialogFileSearch search;
    if (!g_findFirst(&search, "data/sound entities"))
    {
        do
        {
            size_t length = strlen(search.filename);
            if (length <= 3 || _stricmp(search.filename + length - 4, ".xml"))
                continue;
            stl::string path = stl::string("data/sound entities/") + search.filename;
            if (!LoadSoundEntity(path.c_str(), &entity))
                soundDefinitions[soundDefinitionCount++] = entity;
            g_loadingSoundEntity = nullptr;
        }
        while (!g_findNext(&search));
    }
    g_findClose(&search);
}

short GameSoundManager::ParseSoundPriority(const char* text)
{
    if (!text)
        return UnrecognizedSoundPriority;
    if (*text >= '0' && *text <= '9')
        return static_cast<short>(atol(text));

    const char* operation = strchr(text, '+');
    if (!operation)
        operation = strchr(text, '-');
    if (operation)
    {
        char base[SoundTextCapacity];
        strcpy(base, text);
        base[operation - text] = 0;
        unsigned int length = strlen(base);
        if (length != 0 && base[length - 1] == ' ')
            base[length - 1] = 0;
        short value = ParseSoundPriority(base);
        const char* offsetText = operation + 1;
        if (*offsetText == ' ')
            ++offsetText;
        int offset = atol(offsetText);
        return static_cast<short>(*operation == '+' ? value + offset : value - offset);
    }

    for (unsigned int index = 0; index < g_soundPriorityCount; ++index)
    {
        if (_stricmp(g_soundPriorities[index].name, text) == 0)
            return g_soundPriorities[index].value;
    }
    return UnrecognizedSoundPriority;
}

unsigned int __stdcall ParseSoundCategory(const char* text)
{
    if (!text)
        return 0;
    int comparison = static_cast<signed char>(*text);
    if (comparison >= '0' && comparison <= '9')
        return static_cast<unsigned int>(atol(text));

    for (unsigned int index = 0; index < g_soundCategoryCount; ++index)
    {
        comparison = _stricmp(g_soundCategoryTable[index].name, text);
        if (comparison == 0)
            return g_soundCategoryTable[index].id;
    }
    return static_cast<unsigned int>(comparison) & SoundCategoryComparisonMask;
}

int GameSoundManager::CountOccupiedSoundEntriesByType(short type)
{
    int matches = 0;
    for (unsigned int index = 0; index < channelCount; ++index)
    {
        DirectMusicPlayer* channel = channels[index];
        if (channel && channel->currentSegment && channel->channelId == static_cast<unsigned short>(type))
            ++matches;
    }
    return matches;
}

DirectMusicPlayer* GameSoundManager::CreateDirectMusicChannel(unsigned int unused)
{
    return new GameMusicPlayer;
}

void GameSoundManager::HandleKeyEvent(int notification, DirectMusicPlayer* channel, MusicSegment* segment)
{
    constexpr unsigned short kAmbientCategory = 2;
    constexpr unsigned short kEnvironmentalCategory = 8;

    AmbientSoundController* controller = g_ambientSoundController;
    if (!controller || notification != kSegmentEnded || !channel)
        return;
    if (channel->channelId == kAmbientCategory)
        controller->PlayAmbient();
    else if (channel->channelId == kEnvironmentalCategory)
        controller->PlayEnvironmentalSound();
}

void GameSoundManager::StopAllSoundSlots()
{
    for (int index = 0; index < SoundSlotCount; ++index)
        StopChannel(index);
}

void SoundPlaybackSegment::StorePlaybackSelectionAndArgument(int selection, unsigned int argument)
{
    x = selection;
    y = argument;
    hasPosition = selection != -1;
}

void SoundPlaybackSegment::StorePlaybackMiddleWord(unsigned short word)
{
    priority = word;
}

void SoundPlaybackSegment::StorePlaybackTrailingWord(unsigned short word)
{
    category = word;
}

void SoundPlaybackSegment::BindPlaybackRecordAndApplyResolvedPair(SoundPlaybackRecord* record)
{
    playbackRecord = record;
    unsigned int handle = (reinterpret_cast<unsigned int>(record) & kUpperWordMask) | record->objectId;
    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
    if (object)
        StorePlaybackSelectionAndArgument(object->position.x, object->position.y);
}

void SoundPlaybackSegment::StorePlaybackLeadingWord(unsigned short word)
{
    channelIndex = word;
}

const char* SoundPlaybackSegment::SetDirectMusicSegmentLooping(int enable)
{
    loopingArgument = enable;
    return MusicSegment::SetDirectMusicSegmentLooping(enable);
}

unsigned int GameMusicPlayer::SelectPlaybackCodeForCategory(unsigned short category)
{
    return category == CategoryOne ? CategoryOnePlaybackCode : OtherCategoryPlaybackCode;
}

const char* LoadSoundEntity(const char* input, SoundEntity** output)
{
    g_loadingSoundCount = 0;
    *output = nullptr;
    XmlParseContext reader(ParseSoundEntityElement, g_memoryPointerPool, 0);
    void* status = reader.ParseFile(input, SoundXmlBufferCapacity);
    if (status)
        return static_cast<const char*>(status);

    *output = g_loadingSoundEntity;
    _splitpath(input, nullptr, nullptr, (*output)->name, nullptr);
    (*output)->soundCount = g_loadingSoundCount;
    (*output)->sounds = static_cast<SoundChoice*>(
        GetMemoryPool()->Allocate((static_cast<unsigned int>(g_loadingSoundCount) + 1) * sizeof(SoundChoice)));
    stl::copy(g_loadingSoundChoices, g_loadingSoundChoices + g_loadingSoundCount, (*output)->sounds);

    unsigned int totalWeight = 0;
    unsigned short unspecifiedCount = 0;
    for (unsigned int index = 0; index < g_loadingSoundCount; ++index)
    {
        totalWeight += g_loadingSoundChoices[index].weight;
        if (g_loadingSoundChoices[index].weight == 0)
            ++unspecifiedCount;
    }

    if (unspecifiedCount != 0)
    {
        if (static_cast<unsigned short>(totalWeight) >= FullSoundWeight)
            return nullptr;
        int share = (FullSoundWeight - static_cast<unsigned short>(totalWeight)) / unspecifiedCount;
        for (unsigned short index = 0; index < g_loadingSoundCount; ++index)
        {
            if (g_loadingSoundChoices[index].weight == 0)
            {
                (*output)->sounds[index].weight = static_cast<unsigned short>(share);
                totalWeight += share;
            }
        }
    }

    if (static_cast<unsigned short>(totalWeight) < FullSoundWeight)
    {
        SoundChoice& silence = (*output)->sounds[g_loadingSoundCount];
        silence.file[0] = 0;
        silence.weight = static_cast<unsigned short>(FullSoundWeight - totalWeight);
        ++(*output)->soundCount;
    }
    return nullptr;
}

int ParseSoundEntityElement(unsigned int unused, XmlElement* element, int opening)
{
    if (!opening)
    {
        return 0;
    }

    if (_stricmp(element->name, "entity") == 0)
    {
        g_loadingSoundEntity = new SoundEntity;
        char priority[kSoundTextCapacity] = {kEmptyTextLiteral[0]};
        char type[kSoundTextCapacity] = {kEmptyTextLiteral[0]};

        XmlAttributeReader reader(element);
        while (reader.HasMore())
        {
            for (int attribute = 0; attribute < kEntityAttributeCount; ++attribute)
            {
                const char* value;
                if (!reader.Take(kEntityAttributeNames[attribute], value))
                {
                    continue;
                }
                switch (attribute)
                {
                case kEntityType:
                    strncpy(type, UnescapeXmlText(value).c_str(), kSoundTextCapacity - 1);
                    type[kSoundTextCapacity - 1] = '\0';
                    break;
                case kEntityPriority:
                    strncpy(priority, UnescapeXmlText(value).c_str(), kSoundTextCapacity - 1);
                    priority[kSoundTextCapacity - 1] = '\0';
                    break;
                case kEntityDescription:
                    strncpy(g_loadingSoundEntity->description, UnescapeXmlText(value).c_str(),
                        kSoundTextCapacity - 1);
                    g_loadingSoundEntity->description[kSoundTextCapacity - 1] = '\0';
                    break;
                }
            }
            reader.SkipUnknown();
        }

        g_loadingSoundEntity->priority = g_soundManager->ParseSoundPriority(priority);
        g_loadingSoundEntity->type = static_cast<unsigned short>(ParseSoundCategory(type));
        return 0;
    }

    if (g_loadingSoundEntity && _stricmp(element->name, "sound") == 0)
    {
        char weight[kSoundTextCapacity];
        SoundChoice& choice = g_loadingSoundChoices[g_loadingSoundCount];
        XmlAttributeReader reader(element);
        while (reader.HasMore())
        {
            const char* value;
            if (reader.Take("file", value))
            {
                strncpy(choice.file, UnescapeXmlText(value).c_str(), kSoundTextCapacity - 1);
                choice.file[kSoundTextCapacity - 1] = '\0';
            }
            if (reader.Take("frequency", value))
            {
                strncpy(weight, UnescapeXmlText(value).c_str(), kSoundTextCapacity - 1);
                weight[kSoundTextCapacity - 1] = '\0';
            }
            reader.SkipUnknown();
        }
        unsigned short frequency = static_cast<unsigned short>(
            ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(weight)));
        g_loadingSoundChoices[g_loadingSoundCount++].weight = frequency;
    }
    return 0;
}

char* SoundEntity::SelectSoundFile()
{
    unsigned short initialCount = soundCount;
    if (initialCount == 0)
        return nullptr;
    if (initialCount == 1)
        return sounds[0].file[0] ? sounds[0].file : nullptr;

    int randomValue = rand();
    unsigned short count = soundCount;
    unsigned short roll = static_cast<unsigned short>(randomValue % 100);
    unsigned short cumulativeWeight = 0;
    if (!count)
        return nullptr;

    SoundChoice* choices = sounds;
    for (unsigned short index = 0; index < count; ++index)
    {
        cumulativeWeight = static_cast<unsigned short>(cumulativeWeight + choices[index].weight);
        if (roll >= cumulativeWeight)
            continue;
        if (initialCount != 2)
        {
            if (index == lastSoundIndex)
                index = static_cast<unsigned short>(index + 1) % count;
            lastSoundIndex = index;
        }
        return choices[index].file[0] ? choices[index].file : nullptr;
    }
    return nullptr;
}
