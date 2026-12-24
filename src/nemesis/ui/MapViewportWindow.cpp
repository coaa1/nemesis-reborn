#include "ui/MapViewportWindow.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/MapEditorGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/OSWindow.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/InfoBar.h"
#include "ui/IngameChat.h"
#include "ui/KeyScriptBindings.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/SelectionHealthControl.h"
#include "ui/TranslucentUnits.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kWindowFlags = 2;

struct ViewportPlacement
{
    Rect16 rectangle;

    ViewportPlacement(Point16 topLeft, Point16 bottomRight)
        : rectangle{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y}
    {
    }

    operator const void*() const
    {
        return &rectangle;
    }
};

constexpr unsigned int kMergeAreaAllowance = 0x1500;
constexpr unsigned short kInvalidUnitId = 0xffff;
constexpr unsigned int kMinimumAlignment = 4;

unsigned int InclusiveRectangleArea(const Rect32& rectangle)
{
    return (static_cast<unsigned int>(rectangle.right) - static_cast<unsigned int>(rectangle.left) + 1) *
        (static_cast<unsigned int>(rectangle.bottom) - static_cast<unsigned int>(rectangle.top) + 1);
}

const unsigned int DirtyRectangleCapacity = 512;
const unsigned int SuppressMapRedrawFlag = 0x400;
const int TerrainProjectionScale = 181;
const int TerrainProjectionShift = 8;
const unsigned int DirtyOutlineColor = 0x7fff;
const unsigned int SolidOutlinePattern = 0xffff;

void IncludeNonemptyRectangle(Rect32& bounds, const Rect32& rectangle)
{
    if (rectangle.left > rectangle.right || rectangle.top > rectangle.bottom)
    {
        return;
    }
    if (bounds.IsEmpty())
    {
        bounds = rectangle;
        return;
    }
    bounds.left = stl::min(bounds.left, rectangle.left);
    bounds.top = stl::min(bounds.top, rectangle.top);
    bounds.right = stl::max(bounds.right, rectangle.right);
    bounds.bottom = stl::max(bounds.bottom, rectangle.bottom);
}

Rect16 NarrowTranslatedRectangle(const Rect32& rectangle, int offsetX, int offsetY)
{
    Rect16 narrowed;
    narrowed.left = static_cast<short>(rectangle.left + offsetX);
    narrowed.top = static_cast<short>(rectangle.top + offsetY);
    narrowed.right = static_cast<short>(rectangle.right + offsetX);
    narrowed.bottom = static_cast<short>(rectangle.bottom + offsetY);
    return narrowed;
}

enum KeyMessage
{
    KeyPressed = 0x201,
    KeyReleased = 0x202
};

const int HealthBarsHidden = 0;
const int HealthBarModeCount = 3;
const unsigned int HealthBarHoldTime = 500;
const short ScreenshotFormat = 3;
const int ScreenshotOrientation = 1;
const int WholeBitmapExtent = 32000;
const unsigned int DefaultBlitOptions = 0xffffffff;
const int DefaultSaveMode = -1;

// Off-screen copy of a window's contents together with the canvas that draws into it.
struct Screenshot
{
    CBitmap* bitmap;
    CMemoryDC* canvas;

    explicit Screenshot(CBitmap* screen) : bitmap(new CBitmap)
    {
        bitmap->Create(screen->width, screen->height, ScreenshotFormat, 0, ScreenshotOrientation, 0);
        canvas = new CMemoryDC(bitmap);
        canvas->DrawBitmapRegion(screen, 0, 0, WholeBitmapExtent, WholeBitmapExtent, 0, 0, DefaultBlitOptions, 0);
    }

    ~Screenshot()
    {
        delete canvas;
        delete bitmap;
    }
};

void RefreshRegisteredObjects(const MapView& view)
{
    for (unsigned int bin = 0; bin < view.zBinCount; ++bin)
    {
        for (const VisibleSortNode* node = view.zBinLists[bin]->head; node; node = node->next)
        {
            if (node->layerIndex)
            {
                RefreshVisibleObjectBounds(node->owner);
            }
        }
    }
}

