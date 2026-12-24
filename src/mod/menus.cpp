// Shows the main menu as large as the window. The game goes on drawing it at 1024 x 768; here that picture is enlarged on its way to
// the window, the room at its sides is filled with a dark, blurred copy of it, and mouse positions are converted back.
#include "menus.h"
#include "scaler.h"

#include "platform/OSWindow.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/Win32.h"
#include "ui/Window.h"

#include "menus.h"
#include "scaler.h"

namespace {
struct MaskedBitmapInfo {               // a bitmap's header and, for 16-bit pictures in 565, the masks of its colours
    BITMAPINFOHEADER header;
    DWORD masks[3];
};
const unsigned short Format565 = 6;     // CBitmap::pixelFormat

OSWindow* mainWindow()
{
    return static_cast<OSWindow*>(g_applicationWindowInterface);
}
}

bool menus::open;

namespace {
struct Layout { int width, height; double zoom; int left, top; };        // the window's inside, and the menu's place in it

Layout layout()
{
    RECT r = {0, 0, 0, 0};
    GetClientRect(static_cast<HWND>(mainWindow()->nativeWindow), &r);
    Layout l = {int(r.right), int(r.bottom), 1, 0, 0};
    double w = double(l.width) / menus::WIDTH, h = double(l.height) / menus::HEIGHT;
    l.zoom = w < h ? w : h;
    if (l.zoom <= 0)
        l.zoom = 1;
    l.left = int((l.width - menus::WIDTH * l.zoom) / 2);
    l.top = int((l.height - menus::HEIGHT * l.zoom) / 2);
    return l;
}

// Whether the main window now shows a scaled menu. Movies and splash screens have a picture as large as the window instead.
bool scaled()
{
    OSWindow* w = mainWindow();
    return menus::open && w && w->nativeWindow && w->backingBitmap && w->backingBitmap->width == menus::WIDTH &&
           w->backingBitmap->height == menus::HEIGHT;
}

int down(double v) { int i = int(v); return i > v ? i - 1 : i; }
int within(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

void toMenu(long& x, long& y)                               // from the window's inside
{
    Layout l = layout();
    x = down((x + 0.5 - l.left) / l.zoom);
    y = down((y + 0.5 - l.top) / l.zoom);
}

// ---------------------------------------------------------------- the picture

unsigned* screen;                                           // the window's inside in 32-bit colour, bottom row last
int room;
int madeWidth, madeHeight;

bool makeRoom(const Layout& l)
{
    if (l.width * l.height > room) {
        // The game does not import these: they are looked up
        typedef LPVOID(WINAPI * Allocate)(LPVOID, SIZE_T, DWORD, DWORD);
        typedef BOOL(WINAPI * Free)(LPVOID, SIZE_T, DWORD);
        HMODULE kernel = LoadLibraryA("kernel32.dll");
        if (screen)
            ((Free)GetProcAddress(kernel, "VirtualFree"))(screen, 0, MEM_RELEASE);
        room = l.width * l.height;
        screen = (unsigned*)((Allocate)GetProcAddress(kernel, "VirtualAlloc"))(0, room * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!screen)
            room = 0;
    }
    bool same = madeWidth == l.width && madeHeight == l.height;
    madeWidth = l.width;
    madeHeight = l.height;
    return !same;
}

// ---- the sides: the whole picture so small that only its colours remain, enlarged to cover the window
const int SMALL_WIDTH = 32, SMALL_HEIGHT = 24, BLOCK = 32;  // 1024 x 768 in blocks of 32
struct Colour { int part[3]; };
Colour shrunk[SMALL_HEIGHT][SMALL_WIDTH];
const int DARK = 115;                                       // of 256

// Whether the colours have changed since the sides were drawn. Small changes do not count: a button that lights up, say.
bool shrink(const scaler::Picture& p, bool always)
{
    const int NOTICED = 6 * 64;
    static Colour now[SMALL_HEIGHT][SMALL_WIDTH];
    bool changed = always;
    static Colour raw[SMALL_HEIGHT][SMALL_WIDTH];
    for (int y = 0; y < SMALL_HEIGHT; ++y)
        for (int x = 0; x < SMALL_WIDTH; ++x) {
            Colour sum = {0, 0, 0};
            for (int dy = 2; dy < BLOCK; dy += 4) {
                const unsigned short* row = (const unsigned short*)(p.first + (y * BLOCK + dy) * p.pitch) + x * BLOCK;
                for (int dx = 2; dx < BLOCK; dx += 4) {
                    sum.part[0] += row[dx] & 31;
                    sum.part[1] += row[dx] >> 5 & 31;
                    sum.part[2] += row[dx] >> 10 & 31;
                }
            }
            for (int c = 0; c < 3; ++c)                     // 64 samples of 0 to 31, to 0 to 255 * 64
                raw[y][x].part[c] = sum.part[c] * 255 / 31;
        }
    for (int y = 0; y < SMALL_HEIGHT; ++y)                  // blurred over 5 x 5 blocks
        for (int x = 0; x < SMALL_WIDTH; ++x)
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        sum += raw[within(y + dy, 0, SMALL_HEIGHT - 1)][within(x + dx, 0, SMALL_WIDTH - 1)].part[c];
                now[y][x].part[c] = sum / 25;
                int difference = now[y][x].part[c] - shrunk[y][x].part[c];
                changed |= difference > NOTICED || difference < -NOTICED;
            }
    if (changed)
        for (int y = 0; y < SMALL_HEIGHT; ++y)
            for (int x = 0; x < SMALL_WIDTH; ++x)
                shrunk[y][x] = now[y][x];
    return changed;
}

void sidesPart(void* what, int part, int parts)
{
    const Layout& l = *(const Layout*)what;
    int menuRight = l.left + int(menus::WIDTH * l.zoom), menuBottom = l.top + int(menus::HEIGHT * l.zoom);
    double w = double(l.width) / menus::WIDTH, h = double(l.height) / menus::HEIGHT, cover = (w > h ? w : h) * BLOCK;
    double startX = (SMALL_WIDTH - l.width / cover) / 2 - 0.5, startY = (SMALL_HEIGHT - l.height / cover) / 2 - 0.5;
    for (int y = l.height * part / parts, end = l.height * (part + 1) / parts; y < end; ++y) {
        int fy = int((startY + 1 + y / cover) * 256), y0 = within((fy >> 8) - 1, 0, SMALL_HEIGHT - 1), y1 = within(fy >> 8, 0, SMALL_HEIGHT - 1);
        fy &= 255;
        unsigned* out = screen + y * l.width;
        bool beside = y >= l.top && y < menuBottom;
        for (int x = 0; x < l.width; ++x) {
            if (beside && x == l.left)
                x = menuRight;
            if (x >= l.width)
                break;
            int fx = int((startX + 1 + x / cover) * 256), x0 = within((fx >> 8) - 1, 0, SMALL_WIDTH - 1), x1 = within(fx >> 8, 0, SMALL_WIDTH - 1);
            fx &= 255;
            int noise = (x * 7 + y * 13 + (x * y & 5)) & 15;                    // hides the steps between so few colours
            unsigned pixel = 0;
            for (int c = 0; c < 3; ++c) {
                int top = shrunk[y0][x0].part[c] * (256 - fx) + shrunk[y0][x1].part[c] * fx;
                int bottom = shrunk[y1][x0].part[c] * (256 - fx) + shrunk[y1][x1].part[c] * fx;
                int v = ((top >> 8) * (256 - fy) + (bottom >> 8) * fy) >> 8;    // 0 to 255 * 64
                v = (v * DARK / 256 + noise * 4) >> 6;
                pixel |= unsigned(v > 255 ? 255 : v) << (8 * c);
            }
            out[x] = pixel;
        }
    }
}

void send(HDC dc, const Layout& l, const scaler::Area& a)
{
    MaskedBitmapInfo info = {{sizeof(BITMAPINFOHEADER), l.width, -(a.bottom - a.top), 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {0, 0, 0}};
    SetDIBitsToDevice(dc, a.left, a.top, a.right - a.left, a.bottom - a.top, a.left, 0, 0, a.bottom - a.top,
                      screen + a.top * l.width, reinterpret_cast<BITMAPINFO*>(&info), DIB_RGB_COLORS);
}

// Puts an area of the menu's picture into the window, or with it all: the sides too.
void present(HDC dc, CBitmap* p, int left, int top, int right, int bottom, bool everything)
{
    Layout l = layout();
    if (l.width < 1 || l.height < 1)
        return;
    everything |= makeRoom(l);
    if (!screen)
        return;
    unsigned char* pixels = static_cast<unsigned char*>(LockMemory(p->pixelsHandle));
    if (!pixels)
        return;
    scaler::Picture source = {pixels + (p->pitch > 0 ? 0 : (1 - p->height) * p->pitch), p->pitch, p->width, p->height};
    scaler::Target target = {(unsigned char*)screen, l.width * 4, true};
    scaler::Area menu = {l.left, l.top, l.left + int(menus::WIDTH * l.zoom), l.top + int(menus::HEIGHT * l.zoom)}, a = menu;
    if (!everything) {
        a.left = within(l.left + down((left - 2) * l.zoom), menu.left, menu.right);
        a.top = within(l.top + down((top - 2) * l.zoom), menu.top, menu.bottom);
        a.right = within(l.left + down((right + 3) * l.zoom) + 1, menu.left, menu.right);
        a.bottom = within(l.top + down((bottom + 3) * l.zoom) + 1, menu.top, menu.bottom);
    }
    scaler::scale(source, -l.left / l.zoom, -l.top / l.zoom, 1 / l.zoom, target, a);
    bool sides = menu.left > 0 || menu.top > 0 || menu.right < l.width || menu.bottom < l.height;
    if (sides && shrink(source, everything)) {
        scaler::onAllCores(sidesPart, &l);
        a.left = a.top = 0;
        a.right = l.width;
        a.bottom = l.height;
    }
    UnlockMemory(p->pixelsHandle);
    if (a.left < a.right && a.top < a.bottom)
        send(dc, l, a);
}
}

// ---------------------------------------------------------------- in place of the game's own functions

// The window procedure of all the game's windows.
LRESULT __stdcall WindowProc(HWND window, unsigned int message, WPARAM wParam, LPARAM lParam)
{
    const unsigned int LastMouseButtonMessage = WM_MBUTTONDBLCLK;       // not the wheel
    OSWindow* self = reinterpret_cast<OSWindow*>(GetWindowLongA(window, 0));
    if (!self)
        return DefWindowProcA(window, message, wParam, lParam);
    if (self == mainWindow() && scaled()) {
        if (message == WM_ERASEBKGND)
            return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint;
            BeginPaint(window, &paint);
            present(paint.hdc, self->backingBitmap, 0, 0, menus::WIDTH - 1, menus::HEIGHT - 1, true);
            EndPaint(window, &paint);
            return 0;
        }
        if (message >= WM_MOUSEFIRST && message <= LastMouseButtonMessage) {
            long x = short(lParam), y = short(lParam >> 16);
            toMenu(x, y);
            lParam = ((x + self->localBounds.left) & 0xffff) | (y + self->localBounds.top) << 16;
        }
    }
    return self->HandleWindowMessage(window, message, wParam, lParam);
}

