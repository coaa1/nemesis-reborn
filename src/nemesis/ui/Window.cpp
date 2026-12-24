#include "ui/Window.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TaggedRecordQueue.h"
#include "engine/ScriptRegistry.h"
#include "game/Item.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/OSWindow.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/CompressedFile.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "ui/DragDrop.h"
#include "ui/Menu.h"
#include "ui/SelectionController.h"
#include "ui/SelectionHealthControl.h"

#include "stl/algorithm.h"

namespace
{
enum WindowFlags
{
    DrawThroughParent = 0x1,
    Visible = 0x2,
    TraversalMarked = 0x10,
    MarkDuringTraversal = 0x20,
    SubtractFromWindowRegion = 0x40,
    DebugRedraw = 0x200,
    SuppressRedraw = 0x400,
    PresentEntireSurface = 0x800,
    PrimaryPressSeen = 0x1000,
    SecondaryPressSeen = 0x2000,
    KeepDesktopBounds = 0x4000
};

enum WindowLimits
{
    RedrawRectangleCapacity = 50,
    OcclusionRectangleCapacity = 16
};

enum DesktopEventCode
{
    EventFamilyMask = 0xffffff00u,
    IdleEventFamily = 0,
    MouseEventFamily = 0x100,
    KeyEventFamily = 0x200,
    PaintEventFamily = 0x400,
    MarkWindowsEventFamily = 0x500,
    ResizeEventFamily = 0x900,
    DestroyEventFamily = 0xb00,
    MouseLeaveEventFamily = 0xc00,
    FocusGainedEventFamily = 0xd00,
    FocusLostEventFamily = 0xe00,
    FirstOriginEventFamily = 0x1000,
    SecondOriginEventFamily = 0x1100,
    ForwardEventFamily = 0x1200,
    MouseEnterMessage = 1,
    MouseLeaveMessage = 2,
    PrimaryPressMessage = 0x111,
    PrimaryRepeatMessage = 0x113,
    SecondaryPressMessage = 0x121,
    SecondaryRepeatMessage = 0x123,
    FocusGainedMessage = 0x204,
    FocusLostMessage = 0x205,
    PaintPermissionProperty = 0x2000c
};

enum WindowNotifications
{
    FocusRemoved = 0x02897122,
    DesktopBoundsChanged = 0x02897123,
    WindowRegionUpdated = 0x02d98e92
};

enum RectCoordinate
{
    RectLeft,
    RectTop,
    RectRight,
    RectBottom
};

Rect16 LoadWindowRect(const short* coordinates)
{
    return {coordinates[RectLeft], coordinates[RectTop], coordinates[RectRight], coordinates[RectBottom]};
}

Rect16 IntersectWindowRect(Rect16 rectangle, const Rect16& clip)
{
    if (rectangle.left < clip.left) rectangle.left = clip.left;
    if (rectangle.top < clip.top) rectangle.top = clip.top;
    if (rectangle.right > clip.right) rectangle.right = clip.right;
    if (rectangle.bottom > clip.bottom) rectangle.bottom = clip.bottom;
    return rectangle;
}

bool IsWindowRectValid(const Rect16& rectangle)
{
    return rectangle.left <= rectangle.right && rectangle.top <= rectangle.bottom;
}

unsigned int WindowRectArea(const Rect16& rectangle)
{
    return static_cast<unsigned int>(rectangle.bottom - rectangle.top + 1) *
        static_cast<unsigned int>(rectangle.right - rectangle.left + 1);
}

bool IsWithinFocusScope(CWindow* target, CWindow* scope)
{
    if (!scope || target == scope)
        return true;
    for (CWindow* child = scope->lastChild; child; child = child->previousSibling)
    {
        if (child == target)
            return true;
    }
    return false;
}

constexpr unsigned int MenuChangeNotification = 0x35430000;
constexpr unsigned int WindowDestroyedEvent = 0x0b00;
constexpr unsigned int WindowClosedEvent = 0x0a00;
constexpr short MaximumDialogDimension = 32000;
constexpr short IndexedBitmapFormat = 1;
constexpr short CurrentDisplayBitmapFormat = -1;
constexpr unsigned int ConstructorPromotedFlag = 0x10;
constexpr unsigned int ConstructorPromotionFlag = 0x20;
constexpr unsigned int VisibleWindowFlag = 2;

void AppendWindowChild(CWindow& owner, CWindow& child)
{
    child.previousSibling = owner.lastChild;
    child.nextSibling = nullptr;
    child.parent = &owner;
    child.SetDesktop(owner.desktop);
    if (owner.lastChild)
    {
        owner.lastChild->nextSibling = &child;
    }
    else
    {
        owner.firstChild = &child;
    }
    owner.lastChild = &child;
    owner.desktop->windowRegionDirty = 1;
    owner.desktop->mouseHoverDirty = 1;
    child.Invalidate(nullptr, 0);
}

constexpr short VisibleRegionCapacity = 128;
constexpr unsigned short OcclusionRegionCapacity = 16;

void IntersectWindowBounds(Rect16& rectangle, const Rect16& clip)
{
    rectangle.left = stl::max(rectangle.left, clip.left);
    rectangle.top = stl::max(rectangle.top, clip.top);
    rectangle.right = stl::min(rectangle.right, clip.right);
    rectangle.bottom = stl::min(rectangle.bottom, clip.bottom);
}

bool StoredWindowBoundsOverlap(const Rect16& first, const Rect16& second)
{
    return first.left <= second.right && first.right >= second.left &&
        first.top <= second.bottom && first.bottom >= second.top;
}

void SetStoredWindowBounds(CWindow& window, const Rect16& rectangle)
{
    window.bounds[0] = rectangle.left;
    window.bounds[1] = rectangle.top;
    window.bounds[2] = rectangle.right;
    window.bounds[3] = rectangle.bottom;
}

const Rect16* StoredWindowBoundsAddress(const CWindow& window)
{
    return reinterpret_cast<const Rect16*>(window.bounds);
}

Rect16 GetStoredWindowBounds(const CWindow& window)
{
    return {window.bounds[0], window.bounds[1], window.bounds[2], window.bounds[3]};
}

constexpr unsigned int visibleWindowFlag = 0x02;
constexpr unsigned int constructorPromotedFlag = 0x10;
constexpr unsigned int constructorPromotionFlag = 0x20;
constexpr unsigned int regionAffectingFlags = 0x42;

constexpr unsigned int defaultWindowFlags =
    visibleWindowFlag | constructorPromotedFlag | constructorPromotionFlag;

void InsertAtFront(CWindow& owner, CWindow& child, int notify)
{
    child.previousSibling = owner.lastChild;
    child.nextSibling = nullptr;
    child.parent = &owner;
    child.SetDesktop(owner.desktop);
    if (owner.lastChild)
        owner.lastChild->nextSibling = &child;
    else
        owner.firstChild = &child;
    owner.lastChild = &child;
    owner.desktop->windowRegionDirty = 1;
    owner.desktop->mouseHoverDirty = 1;
    if (notify)
        child.Invalidate(nullptr, 0);
}

Rect16& WindowBoundsRectangle(short (&edges)[4])
{
    return *static_cast<Rect16*>(static_cast<void*>(edges));
}

bool HasSameEdges(const Rect16& left, const Rect16& right)
{
    return left.left == right.left && left.right == right.right &&
           left.top == right.top && left.bottom == right.bottom;
}

void TranslateWindowChildren(CWindow& window, short deltaX, short deltaY)
{
    for (CWindow* child = window.lastChild; child; child = child->previousSibling)
    {
        Rect16 movedBounds = WindowBoundsRectangle(child->bounds);
        movedBounds.left = static_cast<short>(movedBounds.left + deltaX);
        movedBounds.top = static_cast<short>(movedBounds.top + deltaY);
        movedBounds.right = static_cast<short>(movedBounds.right + deltaX);
        movedBounds.bottom = static_cast<short>(movedBounds.bottom + deltaY);
        child->SetBounds(&movedBounds, 0, 1);
    }
}

enum
{
    WindowVisible = 2,
    WindowCursorBeforeChildren = 4,
    WindowCursorAfterChildren = 8
};

const unsigned short WindowNotificationKind = 16;

Rect16 ReadWindowBounds(const short (&coordinates)[4])
{
    Rect16 rectangle;
    rectangle.left = coordinates[0];
    rectangle.top = coordinates[1];
    rectangle.right = coordinates[2];
    rectangle.bottom = coordinates[3];
    return rectangle;
}

enum DesktopWindowFlags : unsigned int
{
    TransparentWindow = 1,
    VisibleWindow = 2,
    CursorBeforeChildren = 4,
    CursorAfterChildren = 8,
    RefreshBackgroundFill = 0x10,
    TraverseOccludingWindows = 0x100,
    MouseHoverFlags = 0x3000
};

enum DesktopInputMessage : unsigned int
{
    MouseEntered = 1,
    MouseLeft = 2,
    MouseCaptureLost = 3,
    FocusGained = 0x204,
    FocusLost = 0x205
};

const unsigned short LogicalWindowEventSource = 0x10;

void SendMouseInputMessage(CWindow* window, unsigned int message, const short* position)
{
    window->HandleInputMessage(message, reinterpret_cast<unsigned int>(position));
}

int ReadDesktopCursorId(OSWindow* window)
{
    return reinterpret_cast<int>(window->GetCursorResource());
}

void StoreWindowRectangle(short* coordinates, const Rect16& rectangle)
{
    coordinates[0] = rectangle.left;
    coordinates[1] = rectangle.top;
    coordinates[2] = rectangle.right;
    coordinates[3] = rectangle.bottom;
}

Rect16 UnionWindowRectangles(const Rect16& first, const Rect16& second)
{
    return {stl::min(first.left, second.left), stl::min(first.top, second.top),
        stl::max(first.right, second.right), stl::max(first.bottom, second.bottom)};
}

struct DesktopInputEvent
{
    unsigned int routingData[3];
    unsigned int code;
    union
    {
        unsigned int value1;
        Point16 point;
    };
    unsigned int value2;
};

const int maximumRegionRectangles = 128;

void TrackWindowDimensions(PlatformWindow& window, const Rect16& bounds)
{
    short width = static_cast<short>(bounds.right - bounds.left + 1);
    short height = static_cast<short>(bounds.bottom - bounds.top + 1);
    if (width < window.minimumDialogSize.x)
        window.minimumDialogSize.x = width;
    if (height < window.minimumDialogSize.y)
        window.minimumDialogSize.y = height;
    if (width > window.maximumDialogSize.x)
        window.maximumDialogSize.x = width;
    if (height > window.maximumDialogSize.y)
        window.maximumDialogSize.y = height;
}

void DrawBufferedRectangle(CDC& context, CBitmap* bitmap, const Rect16& rectangle)
{
    unsigned int x = static_cast<unsigned short>(rectangle.left);
    unsigned int y = static_cast<unsigned short>(rectangle.top);
    unsigned int width = static_cast<unsigned short>(rectangle.right - rectangle.left) + 1u;
    unsigned int height = static_cast<unsigned short>(rectangle.bottom - rectangle.top) + 1u;
    context.DrawBitmapRegion(bitmap, x, y, width, height, x, y, -1, 0);
}

constexpr unsigned int PaletteChangedNotification = 0x500;
constexpr unsigned int kItemUseNotification = 0x1a0000ff;
}

