#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/TaggedRecordQueue.h"
#include "graphics/Bitmap.h"
#include "graphics/Cursor.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/WindowEventDispatcher.h"
#include "platform/Win32.h"

class CBitmap;
class CCursor;
class CDesktop;
class CMemoryDC;
class CPalette;
class CUIDialog;
class CVXItem;
class CVXUIMenu;
class CWindow;
class OSWindow;
class PlatformWindow;
class Point16;
class Rect16;
class WindowEventDispatcher;

#pragma pack(push, 2)
class CWindow : virtual public CObject
{
public:
    virtual ~CWindow();
    virtual void* GetBounds(void* bounds);
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual unsigned int GetFlags();
    virtual void SetFlags(unsigned int flags, int redraw);
    virtual void SetParent(CWindow* parent, int notify);
    virtual void SetDesktop(CDesktop* desktop);
    virtual unsigned int GetId();
    virtual CWindow* FindChildById(int id);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual void DrawChildren(void* renderContext, void* clip);
    virtual void Invalidate(const void* rectangle, int includeWindow);
    virtual int HitTest(const void* point);
    virtual CWindow* FindMatchingChild(int query);
    virtual CWindow* FindMatchingWindow(int query);
    virtual int IsAreaUnobscured(const void* clip);
    virtual const char* GetVisibleRectangles(void* rectangles, unsigned short* count, const void* clip);
    virtual int GetOcclusionRectangles(void* rectangles, unsigned short* count);
    virtual CWindow* FindWindowAtPoint(const void* point, int* cursorId);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int DispatchToMatchingChild(int query);
    virtual int DispatchToHitChildren(int query);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CWindow(CWindow* parent, const void* bounds, unsigned int flags);
    CWindow();
    int HasFlags(unsigned int requiredFlags);
    void ModifyFlags(unsigned int setBits, unsigned int clearBits, int redraw);
    int HasChild(CWindow* child);
    void InsertChildAtFront(CWindow* child, int notify);
    int RemoveChild(CWindow* child, int notify);
    int BringChildToFront(CWindow* child, int notify);
    int SendChildToBack(CWindow* child, int notify);
    void PostNotification(CWindow* target, unsigned int eventCode, unsigned int argument, unsigned int unused, unsigned int delay);
    int SubmitTimedEvent(unsigned int targetId, unsigned int notificationCode, unsigned int firstParameter, unsigned int secondParameter, unsigned int duration);
    void RequestMenuChange(CVXUIMenu* menu);
    void StartItemUseFeedback(CVXItem* item);
    void PostNotification(unsigned int source, unsigned int notification, unsigned int argument,
                          unsigned int extra, unsigned int delay)
    {
        PostNotification(reinterpret_cast<CWindow*>(source), notification, argument, extra, delay);
    }
    int SubmitTimedEvent(CWindow* target, unsigned int eventCode, unsigned int argumentA,
        unsigned int argumentB, unsigned int duration)
    {
        return SubmitTimedEvent(reinterpret_cast<unsigned int>(target), eventCode, argumentA, argumentB, duration);
    }
    void HandleInputMessage(unsigned int message, Point16* position)
    {
        HandleInputMessage(message, reinterpret_cast<unsigned int>(position));
    }
    int DispatchToMatchingChild(const Point16* position)
    {
        return DispatchToMatchingChild(reinterpret_cast<int>(position));
    }
    int DispatchToHitChildren(const Point16* position)
    {
        return DispatchToHitChildren(reinterpret_cast<int>(position));
    }
    CWindow* GetParentWindow()
    {
        return parent;
    }
    void ScreenToLocal(Point16* point)
    {
        point->x = static_cast<short>(point->x - bounds[0]);
        point->y = static_cast<short>(point->y - bounds[1]);
    }

    CDesktop* desktop;
    CWindow* parent;
    short bounds[4];
    CWindow* previousSibling;
    CWindow* nextSibling;
    CWindow* lastChild;
    CWindow* firstChild;
    unsigned int flags;
    int cursorId;
};

class CDesktop : public CWindow, virtual public CObject
{
public:
    virtual ~CDesktop();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual CWindow* FindWindowAtPoint(const void* point, int* cursorId);
    virtual int HandleEvent(void* event);
    virtual void SetModalWindow(CWindow* window);
    virtual CWindow* GetMouseCapture();
    virtual void SetMouseCapture(CWindow* window);
    virtual void UpdateMouseHover(int force);
    virtual CWindow* GetFocus();
    virtual void SetFocus(CWindow* window);
    virtual void InvalidateRect(const void* rect, CWindow* window, int includeWindow);
    virtual void UpdateWindowRegion(int force);
    virtual void RedrawInvalidRegions(int unused);
    virtual void DrawRegion(void* drawingContext, const void* rect, CWindow* window);
    virtual void DrawWindowRegion(void* drawingContext, void* rect, CWindow* window);
    virtual void MarkFlaggedWindowsDuringTraversal();
    virtual void OnWindowRemoved(CWindow* window);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CDesktop(OSWindow* owner);