void OSWindow::ScreenToLocal(Point16* point)          // from the screen to the game's picture
{
    POINT p = {point->x, point->y};
    ScreenToClient(static_cast<HWND>(nativeWindow), &p);
    if (this == mainWindow() && scaled()) {
        toMenu(p.x, p.y);
    } else {
        p.x -= localBounds.left;
        p.y -= localBounds.top;
    }
    point->x = short(p.x);
    point->y = short(p.y);
}

void OSWindow::LocalToScreen(Point16* point)          // and back
{
    POINT p = {point->x, point->y};
    if (this == mainWindow() && scaled()) {
        Layout l = layout();
        p.x = l.left + down((p.x + 0.5) * l.zoom);
        p.y = l.top + down((p.y + 0.5) * l.zoom);
    } else {
        p.x += localBounds.left;
        p.y += localBounds.top;
    }
    ClientToScreen(static_cast<HWND>(nativeWindow), &p);
    point->x = short(p.x);
    point->y = short(p.y);
}

// ---- 16-bit pictures to the screen: Windows turns each pixel into 32 bits on one core as it copies; for large areas that is
// done here, on all cores, by a table Windows itself filled, so every pixel comes out as Windows would have made it.
namespace {
const int SmallestConvertedArea = 64 * 1024;            // pixels: smaller copies are left to Windows
const int ColourCount = 65536;

unsigned int* screenColours[2];                         // a 16-bit pixel as 32 bits, for 555 and for 565 pictures

// The parts of GDI the game itself does not import.
struct Gdi {
    HDC(__stdcall* createCompatibleDC)(HDC);
    HBITMAP(__stdcall* createDIBSection)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD);
    BOOL(__stdcall* deleteDC)(HDC);
    BOOL(__stdcall* flush)();
};

