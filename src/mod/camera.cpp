// The camera over the map. The game drew the map straight onto the screen's picture, always 1:1 and moved in steps of 16 pixels.
// Now the map is drawn into a picture of its own (`map`), a little larger than what can be seen, and that is copied or scaled to a
// picture as large as the view (`shown`) at any position and zoom, once per refresh of the monitor. The map's viewport, which the
// rest of the game goes by, is the part in `map`; mouse positions are converted to it. Texts and portraits that belong to the
// screen rather than the map ("pinned") are left out of `map` and drawn 1:1 on `shown`.
#include "camera.h"
#include "formation_orders.h"
#include "scaler.h"

#include "base/Geometry.h"
#include "editor/MapEditorGame.h"
#include "editor/ToolWindow.h"
#include "game/GlobalSpells.h"
#include "game/PlayerScripts.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/Win32.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/GlobalSpellsVisible.h"
#include "ui/InfoBar.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/StatusVisible.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/DecorObject.h"
#include "world/MapObject.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

unsigned scrollDirections();            // scrolling.cpp

namespace {
enum { Left, Top, Right, Bottom };                          // CWindow::bounds

const unsigned int MouseMoved = 0x101;
const unsigned int SuppressMapRedrawFlag = 0x400;           // of the desktop: nothing is to be drawn now
const int TerrainProjectionScale = 181;                     // the view is tilted: world rows times 181/256
const int TerrainProjectionShift = 8;
const int ScreenMapVerticalOffset = 80;
const short Format555 = 3;
const int BottomUp = 1;

const double SMALLEST = 0.5, LARGEST = 2.5, NOTCH = 1.125;  // zoom, and what one click of the wheel does
const double START = 0.045, STOP = 0.07, ZOOM = 0.07, GLIDE = 0.09;     // seconds to do most of a change
const int MARGIN = 2;                                       // map pixels needed around those shown, to scale the edges
const int MOST_AREAS = 24, MOST_PINNED = 32;

int smaller(int a, int b) { return a < b ? a : b; }
int larger(int a, int b) { return a > b ? a : b; }
int down(double v) { int i = int(v); return i > v ? i - 1 : i; }
int up(double v) { return -down(-v); }
double size(double v) { return v < 0 ? -v : v; }
double within(double v, double low, double high) { return v < low || high < low ? low : v > high ? high : v; }
int width(const Rect32& r) { return r.right - r.left + 1; }
int height(const Rect32& r) { return r.bottom - r.top + 1; }
bool same(const Rect32& a, const Rect32& b) { return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom; }
bool empty(const Rect32& r) { return r.left > r.right || r.top > r.bottom; }
Rect32 common(const Rect32& a, const Rect32& b)
{
    return Rect32(larger(a.left, b.left), larger(a.top, b.top), smaller(a.right, b.right), smaller(a.bottom, b.bottom));
}
Rect32 moved(const Rect32& r, int dx, int dy)
{
    return Rect32(r.left + dx, r.top + dy, r.right + dx, r.bottom + dy);
}
Rect16 short16(const Rect32& r)
{
    Rect16 s = {short(r.left), short(r.top), short(r.right), short(r.bottom)};
    return s;
}
unsigned int packed(const Point16& p) { return *reinterpret_cast<const unsigned int*>(&p); }     // y in the high half

// ---------------------------------------------------------------- time

typedef int(__stdcall* Query)(__int64*);
Query queryCounter;
long(__stdcall* waitForRefresh)();
__int64 ticksPerSecond, before;

double secondsSinceLast()
{
    if (!queryCounter) {
        HMODULE kernel = LoadLibraryA("kernel32.dll");
        queryCounter = (Query)GetProcAddress(kernel, "QueryPerformanceCounter");
        ((Query)GetProcAddress(kernel, "QueryPerformanceFrequency"))(&ticksPerSecond);
        if (HMODULE composer = LoadLibraryA("dwmapi.dll"))
            waitForRefresh = (long(__stdcall*)())GetProcAddress(composer, "DwmFlush");
    }
    __int64 now;
    queryCounter(&now);
    double passed = double(now - before) / double(ticksPerSecond);
    before = now;
    return within(passed, 0, 0.1);
}

// The part of a change to do in this time, so that it starts fast and ends gently.
double part(double seconds, double most) { return seconds / (seconds + most); }

// ---------------------------------------------------------------- pictures

struct Sheet {                                              // a picture and the means to draw on it
    CBitmap* bitmap;
    CMemoryDC* canvas;