const char* CWindow::GetClassName()
{
    return g_cWindowClassName;
}

void* CWindow::CastTo(const char* className)
{
    if (className == g_cWindowClassName)
        return this;
    return CObject::CastTo(className);
}

CWindow::CWindow(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags)
    : desktop(parentWindow->desktop), parent(parentWindow), bounds{1, 1, 0, 0},
      previousSibling(nullptr), nextSibling(nullptr), lastChild(nullptr), firstChild(nullptr),
      flags(initialFlags), cursorId(0)
{
    if (initialBounds)
    {
        SetStoredWindowBounds(*this, *static_cast<const Rect16*>(initialBounds));
    }
    AppendWindowChild(*parent, *this);
    desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;
    if (flags & ConstructorPromotionFlag)
    {
        flags |= ConstructorPromotedFlag;
    }
}

CWindow::CWindow()
    : desktop(nullptr), parent(nullptr), bounds{1, 1, 0, 0},
      previousSibling(nullptr), nextSibling(nullptr), lastChild(nullptr), firstChild(nullptr),
      flags(defaultWindowFlags), cursorId(0)
{
}

CWindow::~CWindow()
{
    while (lastChild)
    {
        delete lastChild;
    }
    if (parent)
    {
        parent->RemoveChild(this, 0);
    }
    if (desktop->inputDispatcher && desktop->inputDispatcher->eventSink)
    {
        desktop->inputDispatcher->eventSink->ClearMatchingArguments(reinterpret_cast<int>(this));
    }
    if (desktop != this)
    {
        desktop->OnWindowRemoved(this);
    }
}

void* CWindow::GetBounds(void* output)
{
    *static_cast<Rect16*>(output) = GetStoredWindowBounds(*this);
    return output;
}

// Compiler gap: not proven equal to the original (different: 262 of 270 trials agree. First difference: return value: original 0x0, rebuilt 0x700). The game runs the original machine code for this function.
void CWindow::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    const Rect16& requestedBounds = *static_cast<const Rect16*>(newBounds);
    Rect16& currentBounds = WindowBoundsRectangle(bounds);
    const Rect16 oldBounds = currentBounds;
    if (HasSameEdges(oldBounds, requestedBounds))
    {
        return;
    }

    currentBounds = requestedBounds;
    desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;

    const short deltaX = static_cast<short>(requestedBounds.left - oldBounds.left);
    const short deltaY = static_cast<short>(requestedBounds.top - oldBounds.top);
    if (moveChildren && (deltaX || deltaY))
    {
        TranslateWindowChildren(*this, deltaX, deltaY);
    }

    const bool shouldRedraw = redraw != 0;
    if (!shouldRedraw)
    {
        return;
    }

    Rect16 exposedParts[4];
    SubtractRectangle(&oldBounds, &currentBounds, &exposedParts[0], &exposedParts[1], &exposedParts[2],
                      &exposedParts[3]);
    for (const Rect16& exposedPart : exposedParts)
    {
        Invalidate(&exposedPart, 0);
    }
    Invalidate(&currentBounds, 0);
}

void CWindow::SetFlags(unsigned int newFlags, int redraw)
{
    if (flags == newFlags)
        return;

    if ((flags ^ newFlags) & regionAffectingFlags)
        desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;

    if (redraw && (flags & visibleWindowFlag) && !(newFlags & visibleWindowFlag))
    {
        Invalidate(nullptr, 0);
        flags = newFlags;
        return;
    }

    flags = newFlags;
    if (redraw)
        Invalidate(nullptr, 0);
}

int CWindow::HasFlags(unsigned int requiredFlags)
{
    return (flags & requiredFlags) == requiredFlags;
}

void CWindow::ModifyFlags(unsigned int setBits, unsigned int clearBits, int redraw)
{
    SetFlags((GetFlags() & ~clearBits) | setBits, redraw);
}

void PlatformWindow::ScreenToLocal(Point16* point)
{
    point->x = static_cast<short>(point->x - localBounds.left);
    point->y = static_cast<short>(point->y - localBounds.top);
}

void CWindow::SetParent(CWindow* newParent, int notify)
{
    if (parent == newParent)
        return;

    if (parent)
        parent->RemoveChild(this, notify);

    parent = newParent;
    if (newParent)
        InsertAtFront(*newParent, *this, notify);
}

void CWindow::SetDesktop(CDesktop* newDesktop)
{
    if (desktop == newDesktop)
        return;

    desktop->OnWindowRemoved(this);
    desktop = newDesktop;
    for (CWindow* child = lastChild; child; child = child->previousSibling)
        child->SetDesktop(desktop);
}