void SetHealthBarMode(int mode)
{
    g_showHealthBars = mode;
    RefreshRegisteredObjects(*g_mapView);
}

void CycleHealthBarMode()
{
    g_showHealthBars = (g_showHealthBars + 1) % HealthBarModeCount + 1;
    g_mapView->RefreshVisibleObjectBounds(VisibleBoundsRefresher());
    g_graveKeyPressTime = g_keyboardInput->GetEventStamp();
}

void ToggleHealthBars()
{
    if (g_showHealthBars != HealthBarsHidden)
    {
        g_savedHealthBarMode = g_showHealthBars;
        SetHealthBarMode(HealthBarsHidden);
        return;
    }

    SetHealthBarMode(g_savedHealthBarMode);
    g_graveKeyPressTime = g_keyboardInput->GetEventStamp();
}

void OnGraveKeyPressed()
{
    g_graveKeyHeld = true;
    if (g_keyboardInput->IsKeyDown(VK_CONTROL))
    {
        CycleHealthBarMode();
    }
    else
    {
        ToggleHealthBars();
    }
}

// A short tap leaves the health bars on; holding the key shows them only until it is released.
void OnGraveKeyReleased()
{
    g_graveKeyHeld = false;
    if (g_keyboardInput->GetEventStamp() - g_graveKeyPressTime > HealthBarHoldTime)
    {
        SetHealthBarMode(HealthBarsHidden);
    }
}

void OpenChatWindow(WindowEventDispatcher& input)
{
    if (!input.IsKeyDown(VK_SHIFT) && !input.IsKeyDown(VK_MENU) && g_consoleEnabled)
    {
        new IngameChatWindow(g_keyboardInput->IsKeyDown(VK_CONTROL));
    }
}

void SaveScreenshot(const OSWindow& window)
{
    char filename[64];
    sprintf(filename, "screen%02d.bmp", g_screenshotIndex++);

    Screenshot screenshot(window.backingBitmap);
    SaveBitmapToFile(filename, screenshot.bitmap, DefaultSaveMode);
}

void RunKeyBoundScript(WindowEventDispatcher& input, unsigned short virtualKey)
{
    if (!input.IsKeyDown(VK_SHIFT) && !input.IsKeyDown(VK_MENU) && !input.IsKeyDown(VK_CONTROL))
    {
        ExecuteKeyBoundScript(virtualKey);
    }
}

enum MapInputMessage
{
    MouseMoved = 0x101,
    ScrollViewport = 0x19a87453
};

enum MapScrollDirection
{
    ScrollDown = 1,
    ScrollUp = 2,
    ScrollRight = 4,
    ScrollLeft = 8
};

const unsigned int MillisecondsPerSecond = 1000;

unsigned int GetArrowScrollDirection(unsigned int key)
{
    switch (key)
    {
        case VK_LEFT: return ScrollLeft;
        case VK_UP: return ScrollUp;
        case VK_RIGHT: return ScrollRight;
        case VK_DOWN: return ScrollDown;
        default: return 0;
    }
}
}

MapViewportWindow::MapViewportWindow(CWindow* parent, MapView* target, Point16 topLeft, Point16 bottomRight)
    : CWindow(parent, ViewportPlacement(topLeft, bottomRight), kWindowFlags),
      mapView(target), viewportState(0), viewportUpdateState(0)
{
    Rect16 rectangle{bounds[0], bounds[1], bounds[2], bounds[3]};
    Rect32 viewport;
    viewport.Assign(&rectangle);
    mapView->SetViewport(viewport, 0);
    if (!desktop->focusedWindow)
        desktop->SetFocus(this);
    parent->SendChildToBack(this, 0);
}

int MapViewportWindow::DispatchToHitChildren(int query)
{
    return reinterpret_cast<int>(&g_sharedInventoryDragEndpointVtable);
}

void MapViewportWindow::InvalidateTranslucentUnitList()
{
    g_translucentUnits->InvalidateUnitList();
}