bool loadGdi(Gdi& gdi)
{
    HMODULE module = LoadLibraryA("gdi32.dll");
    if (!module)
        return false;
    gdi.createCompatibleDC = reinterpret_cast<HDC(__stdcall*)(HDC)>(GetProcAddress(module, "CreateCompatibleDC"));
    gdi.createDIBSection = reinterpret_cast<HBITMAP(__stdcall*)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD)>(
        GetProcAddress(module, "CreateDIBSection"));
    gdi.deleteDC = reinterpret_cast<BOOL(__stdcall*)(HDC)>(GetProcAddress(module, "DeleteDC"));
    gdi.flush = reinterpret_cast<BOOL(__stdcall*)()>(GetProcAddress(module, "GdiFlush"));
    return gdi.createCompatibleDC && gdi.createDIBSection && gdi.deleteDC && gdi.flush;
}

// Asks Windows how it shows each of the 65536 values of a 16-bit picture in this format.
unsigned int* screenColoursOf(const MaskedBitmapInfo& format)
{
    unsigned int*& table = screenColours[format.header.biCompression == BI_BITFIELDS];
    if (table)
        return table;
    Gdi gdi;
    if (!loadGdi(gdi))
        return 0;
    const int Side = 256;
    BITMAPINFOHEADER wide = {sizeof(BITMAPINFOHEADER), Side, -Side, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* converted = 0;
    HDC dc = gdi.createCompatibleDC(0);
    HBITMAP section = gdi.createDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&wide), DIB_RGB_COLORS, &converted, 0, 0);
    unsigned short* values = static_cast<unsigned short*>(VirtualAlloc(0, ColourCount * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    unsigned int* filled = static_cast<unsigned int*>(VirtualAlloc(0, ColourCount * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (dc && section && values && filled) {
        for (int v = 0; v < ColourCount; ++v)
            values[v] = static_cast<unsigned short>(v);
        MaskedBitmapInfo source = format;
        source.header.biWidth = Side;
        source.header.biHeight = -Side;
        HGDIOBJ previous = SelectObject(dc, section);
        SetDIBitsToDevice(dc, 0, 0, Side, Side, 0, 0, 0, Side, values, reinterpret_cast<BITMAPINFO*>(&source), DIB_RGB_COLORS);
        gdi.flush();
        for (int v = 0; v < ColourCount; ++v)
            filled[v] = static_cast<unsigned int*>(converted)[v];
        SelectObject(dc, previous);
        table = filled;
        filled = 0;
    }
    if (filled)
        VirtualFree(filled, 0, MEM_RELEASE);
    if (values)
        VirtualFree(values, 0, MEM_RELEASE);
    if (section)
        DeleteObject(section);
    if (dc)
        gdi.deleteDC(dc);
    return table;
}

struct Conversion {
    const unsigned char* firstRow;                      // of the area, in the picture
    int pitch;                                          // bytes from a row of the picture to the one below it on the screen
    int width, height;
    const unsigned int* colours;
    unsigned int* converted;                            // top-down, `width` pixels a row
};

void convertPart(void* what, int part, int parts)
{
    const Conversion& c = *static_cast<const Conversion*>(what);
    for (int y = c.height * part / parts, end = c.height * (part + 1) / parts; y < end; ++y) {
        const unsigned short* in = reinterpret_cast<const unsigned short*>(c.firstRow + y * c.pitch);
        unsigned int* out = c.converted + y * c.width;
        for (int x = 0; x < c.width; ++x)
            out[x] = c.colours[in[x]];
    }
}

unsigned int* convertedPixels;
int convertedCapacity;

// Copies an area of a 16-bit picture to the device by way of 32 bits. False: it was left to Windows.
bool copyConverted(HDC dc, const MaskedBitmapInfo& format, const unsigned char* pixels, const CBitmap* p,
                   int x, int y, int width, int height, int sourceX, int sourceY)
{
    if (width * height < SmallestConvertedArea || p->bitsPerPixel != 16)
        return false;
    const unsigned int* colours = screenColoursOf(format);
    if (!colours)
        return false;
    if (width * height > convertedCapacity) {
        if (convertedPixels)
            VirtualFree(convertedPixels, 0, MEM_RELEASE);
        convertedPixels = static_cast<unsigned int*>(VirtualAlloc(0, width * height * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        convertedCapacity = convertedPixels ? width * height : 0;
        if (!convertedPixels)
            return false;
    }
    // Row `sourceY` from the top of the picture: bottom-up pictures (positive heights in Windows' terms) keep it lower in memory.
    const int bytesPerRow = p->pitch < 0 ? -p->pitch : p->pitch;
    const bool topDown = format.header.biHeight < 0;
    const unsigned char* first = topDown ? pixels + sourceY * bytesPerRow + sourceX * 2
                                         : pixels + (p->height - 1 - sourceY) * bytesPerRow + sourceX * 2;
    Conversion c = {first, topDown ? bytesPerRow : -bytesPerRow, width, height, colours, convertedPixels};
    scaler::onAllCores(convertPart, &c);
    BITMAPINFOHEADER wide = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    SetDIBitsToDevice(dc, x, y, width, height, 0, 0, 0, height, convertedPixels, reinterpret_cast<BITMAPINFO*>(&wide), DIB_RGB_COLORS);
    return true;
}
}

// Copies a part of a picture to a window.
static void copyToWindow(GdiDrawingContext* self, CBitmap* p, short x, short y, short width, short height, short sourceX, short sourceY)
{
    if (sourceX < 0) { width = short(width + sourceX); x = short(x - sourceX); sourceX = 0; }
    if (sourceY < 0) { height = short(height + sourceY); y = short(y - sourceY); sourceY = 0; }
    if (width + sourceX > p->width) width = short(p->width - sourceX);
    if (height + sourceY > p->height) height = short(p->height - sourceY);
    x = short(x + self->originX);
    y = short(y + self->originY);
    if (x < self->clipLeft) { width = short(width + x - self->clipLeft); sourceX = short(sourceX + self->clipLeft - x); x = self->clipLeft; }
    if (y < self->clipTop) { height = short(height + y - self->clipTop); sourceY = short(sourceY + self->clipTop - y); y = self->clipTop; }
    if (width + x - 1 > self->clipRight) width = short(self->clipRight - x + 1);
    if (height + y - 1 > self->clipBottom) height = short(self->clipBottom - y + 1);
    if (width <= 0 || height <= 0)
        return;
    MaskedBitmapInfo info = {{sizeof(BITMAPINFOHEADER), p->width, p->pitch < 0 ? p->height : -p->height, 1, (unsigned short)p->bitsPerPixel,
                              BI_RGB, 0, 0, 0, 0, 0}, {0, 0, 0}};
    if (p->pixelFormat == Format565) {
        info.header.biCompression = BI_BITFIELDS;
        info.masks[0] = 0xf800;
        info.masks[1] = 0x7e0;
        info.masks[2] = 0x1f;
    }
    if (unsigned char* pixels = static_cast<unsigned char*>(LockMemory(p->pixelsHandle))) {
        if (!copyConverted(static_cast<HDC>(self->deviceContext), info, pixels, p, x, y, width, height, sourceX, sourceY))
            SetDIBitsToDevice(static_cast<HDC>(self->deviceContext), x, y, width, height, sourceX, p->height - sourceY - height, 0, p->height, pixels,
                          reinterpret_cast<BITMAPINFO*>(&info), DIB_RGB_COLORS);
        UnlockMemory(p->pixelsHandle);
    }
}

// Coordinates and sizes are 16-bit: the callers pass them with junk in the upper half.
void GdiDrawingContext::DrawBitmapRegion(CBitmap* p, int x, int y, int width, int height, int sourceX, int sourceY,
                                         unsigned int unusedOptions, unsigned int unusedTransparentColor)
{
    if (!deviceContext || !p->pixelsHandle)
        return;
    if (scaled() && p == mainWindow()->backingBitmap)
        present(static_cast<HDC>(deviceContext), p, short(sourceX), short(sourceY), short(sourceX) + short(width) - 1, short(sourceY) + short(height) - 1, false);
    else
        copyToWindow(this, p, short(x), short(y), short(width), short(height), short(sourceX), short(sourceY));
}

// Where the program runs the main menu (in RunApplication).
extern "C" int __cdecl RunPlacedMainMenu(TVXBasicGameSettings** destination)
{
    menus::open = true;
    menus::place();
    bool result = RunMainMenu(destination);
    menus::open = false;
    if (result)
        menus::place();
    return result;
}
