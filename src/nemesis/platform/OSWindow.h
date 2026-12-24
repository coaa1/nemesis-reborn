#pragma once
#include "base/Geometry.h"
#include "graphics/Cursor.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/WindowEventDispatcher.h"
#include "ui/Window.h"
#include "platform/Win32.h"

class CCursor;
class CMemoryDC;
class CPalette;
struct NativeLogicalPalette;
struct NativePaletteEntry;
class Point16;
class Rect16;
class WindowEventDispatcher;

#pragma pack(push, 2)
class OSWindow : public PlatformWindow
{
public:
    virtual ~OSWindow();
    virtual void Update();
    virtual unsigned int Show();
    virtual unsigned int Destroy();
    virtual void ScreenToLocal(Point16* point);
    virtual void LocalToScreen(Point16* point);
    virtual const char* GetText(char* buffer, unsigned int capacity);
    virtual const char* SetText(char* text);
    virtual int SetBounds(const Rect16* bounds, int clientCoordinates);
    virtual int SetZOrder(OSWindow* insertAfter, int unused);
    virtual int SetScrollContentSize(short contentWidth, short contentHeight);
    virtual int SetScrollPosition(short horizontalPosition, short verticalPosition);
    virtual void* AcquireDrawingSurface(unsigned int options);
    virtual void ReleaseDrawingSurface(CMemoryDC* context, const Rect16* rectangles, unsigned int rectangleCount);
    virtual const char* SetPalette(CPalette* source, unsigned int destinationOffset, unsigned int sourceOffset, unsigned int count);
    virtual const char* GetPalette(CPalette* target);
    virtual int ShowSystemCursor(int unused);
    virtual int HideSystemCursor(int unused);
    virtual CCursor* GetCursorResource();
    virtual void SetCursorResource(CCursor* resource);
    virtual const char* SetProperty(unsigned int property, void* argument);
    virtual int GetProperty(unsigned int property, void* output);
    OSWindow(WindowEventDispatcher* dispatcher);
    LRESULT HandleWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    void* nativeWindow;
    void* parentWindow;
    void* nativePalette;
    void* nativeCursor;
    CCursor* cursorResource;
    char title[128];
    char windowClassName[64];
    unsigned int extendedStyle;
    unsigned int style;
    void* menu;
    unsigned int nativeWindowOptions;
    unsigned short captureState;
    unsigned int isForegroundWindow;
};

// A native palette entry containing red, green, blue and flags bytes.
struct NativePaletteEntry
{

    unsigned char peRed;
    unsigned char peGreen;
    unsigned char peBlue;
    unsigned char peFlags;
};

// Native palette header and storage for 256 entries.
struct NativeLogicalPalette
{

    unsigned short palVersion;
    unsigned short palNumEntries;
    NativePaletteEntry palPalEntry[256];
};
#pragma pack(pop)

LRESULT __stdcall WindowProc(HWND window, unsigned int message, WPARAM wParam, LPARAM lParam);

extern unsigned int g_windowCreationError;
extern NativePaletteEntry g_paletteEntryBuffer[256];
extern NativeLogicalPalette g_logicalPaletteBuffer;