    bool fit(int w, int h)
    {
        if (canvas && bitmap->width == w && bitmap->height == h)
            return true;
        delete canvas;
        canvas = 0;
        if (!bitmap)
            bitmap = new CBitmap;
        if (bitmap->Create(w, h, Format555, nullptr, BottomUp, 0))
            return false;
        canvas = new CMemoryDC(bitmap);
        return true;
    }
    unsigned char* row(int y) const
    {
        return canvas->pixels + bitmap->pitch * (bitmap->pitch > 0 ? y : y - bitmap->height + 1);
    }
};
Sheet map, shown;               // `map` has spare rows on top: MapView::SetViewport moves its contents as if the view began that far down
Sheet marked, markedShown;      // the same with a mouse mode's marks on it

// ---------------------------------------------------------------- state

MapViewportWindow* view;
Rect32 known;                   // the viewport as last set here
double x, y;                    // the map's pixel in the view's corner
double zoom = 1, wantedZoom = 1;
int level;
double speedX, speedY;
bool gliding;
double glideX, glideY;          // where the middle of the view is going
unsigned directions;
bool fresh;                     // `shown` has yet to be made
double shownX, shownY, shownZoom;
Point16 mouse;                  // in the view
bool dragging, dragged, modeChanged;

struct Pinned { Rect32 place, inMap; };
// Rect32 has a constructor, and an array of it here would need a static constructor, which nothing would run: plain storage instead.
__declspec(align(4)) unsigned char pinnedStorage[MOST_PINNED * sizeof(Pinned)];
Pinned* const pinned = reinterpret_cast<Pinned*>(pinnedStorage);
int pinnedCount;

int viewWidth() { return view->bounds[Right] - view->bounds[Left] + 1; }
int viewHeight() { return view->bounds[Bottom] - view->bounds[Top] + 1; }
Rect32 wholeView()
{
    return Rect32(0, 0, viewWidth() - 1, viewHeight() - 1);
}

double smallestZoom()
{
    const Rect32& b = view->mapView->projectedMapBounds;
    double z = SMALLEST, w = double(viewWidth()) / width(b), h = double(viewHeight()) / height(b);
    if (z < w) z = w;
    return z < h ? h : z;
}

double zoomOf(int notches)
{
    double z = 1;
    for (; notches > 0; --notches) z *= NOTCH;
    for (; notches < 0; ++notches) z /= NOTCH;
    return z;
}

void keepOnMap()
{
    const Rect32& b = view->mapView->projectedMapBounds;
    x = within(x, b.left, b.right + 1 - viewWidth() / zoom);
    y = within(y, b.top, b.bottom + 1 - viewHeight() / zoom);
}

void centre(double cx, double cy)
{
    x = cx - viewWidth() / zoom / 2;
    y = cy - viewHeight() / zoom / 2;
}

bool ready() { return view && view == g_mapViewport && !fresh; }

// ---------------------------------------------------------------- pinned objects

const void* virtualTableOf(const CVXVisible* o) { return *reinterpret_cast<const void* const*>(o); }

bool isPinned(const CVXVisible* o)
{
    const void* v = virtualTableOf(o);
    return v == kConsoleTextLineVirtualTable || v == kViewDarkeningOverlayVirtualTable || v == kGlobalSpellsVisibleVirtualTable ||
           v == kScoreVisibleVirtualTable || v == kStatusVisibleVirtualTable || v == kInfoBarPanelVirtualTable;
}

bool isPinnedNode(const VisibleSortNode* node) { return isPinned(node->owner); }

// From an object's place on the map, which the game keeps in step with the viewport, to its place in the view.
Point32 pinnedOffset(const CVXVisible* o)
{
    const Rect32& v = view->mapView->viewport;
    Point32 p(-v.left, -v.top);
    const void* type = virtualTableOf(o);
    if (type == kInfoBarPanelVirtualTable) {      // a group's portrait keeps its own place in the view: the game moves it only now and then
        const InfoBarPanel* panel = static_cast<const InfoBarPanel*>(o);
        return Point32(panel->localBounds.left - panel->viewBounds.left, panel->localBounds.top - panel->viewBounds.top);
    }
    if (type == kGlobalSpellsVisibleVirtualTable || type == kScoreVisibleVirtualTable || type == kStatusVisibleVirtualTable)  // on the right
        p.x = viewWidth() - 1 - v.right;
    if (type == kScoreVisibleVirtualTable)                                                                    // at the bottom
        p.y = viewHeight() - 1 - v.bottom;
    return p;
}

void findPinned()
{
    pinnedCount = 0;
    MapView* m = view->mapView;
    for (unsigned i = 0; i < m->zBinCount; ++i)
        for (VisibleSortNode* n = m->zBinLists[i]->head; n; n = n->next)
            if (isPinned(n->owner) && !empty(n->owner->viewBounds) && pinnedCount < MOST_PINNED) {
                Pinned& p = pinned[pinnedCount++];
                Point32 o = pinnedOffset(n->owner);
                p.inMap = n->owner->viewBounds;
                p.place = common(moved(p.inMap, o.x, o.y), wholeView());
            }
}

void drawPinned(CMemoryDC* canvas, const Rect32& area)
{
    MapView* m = view->mapView;
    for (unsigned i = 0; i < m->zBinCount; ++i)
        for (VisibleSortNode* n = m->zBinLists[i]->head; n; n = n->next) {
            if (!isPinned(n->owner))
                continue;
            Point32 o = pinnedOffset(n->owner);
            Rect16 old, clip = short16(moved(area, -o.x, -o.y));
            canvas->OffsetOrigin(o.x, o.y);
            canvas->GetClipRect(&old);
            canvas->SetClipRect(&clip);
            n->owner->Draw(canvas, reinterpret_cast<int>(n));
            canvas->SetClipRect(&old);
            canvas->OffsetOrigin(-o.x, -o.y);
        }
}

// ---------------------------------------------------------------- the map's picture

void setVisible(const Rect32& r, CBitmap* contents)
{
    view->mapView->SetViewport(r, contents);
    known = view->mapView->viewport;
}

// Makes `map` cover what the view shows.
void cover(bool contentsLost)
{
    const Rect32& b = view->mapView->projectedMapBounds;
    double z = zoom, seenWidth = viewWidth() / zoom, seenHeight = viewHeight() / zoom;
    if (wantedZoom < zoom)                                  // zooming out: with room for more clicks of the wheel
        z = larger(int(smallestZoom() * 1000), int(wantedZoom / (NOTCH * NOTCH * NOTCH) * 1000)) / 1000.0;
    int w = smaller(width(b), (up(viewWidth() / z) + 15) & ~3), h = smaller(height(b), up(viewHeight() / z) + 8);
    Rect32 v = known;
    bool resized = contentsLost || !map.canvas || w > width(v) || h > height(v);
    if (!resized && zoom == wantedZoom && (w != width(v) || h != height(v)))
        resized = true;                                     // smaller again, once zooming has ended
    if (!resized) {
        w = width(v);
        h = height(v);
        if (v.left <= larger(b.left, down(x) - MARGIN) && v.right >= smaller(b.right, up(x + seenWidth) + MARGIN) &&
            v.top <= larger(b.top, down(y) - MARGIN) && v.bottom >= smaller(b.bottom, up(y + seenHeight) + MARGIN))
            return;
    }
    v.left = down(x - (w - seenWidth) / 2) & ~3;
    v.top = down(y - (h - seenHeight) / 2);
    v.left = larger(b.left, smaller(v.left, b.right + 1 - w));
    v.top = larger(b.top, smaller(v.top, b.bottom + 1 - h));
    v.right = v.left + w - 1;
    v.bottom = v.top + h - 1;
    if (resized)
        map.fit(w, h + view->bounds[Top]);
    setVisible(v, resized || empty(common(v, known)) ? 0 : map.bitmap);
}

// The part of the view that shows an area of the map.
Rect32 placeOf(const Rect32& r)
{
    Rect32 p(down((r.left - MARGIN - x) * zoom), down((r.top - MARGIN - y) * zoom),
             up((r.right + 1 + MARGIN - x) * zoom), up((r.bottom + 1 + MARGIN - y) * zoom));
    return common(p, wholeView());
}

void show(const Sheet& from, const Sheet& to, const Rect32& r)
{
    if (empty(r))
        return;
    const Rect32& v = view->mapView->viewport;
    scaler::Picture source = {from.row(view->bounds[Top]), from.bitmap->pitch, width(v), height(v)};
    scaler::Target target = {to.row(0), to.bitmap->pitch, false};
    scaler::Area area = {r.left, r.top, r.right + 1, r.bottom + 1};
    scaler::scale(source, x - v.left, y - v.top, 1 / zoom, target, area);
}

// Moves the picture in `shown` as the view has moved: by (dx, dy) whole pixels of the screen. What comes into view at the edges
// is still to be drawn, and so are EDGE more pixels: they were scaled from what lay beyond the map's picture.
const int EDGE = 4;

void shiftShown(int dx, int dy)
{
    int w = viewWidth() - (dx < 0 ? -dx : dx), h = viewHeight() - (dy < 0 ? -dy : dy);
    Move16BitSurfaceRectangle(shown.bitmap, larger(dx, 0), larger(dy, 0), larger(-dx, 0), larger(-dy, 0), w, h);
    const Rect32 all = wholeView();
    if (dx > 0)
        show(map, shown, Rect32(all.right + 1 - dx - EDGE, all.top, all.right, all.bottom));
    else if (dx < 0)
        show(map, shown, Rect32(all.left, all.top, -dx - 1 + EDGE, all.bottom));
    if (dy > 0)
        show(map, shown, Rect32(all.left, all.bottom + 1 - dy - EDGE, all.right, all.bottom));
    else if (dy < 0)
        show(map, shown, Rect32(all.left, all.top, all.right, -dy - 1 + EDGE));
    for (int i = 0; i < pinnedCount; ++i)                   // what was under the texts and portraits, moved with the rest
        show(map, shown, common(moved(pinned[i].place, -dx, -dy), all));
}

// By how many whole pixels of the screen the view has moved since it was last shown, if it moved that way and the picture shown
// can be moved with it rather than scaled again.
bool movedByWholePixels(int& dx, int& dy)
{
    if (zoom != shownZoom || zoom != wantedZoom)
        return false;
    const double exactX = (x - shownX) * zoom, exactY = (y - shownY) * zoom;
    dx = down(exactX + 0.5);
    dy = down(exactY + 0.5);
    return size(exactX - dx) < 1e-4 && size(exactY - dy) < 1e-4 && size(dx) * 2 < viewWidth() && size(dy) * 2 < viewHeight();
}

// Puts an area of a picture as large as the view where it belongs on the screen.
void put(const Sheet& from, CMemoryDC* target, const Rect32& r)
{
    int dx = view->bounds[Left] + target->originX, dy = view->bounds[Top] + target->originY;
    Rect32 clip(target->clipLeft, target->clipTop, target->clipRight, target->clipBottom);
    Rect32 to = common(moved(common(r, wholeView()), dx, dy), clip);
    if (empty(to))
        return;
    const CBitmap* p = target->bitmap;
    scaler::Picture source = {from.row(0), from.bitmap->pitch, from.bitmap->width, from.bitmap->height};
    scaler::Target screen = {target->pixels + p->pitch * (p->pitch > 0 ? 0 : 1 - p->height), p->pitch, false};
    scaler::Area area = {to.left, to.top, to.right + 1, to.bottom + 1};
    scaler::scale(source, -dx, -dy, 1, screen, area);
}

// Draws what has changed on the map into `map`. Returns how many areas that were, more than MOST_AREAS for everything.
int drawMap(Rect32* areas)
{
    const unsigned ROOM = 512;
    static Rect32 changed[ROOM];
    MapView* m = view->mapView;
    int count = 0;
    view->InvalidateTranslucentUnitList();
    unsigned n = m->ExtractDirtyRectangles(changed, ROOM);
    for (int i = 0; i < 3; ++i)
        n = CoalesceAdjacentRectangles(changed, n);
    for (unsigned i = 0; i < n; ++i)
        m->InvalidateRectangle(&changed[i]);
    {
        stl::vector<VisibleSortNode*> objects;               // what MapView::CollectRedrawObjects lists: the objects' places in its bins
        m->CollectRedrawObjects(&objects, 0);
        objects.erase(stl::remove_if(objects.begin(), objects.end(), isPinnedNode), objects.end());

        int dx = -m->viewport.left, dy = view->bounds[Top] - m->viewport.top;
        map.canvas->OffsetOrigin(dx, dy);
        while ((n = m->ExtractDirtyRectangles(changed, ROOM)) != 0)
            for (unsigned i = 0; i < n; ++i) {
                m->DrawRegion(map.canvas, &changed[i], &objects);
                if (count < MOST_AREAS)
                    areas[count] = changed[i];
                ++count;
            }
        map.canvas->OffsetOrigin(-dx, -dy);
        m->viewportPresentationPending = 0;
    }
    view->RefreshViewport();
    return count;
}

// ---------------------------------------------------------------- movement

void lookAt(double cx, double cy)
{
    double dx = cx - (x + viewWidth() / zoom / 2), dy = cy - (y + viewHeight() / zoom / 2);
    speedX = speedY = 0;
    gliding = size(dx) < viewWidth() / zoom && size(dy) < viewHeight() / zoom;
    if (gliding) {
        glideX = cx;
        glideY = cy;
    } else {
        centre(cx, cy);
    }
}

void followUnit()
{
    CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(g_followedUnitId));
    if (IsNullOrDead(unit))
        return;
    Point32 p;
    unit->GetInterpolatedPosition(&p);
    const Rect32& b = g_world->bounds;
    p.x = larger(b.left, smaller(b.right, p.x));
    p.y = larger(b.top, smaller(b.bottom, p.y));
    int hill = g_world->SampleHeight(&p);
    lookAt(p.x, ((p.y * TerrainProjectionScale) >> TerrainProjectionShift) - hill);
}

