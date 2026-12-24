#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "engine/ScriptArguments.h"
#include "game/Settlement.h"
#include "graphics/Image.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "ui/NotificationManager.h"
#include "ui/WorldImageControl.h"

class CImage;
class CVXImage;
class CVXSettlement;
class NotificationEntry;
class NotificationMarker;
class Point32;
class Rect16;
class TaggedArgumentList;
class WorldImageControl;

#pragma pack(push, 2)
class NotificationMarker : public WorldImageControl
{
public:
    virtual ~NotificationMarker();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void AppendActionArguments(TaggedArgumentList* arguments);
    NotificationMarker(NotificationEntry* owner, CImage* image, const Point32* coordinates, int frameChangeTime, unsigned int displayArgument);

    NotificationEntry* notification;
    int frameChangeTime;
    unsigned int priority;
    unsigned int displayArgument;
};

class SettlementMapIconControl : public WorldImageControl
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void AppendActionArguments(TaggedArgumentList* arguments);
    SettlementMapIconControl(int x, int y, CVXImage* image, CVXSettlement* owner)
        : WorldImageControl(x, y, image), settlement(owner), updateState(0)
    {
        ModifyFlags(0, 2, 0);
        PostNotification(this, 0x18018272, 0, 0, 0);
    }

    CVXSettlement* settlement;
    unsigned int updateState;
};

// Packed doubly linked notification entry containing identifier, creation time, and expiry.
struct NotificationMarkerEntry
{

    NotificationMarkerEntry* next;
    NotificationMarkerEntry* previous;
    short id;
    unsigned int createdAt;
    unsigned int expiresAt;
};
#pragma pack(pop)

void InitializeNotificationMarkerList();
void DestroyNotificationMarkerList();

extern unsigned char g_notificationMarkerListDestructionFlags;
extern stl::list<NotificationMarker*> g_notificationMarkers;