int CWindow::HasChild(CWindow* child)
{
    for (CWindow* candidate = lastChild; candidate; candidate = candidate->previousSibling)
    {
        if (candidate == child)
            return 1;
    }
    return 0;
}

void CWindow::InsertChildAtFront(CWindow* child, int notify)
{
    if (child)
        InsertAtFront(*this, *child, notify);
}

__declspec(noinline) int CWindow::RemoveChild(CWindow* child, int notify)
{
    if (!child || child->parent != this)
    {
        return 0;
    }

    desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;
    if (notify)
    {
        child->Invalidate(nullptr, 0);
    }
    if (child->previousSibling)
    {
        child->previousSibling->nextSibling = child->nextSibling;
    }
    else
    {
        firstChild = child->nextSibling;
    }
    if (child->nextSibling)
    {
        child->nextSibling->previousSibling = child->previousSibling;
    }
    else
    {
        lastChild = child->previousSibling;
    }
    child->previousSibling = nullptr;
    child->nextSibling = nullptr;
    child->parent = nullptr;
    return 1;
}

int CWindow::BringChildToFront(CWindow* child, int notify)
{
    const int removed = RemoveChild(child, 0);
    if (!removed || !child)
    {
        return removed;
    }

    child->previousSibling = lastChild;
    child->nextSibling = nullptr;
    child->parent = this;
    child->SetDesktop(desktop);
    if (lastChild)
    {
        lastChild->nextSibling = child;
    }
    else
    {
        firstChild = child;
    }
    lastChild = child;
    desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;
    if (notify)
    {
        child->Invalidate(nullptr, 0);
    }
    return removed;
}

int CWindow::SendChildToBack(CWindow* child, int notify)
{
    int removed = RemoveChild(child, 0);
    if (!removed || !child)
        return removed;

    child->previousSibling = nullptr;
    child->nextSibling = firstChild;
    child->parent = this;
    child->SetDesktop(desktop);
    if (firstChild)
        firstChild->previousSibling = child;
    else
        lastChild = child;
    firstChild = child;
    desktop->windowRegionDirty = 1;
    desktop->mouseHoverDirty = 1;
    if (notify)
        child->Invalidate(nullptr, 0);
    return removed;
}

CWindow* CWindow::FindChildById(int id)
{
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        if (child->GetId() == static_cast<unsigned int>(id))
            return child;
    }
    return nullptr;
}

void CWindow::DrawChildren(void* renderContext, void* clip)
{
    CDC* context = static_cast<CDC*>(renderContext);
    const Rect16& clipRectangle = *static_cast<const Rect16*>(clip);
    for (CWindow* child = firstChild; child; child = child->nextSibling)
    {
        if (!(child->flags & VisibleWindowFlag))
        {
            continue;
        }
        Rect16 intersection = clipRectangle;
        IntersectWindowBounds(intersection, GetStoredWindowBounds(*child));
        if (intersection.left > intersection.right || intersection.top > intersection.bottom)
        {
            continue;
        }
        context->SetClipRect(&intersection);
        child->Draw(renderContext, &intersection);
        child->DrawChildren(renderContext, &intersection);
        child->DrawContents(renderContext, &intersection);
    }
    context->SetClipRect(clip);
}

void CWindow::Invalidate(const void* rectangle, int includeWindow)
{
    desktop->InvalidateRect(rectangle ? rectangle : &bounds, this, includeWindow);
}

int CWindow::HitTest(const void* point)
{
    const Point16& position = *static_cast<const Point16*>(point);
    const Rect16 rectangle = GetStoredWindowBounds(*this);
    return (flags & VisibleWindowFlag) && position.x >= rectangle.left && position.x <= rectangle.right &&
        position.y >= rectangle.top && position.y <= rectangle.bottom;
}

int CWindow::IsAreaUnobscured(const void* clip)
{
    Rect16 area = GetStoredWindowBounds(*this);
    if (clip)
    {
        IntersectWindowBounds(area, *static_cast<const Rect16*>(clip));
    }
    CWindow* window = this;
    for (;;)
    {
        while (window->nextSibling)
        {
            window = window->nextSibling;
            if ((window->flags & VisibleWindowFlag) && StoredWindowBoundsOverlap(area, GetStoredWindowBounds(*window)))
            {
                return 0;
            }
        }
        for (;;)
        {
            window = window->parent;
            if (!window)
            {
                return 1;
            }
            if (!(window->flags & VisibleWindowFlag))
            {
                return 0;
            }
            if (!IsRectangleContained(&area, StoredWindowBoundsAddress(*window)))
            {
                return 0;
            }
            if (window->nextSibling)
            {
                break;
            }
        }
    }
}

CWindow* CWindow::FindMatchingChild(int query)
{
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        if (child->HitTest(reinterpret_cast<const void*>(query)))
            return child;
    }
    return nullptr;
}

CWindow* CWindow::FindMatchingWindow(int query)
{
    if (!HitTest(reinterpret_cast<const void*>(query)))
        return nullptr;
    CWindow* child = FindMatchingChild(query);
    return child ? child->FindMatchingWindow(query) : this;
}

const char* CWindow::GetVisibleRectangles(void* rectangles, unsigned short* count, const void* clip)
{
    Rect16 regions[VisibleRegionCapacity];
    Rect16 occluders[OcclusionRegionCapacity];
    short regionCount = 1;
    regions[0] = GetStoredWindowBounds(*this);
    if (clip)
    {
        IntersectWindowBounds(regions[0], *static_cast<const Rect16*>(clip));
    }

    CWindow* window = this;
    for (;;)
    {
        while (window->nextSibling)
        {
            window = window->nextSibling;
            if (!(window->flags & VisibleWindowFlag))
            {
                continue;
            }

            unsigned short occluderCount = OcclusionRegionCapacity;
            window->GetOcclusionRectangles(occluders, &occluderCount);
            const char* error = SubtractRectangles(
                regions, &regionCount, VisibleRegionCapacity, occluders, static_cast<short>(occluderCount));
            if (error)
            {
                return error;
            }
        }

        window = window->parent;
        if (!window)
        {
            break;
        }
        if (!(window->flags & VisibleWindowFlag))
        {
            *count = 0;
            return nullptr;
        }
        ClipRectangles(regions, &regionCount, StoredWindowBoundsAddress(*window));
    }

    OSWindow* owner = desktop->owner;
    if (owner)
    {
        Rect16 translated = owner->localBounds;
        translated.right = static_cast<short>(translated.right + desktop->originX - translated.left);
        translated.bottom = static_cast<short>(translated.bottom + desktop->originY - translated.top);
        translated.left = desktop->originX;
        translated.top = desktop->originY;
        ClipRectangles(regions, &regionCount, &translated);
    }
    return NormalizeRectangleUnion(
        regions, regionCount, static_cast<Rect16*>(rectangles), reinterpret_cast<short*>(count));
}

int CWindow::GetOcclusionRectangles(void* rectangles, unsigned short* count)
{
    *static_cast<Rect16*>(rectangles) = ReadWindowBounds(bounds);
    *count = 1;
    return 0;
}

CWindow* CWindow::FindWindowAtPoint(const void* point, int* selectedCursorId)
{
    if (flags & WindowCursorBeforeChildren)
        *selectedCursorId = cursorId;

    CWindow* child = FindMatchingChild(reinterpret_cast<int>(point));
    if (child)
        return child->FindWindowAtPoint(point, selectedCursorId);

    if (flags & WindowCursorAfterChildren)
        *selectedCursorId = cursorId;
    return this;
}