void MapViewportWindow::Draw(void* renderer, Rect16* bounds)
{
    CDC* target = static_cast<CDC*>(renderer);
    if (g_blackFillPending)
    {
        target->FillRect(bounds, 0);
        g_blackFillPending = 0;
        return;
    }
    int dx = CWindow::bounds[0] - mapView->viewport.left;
    int dy = CWindow::bounds[1] - mapView->viewport.top;
    Rect32 rectangle{bounds->left, bounds->top, bounds->right, bounds->bottom};
    target->OffsetOrigin(dx, dy);
    rectangle.left -= dx;
    rectangle.top -= dy;
    rectangle.right -= dx;
    rectangle.bottom -= dy;
    stl::vector<CVXVisible*> objects;
    mapView->CollectRedrawObjects(&objects, 1);
    InvalidateTranslucentUnitList();
    mapView->DrawRegion(target, &rectangle, &objects);
    RefreshViewport();
    target->OffsetOrigin(-dx, -dy);
}

unsigned int CoalesceAdjacentRectangles(Rect32* rectangles, unsigned int count)
{
    if (count < 2)
        return count;

    unsigned int outputCount = 0;
    for (unsigned int index = 0; index + 1 < count; ++index)
    {
        Rect32& current = rectangles[index];
        Rect32& next = rectangles[index + 1];
        Rect32 combined = current;
        if (next.left <= next.right && next.top <= next.bottom)
        {
            if (combined.left > combined.right || combined.top > combined.bottom)
                combined = next;
            else
            {
                combined.left = stl::min(combined.left, next.left);
                combined.top = stl::min(combined.top, next.top);
                combined.right = stl::max(combined.right, next.right);
                combined.bottom = stl::max(combined.bottom, next.bottom);
            }
        }
        if (InclusiveRectangleArea(combined) - InclusiveRectangleArea(current) - InclusiveRectangleArea(next) < kMergeAreaAllowance)
            next = combined;
        else
            rectangles[outputCount++] = current;
    }
    rectangles[outputCount++] = rectangles[count - 1];
    return outputCount;
}

