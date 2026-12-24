#include "platform/NativeWindowPlatform.h"

#include "base/Geometry.h"
#include "graphics/Cursor.h"
#include "platform/OSWindow.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "world/MapFileCodec.h"

namespace
{
enum WindowsPlatformKind
{
    Windows9xPlatform = 2,
    WindowsNtPlatform = 3
};

enum HistoricalWindowsRelease
{
    Windows95Release = 1,
    Windows98Release = 3,
    Windows98SecondEditionRelease = 4,
    WindowsMeRelease = 5,
    WindowsNtBefore4Release = 6,
    WindowsNt4Release = 7,
    WindowsNt5Release = 8
};

unsigned int ReadKeyboardCodePage()
{
    char codePageText[8];
    const unsigned int locale = reinterpret_cast<unsigned int>(GetKeyboardLayout(0)) & 0xffff;
    GetLocaleInfoA(locale, LOCALE_IDEFAULTANSICODEPAGE, codePageText, 6);
    unsigned int codePage = 0;
    for (const char* digit = codePageText; *digit >= '0' && *digit <= '9'; ++digit)
        codePage = codePage * 10 + *digit - '0';
    return codePage;
}

enum
{
    MessageCaptionCapacity = 1024,
    MessageTextCapacity = 8192
};

bool IsMouseMessage(unsigned int message)
{
    return (message >= WM_MOUSEMOVE && message <= WM_MBUTTONDBLCLK) ||
        (message >= WM_NCMOUSEMOVE && message <= WM_NCMBUTTONDBLCLK);
}

enum
{
    CaptureReleased = 1,
    CaptureActive = 2,
    SetBinaryResourceExportEnabled = 0x2000a,
    ExportBinaryResource = 0x2000b,
    ResourceFileOpenFlags = 15,
    PixelFormatUnsupported = 0,
    PixelFormatIndexed8 = 1,
    PixelFormat16 = 3,
    PixelFormatTrueColor = 4
};
}

int SetClipboardText(const wchar_t* text)
{
    if (!OpenClipboard(nullptr))
        return 0;
    EmptyClipboard();
    WindowsVersion version;
    GetWindowsVersion(&version);
    HGLOBAL memory;
    unsigned int format;
    if (version.platform == WindowsNtPlatform)
    {
        const unsigned int bytes = (lstrlenW(text) + 1) * sizeof(wchar_t);
        memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, bytes);
        if (!memory)
        {
            CloseClipboard();
            return 0;
        }
        void* destination = GlobalLock(memory);
        if (!destination)
        {
            GlobalFree(memory);
            CloseClipboard();
            return 0;
        }
        memcpy(destination, text, bytes);
        GlobalUnlock(memory);
        format = CF_UNICODETEXT;
    }
    else
    {
        const unsigned int codePage = ReadKeyboardCodePage();
        const int capacity = WideCharToMultiByte(codePage, 0, text, -1, nullptr, 0, nullptr, nullptr) + 1;
        memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, capacity);
        if (!memory)
        {
            CloseClipboard();
            return 0;
        }
        char* destination = static_cast<char*>(GlobalLock(memory));
        if (!destination)
        {
            GlobalFree(memory);
            CloseClipboard();
            return 0;
        }
        WideCharToMultiByte(codePage, 0, text, -1, destination, capacity, nullptr, nullptr);
        destination[capacity - 1] = 0;
        GlobalUnlock(memory);
        format = CF_TEXT;
    }
    const bool success = SetClipboardData(format, memory) != nullptr;
    if (!success)
        GlobalFree(memory);
    CloseClipboard();
    return success;
}

int GetClipboardText(wchar_t* destination, int capacity)
{
    destination[0] = 0;
    if (!OpenClipboard(nullptr))
        return 0;
    WindowsVersion version;
    GetWindowsVersion(&version);
    bool success = false;
    HANDLE clipboard = GetClipboardData(version.platform == WindowsNtPlatform ? CF_UNICODETEXT : CF_TEXT);
    if (clipboard)
    {
        const void* text = GlobalLock(clipboard);
        if (text)
        {
            if (version.platform == WindowsNtPlatform)
                lstrcpynW(destination, static_cast<const wchar_t*>(text), capacity);
            else
            {
                const unsigned int codePage = ReadKeyboardCodePage();
                const char* source = static_cast<const char*>(text);
                const int converted = MultiByteToWideChar(codePage, 0, source, strlen(source),
                                                          destination, capacity - 1);
                destination[converted] = 0;
            }
            GlobalUnlock(clipboard);
            success = true;
        }
    }
    CloseClipboard();
    return success;
}