void CWindow::PostNotification(
    CWindow* target, unsigned int eventCode, unsigned int argument, unsigned int extra, unsigned int delay)
{
    WindowEvent notification;
    notification.sourceKind = WindowNotificationKind;
    notification.type = WindowNotificationKind;
    notification.notificationCode = eventCode;
    notification.sequence = g_nextNotificationSequence++;
    notification.firstParameter = argument;
    notification.secondParameter = extra;
    notification.sourceId = reinterpret_cast<unsigned int>(target);
    notification.source = this;

    OSWindow* owner = desktop->owner;
    if (owner && owner->dispatcher && owner->dispatcher->eventSink)
    {
        notification.firstStamp = owner->dispatcher->GetEventStamp();
        notification.secondStamp = notification.firstStamp + delay;
        desktop->owner->dispatcher->eventSink->CopyAndEnqueueTaggedRecord(&notification);
    }
}

int CWindow::SubmitTimedEvent(
    unsigned int targetId, unsigned int notificationCode, unsigned int firstParameter,
    unsigned int secondParameter, unsigned int duration)
{
    WindowEvent event;
    event.sourceKind = WindowNotificationKind;
    event.type = WindowNotificationKind;
    event.notificationCode = notificationCode;
    event.firstParameter = firstParameter;
    event.secondParameter = secondParameter;
    event.sequence = 0;
    event.sourceId = targetId;
    event.source = this;

    OSWindow* owner = desktop->owner;
    if (!owner || !owner->dispatcher || !owner->dispatcher->eventSink)
        return 0;

    event.firstStamp = owner->dispatcher->GetEventStamp();
    event.secondStamp = event.firstStamp + duration;
    return reinterpret_cast<int>(desktop->owner->dispatcher->eventSink->ProcessText(
        reinterpret_cast<short*>(&event)));
}

int CWindow::DispatchToMatchingChild(int query)
{
    CWindow* child = FindMatchingChild(query);
    return child ? child->DispatchToMatchingChild(query) : 0;
}

int CWindow::DispatchToHitChildren(int query)
{
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        if (!child->HitTest(reinterpret_cast<const void*>(query)))
            continue;
        int handled = child->DispatchToHitChildren(query);
        if (handled)
            return handled;
    }
    return 0;
}

const char* CDesktop::GetClassName()
{
    return kDesktopRuntimeClassName;
}

void* CDesktop::CastTo(const char* className)
{
    if (className == kDesktopRuntimeClassName || className == g_cWindowClassName)
        return this;
    return CObject::CastTo(className);
}

CDesktop::CDesktop(OSWindow* nativeOwner) : CWindow()
{
    flags |= TraverseOccludingWindows;
    desktop = this;
    owner = nativeOwner;
    if (nativeOwner)
        nativeOwner->GetLocalOrDeferredBounds(reinterpret_cast<Rect16*>(bounds), 1);
    hoveredWindow = nullptr;
    focusedWindow = nullptr;
    savedFocusWindow = nullptr;
    mouseCapture = nullptr;
    pendingRedrawCount = 0;
    activeRedrawCount = 0;
    modalWindow = nullptr;
    if (owner)
    {
        owner->eventSourceId = reinterpret_cast<unsigned int>(this);
        owner->eventSourceKind = LogicalWindowEventSource;
    }
    redrawCount = static_cast<unsigned int>(-1);
    windowRegionUpdateSerial = static_cast<unsigned int>(-1);
    windowRegionDirty = 1;
    mouseHoverDirty = 1;
    inputDispatcher = owner->dispatcher;
    mousePosition[0] = -1;
    mousePosition[1] = -1;
    mouseInputEnabled = 0;
    originX = 0;
    originY = 0;
}

CDesktop::~CDesktop()
{
    while (lastChild)
    {
        delete lastChild;
    }
    if (owner)
    {
        owner->eventSourceId = 0;
        owner->eventSourceKind = 0;
    }
    if (inputDispatcher && inputDispatcher->eventSink)
    {
        inputDispatcher->eventSink->ClearMatchingArguments(reinterpret_cast<int>(this));
    }
}

void CDesktop::SetModalWindow(CWindow* window)
{
    modalWindow = window;
    desktop->mouseHoverDirty = 1;
    if (inputDispatcher)
        inputDispatcher->AttachWindowAndApplySettings(modalWindow ? owner : nullptr);
}

CWindow* CDesktop::FindWindowAtPoint(const void* point, int* outputCursorId)
{
    if (modalWindow)
        return modalWindow->FindWindowAtPoint(point, outputCursorId);
    if (flags & CursorBeforeChildren)
        *outputCursorId = cursorId;
    CWindow* child = FindMatchingChild(reinterpret_cast<int>(point));
    CWindow* found;
    if (child)
        found = child->FindWindowAtPoint(point, outputCursorId);
    else
    {
        if (flags & CursorAfterChildren)
            *outputCursorId = cursorId;
        found = this;
    }
    if (!found)
    {
        if (flags & (CursorBeforeChildren | CursorAfterChildren))
            *outputCursorId = cursorId;
        found = this;
    }
    return found;
}

CWindow* CDesktop::GetMouseCapture()
{
    return mouseCapture;
}

void CDesktop::SetMouseCapture(CWindow* window)
{
    CWindow* previous = mouseCapture;
    if (previous == window)
        return;
    mouseHoverDirty = 1;
    mouseCapture = window;
    if (previous)
        SendMouseInputMessage(previous, MouseCaptureLost, mousePosition);
    if (mouseCapture && hoveredWindow && hoveredWindow != mouseCapture)
    {
        SendMouseInputMessage(hoveredWindow, MouseLeft, mousePosition);
        hoveredWindow = nullptr;
        flags &= ~MouseHoverFlags;
    }
    if (inputDispatcher)
        inputDispatcher->TransferMouseCapture(mouseCapture ? owner : nullptr);
}

void CDesktop::UpdateMouseHover(int force)
{
    if (!owner || (!mouseHoverDirty && !force) || g_updatingMouseHover)
        return;
    mouseHoverDirty = 0;
    g_updatingMouseHover = 1;
    if (!mouseInputEnabled)
    {
        if (mouseCapture)
        {
            SendMouseInputMessage(mouseCapture, MouseCaptureLost, mousePosition);
            mouseCapture = nullptr;
            hoveredWindow = nullptr;
            flags &= ~MouseHoverFlags;
        }
        else if (hoveredWindow)
        {
            CWindow* previous = hoveredWindow;
            hoveredWindow = nullptr;
            flags &= ~MouseHoverFlags;
            SendMouseInputMessage(previous, MouseLeft, mousePosition);
        }
    }
    else
    {
        int nextCursorId = ReadDesktopCursorId(owner);
        CWindow* next = FindWindowAtPoint(mousePosition, &nextCursorId);
        if (mouseCapture && next != mouseCapture)
        {
            next = nullptr;
            nextCursorId = ReadDesktopCursorId(owner);
        }
        if (next != hoveredWindow)
        {
            if (hoveredWindow)
            {
                CWindow* previous = hoveredWindow;
                hoveredWindow = nullptr;
                SendMouseInputMessage(previous, MouseLeft, mousePosition);
            }
            if (mouseHoverDirty)
            {
                next = FindWindowAtPoint(mousePosition, &nextCursorId);
                if (mouseCapture && next != mouseCapture)
                {
                    next = nullptr;
                    nextCursorId = ReadDesktopCursorId(owner);
                }
                mouseHoverDirty = 0;
            }
            if (next)
                SendMouseInputMessage(next, MouseEntered, mousePosition);
            hoveredWindow = next;
            flags &= ~MouseHoverFlags;
        }
        if (g_dragDropManager)
            g_dragDropManager->GetDragCursor(&nextCursorId);
    }
    g_updatingMouseHover = 0;
}

CWindow* CDesktop::GetFocus()
{
    return focusedWindow;
}

void CDesktop::SetFocus(CWindow* window)
{
    CWindow* previous = focusedWindow;
    if (previous == window)
        return;
    focusedWindow = window;
    savedFocusWindow = previous;
    if (previous)
        previous->HandleKeyEvent(FocusLost, 0, 0);
    if (focusedWindow)
        focusedWindow->HandleKeyEvent(FocusGained, 0, 0);
    savedFocusWindow = focusedWindow;
    if (focusedWindow)
        owner->dispatcher->SetWindowFocus(owner);
}

