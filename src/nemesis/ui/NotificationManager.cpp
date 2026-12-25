#include "ui/NotificationManager.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/TextParsing.h"
#include "game/GameSoundManager.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotificationMarker.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"

#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const int kInvalidNotificationCoordinate = -1;
const unsigned int kAllNotificationFlags = static_cast<unsigned int>(-1);
const unsigned int kNotificationSoundPriority = 2000;
const unsigned int kNotificationSoundCategory = 6;
const unsigned int kNotificationSoundVolume = 100;
const unsigned int kNotificationMarkerEvent = 0x29007600;

Logger* GetNotificationLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kDefaultDisplayArgument = static_cast<unsigned int>(-1);
const int kDefaultSuspendRadius = 500;
const int kDefaultActiveTime = 2500;
const int kDefaultChangePositionTime = -1;
const int kDefaultObjectNotifyTime = 2000;
const int kDefaultFrameChangeTime = 100;
const int kDefaultPriority = 0;

struct ParsedNotificationAttributes
{
    stl::string id;
    stl::string animation;
    stl::string sound;
    stl::string text;
    int suspendRadius = kDefaultSuspendRadius;
    int activeTime = kDefaultActiveTime;
    int changePositionTime = kDefaultChangePositionTime;
    int objectNotifyTime = kDefaultObjectNotifyTime;
    int frameChangeTime = kDefaultFrameChangeTime;
    int priority = kDefaultPriority;
};

int ReadIntegerAttribute(const XmlAttribute& attribute)
{
    return ParseDecimalTextInteger(
        reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).data()));
}

void ReadTextAttribute(const XmlAttribute& attribute, stl::string& destination)
{
    destination.assign(UnescapeXmlText(attribute.value).data());
}

struct AttributeBinding
{
    AttributeBinding(const char* attributeName, stl::string& value)
        : name(attributeName), text(&value), number(nullptr)
    {
    }

    AttributeBinding(const char* attributeName, int& value)
        : name(attributeName), text(nullptr), number(&value)
    {
    }

    void Read(const XmlAttribute& attribute) const
    {
        if (text)
        {
            ReadTextAttribute(attribute, *text);
            return;
        }
        *number = ReadIntegerAttribute(attribute);
    }

    const char* name;
    stl::string* text;
    int* number;
};

bool MatchesAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return index < element.attributeCount && _stricmp(element.attributes[index].name, name) == 0;
}

Logger& GetOrCreateNotificationLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return *g_logger;
}

void ReadNotificationAttributes(
    const XmlElement& element, ParsedNotificationAttributes& parsed)
{
    const AttributeBinding bindings[] =
    {
        { "id", parsed.id },
        { "anim", parsed.animation },
        { "sound", parsed.sound },
        { "text", parsed.text },
        { "objnotifytime", parsed.objectNotifyTime },
        { "suspendradius", parsed.suspendRadius },
        { "activetime", parsed.activeTime },
        { "changepositiontime", parsed.changePositionTime },
        { "framechangetime", parsed.frameChangeTime },
        { "framechangetime", parsed.frameChangeTime },
        { "priority", parsed.priority }
    };

    for (unsigned int index = 0; index < element.attributeCount;)
    {
        bool consumedAttribute = false;
        for (const AttributeBinding& binding : bindings)
        {
            if (MatchesAttribute(element, index, binding.name))
            {
                binding.Read(element.attributes[index]);
                ++index;
                consumedAttribute = true;
            }
        }
        if (!consumedAttribute)
        {
            ++index;
        }
    }

}

void LoadNotificationAnimation(NotificationDefinition& definition, const stl::string& filename)
{
    definition.animation = nullptr;
    if (!filename.empty() && LoadRLEImage(filename.c_str(), &definition.animation)
        && GetOrCreateNotificationLogger().reportInvalidThread)
    {
        LogFormatted(&GetOrCreateNotificationLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(
            &GetOrCreateNotificationLogger(), "Couldn't load notification animation %s", filename.c_str());
    }

}

void ApplyNotificationAttributes(
    NotificationDefinition& definition, const ParsedNotificationAttributes& parsed)
{
    LoadNotificationAnimation(definition, parsed.animation);

    definition.objectNotifyTime = parsed.objectNotifyTime;
    definition.priority = parsed.priority;
    definition.frameChangeTime = parsed.frameChangeTime;
    definition.text = g_gameLocalization->TranslateNoteText(parsed.text, "");
    definition.sound = parsed.sound;
    definition.suspendRadius = parsed.suspendRadius;
    definition.activeTime = parsed.activeTime;
    definition.changePositionTime = parsed.changePositionTime;
}
}