// Measure wide strings with the runtime's wcslen, not the compiler's inline version.
#pragma function(wcslen)
int ShowUtf8MessageBox(const char* caption, const char* text, unsigned int flags)
{
    OSVERSIONINFOA version;
    version.dwOSVersionInfoSize = sizeof(version);
    if (!GetVersionExA(&version))
    {
        return reinterpret_cast<int>(g_rleMappingError);
    }

    const bool useUnicode = version.dwPlatformId == VER_PLATFORM_WIN32_NT;
    wchar_t wideCaption[MessageCaptionCapacity];
    wchar_t wideText[MessageTextCapacity];
    MultiByteToWideChar(CP_UTF8, 0, caption, strlen(caption) + 1, wideCaption, MessageCaptionCapacity);
    MultiByteToWideChar(CP_UTF8, 0, text, strlen(text) + 1, wideText, MessageTextCapacity);
    if (useUnicode)
    {
        return MessageBoxW(nullptr, wideText, wideCaption, flags | MB_TASKMODAL);
    }

    char ansiCaption[MessageCaptionCapacity];
    char ansiText[MessageTextCapacity];
    WideCharToMultiByte(CP_OEMCP, 0, wideCaption, wcslen(wideCaption) + 1,
        ansiCaption, MessageCaptionCapacity, nullptr, nullptr);
    WideCharToMultiByte(CP_OEMCP, 0, wideText, wcslen(wideText) + 1,
        ansiText, MessageTextCapacity, nullptr, nullptr);
    return MessageBoxA(nullptr, ansiText, ansiCaption, flags | MB_TASKMODAL);
}
#pragma intrinsic(wcslen)

void GetWindowsVersion(WindowsVersion* result)
{
    OSVERSIONINFOA info;
    info.dwOSVersionInfoSize = sizeof(info);
    GetVersionExA(&info);
    if (info.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS)
        result->platform = Windows9xPlatform;
    else if (info.dwPlatformId == VER_PLATFORM_WIN32_NT)
        result->platform = WindowsNtPlatform;
    result->major = info.dwMajorVersion;
    result->build = info.dwBuildNumber;
    result->minor = info.dwMinorVersion;
    strcpy(result->servicePack, info.szCSDVersion);
    if (result->platform == WindowsNtPlatform)
    {
        if (result->major < 4)
            result->release = WindowsNtBefore4Release;
        else if (result->major == 4 && result->minor == 0)
            result->release = WindowsNt4Release;
        else if (result->major == 5)
            result->release = WindowsNt5Release;
        return;
    }
    if (result->platform != Windows9xPlatform || result->major != 4)
        return;
    if (result->minor >= 90)
        result->release = WindowsMeRelease;
    else if (result->minor >= 10)
        result->release = (result->build & 0xffff) >= 2222
            ? Windows98SecondEditionRelease : Windows98Release;
    else
        result->release = Windows95Release;
}

NativeWindowPlatform::NativeWindowPlatform(unsigned int initializationArgument)
    : WindowEventDispatcher(reinterpret_cast<void*>(initializationArgument))
{
    cursorResourceId = 0;
    const DWORD tick = GetTickCount();
    cursorVisibilityCount = 0;
    binaryResourceExportEnabled = 0;
    ownedNativeCursor = nullptr;
    initializationTick = tick;
    WNDCLASSEXA windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = g_applicationInstance;
    windowClass.lpszClassName = "OSWndClass";
    windowClass.cbWndExtra = sizeof(void*);
    g_registeredWindowPlatform = this;
    if (!RegisterClassExA(&windowClass))
        GetLastError();
    messageWindow = nullptr;
    messageId = 0;
    messageParameter = 0;
    messageLongParameter = 0;
    messageTime = 0;
    messagePointX = 0;
    messagePointY = 0;
}

// Measure wide strings with the runtime's wcslen, not the compiler's inline version.
#pragma function(wcslen)
unsigned int NativeWindowPlatform::ProcessEvents()
{
    MSG* message = CurrentMessage();
    while (PeekMessageA(message, nullptr, 0, 0, PM_REMOVE))
    {
        if (message->message == WM_QUIT)
        {
            return 0;
        }

        // While a window is focused, mouse input meant for any other window is dropped.
        if (!focusedNativeWindow || message->hwnd == focusedNativeWindow->nativeWindow ||
            !IsMouseMessage(message->message))
        {
            TranslateMessage(message);
            DispatchMessageA(message);
        }
    }
    return WindowEventDispatcher::ProcessEvents();
}
#pragma intrinsic(wcslen)