void approach(double& speed, double wanted, double seconds)
{
    speed += (wanted - speed) * part(seconds, wanted == 0 ? STOP : START);
    if (wanted == 0 && size(speed) < 12)
        speed = 0;
}

bool moving() { return gliding || speedX != 0 || speedY != 0 || directions || zoom != wantedZoom; }

void move(double seconds)
{
    bool locked = g_viewLocked != 0;
    if (directions && !locked)
        locked = g_zoomMap->IsVisible();
    unsigned d = locked ? 0 : directions;
    double fast = g_mapScrollMinimumSpeed + double(g_mapScrollMaximumSpeed - g_mapScrollMinimumSpeed) * g_mapScrollSpeedPercent / 100;
    approach(speedX, d & camera::LEFT ? -fast : d & camera::RIGHT ? fast : 0, seconds);
    approach(speedY, d & camera::UP ? -fast : d & camera::DOWN ? fast : 0, seconds);
    if (d)
        gliding = false;
    x += speedX * seconds / zoom;                           // as fast across the screen at any zoom
    y += speedY * seconds / zoom;

    if (gliding) {
        const Rect32& b = view->mapView->projectedMapBounds;                  // as near to the place as the map's edge allows
        double toX = within(glideX - viewWidth() / zoom / 2, b.left, b.right + 1 - viewWidth() / zoom);
        double toY = within(glideY - viewHeight() / zoom / 2, b.top, b.bottom + 1 - viewHeight() / zoom);
        double p = part(seconds, GLIDE);
        if (size(toX - x) < 0.5 && size(toY - y) < 0.5) {
            p = 1;
            gliding = false;
        }
        x += (toX - x) * p;
        y += (toY - y) * p;
    }
    if (zoom != wantedZoom) {                               // the place under the mouse stays where it is
        double mx = within(mouse.x, 0, viewWidth()), my = within(mouse.y, 0, viewHeight());
        double atX = x + mx / zoom, atY = y + my / zoom;
        zoom += (wantedZoom - zoom) * part(seconds, ZOOM);
        if (size(zoom / wantedZoom - 1) < 0.002)
            zoom = wantedZoom;
        x = atX - mx / zoom;
        y = atY - my / zoom;
    }
    keepOnMap();
}

