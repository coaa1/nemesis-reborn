#pragma once
#include "base/Geometry.h"
#include "ui/Window.h"

class CVXVisible;
class CWindow;
class MapView;
class Point16;
class Point32;
class Rect16;
class Rect32;

#pragma pack(push, 2)
class MapViewportWindow : public CWindow
{
public:
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int DispatchToHitChildren(int query);
    virtual bool UpdateMapViewportRedraw();
    virtual void InvalidateTranslucentUnitList();
    virtual void RefreshViewport();
    MapViewportWindow(CWindow* parent, MapView* target, Point16 topLeft, Point16 bottomRight);
    Rect32 CopyMapViewportBounds();

    MapView* mapView;
    int viewportState;
    int viewportUpdateState;
};

#pragma pack(push, 1)
// Packed script state for timed viewport movement toward a projected world position.
struct ViewportMoveState
{

    Point32 target;
    int duration;
    Point32 origin;
    int startTime;
    unsigned char initialize;
};
#pragma pack(pop)
#pragma pack(pop)

unsigned int CoalesceAdjacentRectangles(Rect32* rectangles, unsigned int count);
void __stdcall RefreshVisibleObjectBounds(CVXVisible* object);
void ResetFollowedUnitIdentifier();
void RegisterEmptyExitCallback();
void RunEmptyExitCallback();
int HandleMapScrollMessage(void* message);
void LoadMapScrollSettings();

extern int g_savedHealthBarMode;
extern unsigned int g_mapScrollMinimumSpeed;
extern unsigned int g_mapScrollMaximumSpeed;
extern unsigned int g_mapScrollMaximumStep;
extern unsigned int g_mapScrollRefreshInterval;
extern int g_mapScrollBorderWidth;
extern unsigned int g_mapScrollInitialDelay;
extern unsigned int g_mapScrollStepAlignment;
extern int g_debugKeysEnabled;
extern int g_consoleEnabled;
extern int g_graveKeyHeld;
extern unsigned int g_graveKeyPressTime;
extern unsigned int g_screenshotIndex;
extern unsigned int g_mapScrollSpeed;
extern unsigned int g_packedDirectionAxisBits;
extern unsigned int g_mapScrollNotificationGeneration;
extern unsigned int g_mapScrollDistanceRemainder;
extern unsigned int g_mapScrollLastUpdateTime;
extern unsigned int g_mapScrollDirections;
extern int g_blackFillPending;
extern unsigned char g_showDirtyRectangles;
extern unsigned int g_mapScrollSpeedPercent;
extern int g_displayWidth;
extern int g_displayHeight;
extern int g_viewportOffsetX;
extern int g_viewportOffsetY;
