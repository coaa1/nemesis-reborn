#pragma once
#include "base/Geometry.h"
#include "graphics/Cursor.h"
#include "platform/OSWindow.h"
#include "platform/WindowEventDispatcher.h"
#include "platform/Win32.h"

class CCursor;
class NativeWindowPlatform;
class OSWindow;
class Point16;
struct WindowsVersion;

#pragma pack(push, 2)
class NativeWindowPlatform : public WindowEventDispatcher
{
public:
    virtual ~NativeWindowPlatform();
    virtual unsigned int ProcessEvents();
    virtual void RequestQuit();
    virtual void* Clone();
    virtual void DispatchWindowAtScreenPoint(const Point16* screenPosition);
    virtual OSWindow* ReadCursorAndDispatchWindow(Point16* cursorPosition);
    virtual int ShowSystemCursor();
    virtual void HideSystemCursor();
    virtual void TransferMouseCapture(OSWindow* targetWindow);
    virtual unsigned int GetCursorResourceId();
    virtual void* SetCursorResource(CCursor* cursor);
    virtual void AttachWindowAndApplySettings(OSWindow* attachedWindow);
    virtual int IsKeyDown(unsigned int virtualKey);
    virtual void DispatchFocusedWindow();
    virtual void SetWindowFocus(OSWindow* window);
    virtual unsigned int GetCurrentDisplayMode();
    virtual int ApplyEnumeratedDisplayMode(unsigned short displayModeIndex);
    virtual unsigned int GetNextDisplayMode(unsigned int modeNumber);
    virtual int GetDisplayModeDimensionsAndPixelFormat(unsigned int modeNumber, unsigned short* width, unsigned short* height, unsigned short* pixelFormat);
    virtual unsigned int GetEventStamp();
    virtual int PlaySystemBeep();
    virtual void ExportEmbeddedBinaryResource(int message, const char* resourceAndDestination);
    virtual OSWindow* FindWindowByHandle(HWND windowHandle);
    NativeWindowPlatform(unsigned int initializationArgument);
    // The message fields are laid out as the system's MSG, so Windows can fill them in place.
    MSG* CurrentMessage()
    {
        return reinterpret_cast<MSG*>(&messageWindow);
    }

    unsigned int initializationTick;
    int cursorVisibilityCount;
    int binaryResourceExportEnabled;
    CCursor* cursorResourceId;
    void* ownedNativeCursor;
    void* messageWindow;
    unsigned int messageId;
    unsigned int messageParameter;
    long messageLongParameter;
    unsigned long messageTime;
    long messagePointX;
    long messagePointY;
};

// Windows platform identification, version numbers and service pack text.
struct WindowsVersion
{

    unsigned long platform;
    unsigned long major;
    unsigned long minor;
    unsigned long build;
    char servicePack[128];
    unsigned long release;
};
#pragma pack(pop)

int SetClipboardText(const wchar_t* text);
int GetClipboardText(wchar_t* destination, int capacity);
int ShowUtf8MessageBox(const char* caption, const char* text, unsigned int flags);
void GetWindowsVersion(WindowsVersion* result);
NativeWindowPlatform* CreateNativeWindowPlatform(unsigned int initializationArgument);
bool IsWindows9x();

extern unsigned char g_windowsVersionCheckPending;
extern unsigned char g_isWindows9x;
extern NativeWindowPlatform* g_registeredWindowPlatform;
extern int g_lastKeyState;