// ---------------------------------------------------------------- the mouse

// A position in the view as one in the viewport.
Point32 inVisible(int px, int py, bool withPinned)
{
    const Rect32& v = view->mapView->viewport;
    if (withPinned)
        for (int i = pinnedCount; i--;) {
            const Rect32& r = pinned[i].place;
            if (px >= r.left && px <= r.right && py >= r.top && py <= r.bottom) {
                return Point32(pinned[i].inMap.left - known.left + px - r.left, pinned[i].inMap.top - known.top + py - r.top);
            }
        }
    return Point32(larger(0, smaller(width(v) - 1, down(shownX + (px + 0.5) / shownZoom) - v.left)),
                   larger(0, smaller(height(v) - 1, down(shownY + (py + 0.5) / shownZoom) - v.top)));
}

// Tells the game that the mouse is over something else, though it has not moved.
void mapMovedUnderMouse()
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    if (desktop->mouseCapture || !desktop->hoveredWindow ||
        (desktop->hoveredWindow != view && desktop->hoveredWindow != g_currentEditorTool))
        return;
    if (g_currentEditorTool) {
        Point16 p(short(mouse.x + view->bounds[Left]), short(mouse.y + view->bounds[Top]));
        g_currentEditorTool->HandleInputMessage(MouseMoved, reinterpret_cast<unsigned int>(&p));
    } else if (g_userInput) {
        g_userInput->HandleMapInputMessage(MouseMoved, packed(mouse), 0);
    }
}