void NativeWindowPlatform::RequestQuit()
{
    PostQuitMessage(0);
}

void* NativeWindowPlatform::Clone()
{
    return new OSWindow(this);
}

OSWindow* NativeWindowPlatform::FindWindowByHandle(HWND windowHandle)
{
    if (!windowHandle)
        return nullptr;
    for (OSWindow* window = nativeWindows; window; window = window->nextNativeWindow)
    {
        if (window->nativeWindow == windowHandle)
            return window;
    }
    return nullptr;
}

void NativeWindowPlatform::DispatchWindowAtScreenPoint(const Point16* screenPosition)
{
    POINT point;
    point.x = screenPosition->x;
    point.y = screenPosition->y;
    FindWindowByHandle(WindowFromPoint(point));
}

OSWindow* NativeWindowPlatform::ReadCursorAndDispatchWindow(Point16* cursorPosition)
{
    POINT cursor;
    GetCursorPos(&cursor);
    HWND window = WindowFromPoint(cursor);
    cursorPosition->x = static_cast<short>(cursor.x);
    cursorPosition->y = static_cast<short>(cursor.y);
    return FindWindowByHandle(window);
}

int NativeWindowPlatform::ShowSystemCursor()
{
    return ShowCursor(TRUE);
}

void NativeWindowPlatform::HideSystemCursor()
{
    ShowCursor(FALSE);
}

unsigned int NativeWindowPlatform::GetCursorResourceId()
{
    return reinterpret_cast<unsigned int>(cursorResourceId);
}

void* NativeWindowPlatform::SetCursorResource(CCursor* cursor)
{
    if (cursorResourceId != cursor)
    {
        if (ownedNativeCursor)
        {
            DestroyCursor(static_cast<HCURSOR>(ownedNativeCursor));
        }
        cursorResourceId = cursor;
        ownedNativeCursor = GetNativeCursorHandle(cursor);
        if (!ownedNativeCursor)
        {
            ownedNativeCursor = LoadCursorA(nullptr, IDC_ARROW);
        }
    }
    return SetCursor(static_cast<HCURSOR>(ownedNativeCursor));
}

void NativeWindowPlatform::AttachWindowAndApplySettings(OSWindow* attachedWindow)
{
    focusedNativeWindow = attachedWindow;
    if (!attachedWindow)
    {
        return;
    }

    SetWindowFocus(attachedWindow);
    SetCursorResource(focusedNativeWindow->cursorResource);
}

int NativeWindowPlatform::IsKeyDown(unsigned int virtualKey)
{
    g_lastKeyState = static_cast<short>(GetKeyState(static_cast<int>(virtualKey & 0xffffu)));
    return g_lastKeyState < 0;
}

void NativeWindowPlatform::DispatchFocusedWindow()
{
    FindWindowByHandle(GetFocus());
}

void NativeWindowPlatform::SetWindowFocus(OSWindow* window)
{
    HWND windowHandle = window ? static_cast<HWND>(window->nativeWindow) : nullptr;
    if (GetFocus() != windowHandle)
        SetFocus(windowHandle);
}

void NativeWindowPlatform::TransferMouseCapture(OSWindow* targetWindow)
{
    HWND previousHandle;
    if (targetWindow && targetWindow->nativeWindow)
    {
        previousHandle = SetCapture(static_cast<HWND>(targetWindow->nativeWindow));
        targetWindow->captureState = CaptureActive;
        if (previousHandle == targetWindow->nativeWindow)
            return;
    }
    else
    {
        previousHandle = SetCapture(nullptr);
        ReleaseCapture();
    }

    OSWindow* previousWindow = FindWindowByHandle(previousHandle);
    if (previousWindow)
        previousWindow->captureState = CaptureReleased;
}