bool MapViewportWindow::UpdateMapViewportRedraw()
{
    CVXScriptObj* followedUnit = static_cast<CVXScriptObj*>(ResolveHandle(g_followedUnitId));
    if (!IsNullOrDead(followedUnit))
    {
        Point32 position;
        followedUnit->GetInterpolatedPosition(&position);
        World* world = g_world;
        position.x = stl::max(position.x, world->bounds.left);
        position.x = stl::min(position.x, world->bounds.right);
        position.y = stl::max(position.y, world->bounds.top);
        position.y = stl::min(position.y, world->bounds.bottom);
        Point32 projected = position;
        int height = world->SampleHeight(&projected);
        projected.y = ((projected.y * TerrainProjectionScale) >> TerrainProjectionShift) - height;
        mapView->CenterOn(projected.x, projected.y, 0);
    }

    int offsetX = bounds[0] - mapView->viewport.left;
    int offsetY = bounds[1] - mapView->viewport.top;
    stl::vector<CVXVisible*> redrawObjects;
    ++viewportUpdateState;
    if (!mapView->hasDirtyRegions)
    {
        return false;
    }

    ++viewportState;
    if (g_uiRootWindow->HasFlags(SuppressMapRedrawFlag))
    {
        return true;
    }

    InvalidateTranslucentUnitList();
    Rect32 rectangles[DirtyRectangleCapacity];
    if (IsAreaUnobscured(nullptr) && !lastChild)
    {
        CMemoryDC* surface = static_cast<CMemoryDC*>(desktop->owner->AcquireDrawingSurface(1));
        if (!surface)
        {
            RefreshViewport();
            return false;
        }
        unsigned int count = mapView->ExtractDirtyRectangles(rectangles, DirtyRectangleCapacity);
        count = CoalesceAdjacentRectangles(rectangles, count);
        count = CoalesceAdjacentRectangles(rectangles, count);
        count = CoalesceAdjacentRectangles(rectangles, count);
        for (unsigned int index = 0; index < count; ++index)
        {
            g_mapView->InvalidateRectangle(&rectangles[index]);
        }
        mapView->CollectRedrawObjects(&redrawObjects, 0);
        count = mapView->ExtractDirtyRectangles(rectangles, DirtyRectangleCapacity);
        Rect32 dirtyBounds = rectangles[0];
        surface->OffsetOrigin(offsetX, offsetY);
        while (count != 0)
        {
            for (unsigned int index = 0; index < count; ++index)
            {
                Rect32& rectangle = rectangles[index];
                IncludeNonemptyRectangle(dirtyBounds, rectangle);
                mapView->DrawRegion(surface, &rectangle, &redrawObjects);
                if (g_showDirtyRectangles)
                {
                    Rect16 outline = NarrowTranslatedRectangle(rectangle, 0, 0);
                    surface->DrawRect(&outline, DirtyOutlineColor, SolidOutlinePattern);
                }
            }
            count = mapView->ExtractDirtyRectangles(rectangles, DirtyRectangleCapacity);
        }
        surface->OffsetOrigin(-offsetX, -offsetY);
        if (mapView->viewportPresentationPending)
        {
            IncludeNonemptyRectangle(dirtyBounds, mapView->viewport);
            mapView->viewportPresentationPending = 0;
        }
        Rect16 presentationBounds = NarrowTranslatedRectangle(dirtyBounds, offsetX, offsetY);
        desktop->owner->ReleaseDrawingSurface(surface, &presentationBounds, 1);
    }
    else
    {
        unsigned int count = mapView->ExtractDirtyRectangles(rectangles, DirtyRectangleCapacity);
        if (mapView->viewportPresentationPending)
        {
            Invalidate(nullptr, 1);
            mapView->viewportPresentationPending = 0;
        }
        while (count != 0)
        {
            for (unsigned int index = 0; index < count; ++index)
            {
                Rect32& rectangle = rectangles[index];
                rectangle.top += offsetY;
                rectangle.left += offsetX;
                rectangle.bottom += offsetY;
                rectangle.right += offsetX;
                Rect16 invalidBounds = NarrowTranslatedRectangle(rectangle, 0, 0);
                Invalidate(&invalidBounds, 1);
            }
            count = mapView->ExtractDirtyRectangles(rectangles, DirtyRectangleCapacity);
        }
    }
    RefreshViewport();
    return true;
}

void MapViewportWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    const unsigned short virtualKey = static_cast<unsigned short>(key);
    if (message == KeyPressed)
    {
        if (virtualKey == VK_RETURN)
        {
            OpenChatWindow(*desktop->inputDispatcher);
        }
        else if (virtualKey == VK_OEM_3 && !g_graveKeyHeld)
        {
            OnGraveKeyPressed();
        }
    }
    else if (message == KeyReleased)
    {
        if (virtualKey == VK_SNAPSHOT)
        {
            SaveScreenshot(*desktop->owner);
        }
        else if (virtualKey == VK_OEM_3)
        {
            OnGraveKeyReleased();
        }
        else if (g_debugKeysEnabled)
        {
            RunKeyBoundScript(*desktop->inputDispatcher, virtualKey);
        }
    }

    if (g_zoomMap)
    {
        g_zoomMap->HandleHotkey(message, key, keyData);
    }
    if (g_userInput)
    {
        g_userInput->HandleKeyEvent(message, key, keyData);
    }
}

void __stdcall RefreshVisibleObjectBounds(CVXVisible* object)
{
    if (!object)
        return;
    CObject* base = object;
    if (!base)
        return;
    CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(base->CastTo(g_cvxVisibleObjClassName));
    if (!visible || !visible->owner)
        return;

    visible->InvalidateView();
    visible->owner->UpdateVisibleObject();
    Rect32 temporary;
    const Rect32* animationBounds = visible->GetCurrentAnimationBounds(&temporary);
    visible->SetViewBounds(
        static_cast<unsigned int>(animationBounds->left) + visible->x,
        static_cast<unsigned int>(animationBounds->top) + visible->y,
        static_cast<unsigned int>(animationBounds->right) + visible->x,
        static_cast<unsigned int>(animationBounds->bottom) + visible->y);
    visible->InvalidateView();
}