// ---------------------------------------------------------------- a frame

void invalidate(const Rect32& r)                              // an area of the view, to be put on the screen
{
    if (empty(r))
        return;
    Rect16 s = short16(moved(r, view->bounds[Left], view->bounds[Top]));
    view->Invalidate(&s, 1);
}

// Brings `shown` up to date. Returns whether anything changed.
bool frame(MapViewportWindow* v)
{
    if (view != v) {
        camera::forget();
        view = v;
        fresh = true;
    }
    MapView* m = v->mapView;
    bool outside = fresh || !same(m->viewport, known);       // the game moved the view itself: to a place on the small map, for instance
    if (outside) {
        double cx = (m->viewport.left + m->viewport.right + 1) / 2.0, cy = (m->viewport.top + m->viewport.bottom + 1) / 2.0;
        if (fresh)
            centre(cx, cy);
        else
            lookAt(cx, cy);
    }
    followUnit();

    directions = scrollDirections();
    bool wasMoving = moving();
    if (wasMoving && waitForRefresh)
        waitForRefresh();
    double seconds = secondsSinceLast(), least = smallestZoom();
    wantedZoom = wantedZoom < least ? least : wantedZoom;
    zoom = zoom < least ? least : zoom;
    move(wasMoving ? seconds : 0);

    const double exactX = x, exactY = y;
    if (zoom == wantedZoom) {                               // whole pixels of the screen, so that nothing shimmers
        x = down(x * zoom + 0.5) / zoom;
        y = down(y * zoom + 0.5) / zoom;
    }
    cover(outside);

    Rect32 areas[MOST_AREAS];
    int count = 0;
    bool pending = m->hasDirtyRegions != 0;
    if (pending) {
        ++v->viewportState;
        count = drawMap(areas);
    }
    bool newSize = !shown.canvas || shown.bitmap->width != viewWidth() || shown.bitmap->height != viewHeight();
    if (newSize)
        shown.fit(viewWidth(), viewHeight());
    bool newPlace = x != shownX || y != shownY || zoom != shownZoom;
    int dx = 0, dy = 0;
    bool shift = newPlace && !fresh && !newSize && count <= MOST_AREAS && movedByWholePixels(dx, dy);
    bool all = fresh || newSize || (newPlace && !shift) || count > MOST_AREAS;
    bool marksChanged = g_currentEditorTool && (modeChanged || pending);
    modeChanged = false;
    if (all) {
        show(map, shown, wholeView());
        findPinned();
    } else if (pending || shift) {
        if (shift)
            shiftShown(dx, dy);
        for (int i = 0; i < count; ++i) {
            areas[i] = placeOf(areas[i]);
            show(map, shown, areas[i]);
            invalidate(areas[i]);
        }
        for (int i = 0; i < pinnedCount; ++i) {             // what is under the texts and portraits, where they were and are
            show(map, shown, pinned[i].place);
            invalidate(pinned[i].place);
        }
        findPinned();
        for (int i = 0; i < pinnedCount; ++i) {
            show(map, shown, pinned[i].place);
            invalidate(pinned[i].place);
        }
    }
    if (all || pending || shift)
        drawPinned(shown.canvas, wholeView());
    if (all || shift || marksChanged)
        invalidate(wholeView());
    shownX = x;
    shownY = y;
    shownZoom = zoom;
    if (moving()) {
        x = exactX;
        y = exactY;
    }
    bool first = fresh;
    fresh = false;
    if (newPlace && !first)
        mapMovedUnderMouse();
    return all || pending;
}
}

