// Windowed play and free resolutions. The game draws into a 16-bit picture of its own and copies it to its window, and Windows
// converts it, so the monitor's colour depth never has to change; only its size, and only in full screen at another resolution.
#include "display.h"
#include "motion.h"

typedef void* Handle;
struct DevMode {
    unsigned char device[32];
    unsigned short specVersion, driverVersion, size, driverExtra;
    unsigned long fields;
    unsigned char unused[60];
    unsigned long bitsPerPixel, width, height, flags, frequency;
    unsigned char rest[32];
};
struct MonitorInfo { unsigned long size; WinRect monitor, work; unsigned long flags; };

extern "C" {
__declspec(dllimport) Handle __stdcall LoadLibraryA(const char*);
__declspec(dllimport) void* __stdcall GetProcAddress(Handle, const char*);
__declspec(dllimport) unsigned long __stdcall GetModuleFileNameA(Handle, char*, unsigned long);
__declspec(dllimport) int __stdcall EnumDisplaySettingsA(const char*, unsigned long, DevMode*);
__declspec(dllimport) long __stdcall ChangeDisplaySettingsA(DevMode*, unsigned long);
__declspec(dllimport) int __stdcall AdjustWindowRectEx(WinRect*, unsigned long, int, unsigned long);
__declspec(dllimport) int __stdcall GetWindowRect(void*, WinRect*);
__declspec(dllimport) int __stdcall GetClientRect(void*, WinRect*);
__declspec(dllimport) int __stdcall ClientToScreen(void*, WinPoint*);
__declspec(dllimport) int __stdcall GetCursorPos(WinPoint*);
__declspec(dllimport) int __stdcall ClipCursor(const WinRect*);
__declspec(dllimport) int __stdcall ShowWindow(void*, int);
__declspec(dllimport) void* __stdcall GetForegroundWindow();
}

namespace {
const unsigned long CURRENT_SETTINGS = 0xffffffff, REGISTRY_SETTINGS = 0xfffffffe;
const unsigned long DM_SIZE = 0x180000, CDS_FULLSCREEN = 4;
const unsigned long STYLE_POPUP = 0x80000000, STYLE_CAPTION = 0xC00000, STYLE_SYSMENU = 0x80000, STYLE_MINIMIZE = 0x20000,
                    STYLE_VISIBLE = 0x10000000, EX_TOPMOST = 8;
const int SMALLEST_WIDTH = 1024, SMALLEST_HEIGHT = 720;     // below this the game's own panels no longer fit

typedef int(__stdcall* SetAware)();
typedef Handle(__stdcall* MonitorFrom)(void*, unsigned long);
typedef int(__stdcall* GetMonitor)(Handle, MonitorInfo*);
typedef unsigned int(__stdcall* ReadInt)(const char*, const char*, int, const char*);
typedef int(__stdcall* WriteString)(const char*, const char*, const char*, const char*);
MonitorFrom monitorFromWindow;
GetMonitor getMonitorInfo;
ReadInt readInt;
WriteString writeString;

char settingsFile[280];
bool ready, switched, lockMouse;
Size placed;                        // the size the window was last placed at, so that a window the user moved stays there

void numberText(int value, char* out)
{
    char digits[12];
    int n = 0;
    do digits[n++] = char('0' + value % 10); while (value /= 10);
    while (n) *out++ = digits[--n];
    *out = 0;
}

void save(const char* key, int value)
{
    char text[12];
    numberText(value, text);
    writeString("Display", key, text, settingsFile);
}

bool mode(unsigned long index, DevMode& m)
{
    m.size = sizeof(DevMode);
    m.driverExtra = 0;
    return EnumDisplaySettingsA(0, index, &m) != 0;
}

MonitorInfo monitorOf(void* window)
{
    MonitorInfo info;
    info.size = sizeof info;
    getMonitorInfo(monitorFromWindow(window, 1 /* the primary one when there is no window yet */), &info);
    return info;
}
}

