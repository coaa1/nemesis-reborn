// The game's own display functions, on top of display.cpp.
#include "platform/NativeWindowPlatform.h"
#include "platform/OSWindow.h"

#include "app/Application.h"
#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "game/GameOptions.h"
#include "graphics/Cursor.h"
#include "platform/CRuntime.h"
#include "platform/DisplayResolution.h"
#include "platform/WindowEventDispatcher.h"
#include "platform/Win32.h"
#include "resource/TranslationTable.h"
#include "ui/GameConsole.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MediaWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/Window.h"

#include "menus.h"

namespace
{
const int Format16Bit = 3;
const int MovieWidth = 800;             // movies and splash screens ask for 640 x 480: they fill the present screen instead
const unsigned int NativeWindowHandleProperty = 0x20004;
const unsigned int NoDisplayMode = 0xffff;
}

// The main window's native handle (scrolling.cpp uses it too)
void* mainWindow()
{
    void* window = 0;
    if (g_applicationWindowInterface)
        g_applicationWindowInterface->GetProperty(NativeWindowHandleProperty, &window);
    return window;
}

// ---------------------------------------------------------------- display driver

// The number of the current display mode. The game keeps it only to go back to it.
unsigned int NativeWindowPlatform::GetCurrentDisplayMode() { return 1; }

// Back to a mode by its number: always the desktop's.
int NativeWindowPlatform::ApplyEnumeratedDisplayMode(unsigned short unusedDisplayModeIndex)
{
    display::restoreDesktop();
    return 1;
}

// A mode's size and pixel format: the screen as the game sees it.
int NativeWindowPlatform::GetDisplayModeDimensionsAndPixelFormat(unsigned int unusedModeNumber, unsigned short* width,
                                                                  unsigned short* height, unsigned short* pixelFormat)
{
    display::init();
    *width = (unsigned short)display::screen.width;
    *height = (unsigned short)display::screen.height;
    *pixelFormat = Format16Bit;
    return 1;
}

// ---------------------------------------------------------------- the main window

static void applyFrame(OSWindow* self)
{
    self->style = display::windowStyle(self->style);
    self->extendedStyle = display::windowExStyle(self->extendedStyle);
}

template <class WindowsRect>                        // RECT, or display.h's WinRect
static Rect16 toRect16(const WindowsRect& r)
{
    Rect16 s;
    s.left = (short)r.left;
    s.top = (short)r.top;
    s.right = (short)(r.right - 1);
    s.bottom = (short)(r.bottom - 1);
    return s;
}

// Creates the native window, or shows it again.
unsigned int OSWindow::Show()
{
    if (!nativeWindow) {
        isForegroundWindow = 0;
        if (fullscreen) {
            applyFrame(this);
            nativeBounds = toRect16(display::outerRect(0, style, extendedStyle));
        }
        int x = nativeBounds.left, y = nativeBounds.top;
        if (x == -1)
            x = CW_USEDEFAULT;
        if (y == -1)
            y = CW_USEDEFAULT;
        nativeWindow = CreateWindowExA(extendedStyle, windowClassName, title, style, x, y,
                                       (short)(nativeBounds.right - nativeBounds.left + 1),
                                       (short)(nativeBounds.bottom - nativeBounds.top + 1),
                                       static_cast<HWND>(parentWindow), static_cast<HMENU>(menu), g_applicationInstance, 0);
        if (!nativeWindow)
            return g_windowCreationError;
    }
    SetWindowLongA(static_cast<HWND>(nativeWindow), 0, (LONG)this);
    ShowWindow(static_cast<HWND>(nativeWindow), SW_SHOW);
    if (nativeWindow && nativePalette) {
        HDC dc = GetDC(static_cast<HWND>(nativeWindow));
        SelectPalette(dc, static_cast<HPALETTE>(nativePalette), FALSE);
        RealizePalette(dc);
        ReleaseDC(static_cast<HWND>(nativeWindow), dc);
    }
    if (this == dispatcher->focusedNativeWindow) {
        SetFocus(static_cast<HWND>(nativeWindow));
        SetCursorResource(cursorResource);
    }
    return 0;                                   // the original ends in a call to a function that returns 0
}

static short width(const Rect16& r) { return (short)(r.right - r.left + 1); }
static short height(const Rect16& r) { return (short)(r.bottom - r.top + 1); }

static void move(Rect16& r, int dx, int dy)
{
    r.left = (short)(r.left + dx);
    r.right = (short)(r.right + dx);
    r.top = (short)(r.top + dy);
    r.bottom = (short)(r.bottom + dy);
}