namespace camera {
// The view, or the window of a mouse mode that covers it, if it is what the mouse is over. Otherwise 0.
static CWindow* mapUnder(const Point16& at)
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    if (!ready() || desktop->modalWindow)
        return 0;
    int cursor = 0;
    CWindow* under = desktop->FindWindowAtPoint(&at, &cursor);
    return under == view || under == g_currentEditorTool ? under : 0;
}

bool mouseEvent(unsigned event, short screenX, short screenY)
{
    const unsigned MIDDLE_DOWN = 0x131, MIDDLE_UP = 0x132;
    const int MIDDLE_BUTTON = 4;
    if (event != MouseMoved && event != MIDDLE_DOWN && event != MIDDLE_UP)
        return false;
    Point16 position(screenX, screenY);
    if (event == MIDDLE_DOWN) {
        if (g_viewLocked || !mapUnder(position))
            return false;
        dragging = true;
        dragged = false;
        mouse.x = short(screenX - view->bounds[Left]);
        mouse.y = short(screenY - view->bounds[Top]);
        return true;                                        // the game hears of it later, if it turns out to be a click
    }
    if (!dragging)
        return false;
    if (event == MouseMoved && GetKeyState(MIDDLE_BUTTON) >= 0) { // let go outside the window
        dragging = false;
        return false;
    }
    Point16 at(short(screenX - view->bounds[Left]), short(screenY - view->bounds[Top]));
    if (at.x != mouse.x || at.y != mouse.y) {
        dragged = true;
        gliding = false;
        x += (mouse.x - at.x) / zoom;
        y += (mouse.y - at.y) / zoom;
        keepOnMap();
        mouse = at;
    }
    if (event == MIDDLE_UP) {
        dragging = false;
        if (!dragged) {
            if (CWindow* under = mapUnder(position))
                under->HandleInputMessage(MIDDLE_DOWN, &position);
            return false;
        }
    }
    return true;
}

