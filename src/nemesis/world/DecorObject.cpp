#include "world/DecorObject.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/StandardString.h"
#include "editor/DecorationTool.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "ui/AmbientSoundController.h"
#include "ui/BasicGame.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/Visible.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const unsigned char kExitCallbackEntered = 1;
const unsigned int kDecorTypeShift = 8;
const unsigned int kDecorTypeCount = 256;
const unsigned int kDecorTileVariantCount = 64;
const unsigned int kDecorSectionIndexSize = 64;
const unsigned int kDecorEntryIndexSize = 128;

enum Season
{
    kSeasonSpring = 1,
    kSeasonAutumn = 2,
    kSeasonWinter = 3
};

Logger* GetLoggerInline()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void LogDecorLoadFailure(const char* filename)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), "Coudn't load: %s", filename);
    }
}

const char* GetSeasonalEntityKey(int season)
{
    switch (season)
    {
    case kSeasonSpring:
        return "Entity_spring";
    case kSeasonAutumn:
        return "Entity_autumn";
    case kSeasonWinter:
        return "Entity_winter";
    default:
        return "Entity";
    }
}

bool LoadDecorEntity(IniConfiguration& configuration, const char* sectionName, EntityResource*& entity)
{
    char entityPath[256];
    const char* seasonalKey = GetSeasonalEntityKey(g_game->season);
    if (configuration.ReadString(sectionName, seasonalKey, entityPath, sizeof(entityPath)))
    {
        configuration.ReadString(sectionName, "Entity", entityPath, sizeof(entityPath));
    }

    if (LoadEntityResource(entityPath, &entity))
    {
        LogDecorLoadFailure(entityPath);
        return false;
    }
    return true;
}

int GetFirstAnimationDuration(const EntityResource& entity)
{
    for (const AnimationConfig* animation : entity.animations)
    {
        if (animation)
        {
            return animation->totalDuration;
        }
    }
    return 0;
}

void ReadDecorText(IniConfiguration& configuration, const char* sectionName, const char* key, stl::string& text)
{
    if (const char* value = configuration.GetString(sectionName, key))
    {
        text = value;
    }
}

void RandomizeTileAnimationOffsets(int type, int animationDuration)
{
    for (unsigned int variant = 0; variant < kDecorTileVariantCount; ++variant)
    {
        g_entityTileResourceIds[type][variant] =
            animationDuration ? g_game->randomGenerators[1].NextInt(0, animationDuration) : 0;
    }
}

void LoadDecorDefinition(IniConfiguration& configuration, const char* sectionName, unsigned int& loadedType)
{
    EntityResource* entity;
    if (!LoadDecorEntity(configuration, sectionName, entity))
    {
        return;
    }

    int type = 0;
    configuration.ReadInteger(sectionName, "type", &type);
    if (type <= 0 || type >= static_cast<int>(kDecorTypeCount))
    {
        if (entity)
        {
            entity->GetMapResource()->ReleaseResources();
            delete entity;
        }
        return;
    }

    g_decorEntityResourceIds[type] = entity->GetMapResource();
    loadedType = type;
    ReadDecorText(configuration, sectionName, "Name", g_decorNames[type]);
    ReadDecorText(configuration, sectionName, "Group", g_decorGroups[type]);
    ReadDecorText(configuration, sectionName, "SubGroup", g_decorSubgroups[type]);
    RandomizeTileAnimationOffsets(type, GetFirstAnimationDuration(*entity));
    g_maxDecorType = stl::max(g_maxDecorType, static_cast<unsigned int>(type));
}
}

const char* CVXDecorObj::GetClassName()
{
    return g_decorObjectClassName;
}

void* CVXDecorObj::CastTo(const char* className)
{
    if (className == g_decorObjectClassName)
    {
        return this;
    }
    return CVXMapObj::CastTo(className);
}

CVXDecorObj::CVXDecorObj(ScriptClassDefinition* objectDefinition)
    : CVXMapObj(objectDefinition, 1u, 1u, nullptr)
{
}

void CVXDecorObj::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "DecorObj");
    CVXMapObj::Persist(stream);
}

void* CVXDecorObj::CreateVisibleObject()
{
    CVXVisibleDecorObj* visible = new CVXVisibleDecorObj(this, 0, 0, 0);
    visible->RestartAnimationScheduling();
    UpdateVisibleDirection();
    return visible;
}

VisibleObjectList::~VisibleObjectList()
{
    while (head)
    {
        delete head->owner;
    }
}

VisibleSortNode* __stdcall ReadDecorEntryWord(const DecorObjectIterator* iterator)
{
    return iterator->node;
}

void __stdcall FreeDecorEntryStorage(void* storage)
{
    ::operator delete(storage);
}

bool __stdcall IsNonzero(const DecorObjectIterator* iterator)
{
    return iterator->node != nullptr;
}

const char* LoadDecorDefinitions(const char* filename)
{
    if (g_decorDefinitionsLoaded && g_loadedDecorSeason == g_game->season)
    {
        return nullptr;
    }

    for (unsigned int type = 0; type < kDecorTypeCount; ++type)
    {
        g_decorEntityResourceIds[type] = nullptr;
    }

    IniFile definitions(kDecorSectionIndexSize, kDecorEntryIndexSize, g_memoryPointerPool, 0);
    if (const char* error = definitions.LoadFromFile(filename))
    {
        LogDecorLoadFailure(filename);
        return error;
    }

    g_maxDecorType = 0;
    const IniSectionKey* section = definitions.firstSection;
    for (unsigned int index = 0; section && index < kDecorTypeCount; ++index)
    {
        LoadDecorDefinition(*definitions.GetConfiguration(), section->text, g_loadedDecorTypes[index]);
        section = section->previous;
    }

    BuildForestDecorFlags();
    g_decorDefinitionsLoaded = true;
    g_loadedDecorSeason = g_game->season;
    return nullptr;
}

void RegisterExitCallbackMarker()
{
    atexit(MarkExitCallbackEntered);
}

void MarkExitCallbackEntered()
{
    if (!(g_exitCallbackEntryFlags & kExitCallbackEntered))
    {
        g_exitCallbackEntryFlags |= kExitCallbackEntered;
    }
}

Point32* GetDecorPositionOffset(Point32* result, unsigned int decorCode)
{
    *result = g_decorPositionOffsets[decorCode >> kDecorTypeShift];
    return result;
}
