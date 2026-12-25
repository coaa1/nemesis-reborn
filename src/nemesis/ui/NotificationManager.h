#pragma once
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "graphics/VXImage.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"

class CVXImage;
class CVXMapObj;
class NotificationChannel;
struct NotificationDefinition;
class NotificationEntry;
class NotificationManager;
class NotificationMarker;
struct NotificationObjectReference;
class Point32;

#pragma pack(push, 2)
// XML notification settings containing animation, sound, text, timing, radius, and priority.
struct NotificationDefinition
{
    NotificationDefinition();
    ~NotificationDefinition();

    CVXImage* animation;
    stl::string sound;
    stl::string text;
    unsigned int suspendRadius;
    unsigned int activeTime;
    int changePositionTime;
    int frameChangeTime;
    int objectNotifyTime;
    int priority;
};

// An object identifier with creation and expiration command times.
struct NotificationObjectReference
{

    short objectId;
    unsigned int createdAt;
    unsigned int expiresAt;
};

// Active notification containing cached coordinates, object references, timing, definition, and marker.
class NotificationEntry
{
public:
    void AddOrRefreshMarker(const short* id);
    Point32* GetPosition(Point32* result, int forceRefresh);
    NotificationEntry() : cachedPosition{-1, -1}, explicitPosition{-1, -1}, definition(nullptr), lastPositionUpdateTime(0), expirationTime(0), marker(nullptr) {}

    Point32 cachedPosition;
    stl::list<NotificationObjectReference> objectReferences;
    Point32 explicitPosition;
    NotificationDefinition* definition;
    unsigned int lastPositionUpdateTime;
    unsigned int expirationTime;
    NotificationMarker* marker;
};

// Notification entry list paired with its shared notification definition.
class NotificationChannel
{
public:
    void Notify(stl::string text, int x, int y, CVXMapObj* object, unsigned int flags);

    stl::list<NotificationEntry> entries;
    NotificationDefinition* definition;
};

// Polymorphic XML handler owning definition and channel maps plus last notification coordinates.
class NotificationManager : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ~NotificationManager();
    static unsigned int __stdcall LoadDefinitions(stl::string filename);
    NotificationManager() : definitions(stl::less<stl::string>()), channels(stl::less<stl::string>()), lastNotificationPosition{-1, -1} {}

    stl::map<stl::string, NotificationDefinition> definitions;
    stl::map<stl::string, NotificationChannel> channels;
    Point32 lastNotificationPosition;
};

// Value type of NotificationManager::definitions: the notification identifier followed by the NotificationDefinition members, flat because the original pair destructor inlines the definition destructor.
struct NotificationDefinitionEntry
{
    ~NotificationDefinitionEntry();

    stl::string key;
    CVXImage* animation;
    stl::string sound;
    stl::string text;
    unsigned int suspendRadius;
    unsigned int activeTime;
    int changePositionTime;
    int frameChangeTime;
    int objectNotifyTime;
    int priority;
};
#pragma pack(pop)

void InitializeNotifications();
void ReleaseNotifications();
NotificationChannel* FindOrCreateNotificationChannel(stl::string notificationId);
void ShowNotification(stl::string notificationId, stl::string text, int x, int y, unsigned int flags);
void ShowObjectNotification(stl::string channel, stl::string message, CVXMapObj* object);

extern const char kNotificationDefinitionsPath[25];
extern NotificationManager* g_notificationManager;