// Places the window. inner: bounds are the contents', and the frame is added around them.
int OSWindow::SetBounds(const Rect16* bounds, int inner)
{
    OSWindow* self = this;
    Rect16 content = self->localBounds;
    if (self->fullscreen) {
        applyFrame(self);
        self->nativeBounds = toRect16(display::outerRect(static_cast<HWND>(self->nativeWindow), self->style, self->extendedStyle));
        if (inner) {
            content = *bounds;
            move(content, -bounds->left, -bounds->top);
        }
    } else if (inner) {
        content = *bounds;
        move(content, -bounds->left, -bounds->top);
        RECT r = {bounds->left, bounds->top, bounds->right + 1, bounds->bottom + 1};
        AdjustWindowRectEx(&r, self->style, self->menu != 0, self->extendedStyle);
        self->nativeBounds = toRect16(r);
        if (bounds->left == -1) {                           // -1: Windows chooses the place
            short offset = (short)(-1 - r.left);
            self->nativeBounds.left = (short)(self->nativeBounds.left + offset);
            self->nativeBounds.right = (short)(self->nativeBounds.right + offset);
        }
        if (bounds->top == -1) {
            short offset = (short)(-1 - self->nativeBounds.top);
            self->nativeBounds.top = (short)(self->nativeBounds.top + offset);
            self->nativeBounds.bottom = (short)(self->nativeBounds.bottom + offset);
        }
    } else {
        self->nativeBounds = *bounds;
    }

    if (self->nativeWindow) {
        if (width(content) < self->minimumDialogSize.x) self->minimumDialogSize.x = width(content);
        if (height(content) < self->minimumDialogSize.y) self->minimumDialogSize.y = height(content);
        if (width(content) > self->maximumDialogSize.x) self->maximumDialogSize.x = width(content);
        if (height(content) > self->maximumDialogSize.y) self->maximumDialogSize.y = height(content);
        const Rect16 outer = self->nativeBounds;                   // the window procedure changes it whenever Windows reports a size
        HWND order = 0;
        unsigned int flags = SWP_NOZORDER | SWP_NOACTIVATE;
        if (self->fullscreen) {
            if (width(outer) > self->maximumDialogSize.x) self->maximumDialogSize.x = width(outer);
            if (height(outer) > self->maximumDialogSize.y) self->maximumDialogSize.y = height(outer);
            SetWindowLongA(static_cast<HWND>(self->nativeWindow), GWL_STYLE, self->style | WS_VISIBLE);
            SetWindowLongA(static_cast<HWND>(self->nativeWindow), GWL_EXSTYLE, self->extendedStyle);
            // the frame changed; out of the topmost windows in a window, back in front in full screen
            order = self->extendedStyle & WS_EX_TOPMOST ? HWND_TOPMOST : HWND_NOTOPMOST;
            flags = SWP_FRAMECHANGED | SWP_NOACTIVATE;
        }
        SetWindowPos(static_cast<HWND>(self->nativeWindow), order, outer.left, outer.top, width(outer), height(outer), flags);
        if (!self->fullscreen && self->extendedStyle & WS_EX_TOPMOST)
            SetWindowPos(static_cast<HWND>(self->nativeWindow), 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        if (self->fullscreen) {
            RECT r;
            GetClientRect(static_cast<HWND>(self->nativeWindow), &r);
            Rect16 area = toRect16(r);
            move(content, (short)((width(area) - width(content)) / 2 - content.left), (short)((height(area) - height(content)) / 2 - content.top));
            if (!(menus::open && inner)) {                  // a menu larger than the window is scaled down instead
                if (content.left < area.left) content.left = area.left;
                if (content.top < area.top) content.top = area.top;
                if (content.right > area.right) content.right = area.right;
                if (content.bottom > area.bottom) content.bottom = area.bottom;
            }
        }
    }
    return PlatformWindow::SetBounds(&content, 1);
}

// ---------------------------------------------------------------- resolutions

static void placePicture(int pictureWidth, int pictureHeight)
{
    g_mapInputLeft = 0;
    g_mapInputTop = 0;
    g_mapInputRight = pictureWidth - 1;
    g_mapInputBottom = pictureHeight - 1;
    g_displayWidth = pictureWidth;
    g_displayHeight = pictureHeight;
    g_viewportOffsetX = 0;
    g_viewportOffsetY = 0;
    Rect16 picture;
    picture.left = -1;
    picture.top = -1;
    picture.right = (short)(pictureWidth - 2);
    picture.bottom = (short)(pictureHeight - 2);
    g_applicationWindowInterface->SetBounds(&picture, 1);
    display::confineMouse(mainWindow(), true);
}

void menus::place()
{
    if (menus::open)
        placePicture(menus::WIDTH, menus::HEIGHT);
    else
        placePicture(display::screen.width, display::screen.height);
}

// Gives the game a picture of this size, and the monitor or window to go with it. 0xffff in the low half: not possible.
unsigned int ConfigureDisplayViewport(int switchMode, int pictureWidth, int pictureHeight)
{
    if (pictureWidth >= MovieWidth) {
        if (!display::useScreen(pictureWidth, pictureHeight, mainWindow())) {
            char message[1024], title[1024];
            if (g_gameLocalization) {
                TranslateFormat(g_gameLocalization, message,
                    "Cannot switch to %d1 x %d2 video mode with 65536 colors. Try setting your Windows desktop "
                    "resolution to this mode and launch the application again.",
                    pictureWidth, pictureHeight);
                TranslateFormat(g_gameLocalization, title, "Video Mode Unavailable");
            } else {
                sprintf(message,
                    "Cannot switch to %d x %d video mode with 65536 colors. Try setting your Windows desktop "
                    "resolution to this mode and launch the application again.",
                    pictureWidth, pictureHeight);
                sprintf(title, "Video Mode Unavailable");
            }
            return ShowUtf8MessageBox(title, message, 0) | NoDisplayMode;
        }
        if (switchMode)
            display::saveResolution(pictureWidth, pictureHeight);
    }
    if (pictureWidth >= MovieWidth)
        menus::place();
    else
        placePicture(display::screen.width, display::screen.height);
    if (!g_applicationWindowInterface->backingBitmap)
        g_applicationWindowInterface->ConfigureBackingBitmap(Format16Bit);
    return switchMode ? 1 : NoDisplayMode;
}

// The resolutions the options menu offers: every one of the monitor's.
bool LoadAvailableResolutions()
{
    if (g_displayResolutionsBegin == g_displayResolutionsEnd) {
        const int Room = 64;
        DisplayResolution* list = static_cast<DisplayResolution*>(operator new(Room * sizeof(DisplayResolution)));
        g_displayResolutionsBegin = list;
        g_displayResolutionsEnd = list + display::listModes(reinterpret_cast<Size*>(list), Room);
        g_displayResolutionsCapacityEnd = list + Room;
    }
    return g_displayResolutionsBegin != g_displayResolutionsEnd;
}

static int placeInList(const Size& s)
{
    for (int i = 0; i < g_displayResolutionsEnd - g_displayResolutionsBegin; ++i)
        if (g_displayResolutionsBegin[i].width == s.width && g_displayResolutionsBegin[i].height == s.height)
            return i;
    return -1;
}

// The resolution to start with, as a place in the list: the one last used, else the best for this screen.
static int resolutionToUse()
{
    LoadAvailableResolutions();
    Size s;
    int at = -1;
    if (display::savedResolution(s))
        at = placeInList(s);
    if (at < 0)
        at = placeInList(s = display::defaultResolution());
    if (at < 0)
        at = 0;
    return at;
}

void GetSelectedResolution(unsigned short* width, unsigned short* height)
{
    int at = resolutionToUse();
    g_optionsDisplayModeIndex = at;
    *width = (unsigned short)g_displayResolutionsBegin[at].width;
    *height = (unsigned short)g_displayResolutionsBegin[at].height;
}

// Puts options in force together with a change between window and full screen. Each of the two has a resolution of its own, unless
// the options bring a new one.
void applyDisplay(GameOptions* options, bool windowed)
{
    display::windowed = windowed;
    display::saveWindowed();
    if (options->resolutionIndex == g_optionsDisplayModeIndex)
        options->resolutionIndex = resolutionToUse();
    DisplayResolution next = g_displayResolutionsBegin[options->resolutionIndex];
    if (next.width == display::screen.width && next.height == display::screen.height) {
        display::useScreen(next.width, next.height, mainWindow());
        menus::place();
    }
    ApplyOptions(options);                                      // lays the game out again if the size is a new one
}

void toggleWindowed()
{
    if (g_splashActive || g_movieWindowActive)
        return;                                                 // a splash screen or movie is on
    GameOptions options = g_options;
    applyDisplay(&options, !display::windowed);
}