bool wheel(int notches)
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    const Point16& at = *reinterpret_cast<const Point16*>(desktop->mousePosition);
    if (!mapUnder(at))
        return false;
    mouse.x = short(at.x - view->bounds[Left]);
    mouse.y = short(at.y - view->bounds[Top]);
    int next = level + notches;
    double least = smallestZoom();
    while (next < level && zoomOf(next + 1) <= least)
        ++next;
    while (next > level && zoomOf(next) > LARGEST)
        --next;
    level = next;
    wantedZoom = zoomOf(level);
    if (wantedZoom < least)
        wantedZoom = least;
    gliding = false;
    return true;
}

void forget()
{
    view = 0;
    level = 0;
    zoom = wantedZoom = 1;
    speedX = speedY = 0;
    directions = 0;
    gliding = dragging = false;
    pinnedCount = 0;
}
}

// ---------------------------------------------------------------- in place of the game's own functions

// The view's turn in the main loop.
bool MapViewportWindow::UpdateMapViewportRedraw()
{
    ++viewportUpdateState;
    if (g_uiRootWindow->HasFlags(SuppressMapRedrawFlag))
        return mapView->hasDirtyRegions != 0;
    return frame(this);
}

// Draws a part of the view, below everything else on the screen.
void MapViewportWindow::Draw(void* renderer, Rect16* area)
{
    CMemoryDC* target = static_cast<CMemoryDC*>(renderer);
    if (g_blackFillPending) {
        target->FillRect(area, 0);
        g_blackFillPending = 0;
        return;
    }
    if (this != view || fresh || !shown.canvas)
        frame(this);
    Rect32 r(area->left - bounds[Left], area->top - bounds[Top], area->right - bounds[Left], area->bottom - bounds[Top]);
    put(shown, target, r);
}