unsigned int NativeWindowPlatform::GetCurrentDisplayMode()
{
    HDC desktopContext = GetDC(nullptr);
    const unsigned int width = GetDeviceCaps(desktopContext, HORZRES);
    const unsigned int height = GetDeviceCaps(desktopContext, VERTRES);
    const unsigned int planes = GetDeviceCaps(desktopContext, PLANES);
    const unsigned int bitsPerPixel = planes * static_cast<unsigned int>(GetDeviceCaps(desktopContext, BITSPIXEL));
    const unsigned int frequency = GetDeviceCaps(desktopContext, VREFRESH);
    ReleaseDC(nullptr, desktopContext);

    DEVMODEA mode;
    for (unsigned int modeIndex = 0; ; ++modeIndex)
    {
        mode.dmSize = sizeof(mode);
        mode.dmDriverExtra = 0;
        if (!EnumDisplaySettingsA(nullptr, static_cast<unsigned short>(modeIndex), &mode))
        {
            return 0;
        }
        if (bitsPerPixel == mode.dmBitsPerPel && width == mode.dmPelsWidth &&
            height == mode.dmPelsHeight && frequency == mode.dmDisplayFrequency)
        {
            return static_cast<unsigned short>(modeIndex + 1);
        }
    }
}

// Measure wide strings with the runtime's wcslen, not the compiler's inline version.
#pragma function(wcslen)
int NativeWindowPlatform::ApplyEnumeratedDisplayMode(unsigned short displayModeIndex)
{
    if (displayModeIndex == static_cast<unsigned short>(GetCurrentDisplayMode()))
    {
        return TRUE;
    }

    DEVMODEA mode;
    mode.dmSize = sizeof(mode);
    mode.dmDriverExtra = 0;
    // Mode numbers are one-based here, zero-based in Windows.
    if (!EnumDisplaySettingsA(nullptr, static_cast<unsigned int>(displayModeIndex) - 1, &mode))
    {
        return FALSE;
    }

    return ChangeDisplaySettingsA(&mode, 0) == DISP_CHANGE_SUCCESSFUL;
}
#pragma intrinsic(wcslen)

unsigned int NativeWindowPlatform::GetNextDisplayMode(unsigned int modeNumber)
{
    DEVMODEA mode;
    modeNumber &= 0xffffu;
    return EnumDisplaySettingsA(nullptr, modeNumber, &mode) ? modeNumber + 1 : 0;
}

int NativeWindowPlatform::GetDisplayModeDimensionsAndPixelFormat(
    unsigned int modeNumber, unsigned short* width, unsigned short* height, unsigned short* pixelFormat)
{
    DEVMODEA mode;
    mode.dmSize = sizeof(mode);
    mode.dmDriverExtra = 0;
    if (!EnumDisplaySettingsA(nullptr, (modeNumber & 0xffffu) - 1u, &mode))
        return 0;

    switch (mode.dmBitsPerPel)
    {
    case 8:
        *pixelFormat = PixelFormatIndexed8;
        break;
    case 16:
        *pixelFormat = PixelFormat16;
        break;
    case 24:
    case 32:
        *pixelFormat = PixelFormatTrueColor;
        break;
    default:
        *pixelFormat = PixelFormatUnsupported;
        break;
    }
    *width = static_cast<unsigned short>(mode.dmPelsWidth);
    *height = static_cast<unsigned short>(mode.dmPelsHeight);
    return 1;
}

void NativeWindowPlatform::ExportEmbeddedBinaryResource(int message, const char* resourceAndDestination)
{
    if (message == SetBinaryResourceExportEnabled)
    {
        binaryResourceExportEnabled = resourceAndDestination != nullptr;
        return;
    }
    if (message != ExportBinaryResource || !resourceAndDestination)
        return;

    const char* destination = resourceAndDestination + strlen(resourceAndDestination) + 1;
    HRSRC resource = FindResourceA(nullptr, resourceAndDestination, "Binary");
    if (!resource)
        return;
    DWORD size = SizeofResource(nullptr, resource);
    if (!size)
        return;
    HGLOBAL resourceHandle = LoadResource(nullptr, resource);
    if (!resourceHandle)
        return;
    void* data = LockResource(resourceHandle);
    if (data)
    {
        CFile* file = g_openFile(destination, ResourceFileOpenFlags, nullptr);
        if (file)
        {
            file->Write(data, size, nullptr);
            delete file;
        }
    }
    FreeResource(resourceHandle);
}

int NativeWindowPlatform::PlaySystemBeep()
{
    return MessageBeep(static_cast<unsigned int>(-1));
}

NativeWindowPlatform* CreateNativeWindowPlatform(unsigned int initializationArgument)
{
    return new NativeWindowPlatform(initializationArgument);
}

bool IsWindows9x()
{
    if (g_windowsVersionCheckPending)
    {
        OSVERSIONINFOA version = {};
        version.dwOSVersionInfoSize = sizeof(version);
        GetVersionExA(&version);
        g_isWindows9x = version.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS;
        g_windowsVersionCheckPending = 0;
    }
    return g_isWindows9x;
}