void CDesktop::Draw(void* renderer, Rect16* bounds)
{
    CDC* context = static_cast<CDC*>(renderer);
    if (flags & RefreshBackgroundFill)
    {
        unsigned int zero = 0;
        context->LocalToSurface(&zero, &backgroundFillValue);
        flags &= ~RefreshBackgroundFill;
    }
    context->FillRect(bounds, backgroundFillValue);
}

void CDesktop::InvalidateRect(const void* rect, CWindow* window, int includeWindow)
{
    Rect16 pending = *static_cast<const Rect16*>(rect);
    if (window)
    {
        for (CWindow* ancestor = includeWindow ? window : window->parent; ancestor; ancestor = ancestor->parent)
        {
            if (!(ancestor->flags & VisibleWindow))
                return;
            IntersectWindowBounds(pending, LoadWindowRect(ancestor->bounds));
        }
        if (flags & TraverseOccludingWindows)
        {
            CWindow* node = window;
            while (node)
            {
                bool descend = false;
                if (node->flags & VisibleWindow)
                {
                    Rect16 clip = LoadWindowRect(node->bounds);
                    if (node->parent)
                        IntersectWindowBounds(clip, LoadWindowRect(node->parent->bounds));
                    if (pending.left >= clip.left && pending.right <= clip.right)
                    {
                        if (!(node->flags & TransparentWindow) && node != window)
                        {
                            if (pending.top >= clip.top && pending.top < clip.bottom)
                                pending.top = clip.bottom;
                            if (pending.bottom <= clip.bottom && pending.bottom > clip.top)
                                pending.bottom = clip.top;
                        }
                        if (node != window || includeWindow)
                            descend = true;
                    }
                    if (pending.top >= clip.top && pending.bottom <= clip.bottom)
                    {
                        if (!(node->flags & TransparentWindow) && node != window)
                        {
                            if (pending.left >= clip.left && pending.left < clip.right)
                                pending.left = clip.right;
                            if (pending.right <= clip.right && pending.right > clip.left)
                                pending.right = clip.left;
                        }
                        if (node != window || includeWindow)
                            descend = true;
                    }
                    if (descend && node->firstChild)
                    {
                        node = node->firstChild;
                        continue;
                    }
                }
                while (!node->nextSibling)
                {
                    node = node->parent;
                    if (!node)
                        break;
                }
                if (node)
                    node = node->nextSibling;
            }
        }
    }
    if (pending.left > pending.right || pending.top > pending.bottom)
        return;
    for (;;)
    {
        short index = 0;
        while (index < pendingRedrawCount)
        {
            Rect16 existing = LoadWindowRect(pendingRedrawRects[index]);
            Rect16 combined = UnionWindowRectangles(pending, existing);
            if (WindowRectArea(combined) < WindowRectArea(existing) + WindowRectArea(pending))
            {
                --pendingRedrawCount;
                if (index < pendingRedrawCount)
                {
                    StoreWindowRectangle(pendingRedrawRects[index],
                        LoadWindowRect(pendingRedrawRects[pendingRedrawCount]));
                }
                pending = combined;
                index = 0;
            }
            else
                ++index;
        }
        if (pendingRedrawCount != RedrawRectangleCapacity)
            break;
        pendingRedrawCount = RedrawRectangleCapacity - 1;
        pending = UnionWindowRectangles(pending, LoadWindowRect(pendingRedrawRects[pendingRedrawCount]));
    }
    StoreWindowRectangle(pendingRedrawRects[pendingRedrawCount], pending);
    ++pendingRedrawCount;
}

void CDesktop::UpdateWindowRegion(int force)
{
    if ((!force && !windowRegionDirty) || !owner)
        return;
    windowRegionDirty = 0;
    short rectangleCount = 0;
    Rect16 clip = LoadWindowRect(bounds);
    Rect16 rectangles[RedrawRectangleCapacity];
    Rect16 shapes[OcclusionRectangleCapacity];
    CWindow* window = this;
    while (window)
    {
        Rect16 clipped = IntersectWindowRect(LoadWindowRect(window->bounds), clip);
        if (window->flags & Visible)
        {
            if (window->flags & SubtractFromWindowRegion)
            {
                SubtractRectangles(rectangles, &rectangleCount, RedrawRectangleCapacity, &clipped, 1);
            }
            else
            {
                unsigned short shapeCount = OcclusionRectangleCapacity;
                window->GetOcclusionRectangles(shapes, &shapeCount);
                short clippedShapeCount = static_cast<short>(shapeCount);
                ClipRectangles(shapes, &clippedShapeCount, &clip);
                shapeCount = static_cast<unsigned short>(clippedShapeCount);
                AddRectanglesToRegion(rectangles, &rectangleCount, RedrawRectangleCapacity, shapes, shapeCount);
            }
            if (window->lastChild)
            {
                clip = clipped;
                window = window->firstChild;
                continue;
            }
        }
        if (window->nextSibling)
        {
            window = window->nextSibling;
            continue;
        }
        while (!window->nextSibling)
        {
            window = window->parent;
            if (!window)
                break;
        }
        if (!window)
            break;
        window = window->nextSibling;
        clip = LoadWindowRect(bounds);
        for (CWindow* ancestor = window->parent; ancestor; ancestor = ancestor->parent)
            clip = IntersectWindowRect(clip, LoadWindowRect(ancestor->bounds));
    }
    short deltaX = static_cast<short>(-originX);
    short deltaY = static_cast<short>(-originY);
    for (int index = 0; index < rectangleCount; ++index)
    {
        Rect16& rectangle = rectangles[index];
        rectangle.left = static_cast<short>(rectangle.left + deltaX);
        rectangle.top = static_cast<short>(rectangle.top + deltaY);
        rectangle.right = static_cast<short>(rectangle.right + deltaX);
        rectangle.bottom = static_cast<short>(rectangle.bottom + deltaY);
    }
    owner->ReplaceClippingRegion(rectangles, static_cast<unsigned short>(rectangleCount));
    unsigned int serial = ++windowRegionUpdateSerial;
    SubmitTimedEvent(this, WindowRegionUpdated, serial, 0, 0);
}

void CDesktop::RedrawInvalidRegions(int unused)
{
    if ((flags & SuppressRedraw) || activeRedrawCount || !owner || !pendingRedrawCount)
        return;
    for (int index = 0; index < RedrawRectangleCapacity; ++index)
        stl::copy(pendingRedrawRects[index], pendingRedrawRects[index] + 4, activeRedrawRects[index]);
    activeRedrawCount = pendingRedrawCount;
    pendingRedrawCount = 0;
    CMemoryDC* context = static_cast<CMemoryDC*>(owner->AcquireDrawingSurface(1));
    if (context)
    {
        context->OffsetOrigin(static_cast<unsigned short>(-originX), static_cast<unsigned short>(-originY));
        for (short index = 0; index < activeRedrawCount; ++index)
        {
            short* rectangle = activeRedrawRects[index];
            Rect16 original = LoadWindowRect(rectangle);
            DrawRegion(context, &original, this);
            rectangle[RectTop] = static_cast<short>(rectangle[RectTop] - originY);
            rectangle[RectBottom] = static_cast<short>(rectangle[RectBottom] - originY);
            rectangle[RectLeft] = static_cast<short>(rectangle[RectLeft] - originX);
            rectangle[RectRight] = static_cast<short>(rectangle[RectRight] - originX);
        }
        context->OffsetOrigin(static_cast<unsigned short>(originX), static_cast<unsigned short>(originY));
        if (flags & PresentEntireSurface)
            owner->ReleaseDrawingSurface(context, nullptr, 0);
        else
            owner->ReleaseDrawingSurface(
                context, reinterpret_cast<const Rect16*>(activeRedrawRects), activeRedrawCount);
    }
    ++redrawCount;
    activeRedrawCount = 0;
}