void NotificationEntry::AddOrRefreshMarker(const short* id)
{
    for (auto& reference : objectReferences)
    {
        if (reference.objectId == *id)
        {
            reference.expiresAt = definition->objectNotifyTime + g_game->commandTime;
            return;
        }
    }
    objectReferences.push_back(NotificationObjectReference());
    NotificationObjectReference& reference = objectReferences.back();
    reference.objectId = *id;
    reference.createdAt = g_game->commandTime;
    reference.expiresAt = definition->objectNotifyTime + g_game->commandTime;
}

Point32* NotificationEntry::GetPosition(Point32* result, int forceRefresh)
{
    if (explicitPosition.x != kInvalidNotificationCoordinate &&
        explicitPosition.y != kInvalidNotificationCoordinate)
    {
        *result = explicitPosition;
        return result;
    }
    if (!forceRefresh &&
        (definition->changePositionTime == -1 ||
         lastPositionUpdateTime + static_cast<unsigned int>(definition->changePositionTime) >= g_game->commandTime))
    {
        *result = cachedPosition;
    return result;
    }

    int count = 0;
    int sumX = 0;
    int sumY = 0;
    auto reference = objectReferences.begin();
    while (reference != objectReferences.end())
    {
        if (reference->expiresAt < g_game->commandTime)
        {
            reference = objectReferences.erase(reference);
            if (reference == objectReferences.end())
            {
                reference = objectReferences.begin();
            }
            else
            {
                ++reference;
            }
            continue;
        }

        CVXMapObj* object = static_cast<CVXMapObj*>(
            ResolveHandle(static_cast<unsigned short>(reference->objectId)));
        if (object && object->position.x != kInvalidNotificationCoordinate &&
            object->position.y != kInvalidNotificationCoordinate)
        {
            sumX += object->position.x;
            sumY += object->position.y;
            ++count;
        }
        ++reference;
    }

    lastPositionUpdateTime = g_game->commandTime;
    cachedPosition = count ? Point32{sumX / count, sumY / count}
                           : Point32{kInvalidNotificationCoordinate, kInvalidNotificationCoordinate};
    *result = cachedPosition;
    return result;
}

void NotificationChannel::Notify(stl::string text, int x, int y, CVXMapObj* object, unsigned int flags)
{
    const unsigned int now = g_game->commandTime;
    for (auto entry = entries.begin(); entry != entries.end();)
    {
        if (now > entry->expirationTime)
        {
            delete entry->marker;
            entry = entries.erase(entry);
            continue;
        }

        Point32 incoming = object ? object->position : Point32{x, y};
        Point32 position;
        Point32* currentPosition = entry->GetPosition(&position, false);
        unsigned int distance = incoming.DistanceTo(currentPosition->x, currentPosition->y);
        if (distance >= entry->definition->suspendRadius)
        {
            bool hasInvalidPosition = entry->GetPosition(&position, false)->x == kInvalidNotificationCoordinate;
            if (hasInvalidPosition)
            {
                hasInvalidPosition = entry->GetPosition(&position, false)->y == kInvalidNotificationCoordinate;
            }
            if (hasInvalidPosition ==
                (incoming.x == kInvalidNotificationCoordinate && incoming.y == kInvalidNotificationCoordinate))
            {
                ++entry;
                continue;
            }
        }

        entry->expirationTime = definition->activeTime + now;
        if (object)
        {
            short objectId = object->Handle;
            entry->AddOrRefreshMarker(&objectId);
        }
        else if (entry->definition->changePositionTime != -1 &&
                 g_game->commandTime >
                     entry->lastPositionUpdateTime + static_cast<unsigned int>(entry->definition->changePositionTime) &&
                 entry->marker && entry->explicitPosition.IsInside(&g_world->bounds))
        {
            entry->explicitPosition = {x, y};
            entry->lastPositionUpdateTime = now;
        }
        return;
    }

    entries.push_back(NotificationEntry());
    NotificationEntry& entry = entries.back();
    entry.lastPositionUpdateTime = now;
    entry.expirationTime = definition->activeTime + now;
    entry.explicitPosition = {x, y};
    entry.definition = definition;

    Point32 position;
    if (object)
    {
        short objectId = object->Handle;
        entry.AddOrRefreshMarker(&objectId);
        entry.GetPosition(&position, true);
    }
    if (!definition->sound.empty())
    {
        g_soundManager->PlaySound(definition->sound.c_str(), kNotificationSoundPriority,
            kNotificationSoundCategory, -1, -1, 0, kNotificationSoundVolume);
    }

    if (definition->animation &&
        entry.GetPosition(&position, false)->x != kInvalidNotificationCoordinate &&
        entry.GetPosition(&position, false)->y != kInvalidNotificationCoordinate)
    {
        Point32* markerPosition = entry.GetPosition(&position, false);
        if (markerPosition->x >= g_world->bounds.left && markerPosition->x <= g_world->bounds.right &&
            markerPosition->y >= g_world->bounds.top && markerPosition->y <= g_world->bounds.bottom)
        {
            int frameChangeTime = definition->frameChangeTime;
            Point32* coordinates = entry.GetPosition(&position, false);
            NotificationMarker* marker = new NotificationMarker(&entry, definition->animation, coordinates,
                frameChangeTime, kDefaultDisplayArgument);
            entry.marker = marker;
            marker->PostNotification(marker, kNotificationMarkerEvent, 0, 0, marker->frameChangeTime);
            g_notificationMarkers.push_back(marker);
        }
        else
        {
            entry.marker = nullptr;
        }
    }
    else
    {
        entry.marker = nullptr;
    }

    if (text.empty())
    {
        text = definition->text.c_str();
    }
    if (text.empty())
    {
        return;
    }
    GameConsole* console = g_game->console;
    if (console->lineCount && strcmp(console->lines[console->lineCount - 1]->text, text.c_str()) == 0)
    {
        return;
    }
    PrintConsoleFormatted(console, "%s", text.c_str());
}