// Draws the marks of an editor tool (the outline of a new building, for instance) over the map.
void CVXToolWnd::Draw(void* renderer, Rect16* unusedBounds)
{
    CMemoryDC* target = static_cast<CMemoryDC*>(renderer);
    if (!ready())
        return;
    if (shownZoom == 1) {
        int dx = view->bounds[Left] - down(shownX), dy = view->bounds[Top] - down(shownY);
        target->OffsetOrigin(dx, dy);
        DrawToolOverlay(target);
        target->OffsetOrigin(-dx, -dy);
        return;
    }
    // on a copy of the map, which is then scaled like the map
    Rect16 clip;
    target->GetClipRect(&clip);
    Rect32 area(clip.left - view->bounds[Left], clip.top - view->bounds[Top], clip.right - view->bounds[Left], clip.bottom - view->bounds[Top]);
    area = common(area, wholeView());
    if (empty(area) || !marked.fit(map.bitmap->width, map.bitmap->height) || !markedShown.fit(viewWidth(), viewHeight()))
        return;
    scaler::Picture source = {map.row(0), map.bitmap->pitch, map.bitmap->width, map.bitmap->height};
    scaler::Target copy = {marked.row(0), marked.bitmap->pitch, false};
    scaler::Area everything = {0, 0, map.bitmap->width, map.bitmap->height};
    scaler::scale(source, 0, 0, 1, copy, everything);
    const Rect32& v = view->mapView->viewport;
    int dx = -v.left, dy = view->bounds[Top] - v.top;
    marked.canvas->OffsetOrigin(dx, dy);
    DrawToolOverlay(marked.canvas);
    marked.canvas->OffsetOrigin(-dx, -dy);
    const double nowX = x, nowY = y, nowZoom = zoom;
    x = shownX;
    y = shownY;
    zoom = shownZoom;
    show(marked, markedShown, area);
    x = nowX;
    y = nowY;
    zoom = nowZoom;
    drawPinned(markedShown.canvas, area);
    put(markedShown, target, area);
}

// A mouse event over the map.
void MapViewportWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* position = reinterpret_cast<const Point16*>(argument);
    Point16 at(short(position->x - bounds[Left]), short(position->y - bounds[Top]));
    if (this == view)
        mouse = at;
    Point16 relative = at;
    if (InfoBarManager* infoBar = GetInfoBarManager())
        if (!infoBar->DispatchPanelMouseEvent(message, reinterpret_cast<int*>(&relative)))
            return;
    if (formationOrders::handleMapMessage(message, packed(relative)))   // a right-drag aims a move order instead
        return;
    if (g_userInput)                                        // it finds the place on the map with MapView::ViewToProjectedMapPoint
        g_userInput->HandleMapInputMessage(message, packed(relative), 0);
}

// A position on the screen as one on the map.
void MapView::ScreenToProjectedMapPoint(Point32* result, int screenX, int screenY)
{
    screenX = larger(g_mapInputLeft, smaller(g_mapInputRight, screenX));
    screenY = larger(g_mapInputTop, smaller(g_mapInputBottom, screenY));
    modeChanged = true;
    Point32 p(screenX, screenY - ScreenMapVerticalOffset);
    if (ready()) {
        mouse.x = short(screenX - view->bounds[Left]);
        mouse.y = short(screenY - view->bounds[Top]);
        p = inVisible(mouse.x, mouse.y, false);
    }
    result->x = p.x + viewport.left;
    result->y = p.y + viewport.top;
}

// A position in the view as one on the map.
Point32 MapView::ViewToProjectedMapPoint(int viewX, int viewY)
{
    Point32 p(viewX, viewY);
    if (ready())
        p = inVisible(viewX, viewY, true);
    return Point32(p.x + viewport.left, p.y + viewport.top);
}

// The texts at the right of the view, drawn on the large map instead: `corner` is where the view would begin.
static Point32 pinnedPlace(const CVXVisible* text, const Point32& corner)
{
    const Rect32& v = g_mapView->viewport;
    Point32 p(corner.x + text->x - v.left, corner.y + text->y - v.top);
    if (ready()) {
        Point32 o = pinnedOffset(text);
        p.x = corner.x + text->x + o.x;
        p.y = corner.y + text->y + o.y;
    }
    return p;
}
void CVXGlobalSpells::DrawZoomMap(void* surface, Point32 corner)
{
    Point32 p = pinnedPlace(visible, corner);
    visible->DrawSpellEntries(surface, &p);
}
void CVXTeamStatus::DrawZoomMapStatusOverlay(void* surface, Point32 corner)
{
    Point32 p = pinnedPlace(statusDisplay, corner);
    statusDisplay->DrawStatusText(surface, &p);
}
void CVXTeamStatus::DrawZoomMapScoreOverlay(void* surface, Point32 corner)
{
    Point32 p = pinnedPlace(scoreDisplay, corner);
    scoreDisplay->DrawScores(surface, &p);
}

// Takes the view and its texts away.
void CVXBasicGame::DestroyGameInterface()
{
    camera::forget();
    DestroyZoomMap();
    delete g_performanceStatisticsTextLine;
    g_performanceStatisticsTextLine = nullptr;
    delete g_mapViewport;
    g_mapViewport = nullptr;
    delete helpText;
    helpText = nullptr;
}