    OSWindow* owner;
    WindowEventDispatcher* inputDispatcher;
    short pendingRedrawRects[50][4];
    short pendingRedrawCount;
    short activeRedrawRects[50][4];
    short activeRedrawCount;
    unsigned int redrawCount;
    CWindow* hoveredWindow;
    CWindow* mouseCapture;
    CWindow* focusedWindow;
    CWindow* savedFocusWindow;
    CWindow* modalWindow;
    unsigned int windowRegionUpdateSerial;
    int mouseHoverDirty;
    int windowRegionDirty;
    unsigned int backgroundFillValue;
    short mousePosition[2];
    int mouseInputEnabled;
    short originX;
    short originY;
};

class PlatformWindow : public CObject
{
public:
    virtual ~PlatformWindow();
    virtual void Update();
    virtual void PrepareOrDispatchType9Event(unsigned int eventCode, unsigned int firstParameter, unsigned int secondParameter, void* outputEvent);
    virtual const char* ConfigureBackingBitmap(int format);
    virtual unsigned int Show();
    virtual unsigned int Destroy();
    virtual void ScreenToLocal(Point16* point);
    virtual void LocalToScreen(Point16* point);
    virtual const char* GetText(char* buffer, unsigned int capacity);
    virtual const char* SetText(char* text);
    virtual Rect16* GetLocalOrDeferredBounds(Rect16* result, int localCoordinates);
    virtual int SetBounds(const Rect16* bounds, int clientCoordinates);
    virtual int SetZOrder(OSWindow* insertAfter, int unused);
    virtual int SetScrollContentSize(short contentWidth, short contentHeight);
    virtual int SetScrollPosition(short horizontalPosition, short verticalPosition);
    virtual void* AcquireDrawingSurface(unsigned int options);
    virtual void ReleaseDrawingSurface(CMemoryDC* context, const Rect16* rectangles, unsigned int rectangleCount);
    virtual const char* ReplaceClippingRegion(const Rect16* rectangles, int rectangleCount);
    virtual const char* SetPalette(CPalette* source, unsigned int destinationOffset, unsigned int sourceOffset, unsigned int count);
    virtual const char* GetPalette(CPalette* target);
    virtual bool NotifyAndTestOwnerLookup(Point16* point);
    virtual int ShowSystemCursor(int unused);
    virtual int HideSystemCursor(int unused);
    virtual CCursor* GetCursorResource();
    virtual void SetCursorResource(CCursor* resource);
    virtual const char* SetProperty(unsigned int property, void* argument);
    virtual int GetProperty(unsigned int property, void* output);
    PlatformWindow(WindowEventDispatcher* dispatcher);

    WindowEventDispatcher* dispatcher;
    OSWindow* nextNativeWindow;
    int fullscreen;
    Rect16 localBounds;
    Rect16 nativeBounds;
    CBitmap* backingBitmap;
    int releaseBitmapPixels;
    unsigned int eventSourceId;
    unsigned short eventSourceKind;
    int (__cdecl *dialogHitTest)(void*, int, int);
    Point16 minimumDialogSize;
    Point16 maximumDialogSize;
    unsigned int creationStamp;
    unsigned int nativeDrawingStampDelta;
    unsigned int drawingStampDelta;
    unsigned int nativeDrawingStartStamp;
    unsigned int drawingStartStamp;
    CUIDialog* dialogHitTestContext;
    Rect16* clippingRectangles;
    short clippingRectangleCount;
    short horizontalScrollRange;
    short verticalScrollRange;
};

// Dispatches queued callbacks through the application platform.
class PlatformEventQueue : public TaggedRecordQueue
{
public:
    virtual ~PlatformEventQueue();
    virtual int DispatchRecord(void* record);
    PlatformEventQueue(short selector, unsigned int argument);
};

// A native window notification with source tags, two parameters, timestamps, and a sequence number.
struct NativeWindowEvent
{

    unsigned short sourceKind;
    unsigned int sourceId;
    unsigned short type;
    PlatformWindow* source;
    unsigned int eventCode;
    unsigned int firstParameter;
    unsigned int secondParameter;
    unsigned int timestamp;
    unsigned int orderingStamp;
    unsigned int sequence;
};
#pragma pack(pop)

extern const char* g_cWindowClassName;
extern const char* const kDesktopRuntimeClassName;
extern unsigned int g_redrawDebugColorPhase;
extern unsigned int g_nextNotificationSequence;
extern int g_updatingMouseHover;
extern unsigned int g_nextEventSequence;
extern void (__cdecl*g_windowMessageHook)(OSWindow*, MSG*);
extern int g_menuSelectionActive;