int MapViewportWindow::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (g_userInput)
    {
        g_userInput->HandleMapInputMessage(notification.notificationCode,
            notification.firstParameter, notification.secondParameter);
    }
    return 0;
}

void MapViewportWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    Point16 relative = *reinterpret_cast<const Point16*>(argument);
    relative.x = static_cast<short>(relative.x - bounds[0]);
    relative.y = static_cast<short>(relative.y - bounds[1]);
    int packedPoint = static_cast<unsigned short>(relative.x)
        | (static_cast<unsigned int>(static_cast<unsigned short>(relative.y)) << 16);
    if (GetInfoBarManager())
    {
        if (!GetInfoBarManager()->DispatchPanelMouseEvent(message, &packedPoint))
        {
            return;
        }
    }
    if (g_userInput)
    {
        g_userInput->HandleMapInputMessage(message, static_cast<unsigned int>(packedPoint), 0);
    }
}

Rect32 MapViewportWindow::CopyMapViewportBounds()
{
    return mapView->viewport;
}

void ResetFollowedUnitIdentifier()
{
    g_followedUnitId = kInvalidUnitId;
}

void RegisterEmptyExitCallback()
{
    atexit(RunEmptyExitCallback);
}

void RunEmptyExitCallback()
{
}

int HandleMapScrollMessage(void* message)
{
    const WindowEvent& event = *static_cast<WindowEvent*>(message);
    const unsigned int now = g_keyboardInput->GetEventStamp();

    if (event.notificationCode == ScrollViewport)
    {
        if (g_viewLocked || g_zoomMap->IsVisible()
            || !g_mapScrollDirections || event.firstParameter != g_mapScrollNotificationGeneration)
        {
            return 0;
        }

        g_mapScrollSpeed = (g_mapScrollMaximumSpeed - g_mapScrollMinimumSpeed) * g_mapScrollSpeedPercent / 100u
            + g_mapScrollMinimumSpeed;
        unsigned int distance = (now - g_mapScrollLastUpdateTime) * g_mapScrollSpeed / MillisecondsPerSecond
            + g_mapScrollDistanceRemainder;
        if (distance > g_mapScrollMaximumStep)
        {
            distance = g_mapScrollMaximumStep;
        }

        const unsigned int step = (distance + (g_mapScrollStepAlignment >> 1)) / g_mapScrollStepAlignment
            * g_mapScrollStepAlignment;
        g_mapScrollDistanceRemainder = distance - step;

        if (step)
        {
            Rect32 viewport = g_mapViewport->CopyMapViewportBounds();
            unsigned int deltaX = 0;
            unsigned int deltaY = 0;
            if (g_mapScrollDirections & ScrollLeft)
            {
                deltaX = 0u - step;
            }
            if (g_mapScrollDirections & ScrollRight)
            {
                deltaX = step;
            }
            if (g_mapScrollDirections & ScrollUp)
            {
                deltaY = 0u - step;
            }
            if (g_mapScrollDirections & ScrollDown)
            {
                deltaY = step;
            }

            viewport.top += deltaY;
            viewport.left += deltaX;
            viewport.right += deltaX;
            viewport.bottom += deltaY;

            unsigned int presentationFlags = 0;
            if (g_mapViewport->IsAreaUnobscured(nullptr))
            {
                presentationFlags = reinterpret_cast<unsigned int>(g_mapViewport->desktop->owner->backingBitmap);
            }
            g_mapViewport->mapView->SetViewport(viewport, presentationFlags);
            g_mapScrollLastUpdateTime = now;
            if (g_currentEditorTool)
            {
                g_currentEditorTool->MoveToolCursor(static_cast<int>(deltaX), static_cast<int>(deltaY));
            }
        }

        g_uiRootWindow->PostNotification(g_mapViewport, ScrollViewport, event.firstParameter, 0,
            g_mapScrollRefreshInterval);
        return 1;
    }

    if (event.notificationCode == MouseMoved)
    {
        const unsigned short screenX = static_cast<unsigned short>(event.firstParameter + g_viewportOffsetX);
        const unsigned short screenY =
            static_cast<unsigned short>((event.firstParameter >> 16) + g_viewportOffsetY);
        const int x = static_cast<short>(screenX);
        const int y = static_cast<short>(screenY);
        unsigned int directions = 0;
        if (x < g_mapScrollBorderWidth)
        {
            directions = ScrollLeft;
        }
        if (x > g_displayWidth - g_mapScrollBorderWidth)
        {
            directions |= ScrollRight;
        }
        if (y < g_mapScrollBorderWidth)
        {
            directions |= ScrollUp;
        }
        if (y > g_displayHeight - g_mapScrollBorderWidth)
        {
            directions |= ScrollDown;
        }

        if (!directions)
        {
            ++g_mapScrollNotificationGeneration;
        }
        if (directions != g_mapScrollDirections)
        {
            g_mapScrollDirections = directions;
            g_packedDirectionAxisBits = screenX | (static_cast<unsigned int>(screenY) << 16);
            if (directions)
            {
                ++g_mapScrollNotificationGeneration;
                g_uiRootWindow->PostNotification(g_mapViewport, ScrollViewport, g_mapScrollNotificationGeneration, 0,
                    g_mapScrollInitialDelay);
                g_mapScrollLastUpdateTime = g_keyboardInput->GetEventStamp();
                g_mapScrollDistanceRemainder = 0;
                return 1;
            }
        }
        return 1;
    }

    if (event.notificationCode == KeyPressed && !g_viewLocked
        && static_cast<CDesktop*>(g_uiRootWindow)->GetFocus() == g_mapViewport)
    {
        const unsigned int direction = GetArrowScrollDirection(event.firstParameter >> 16);
        if (!direction)
        {
            return 1;
        }
        const unsigned int previousDirections = g_mapScrollDirections;
        g_mapScrollDirections |= direction;
        if (!previousDirections)
        {
            ++g_mapScrollNotificationGeneration;
            g_uiRootWindow->PostNotification(g_mapViewport, ScrollViewport, g_mapScrollNotificationGeneration, 0,
                g_mapScrollInitialDelay);
            g_mapScrollLastUpdateTime = g_keyboardInput->GetEventStamp();
        }
    }

    if (event.notificationCode == KeyReleased)
    {
        g_mapScrollDirections &= ~GetArrowScrollDirection(event.firstParameter >> 16);
    }
    return 1;
}