namespace display {
Size screen;
bool windowed;

void init()
{
    if (ready)
        return;
    ready = true;
    Handle user = LoadLibraryA("user32.dll"), kernel = LoadLibraryA("kernel32.dll");
    if (SetAware aware = (SetAware)GetProcAddress(user, "SetProcessDPIAware"))
        aware();                    // real pixels: otherwise Windows reports a scaled-down monitor and blurs the picture
    monitorFromWindow = (MonitorFrom)GetProcAddress(user, "MonitorFromWindow");
    getMonitorInfo = (GetMonitor)GetProcAddress(user, "GetMonitorInfoA");
    readInt = (ReadInt)GetProcAddress(kernel, "GetPrivateProfileIntA");
    writeString = (WriteString)GetProcAddress(kernel, "WritePrivateProfileStringA");

    char* name = settingsFile;
    for (char* p = settingsFile + GetModuleFileNameA(0, settingsFile, 260); p != settingsFile; --p)
        if (p[-1] == '\\') {
            name = p;
            break;
        }
    const char* file = "Display.ini";
    while ((*name++ = *file++) != 0) {}

    windowed = readInt("Display", "Windowed", 0, settingsFile) != 0;
    lockMouse = readInt("Display", "LockMouse", 0, settingsFile) != 0;
    if (!savedResolution(screen))
        screen = defaultResolution();
}

// Full screen: the desktop's own size. In a window: the largest that fits beside the taskbar, frame included.
Size defaultResolution()
{
    Size best = desktop();
    if (!windowed)
        return best;
    WinRect work = monitorOf(0).work, frame = {0, 0, 0, 0};
    AdjustWindowRectEx(&frame, windowStyle(STYLE_VISIBLE), 0, 0);
    int width = work.right - work.left - (frame.right - frame.left), height = work.bottom - work.top - (frame.bottom - frame.top);
    Size list[64];
    int count = listModes(list, 64);
    best.width = 1024;
    best.height = 768;
    for (int i = 0; i < count; ++i)
        if (list[i].width <= width && list[i].height <= height && list[i].width * list[i].height > best.width * best.height)
            best = list[i];
    return best;
}

Size desktop()
{
    DevMode m;
    Size s = {1024, 768};
    if (mode(REGISTRY_SETTINGS, m) || mode(CURRENT_SETTINGS, m)) {
        s.width = m.width;
        s.height = m.height;
    }
    return s;
}

void restoreDesktop()
{
    if (switched)
        ChangeDisplaySettingsA(0, 0);
    switched = false;
}

bool useScreen(int width, int height, void*)
{
    init();
    Size full = desktop();
    if (windowed || (width == full.width && height == full.height)) {
        restoreDesktop();
    } else {
        DevMode m, best;
        bool found = false;
        for (unsigned long i = 0; mode(i, m); ++i)
            if (int(m.width) == width && int(m.height) == height &&
                (!found || m.bitsPerPixel > best.bitsPerPixel ||
                 (m.bitsPerPixel == best.bitsPerPixel && m.frequency > best.frequency))) {
                best = m;
                found = true;
            }
        if (!found || ChangeDisplaySettingsA(&best, CDS_FULLSCREEN) != 0)
            return false;
        switched = true;
    }
    screen.width = width;
    screen.height = height;
    return true;
}

unsigned long windowStyle(unsigned long style)
{
    const unsigned long framed = STYLE_CAPTION | STYLE_SYSMENU | STYLE_MINIMIZE;
    return windowed ? (style & ~STYLE_POPUP) | framed : (style & ~framed) | STYLE_POPUP;
}

unsigned long windowExStyle(unsigned long style) { return windowed ? style & ~EX_TOPMOST : style; }

WinRect outerRect(void* window, unsigned long style, unsigned long exStyle)
{
    init();
    WinRect r = {0, 0, screen.width, screen.height};
    if (!windowed) {
        placed.width = 0;
        return r;
    }
    AdjustWindowRectEx(&r, windowStyle(style), 0, windowExStyle(exStyle));
    long width = r.right - r.left, height = r.bottom - r.top;
    if (window && placed.width == screen.width && placed.height == screen.height) {
        WinRect now;
        GetWindowRect(window, &now);
        r.left = now.left;
        r.top = now.top;
    } else {
        WinRect work = monitorOf(window).work;
        long left = (work.left + work.right - width) / 2, top = (work.top + work.bottom - height) / 2;
        r.left = left;
        r.top = top < work.top ? work.top : top;            // keep the title bar reachable
    }
    r.right = r.left + width;
    r.bottom = r.top + height;
    if (window)
        placed = screen;
    return r;
}

static WinRect inside(void* window)
{
    WinRect r = {0, 0, 0, 0};
    WinPoint corner = {0, 0};
    GetClientRect(window, &r);
    ClientToScreen(window, &corner);
    r.left += corner.x;
    r.right += corner.x;
    r.top += corner.y;
    r.bottom += corner.y;
    return r;
}

bool mouseInside(void* window)
{
    WinPoint p;
    WinRect r = inside(window);
    GetCursorPos(&p);
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

void confineMouse(void* window, bool active)
{
    if (!window || !active || (windowed && !lockMouse)) {
        ClipCursor(0);
        return;
    }
    WinRect r = inside(window);
    ClipCursor(&r);
}

bool savedResolution(Size& size)
{
    size.width = readInt("Display", windowed ? "WindowWidth" : "Width", 0, settingsFile);
    size.height = readInt("Display", windowed ? "WindowHeight" : "Height", 0, settingsFile);
    return size.width >= 640 && size.height >= 480;
}

void saveResolution(int width, int height)
{
    save(windowed ? "WindowWidth" : "Width", width);
    save(windowed ? "WindowHeight" : "Height", height);
}

void saveWindowed()
{
    save("Windowed", windowed);
    save("LockMouse", lockMouse);
}

int listModes(Size* sizes, int room)
{
    int count = 0;
    DevMode m;
    Size full = desktop();
    for (unsigned long i = 0;; ++i) {
        Size s = full;                                       // the desktop itself first: some drivers do not list it
        if (i) {
            if (!mode(i - 1, m))
                break;
            s.width = m.width;
            s.height = m.height;
        }
        if (s.width < SMALLEST_WIDTH || s.height < SMALLEST_HEIGHT || s.height > s.width)
            continue;
        int at = 0;
        while (at < count && (sizes[at].width < s.width || (sizes[at].width == s.width && sizes[at].height < s.height)))
            ++at;
        if ((at < count && sizes[at].width == s.width && sizes[at].height == s.height) || count == room)
            continue;
        for (int k = count++; k > at; --k)
            sizes[k] = sizes[k - 1];
        sizes[at] = s;
    }
    return count;
}
}

extern "C" void nemesis_start()
{
    display::init();
    motion::start();
}