void CDesktop::DrawRegion(void* drawingContext, const void* rect, CWindow* window)
{
    Rect16 remaining = *static_cast<const Rect16*>(rect);
    if (!window || !IsWindowRectValid(remaining))
        return;
    unsigned int area = WindowRectArea(remaining);
    CWindow* child = window->lastChild;
    while (child)
    {
        Rect16 intersection = remaining;
        Rect16 pieces[4];
        SubtractRectangle(&intersection, reinterpret_cast<const Rect16*>(child->bounds), &pieces[0], &pieces[1], &pieces[2], &pieces[3]);
        intersection = IntersectWindowRect(intersection, LoadWindowRect(child->bounds));
        if ((child->flags & Visible) && IsWindowRectValid(intersection) &&
            area < WindowRectArea(intersection) * 2u)
        {
            DrawRegion(drawingContext, &pieces[0], window);
            DrawRegion(drawingContext, &pieces[1], window);
            DrawRegion(drawingContext, &pieces[2], window);
            DrawRegion(drawingContext, &pieces[3], window);
            area = WindowRectArea(intersection);
            remaining = intersection;
            window = child;
            child = child->lastChild;
        }
        else
        {
            child = child->previousSibling;
        }
    }
    DrawWindowRegion(drawingContext, &remaining, window);
}

void CDesktop::DrawWindowRegion(void* drawingContext, void* rect, CWindow* window)
{
    CMemoryDC* context = static_cast<CMemoryDC*>(drawingContext);
    Rect16* area = static_cast<Rect16*>(rect);
    if (!window || !IsWindowRectValid(*area))
        return;
    while (window && (window->flags & DrawThroughParent))
        window = window->parent;
    Rect16 clipped;
    if (!window)
    {
        context->FillRect(area, 0);
        window = this;
    }
    while (window)
    {
        clipped = IntersectWindowRect(*area, LoadWindowRect(window->bounds));
        if ((window->flags & Visible) && IsWindowRectValid(clipped))
        {
            context->SetClipRect(&clipped);
            window->Draw(context, &clipped);
            window->DrawChildren(context, &clipped);
            window->DrawContents(context, &clipped);
        }
        while (!window->nextSibling)
        {
            window = window->parent;
            if (!window)
            {
                if (flags & DebugRedraw)
                {
                    context->DrawRect(area, g_redrawDebugColorPhase ? 0 : 0xff, 0xffff);
                    g_redrawDebugColorPhase = g_redrawDebugColorPhase == 0;
                }
                return;
            }
            context->SetClipRect(area);
            window->DrawContents(context, area);
        }
        window = window->nextSibling;
    }
    context->SetClipRect(&clipped);
}

void CDesktop::MarkFlaggedWindowsDuringTraversal()
{
    CWindow* window = this;
    for (;;)
    {
        if (window->flags & MarkDuringTraversal)
            window->flags |= TraversalMarked;
        if (window->lastChild)
        {
            window = window->lastChild;
            continue;
        }
        while (window && !window->previousSibling)
            window = window->parent;
        if (!window)
            return;
        window = window->previousSibling;
    }
}

void CDesktop::OnWindowRemoved(CWindow* window)
{
    if (focusedWindow == window)
    {
        focusedWindow = nullptr;
        PostNotification(this, FocusRemoved, 0, 0, 0);
    }
    if (savedFocusWindow == window)
        savedFocusWindow = nullptr;
    if (mouseCapture == window)
    {
        WindowEventDispatcher* dispatcher = inputDispatcher;
        mouseCapture = nullptr;
        if (dispatcher)
            dispatcher->TransferMouseCapture(nullptr);
    }
    if (modalWindow == window)
    {
        WindowEventDispatcher* dispatcher = inputDispatcher;
        modalWindow = nullptr;
        if (dispatcher)
            dispatcher->AttachWindowAndApplySettings(nullptr);
    }
    if (hoveredWindow == window)
    {
        hoveredWindow = nullptr;
        flags &= ~(PrimaryPressSeen | SecondaryPressSeen);
    }
    mouseHoverDirty = 1;
    windowRegionDirty = 1;
}

int CDesktop::HandleEvent(void* event)
{
    DesktopInputEvent& input = *static_cast<DesktopInputEvent*>(event);
    unsigned int code = input.code;
    switch (code & EventFamilyMask)
    {
    case IdleEventFamily:
        UpdateMouseHover(0);
        UpdateWindowRegion(0);
        RedrawInvalidRegions(0);
        break;
    case MouseEventFamily:
    {
        input.point.x = static_cast<short>(input.point.x + originX);
        input.point.y = static_cast<short>(input.point.y + originY);
        mousePosition[0] = input.point.x;
        mousePosition[1] = input.point.y;
        mouseInputEnabled = 1;
        int hitCursor = inputDispatcher ? inputDispatcher->GetCursorResourceId() : 0;
        CWindow* hit = FindWindowAtPoint(&input.point, &hitCursor);
        if (mouseCapture && hit != mouseCapture)
            hit = nullptr;
        if (hit != hoveredWindow)
        {
            if (hoveredWindow)
                hoveredWindow->HandleInputMessage(MouseLeaveMessage, &input.point);
            if (hit)
                hit->HandleInputMessage(MouseEnterMessage, &input.point);
            hoveredWindow = hit;
            flags &= ~(PrimaryPressSeen | SecondaryPressSeen);
        }
        mouseHoverDirty = 1;
        if (input.code == PrimaryRepeatMessage && !(flags & PrimaryPressSeen))
            input.code = PrimaryPressMessage;
        if (input.code == SecondaryRepeatMessage && !(flags & SecondaryPressSeen))
            input.code = SecondaryPressMessage;
        if (mouseCapture)
            mouseCapture->HandleInputMessage(input.code, &input.point);
        else if (hit)
            hit->HandleInputMessage(input.code, &input.point);
        if (input.code == PrimaryPressMessage)
            flags |= PrimaryPressSeen;
        if (input.code == SecondaryPressMessage)
            flags |= SecondaryPressSeen;
        break;
    }
    case KeyEventFamily:
        if (focusedWindow && IsWithinFocusScope(focusedWindow, modalWindow))
            focusedWindow->HandleKeyEvent(code, input.value1 >> 16, input.value1 & 0xffff);
        break;
    case PaintEventFamily:
    {
        if (owner->backingBitmap && owner->backingBitmap->pixelsHandle)
        {
            int allowed = 0;
            owner->GetProperty(PaintPermissionProperty, &allowed);
            if (!allowed)
                break;
        }
        Rect16 rectangle;
        rectangle.left = static_cast<short>((input.value1 >> 16) + originX);
        rectangle.top = static_cast<short>((input.value1 & 0xffff) + originY);
        rectangle.right = static_cast<short>((input.value2 >> 16) + originX);
        rectangle.bottom = static_cast<short>((input.value2 & 0xffff) + originY);
        InvalidateRect(&rectangle, this, 0);
        UpdateWindowRegion(0);
        RedrawInvalidRegions(0);
        break;
    }
    case MarkWindowsEventFamily:
        MarkFlaggedWindowsDuringTraversal();
        InvalidateRect(&bounds, this, 0);
        break;
    case ResizeEventFamily:
    {
        if (!owner)
            break;
        Rect16 rectangle;
        owner->GetLocalOrDeferredBounds(&rectangle, 1);
        if (flags & KeepDesktopBounds)
        {
            InvalidateRect(&bounds, this, 0);
        }
        else if (originX || originY ||
            static_cast<short>(bounds[RectRight] - bounds[RectLeft] + 1) !=
                static_cast<short>(rectangle.right - rectangle.left + 1) ||
            static_cast<short>(bounds[RectBottom] - bounds[RectTop] + 1) !=
                static_cast<short>(rectangle.bottom - rectangle.top + 1))
        {
            originX = 0;
            originY = 0;
            SetBounds(&rectangle, 0, 1);
            for (CWindow* child = lastChild; child; child = child->previousSibling)
                SubmitTimedEvent(child, DesktopBoundsChanged, 0, 0, 0);
            InvalidateRect(&rectangle, this, 0);
        }
        UpdateWindowRegion(0);
        RedrawInvalidRegions(0);
        break;
    }
    case DestroyEventFamily:
        owner = nullptr;
        delete this;
        break;
    case MouseLeaveEventFamily:
        mouseInputEnabled = 0;
        UpdateMouseHover(1);
        break;
    case FocusGainedEventFamily:
        if (savedFocusWindow && !focusedWindow)
        {
            CWindow* target = savedFocusWindow;
            focusedWindow = target;
            target->HandleKeyEvent(FocusGainedMessage, 1, 0);
            savedFocusWindow = nullptr;
        }
        break;
    case FocusLostEventFamily:
        if (focusedWindow)
            focusedWindow->HandleKeyEvent(FocusLostMessage, 1, 0);
        savedFocusWindow = focusedWindow;
        focusedWindow = nullptr;
        break;
    case FirstOriginEventFamily:
    case SecondOriginEventFamily:
    {
        short newOriginX = static_cast<short>(input.value1);
        short newOriginY = static_cast<short>(input.value2);
        if (newOriginX == originX && newOriginY == originY)
            break;
        originX = newOriginX;
        originY = newOriginY;
        InvalidateRect(&bounds, this, 0);
        UpdateWindowRegion(0);
        RedrawInvalidRegions(0);
        break;
    }
    case ForwardEventFamily:
        if (focusedWindow && IsWithinFocusScope(focusedWindow, modalWindow))
            SubmitTimedEvent(focusedWindow, code, input.value1, input.value2, 0);
        break;
    }
    return 0;
}