void LoadMapScrollSettings()
{
    int value;
    if (!g_gameplayConfiguration->ReadInteger("Scroll", "ScrollSpeed", &value))
        g_mapScrollSpeed = value;
    if (!g_gameplayConfiguration->ReadInteger("Scroll", "ScrollStepMax", &value))
        g_mapScrollMaximumStep = value;
    if (!g_gameplayConfiguration->ReadInteger("Scroll", "ScrollRefresh", &value))
        g_mapScrollRefreshInterval = value;
    if (!g_gameplayConfiguration->ReadInteger("Scroll", "BorderWidth", &value))
        g_mapScrollBorderWidth = value;
    if (!g_gameplayConfiguration->ReadInteger("Scroll", "ScrollDelay", &value))
        g_mapScrollInitialDelay = value;
    if (g_gameplayConfiguration->ReadInteger("Scroll", "StepAlignment", &value))
        value = g_mapScrollStepAlignment;

    unsigned int alignment = static_cast<unsigned int>(value) & ~(kMinimumAlignment - 1);
    if (alignment < kMinimumAlignment)
        alignment = kMinimumAlignment;
    unsigned int alignedMaximum = (g_mapScrollMaximumStep / alignment) * alignment;
    g_mapScrollStepAlignment = alignment;
    g_mapScrollMaximumStep = stl::max(alignment, alignedMaximum);
}
