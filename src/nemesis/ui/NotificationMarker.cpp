#include "ui/NotificationMarker.h"

#include "base/Geometry.h"
#include "engine/ScriptArguments.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/Image.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/Control.h"
#include "ui/MapView.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptInterface.h"
#include "ui/WorldImageControl.h"
#include "ui/ZoomMapView.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/list.h"

namespace
{
enum MarkerInputMessage
{
    ActivateSettlementIconMessage = 0x111,
    AlternateActivateSettlementIconMessage = 0x113,
    ForwardSettlementIconMessage = 0x121
};

const unsigned int SettlementIconUpdateEvent = 0x18018272;
const unsigned int SettlementIconUpdateDelay = 100;
const unsigned int VisibleWindowFlag = 2;

enum : unsigned int
{
    MarkerUpdateEvent = 0x29007600u,
    MarkerSettlementIconUpdateEvent = 0x18018272u,
    ActivateMarkerMessage = 0x111u,
    AlternateActivateMarkerMessage = 0x113u,
    ForwardMarkerMessage = 0x121u,
    IntegerArgumentType = 0,
    NoDisplayArgument = 0xffffffffu,
    NotificationMarkerUpdateDelay = 100,
    MapProjectionScale = 181,
    MapProjectionShift = 8
};

enum : unsigned char
{
    MarkerListDestroyed = 1
};

enum
{
    BoundsLeft,
    BoundsTop,
    BoundsRight,
    BoundsBottom
};
}

void SettlementMapIconControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == ActivateSettlementIconMessage || message == AlternateActivateSettlementIconMessage)
    {
        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        Point32 position = centralBuilding->position;
        g_zoomMap->HandleMarkerInput(ActivateSettlementIconMessage, &position, settlement->centralBuildingId);

        centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        bool isSelected = g_userInput->GetFirstSelectedObject() == centralBuilding;
        updateState = isSelected;
        SetImageFrame(0, !isSelected);
        Invalidate(nullptr, 1);
        return;
    }
    if (message == ForwardSettlementIconMessage)
    {
        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        Point32 position = centralBuilding->position;
        g_zoomMap->HandleMarkerInput(ForwardSettlementIconMessage, &position, settlement->centralBuildingId);
        return;
    }
    CUIControl::HandleInputMessage(message, argument);
}

int SettlementMapIconControl::HandleEvent(void* event)
{
    if (static_cast<WindowEvent*>(event)->notificationCode != SettlementIconUpdateEvent)
    {
        return CUIControl::HandleEvent(event);
    }

    unsigned int playerIndex = g_game->currentPlayer->playerIndex;
    CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    Point32 position = centralBuilding->position;
    if (g_world->explorationMap->IsPointExplored(&position, playerIndex))
    {
        ModifyFlags(VisibleWindowFlag, 0, 0);
    }

    centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    bool isSelected = g_userInput->GetFirstSelectedObject() == centralBuilding;
    updateState = isSelected;
    SetImageFrame(0, !isSelected);
    Invalidate(nullptr, 1);
    PostNotification(this, SettlementIconUpdateEvent, 0, 0, SettlementIconUpdateDelay);
    return 0;
}

void SettlementMapIconControl::AppendActionArguments(TaggedArgumentList* arguments)
{
    unsigned int playerNumber = settlement->player->playerIndex + 1u;
    arguments->Append(IntegerArgumentType, playerNumber);
}

void InitializeNotificationMarkerList()
{
    new (&g_notificationMarkers) stl::list<NotificationMarker*>();
    atexit(DestroyNotificationMarkerList);
}

void DestroyNotificationMarkerList()
{
    bool alreadyDestroyed = (g_notificationMarkerListDestructionFlags & MarkerListDestroyed) != 0;
    if (alreadyDestroyed)
    {
        return;
    }
    g_notificationMarkerListDestructionFlags |= MarkerListDestroyed;
    g_notificationMarkers.~list();
}

NotificationMarker::NotificationMarker(NotificationEntry* owner, CImage* markerImage, const Point32* coordinates,
    int frameInterval, unsigned int argument)
    : WorldImageControl(coordinates->x, coordinates->y, markerImage),
      notification(owner), frameChangeTime(frameInterval),
      priority(owner->definition->priority), displayArgument(argument)
{
}

NotificationMarker::~NotificationMarker()
{
    g_notificationMarkers.erase(stl::find(g_notificationMarkers.begin(), g_notificationMarkers.end(), this));
}

void NotificationMarker::Draw(void* renderer, Rect16* clipBounds)
{
    for (NotificationMarker* other : g_notificationMarkers)
    {
        if (other != this
            && bounds[BoundsLeft] <= other->bounds[BoundsRight]
            && bounds[BoundsRight] >= other->bounds[BoundsLeft]
            && bounds[BoundsTop] <= other->bounds[BoundsBottom]
            && bounds[BoundsBottom] >= other->bounds[BoundsTop]
            && other->priority > priority)
        {
            return;
        }
    }
    WorldImageControl::Draw(renderer, clipBounds);
}

void NotificationMarker::AppendActionArguments(TaggedArgumentList* arguments)
{
    if (displayArgument == NoDisplayArgument)
    {
        return;
    }
    arguments->Append(IntegerArgumentType, displayArgument);
}

int NotificationMarker::HandleEvent(void* event)
{
    if (static_cast<WindowEvent*>(event)->notificationCode != MarkerUpdateEvent)
    {
        return WorldImageControl::HandleEvent(event);
    }
    if (notification->expirationTime < g_game->commandTime)
    {
        notification->marker = nullptr;
        delete this;
        return 0;
    }
    Point32 position;
    notification->GetPosition(&position, 0);
    if (position.x != -1 && position.y != -1)
    {
        SetWorldPosition(&position);
    }
    PostNotification(this, MarkerUpdateEvent, 0, 0, frameChangeTime);
    int frameCount = image->GetCellHeight();
    int nextFrame = static_cast<int>(static_cast<unsigned int>(imageRow) + 1u) % frameCount;
    SetImageFrame(imageColumn, nextFrame);
    Invalidate(nullptr, 1);
    return WorldImageControl::HandleEvent(event);
}

void NotificationMarker::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == ActivateMarkerMessage)
    {
        Point32 position = {worldX, worldY};
        int terrainHeight = g_world->SampleHeight(&position);
        unsigned int scaledY = static_cast<unsigned int>(position.y) * MapProjectionScale;
        position.y = (static_cast<int>(scaledY) >> MapProjectionShift) - terrainHeight;
        g_mapView->CenterOn(position.x, position.y, 0);
        g_zoomMap->OnMarkerNavigation();
    }
    CUIControl::HandleInputMessage(message, argument);
}