PlatformEventQueue::PlatformEventQueue(short selector, unsigned int argument)
    : TaggedRecordQueue(static_cast<unsigned int>(static_cast<int>(selector)), static_cast<short>(argument))
{
}

int PlatformEventQueue::DispatchRecord(void* record)
{
    const auto* event = static_cast<const TaggedRecord*>(record);
    if (event->leadingTag != 16)
    {
        return TaggedRecordQueue::DispatchRecord(record);
    }

    CWindow* recipient = reinterpret_cast<CWindow*>(event->leadingArgument);
    return recipient ? recipient->HandleEvent(record) : 0;
}

PlatformWindow::PlatformWindow(WindowEventDispatcher* eventDispatcher)
    : dispatcher(eventDispatcher), nextNativeWindow(eventDispatcher->nativeWindows), fullscreen(1),
      localBounds{0, 0, -1, -1}, nativeBounds{0, 0, -1, -1}, backingBitmap(nullptr),
      releaseBitmapPixels(0), eventSourceId(0), eventSourceKind(1), dialogHitTest(nullptr),
      minimumDialogSize{0, 0}, maximumDialogSize{MaximumDialogDimension, MaximumDialogDimension}
{
    eventDispatcher->nativeWindows = static_cast<OSWindow*>(this);
    const unsigned int creationTime = dispatcher->GetEventStamp();
    drawingStampDelta = 0;
    nativeDrawingStampDelta = 0;
    clippingRectangles = nullptr;
    clippingRectangleCount = 0;
    verticalScrollRange = 0;
    horizontalScrollRange = 0;
    creationStamp = creationTime;
}

PlatformWindow::~PlatformWindow()
{
    if (dispatcher && dispatcher->eventSink)
    {
        dispatcher->eventSink->ClearMatchingArguments(reinterpret_cast<int>(this));
        NativeWindowEvent event;
        PlatformWindow::PrepareOrDispatchType9Event(WindowDestroyedEvent, 0, 0, &event);
        dispatcher->eventSink->ProcessText(reinterpret_cast<short*>(&event));
    }
    if (backingBitmap)
    {
        delete backingBitmap;
        backingBitmap = nullptr;
    }
    delete[] clippingRectangles;
}

void PlatformWindow::Update()
{
    if (dispatcher && dispatcher->eventSink)
    {
        PrepareOrDispatchType9Event(0, 0, 0, nullptr);
    }
}

const char* PlatformWindow::ConfigureBackingBitmap(int format)
{
    if (static_cast<short>(format) == CurrentDisplayBitmapFormat)
    {
        unsigned short displayWidth;
        unsigned short displayHeight;
        dispatcher->GetDisplayModeDimensionsAndPixelFormat(
            dispatcher->GetCurrentDisplayMode(), &displayWidth, &displayHeight,
            reinterpret_cast<unsigned short*>(&format));
    }
    if (static_cast<short>(format) == 0)
    {
        if (backingBitmap)
        {
            delete backingBitmap;
            backingBitmap = nullptr;
        }
        return nullptr;
    }
    if (!backingBitmap)
    {
        backingBitmap = new CBitmap;
    }
    if (!backingBitmap)
    {
        return g_outOfMemoryError;
    }

    const short width = static_cast<short>(localBounds.right - localBounds.left + 1);
    const short height = static_cast<short>(localBounds.bottom - localBounds.top + 1);
    if (backingBitmap->width == width && backingBitmap->height == height &&
        static_cast<short>(backingBitmap->pixelFormat) == static_cast<short>(format))
    {
        return nullptr;
    }

    CPalette* previousPalette = backingBitmap->palette;
    backingBitmap->palette = nullptr;
    const bool empty = width == 0 || height == 0;
    const int bitmapWidth = empty ? 1 : static_cast<unsigned short>(localBounds.right - localBounds.left) + 1;
    const short bitmapHeight = empty ? 1 :
        static_cast<short>(static_cast<unsigned short>(localBounds.bottom - localBounds.top) + 1);
    const char* error = backingBitmap->Create(bitmapWidth, bitmapHeight, static_cast<short>(format), nullptr, 1, 0);
    if (!error && static_cast<short>(format) == IndexedBitmapFormat)
    {
        backingBitmap->palette = previousPalette ? previousPalette : new CPalette;
        if (!backingBitmap->palette)
        {
            error = g_outOfMemoryError;
        }
        if (!previousPalette)
        {
            GetPalette(backingBitmap->palette);
        }
    }
    else if (previousPalette)
    {
        delete previousPalette;
    }
    if (error && backingBitmap)
    {
        delete backingBitmap;
        backingBitmap = nullptr;
    }
    return error;
}

unsigned int PlatformWindow::Destroy()
{
    if (backingBitmap)
    {
        delete backingBitmap;
        backingBitmap = nullptr;
    }
    PrepareOrDispatchType9Event(WindowClosedEvent, 0, 0, nullptr);
    return 0;
}

void PlatformWindow::LocalToScreen(Point16* point)
{
    point->x += localBounds.left;
    point->y += localBounds.top;
}

Rect16* PlatformWindow::GetLocalOrDeferredBounds(Rect16* result, int localCoordinates)
{
    if (!localCoordinates)
    {
        *result = nativeBounds;
        return result;
    }

    *result = localBounds;
    result->right = static_cast<short>(result->right - result->left);
    result->bottom = static_cast<short>(result->bottom - result->top);
    result->left = 0;
    result->top = 0;
    return result;
}

int PlatformWindow::SetBounds(const Rect16* bounds, int apply)
{
    if (!apply)
    {
        nativeBounds = *bounds;
        return 0;
    }

    bool changed = localBounds.left != bounds->left || localBounds.right != bounds->right ||
        localBounds.top != bounds->top || localBounds.bottom != bounds->bottom;
    localBounds = *bounds;
    int result = 0;
    if (backingBitmap)
        result = reinterpret_cast<int>(ConfigureBackingBitmap(backingBitmap->pixelFormat));

    TrackWindowDimensions(*this, localBounds);
    WindowEvent notification;
    PrepareOrDispatchType9Event(0x900, 0, 0, &notification);
    if (changed && dispatcher && dispatcher->eventSink)
        dispatcher->eventSink->ProcessText(reinterpret_cast<short*>(&notification));
    return result;
}