NotificationManager::~NotificationManager()
{
    for (stl::map<stl::string, NotificationDefinition>::iterator definition = definitions.begin();
         definition != definitions.end(); ++definition)
    {
        delete definition->second.animation;
        definition->second.animation = nullptr;
    }
}

unsigned int __stdcall NotificationManager::LoadDefinitions(stl::string filename)
{
    XmlParseContext parser(g_notificationManager, g_memoryPointerPool, 0);
    return reinterpret_cast<unsigned int>(parser.ParseFile(filename.c_str(), 2048));
}

// Compiler gap: not proven equal to the original (different: 67 of 226 trials agree. First difference: call #106 to 0070aa80: stack argument 1 is 0x10004100 in the original, 0x1000e300 in the rebuilt). The game runs the original machine code for this function.
const char* NotificationManager::ParseTag(unsigned int unused, void* node)
{
    ParsedNotificationAttributes parsed;

    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (_stricmp(element.name, "notification") != 0)
    {
        return nullptr;
    }

    ReadNotificationAttributes(element, parsed);

    NotificationDefinition& definition = definitions[parsed.id];
    ApplyNotificationAttributes(definition, parsed);
    return nullptr;
}

void InitializeNotifications()
{
    g_notificationManager = new NotificationManager;
    if (NotificationManager::LoadDefinitions(kNotificationDefinitionsPath))
    {
        if (GetNotificationLogger()->reportInvalidThread)
        {
            LogFormatted(GetNotificationLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetNotificationLogger(), "Failed loading vxNotifications.xml");
        }
    }
}

void ReleaseNotifications()
{
    if (g_notificationManager)
    {
        delete g_notificationManager;
        g_notificationManager = nullptr;
    }
}

NotificationChannel* FindOrCreateNotificationChannel(stl::string notificationId)
{
    if (g_editorMode || !g_game->activeMapState || !g_notificationManager)
    {
        return nullptr;
    }
    auto channel = g_notificationManager->channels.find(notificationId);
    auto definition = g_notificationManager->definitions.find(notificationId);
    if (channel == g_notificationManager->channels.end())
    {
        if (definition == g_notificationManager->definitions.end())
        {
            return nullptr;
        }
        NotificationChannel newChannel;
        newChannel.definition = &definition->second;
        channel = g_notificationManager->channels.insert(stl::make_pair(notificationId, newChannel)).first;
    }
    return &channel->second;
}

void ShowNotification(stl::string notificationId, stl::string text, int x, int y, unsigned int flags)
{
    NotificationChannel* channel = FindOrCreateNotificationChannel(notificationId);
    if (!channel)
    {
        return;
    }
    channel->Notify(text, x, y, nullptr, flags);
    if (x != kInvalidNotificationCoordinate && y != kInvalidNotificationCoordinate)
    {
        g_notificationManager->lastNotificationPosition = {x, y};
    }
}

void ShowObjectNotification(stl::string channel, stl::string message, CVXMapObj* object)
{
    NotificationChannel* notificationChannel = FindOrCreateNotificationChannel(channel);
    if (!notificationChannel || !object)
    {
        return;
    }
    notificationChannel->Notify(message, kInvalidNotificationCoordinate, kInvalidNotificationCoordinate, object, kAllNotificationFlags);
    if (object->position.x != kInvalidNotificationCoordinate && object->position.y != kInvalidNotificationCoordinate)
    {
        g_notificationManager->lastNotificationPosition = object->position;
    }
}

NotificationDefinition::NotificationDefinition()
{
}

NotificationDefinition::~NotificationDefinition()
{
}

NotificationDefinitionEntry::~NotificationDefinitionEntry()
{
}