void* PlatformWindow::AcquireDrawingSurface(unsigned int options)
{
    if (!options || !backingBitmap)
        return nullptr;
    if (!backingBitmap->pixelsHandle)
    {
        backingBitmap->pixelsHandle = AllocateMemoryHandle(backingBitmap->pixelBytes);
        if (!backingBitmap->pixelsHandle)
            return nullptr;
    }
    drawingStartStamp = dispatcher->GetEventStamp();
    return new CMemoryDC(backingBitmap);
}

void PlatformWindow::ReleaseDrawingSurface(
    CMemoryDC* context, const Rect16* rectangles, unsigned int rectangleCount)
{
    if (!context)
        return;
    CBitmap* bitmap = context->GetBackingBitmap();
    delete context;
    if (!bitmap || bitmap != backingBitmap)
        return;

    drawingStampDelta += dispatcher->GetEventStamp() - drawingStartStamp;
    CDC* target = static_cast<CDC*>(AcquireDrawingSurface(0));
    if (target)
    {
        if (!clippingRectangles)
        {
            for (unsigned int index = 0; index < rectangleCount; ++index)
                DrawBufferedRectangle(*target, backingBitmap, rectangles[index]);
        }
        else if ((clippingRectangles[0].left <= clippingRectangles[0].right &&
            clippingRectangles[0].top <= clippingRectangles[0].bottom) || clippingRectangleCount > 1)
        {
            Rect16 work[maximumRegionRectangles];
            int total = 0;
            for (unsigned int index = 0; index < rectangleCount; ++index)
            {
                int count = static_cast<unsigned short>(clippingRectangleCount);
                if (static_cast<unsigned int>(static_cast<short>(total) + static_cast<short>(count)) >
                    maximumRegionRectangles)
                    break;
                Rect16* destination = work + static_cast<short>(total);
                stl::copy(clippingRectangles, clippingRectangles + static_cast<short>(count), destination);
                short clippedCount = static_cast<short>(count);
                ClipRectangles(destination, &clippedCount, &rectangles[index]);
                count = (count & 0xffff0000) | static_cast<unsigned short>(clippedCount);
                total += count;
            }

            short normalizedCount = static_cast<short>(maximumRegionRectangles - total);
            int outputCount;
            if (NormalizeRectangleUnion(work, static_cast<short>(total),
                work + static_cast<short>(total), &normalizedCount))
            {
                outputCount = total;
                total = 0;
            }
            else
            {
                outputCount = normalizedCount + total;
            }
            for (; static_cast<short>(total) < static_cast<short>(outputCount); ++total)
                DrawBufferedRectangle(*target, backingBitmap, work[static_cast<short>(total)]);
        }
    }

    ReleaseDrawingSurface(static_cast<CMemoryDC*>(target), nullptr, 0);
    if (releaseBitmapPixels && backingBitmap->pixelsHandle)
    {
        FreeMemoryHandle(backingBitmap->pixelsHandle);
        backingBitmap->pixelsHandle = 0;
    }
}

const char* PlatformWindow::ReplaceClippingRegion(const Rect16* rectangles, int rectangleCount)
{
    delete[] clippingRectangles;
    clippingRectangles = nullptr;
    clippingRectangleCount = 0;
    if (static_cast<short>(rectangleCount) == 0)
    {
        clippingRectangles = new Rect16[1];
        if (clippingRectangles)
            clippingRectangles[0] = {1, 1, 0, 0};
        clippingRectangleCount = 1;
        return nullptr;
    }

    Rect16 normalized[maximumRegionRectangles];
    clippingRectangleCount = maximumRegionRectangles;
    const char* error = NormalizeRectangleUnion(
        const_cast<Rect16*>(rectangles), static_cast<short>(rectangleCount), normalized, &clippingRectangleCount);
    if (error || !clippingRectangleCount)
        return error;

    if (clippingRectangleCount == 1 && normalized[0].left == 0 && normalized[0].top == 0 &&
        static_cast<short>(normalized[0].right + 1) ==
            static_cast<short>(localBounds.right - localBounds.left + 1) &&
        static_cast<short>(normalized[0].bottom + 1) ==
            static_cast<short>(localBounds.bottom - localBounds.top + 1))
        return nullptr;

    clippingRectangles = new Rect16[clippingRectangleCount];
    if (!clippingRectangles)
        return g_outOfMemoryError;
    stl::copy(normalized, normalized + clippingRectangleCount, clippingRectangles);
    return nullptr;
}

const char* PlatformWindow::SetPalette(CPalette* source, unsigned int destinationOffset,
    unsigned int sourceOffset, unsigned int count)
{
    if (!source || !backingBitmap || !backingBitmap->palette)
        return nullptr;

    CPalette* destination = backingBitmap->palette;
    if (destinationOffset >= destination->colorCount || sourceOffset >= source->colorCount)
        return g_invalidCompressionArgumentError;

    if (destinationOffset + count > destination->colorCount)
        count = destination->colorCount - destinationOffset;
    if (count + sourceOffset > source->colorCount)
        count = source->colorCount - sourceOffset;

    unsigned int* destinationColors = static_cast<unsigned int*>(LockMemory(destination->colorsHandle));
    unsigned int* sourceColors = static_cast<unsigned int*>(LockMemory(source->colorsHandle));
    if (destinationColors)
    {
        if (sourceColors)
            CopyMemory(destinationColors + destinationOffset, sourceColors + sourceOffset,
                count * sizeof(unsigned int));
        UnlockMemory(backingBitmap->palette->colorsHandle);
    }
    if (sourceColors)
        UnlockMemory(source->colorsHandle);

    PrepareOrDispatchType9Event(PaletteChangedNotification, 0, 0, nullptr);
    return nullptr;
}

const char* PlatformWindow::GetPalette(CPalette* target)
{
    if (!target || !backingBitmap || !backingBitmap->palette)
        return nullptr;

    unsigned int error = target->Resize(backingBitmap->palette->colorCount);
    if (error)
        return reinterpret_cast<const char*>(error);
    void* destination = LockMemory(backingBitmap->palette->colorsHandle);
    void* source = LockMemory(target->colorsHandle);
    if (destination)
    {
        if (source)
            CopyMemory(destination, source, target->colorCount * sizeof(unsigned int));
        UnlockMemory(backingBitmap->palette->colorsHandle);
    }
    if (source)
        UnlockMemory(target->colorsHandle);
    return nullptr;
}

unsigned int CWindow::GetFlags()
{
    return flags;
}

const char* OSWindow::GetText(char* buffer, unsigned int capacity)
{
    if (!buffer || !capacity)
        return g_variantSelectionError;
    unsigned int length = lstrlenA(title);
    if (length >= capacity)
    {
        stl::copy(title, title + capacity - 1, buffer);
        buffer[capacity - 1] = '\0';
        return g_pathTooLongError;
    }
    CopyMemory(buffer, title, length + 1);
    return nullptr;
}

const char* OSWindow::SetText(char* text)
{
    if (!text)
        return g_variantSelectionError;
    const char* error = nullptr;
    unsigned int length = StringLength(text);
    if (length < sizeof(title))
        CopyMemory(title, text, length + 1);
    else
    {
        stl::copy(text, text + sizeof(title) - 1, title);
        text[127] = '\0';
        error = g_pathTooLongError;
    }
    if (nativeWindow)
        SetWindowTextA(static_cast<HWND>(nativeWindow), title);
    return error;
}

void CWindow::RequestMenuChange(CVXUIMenu* menu)
{
    PostNotification(this, MenuChangeNotification, reinterpret_cast<unsigned int>(menu), 0, 0);
}

void CWindow::StartItemUseFeedback(CVXItem* item)
{
    ItemInventoryControl& inventory = static_cast<ItemInventoryControl&>(*this);
    inventory.glowSuspended = item;
    inventory.glowStartTime = g_keyboardInput->GetEventStamp();
    inventory.glowPhase = 0;
    PostNotification(this, kItemUseNotification, 0, 0, 0);
}
