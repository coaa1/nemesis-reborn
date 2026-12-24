#include "platform/OSWindow.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Strings.h"
#include "engine/ScriptStack.h"
#include "game/ScriptMap.h"
#include "graphics/Cursor.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/HPFileSystem.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned short NativeWindowEventType = 9;
constexpr unsigned short HeldMouseCapture = 1;
constexpr unsigned int MouseCaptureLostEvent = 0xc00;
constexpr unsigned int PaletteSize = 256;
constexpr unsigned short LogicalPaletteVersion = 0x300;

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

enum WindowProperty
{
    StyleProperty = 0x10001,
    MenuHandleProperty = 0x10002,
    ClassNameProperty = 0x20001,
    MenuResourceProperty = 0x20002,
    ExtendedStyleProperty = 0x20003,
    NativeHandleProperty = 0x20004,
    ParentHandleProperty = 0x20005,
    MenuTextProperty = 0x20007,
    MenuCheckedProperty = 0x20008,
    MenuEnabledProperty = 0x20009,
    LargeIconProperty = 0x20018,
    InvalidRectangleProperty = 0x20019,
    SmallIconProperty = 0x2001a,
    CompositionPositionProperty = 0x2001b,
    CancelCompositionProperty = 0x2001c
};

struct MenuPropertyArguments
{
    unsigned int id;
    int enabled;
    int checked;
    char* text;
};

struct CompositionPositionArguments
{
    const Rect16* area;
    const Point16* position;
};
}

void PlatformWindow::PrepareOrDispatchType9Event(
    unsigned int eventCode, unsigned int firstParameter, unsigned int secondParameter, void* outputEvent)
{
    NativeWindowEvent localEvent;
    const bool dispatch = outputEvent == nullptr;
    NativeWindowEvent* event = dispatch ? &localEvent : static_cast<NativeWindowEvent*>(outputEvent);
    event->type = NativeWindowEventType;
    event->source = this;
    event->sourceId = eventSourceId;
    event->sourceKind = eventSourceKind;
    event->secondParameter = secondParameter;
    event->eventCode = eventCode;
    event->firstParameter = firstParameter;
    event->sequence = g_nextEventSequence++;

    if (dispatcher)
    {
        const unsigned int stamp = dispatcher->GetEventStamp();
        event->orderingStamp = stamp;
        event->timestamp = stamp;
        if (dispatch && dispatcher->eventSink)
        {
            dispatcher->eventSink->ProcessText(reinterpret_cast<short*>(event));
        }
    }
}

bool PlatformWindow::NotifyAndTestOwnerLookup(Point16* point)
{
    OSWindow* foundWindow = dispatcher->ReadCursorAndDispatchWindow(point);
    ScreenToLocal(point);
    return foundWindow == this;
}

OSWindow::OSWindow(WindowEventDispatcher* dispatcher)
    : PlatformWindow(dispatcher)
{
    nativeWindow = nullptr;
    parentWindow = nullptr;
    nativePalette = nullptr;
    nativeCursor = LoadCursorA(nullptr, IDC_ARROW);
    cursorResource = nullptr;
    nativeBounds = {0, 0, 0, 0};
    title[0] = '\0';
    menu = nullptr;
    style = WS_POPUP;
    extendedStyle = 0;
    lstrcpyA(windowClassName, "OSWndClass");
    nativeWindowOptions = 0;
    int screenBottom = GetSystemMetrics(SM_CYSCREEN) - 1;
    int screenRight = GetSystemMetrics(SM_CXSCREEN) - 1;
    localBounds = {0, 0, static_cast<short>(screenRight), static_cast<short>(screenBottom)};
    int clientBottom = GetSystemMetrics(SM_CYSCREEN) - 1;
    int clientRight = GetSystemMetrics(SM_CXSCREEN) - 1;
    nativeBounds = {0, 0, static_cast<short>(clientRight), static_cast<short>(clientBottom)};
    captureState = 0;
    isForegroundWindow = 0;
}

unsigned int OSWindow::Show()
{
    if (!nativeWindow)
    {
        int x = nativeBounds.left;
        int y = nativeBounds.top;
        isForegroundWindow = 0;
        if (x == -1)
            x = CW_USEDEFAULT;
        if (y == -1)
            y = CW_USEDEFAULT;
        nativeWindow = CreateWindowExA(extendedStyle, windowClassName, title, style, x, y,
            static_cast<short>(nativeBounds.right - nativeBounds.left + 1),
            static_cast<short>(nativeBounds.bottom - nativeBounds.top + 1),
            static_cast<HWND>(parentWindow), static_cast<HMENU>(menu), g_applicationInstance, nullptr);
        if (!nativeWindow)
            return g_windowCreationError;
    }
    SetWindowLongA(static_cast<HWND>(nativeWindow), 0, reinterpret_cast<LONG>(this));
    ShowWindow(static_cast<HWND>(nativeWindow), SW_SHOW);
    if (nativeWindow && nativePalette)
    {
        HDC context = GetDC(static_cast<HWND>(nativeWindow));
        SelectPalette(context, static_cast<HPALETTE>(nativePalette), FALSE);
        RealizePalette(context);
        ReleaseDC(static_cast<HWND>(nativeWindow), context);
    }
    if (this == dispatcher->focusedNativeWindow)
    {
        SetFocus(static_cast<HWND>(nativeWindow));
        SetCursorResource(cursorResource);
    }
    ScriptStack stack;
    return Script_NothingToDo(stack);
}

unsigned int OSWindow::Destroy()
{
    if (nativeWindow)
        DestroyWindow(static_cast<HWND>(nativeWindow));
    return PlatformWindow::Destroy();
}

void OSWindow::ScreenToLocal(Point16* point)
{
    POINT clientPoint = {point->x, point->y};
    ScreenToClient(static_cast<HWND>(nativeWindow), &clientPoint);
    point->x = static_cast<short>(clientPoint.x - localBounds.left);
    point->y = static_cast<short>(clientPoint.y - localBounds.top);
}

void OSWindow::LocalToScreen(Point16* point)
{
    POINT screenPoint = {localBounds.left + point->x, localBounds.top + point->y};
    ClientToScreen(static_cast<HWND>(nativeWindow), &screenPoint);
    point->x = static_cast<short>(screenPoint.x);
    point->y = static_cast<short>(screenPoint.y);
}

int OSWindow::SetBounds(const Rect16* bounds, int clientCoordinates)
{
    Rect16 requested = *bounds;
    Rect16 content = localBounds;
    RECT nativeRect;
    if (clientCoordinates)
    {
        content = requested;
        content.top = static_cast<short>(content.top - requested.top);
        content.bottom = static_cast<short>(content.bottom - requested.top);
        content.left = static_cast<short>(content.left - requested.left);
        content.right = static_cast<short>(content.right - requested.left);
        short left, top, right, bottom;
        if (fullscreen)
        {
            bottom = static_cast<short>(GetSystemMetrics(SM_CYSCREEN) - 1);
            left = top = 0;
            right = static_cast<short>(GetSystemMetrics(SM_CXSCREEN) - 1);
        }
        else
        {
            left = requested.left;
            top = requested.top;
            right = requested.right;
            bottom = requested.bottom;
        }
        nativeRect = {left, top, right + 1, bottom + 1};
        AdjustWindowRectEx(&nativeRect, style, menu != nullptr, extendedStyle);
        nativeBounds = {static_cast<short>(nativeRect.left), static_cast<short>(nativeRect.top),
            static_cast<short>(nativeRect.right - 1), static_cast<short>(nativeRect.bottom - 1)};
        if (left == -1)
        {
            short offset = static_cast<short>(-1 - nativeRect.left);
            nativeBounds.left = static_cast<short>(nativeBounds.left + offset);
            nativeBounds.right = static_cast<short>(nativeBounds.right + offset);
        }
        if (top == -1)
        {
            short offset = static_cast<short>(-1 - nativeBounds.top);
            nativeBounds.top = static_cast<short>(nativeBounds.top + offset);
            nativeBounds.bottom = static_cast<short>(nativeBounds.bottom + offset);
        }
    }
    else if (fullscreen)
    {
        int height = GetSystemMetrics(SM_CYSCREEN);
        int width = GetSystemMetrics(SM_CXSCREEN);
        nativeBounds = {0, 0, static_cast<short>(width - 1), static_cast<short>(height - 1)};
    }
    else
    {
        nativeBounds = requested;
    }

    if (nativeWindow)
    {
        TrackWindowDimensions(*this, content);
        SetWindowPos(static_cast<HWND>(nativeWindow), nullptr, nativeBounds.left, nativeBounds.top,
            static_cast<short>(nativeBounds.right - nativeBounds.left + 1),
            static_cast<short>(nativeBounds.bottom - nativeBounds.top + 1), SWP_NOZORDER | SWP_NOACTIVATE);
        if (extendedStyle & WS_EX_TOPMOST)
            SetWindowPos(static_cast<HWND>(nativeWindow), nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        GetClientRect(static_cast<HWND>(nativeWindow), &nativeRect);
        requested.right = static_cast<short>(nativeRect.right - 1);
        requested.bottom = static_cast<short>(nativeRect.bottom - 1);
        if (fullscreen)
        {
            short offsetY = static_cast<short>((static_cast<short>(
                requested.bottom - static_cast<short>(nativeRect.top) + 1) -
                static_cast<short>(content.bottom - content.top + 1)) / 2 - content.top);
            content.top = static_cast<short>(content.top + offsetY);
            content.bottom = static_cast<short>(content.bottom + offsetY);
            short offsetX = static_cast<short>((static_cast<short>(
                requested.right - static_cast<short>(nativeRect.left) + 1) -
                static_cast<short>(content.right - content.left + 1)) / 2 - content.left);
            content.right = static_cast<short>(content.right + offsetX);
            content.left = static_cast<short>(content.left + offsetX);
            if (content.left < static_cast<short>(nativeRect.left))
                content.left = static_cast<short>(nativeRect.left);
            if (content.top < static_cast<short>(nativeRect.top))
                content.top = static_cast<short>(nativeRect.top);
            if (content.right > requested.right)
                content.right = requested.right;
            if (content.bottom > requested.bottom)
                content.bottom = requested.bottom;
        }
    }
    return PlatformWindow::SetBounds(&content, 1);
}

int OSWindow::SetZOrder(OSWindow* insertAfter, int unused)
{
    HWND insertAfterHandle = insertAfter ? static_cast<HWND>(insertAfter->nativeWindow) : nullptr;
    return SetWindowPos(static_cast<HWND>(nativeWindow), insertAfterHandle, 0, 0, 0, 0,
        SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
}

int OSWindow::SetScrollContentSize(short contentWidth, short contentHeight)
{
    short viewportWidth = static_cast<short>(localBounds.right - localBounds.left + 1);
    short horizontalRange = contentWidth > viewportWidth
        ? static_cast<short>(localBounds.left - localBounds.right + contentWidth - 1) : 0;
    short viewportHeight = static_cast<short>(localBounds.bottom - localBounds.top + 1);
    short verticalRange = contentHeight > viewportHeight
        ? static_cast<short>(localBounds.top - localBounds.bottom + contentHeight - 1) : 0;

    if (horizontalScrollRange > 0)
        verticalRange = static_cast<short>(verticalRange - GetSystemMetrics(SM_CYHSCROLL));
    if (verticalScrollRange > 0)
        horizontalRange = static_cast<short>(horizontalRange - GetSystemMetrics(SM_CXVSCROLL));
    if (horizontalRange > 0)
        verticalRange = static_cast<short>(verticalRange + GetSystemMetrics(SM_CYHSCROLL));
    if (verticalRange > 0)
        horizontalRange = static_cast<short>(horizontalRange + GetSystemMetrics(SM_CXVSCROLL));

    if (!nativeWindow)
        return 0;

    bool hadHorizontalScrollBar = horizontalScrollRange > 0;
    horizontalScrollRange = horizontalRange;
    if (hadHorizontalScrollBar != (horizontalRange > 0))
        ShowScrollBar(static_cast<HWND>(nativeWindow), SB_HORZ, horizontalRange > 0);

    bool hadVerticalScrollBar = verticalScrollRange > 0;
    verticalScrollRange = verticalRange;
    if (hadVerticalScrollBar != (verticalRange > 0))
        ShowScrollBar(static_cast<HWND>(nativeWindow), SB_VERT, verticalRange > 0);

    if (horizontalScrollRange > 0)
        SetScrollRange(static_cast<HWND>(nativeWindow), SB_HORZ, 0, horizontalScrollRange, TRUE);
    if (verticalScrollRange > 0)
        SetScrollRange(static_cast<HWND>(nativeWindow), SB_VERT, 0, verticalScrollRange, TRUE);
    return 0;
}

int OSWindow::SetScrollPosition(short horizontalPosition, short verticalPosition)
{
    if (nativeWindow)
    {
        SetScrollPos(static_cast<HWND>(nativeWindow), SB_HORZ, horizontalPosition, TRUE);
        SetScrollPos(static_cast<HWND>(nativeWindow), SB_VERT, verticalPosition, TRUE);
    }
    return 0;
}

const char* OSWindow::SetProperty(unsigned int property, void* argument)
{
    HWND window = static_cast<HWND>(nativeWindow);
    switch (property)
    {
    case StyleProperty:
        style = reinterpret_cast<unsigned int>(argument);
        break;
    case ClassNameProperty:
        strcpy(windowClassName, static_cast<const char*>(argument));
        break;
    case MenuResourceProperty:
        if (window)
            DestroyMenu(static_cast<HMENU>(menu));
        menu = LoadMenuA(g_applicationInstance, static_cast<const char*>(argument));
        if (window)
            SetMenu(window, static_cast<HMENU>(menu));
        break;
    case ExtendedStyleProperty:
        extendedStyle = reinterpret_cast<unsigned int>(argument);
        break;
    case ParentHandleProperty:
        parentWindow = argument;
        break;
    case MenuTextProperty:
    {
        if (!menu)
            return g_variantSelectionError;
        const auto& arguments = *static_cast<const MenuPropertyArguments*>(argument);
        MENUITEMINFOA info;
        info.cbSize = sizeof(info);
        info.fMask = MIIM_TYPE;
        info.fType = MFT_STRING;
        info.dwTypeData = arguments.text;
        info.cch = StringLength(info.dwTypeData);
        SetMenuItemInfoA(static_cast<HMENU>(menu), arguments.id, FALSE, &info);
        break;
    }
    case MenuCheckedProperty:
    {
        if (!menu)
            return g_variantSelectionError;
        const auto& arguments = *static_cast<const MenuPropertyArguments*>(argument);
        CheckMenuItem(static_cast<HMENU>(menu), arguments.id, arguments.checked ? MF_CHECKED : MF_UNCHECKED);
        break;
    }
    case MenuEnabledProperty:
    {
        if (!menu)
            return g_variantSelectionError;
        const auto& arguments = *static_cast<const MenuPropertyArguments*>(argument);
        EnableMenuItem(static_cast<HMENU>(menu), arguments.id, arguments.enabled == 0);
        break;
    }
    case LargeIconProperty:
        if (window)
        {
            HANDLE icon = LoadImageA(g_applicationInstance, static_cast<const char*>(argument), IMAGE_ICON,
                0, 0, LR_DEFAULTSIZE);
            SetClassLongA(window, GCL_HICON, HandleToLong(icon));
        }
        break;
    case InvalidRectangleProperty:
        ::InvalidateRect(window, static_cast<const RECT*>(argument), FALSE);
        break;
    case SmallIconProperty:
        if (window)
        {
            HANDLE icon = LoadImageA(g_applicationInstance, static_cast<const char*>(argument), IMAGE_ICON,
                16, 16, 0);
            SetClassLongA(window, GCL_HICONSM, HandleToLong(icon));
        }
        break;
    case CompositionPositionProperty:
        if (window && argument)
        {
            const auto& arguments = *static_cast<const CompositionPositionArguments*>(argument);
            if (arguments.area || arguments.position)
            {
                HIMC context = ImmGetContext(window);
                COMPOSITIONFORM form = {};
                if (arguments.position)
                {
                    form.dwStyle |= CFS_POINT;
                    form.ptCurrentPos.x = arguments.position->x;
                    form.ptCurrentPos.y = arguments.position->y;
                }
                if (arguments.area)
                {
                    form.dwStyle |= CFS_RECT;
                    form.rcArea.left = arguments.area->left;
                    form.rcArea.top = arguments.area->top;
                    form.rcArea.right = arguments.area->right + 1;
                    form.rcArea.bottom = arguments.area->bottom + 1;
                }
                ImmSetCompositionWindow(context, &form);
                ImmReleaseContext(window, context);
            }
        }
        break;
    case CancelCompositionProperty:
        if (window)
        {
            HIMC context = ImmGetContext(window);
            ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(window, context);
        }
        break;
    }
    return nullptr;
}

int OSWindow::GetProperty(unsigned int property, void* output)
{
    switch (property)
    {
    case StyleProperty:
        *static_cast<unsigned int*>(output) = style;
        break;
    case MenuHandleProperty:
        *static_cast<void**>(output) = menu;
        break;
    case ClassNameProperty:
        strcpy(static_cast<char*>(output), windowClassName);
        break;
    case ExtendedStyleProperty:
        *static_cast<unsigned int*>(output) = extendedStyle;
        break;
    case NativeHandleProperty:
        *static_cast<void**>(output) = nativeWindow;
        break;
    case ParentHandleProperty:
        *static_cast<void**>(output) = parentWindow;
        break;
    }
    return 0;
}

void* OSWindow::AcquireDrawingSurface(unsigned int options)
{
    auto* bufferedContext = static_cast<CMemoryDC*>(PlatformWindow::AcquireDrawingSurface(options));
    if (bufferedContext)
        return bufferedContext;
    if (!nativeWindow)
        return nullptr;

    HWND window = static_cast<HWND>(nativeWindow);
    HDC dc = GetDC(window);
    if (!isForegroundWindow && GetForegroundWindow() == window)
    {
        UnrealizeObject(static_cast<HPALETTE>(nativePalette));
        SelectPalette(dc, nullptr, FALSE);
        SelectPalette(dc, static_cast<HPALETTE>(nativePalette), FALSE);
        RealizePalette(dc);
        isForegroundWindow = 1;
    }
    else
    {
        SelectPalette(dc, static_cast<HPALETTE>(nativePalette), FALSE);
    }

    return new GdiDrawingContext(dc, localBounds, *dispatcher, nativeDrawingStartStamp);
}

void OSWindow::ReleaseDrawingSurface(CMemoryDC* context, const Rect16* rectangles, unsigned int rectangleCount)
{
    if (!context)
        return;

    if (!context->GetBackingBitmap())
    {
        auto* nativeContext = static_cast<GdiDrawingContext*>(static_cast<CDC*>(context));
        ReleaseDC(static_cast<HWND>(nativeWindow), static_cast<HDC>(nativeContext->deviceContext));
        nativeDrawingStampDelta += dispatcher->GetEventStamp() - nativeDrawingStartStamp;
    }
    PlatformWindow::ReleaseDrawingSurface(context, rectangles, rectangleCount);
}

void OSWindow::Update()
{
    if (captureState == HeldMouseCapture)
    {
        Point16 cursorPosition;
        if (!NotifyAndTestOwnerLookup(&cursorPosition))
        {
            captureState = 0;
            PrepareOrDispatchType9Event(MouseCaptureLostEvent, 0, 0, nullptr);
        }
    }
    PlatformWindow::Update();
}

LRESULT __stdcall WindowProc(HWND window, unsigned int message, WPARAM wParam, LPARAM lParam)
{
    OSWindow* owner = reinterpret_cast<OSWindow*>(GetWindowLongA(window, 0));
    if (owner)
    {
        return owner->HandleWindowMessage(window, message, wParam, lParam);
    }
    return DefWindowProcA(window, message, wParam, lParam);
}

int OSWindow::ShowSystemCursor(int unused)
{
    ShowCursor(TRUE);
    return 1;
}

int OSWindow::HideSystemCursor(int unused)
{
    ShowCursor(FALSE);
    return 1;
}

CCursor* OSWindow::GetCursorResource()
{
    return cursorResource;
}

void OSWindow::SetCursorResource(CCursor* resource)
{
    if (cursorResource != resource)
    {
        if (nativeCursor)
            DestroyCursor(static_cast<HCURSOR>(nativeCursor));
        cursorResource = resource;
        nativeCursor = GetNativeCursorHandle(resource);
        if (!nativeCursor)
            nativeCursor = LoadCursorA(nullptr, IDC_ARROW);
    }
    SetCursor(static_cast<HCURSOR>(nativeCursor));
}

const char* OSWindow::SetPalette(CPalette* source, unsigned int destinationOffset,
    unsigned int sourceOffset, unsigned int count)
{
    g_logicalPaletteBuffer.palVersion = LogicalPaletteVersion;
    g_logicalPaletteBuffer.palNumEntries = PaletteSize;
    if (!source)
    {
        if (nativePalette)
        {
            UnrealizeObject(static_cast<HPALETTE>(nativePalette));
            DeleteObject(static_cast<HPALETTE>(nativePalette));
        }
        nativePalette = nullptr;
        return nullptr;
    }
    if (!source->colorsHandle)
        return g_variantSelectionError;

    const RGBQUAD* colors = static_cast<const RGBQUAD*>(LockMemory(source->colorsHandle));
    for (unsigned int index = 0; index < source->colorCount && index < PaletteSize; ++index)
    {
        NativePaletteEntry& entry = g_logicalPaletteBuffer.palPalEntry[index];
        entry.peBlue = colors[index].rgbBlue;
        entry.peRed = colors[index].rgbRed;
        entry.peGreen = colors[index].rgbGreen;
        entry.peFlags = 0;
    }
    UnlockMemory(source->colorsHandle);
    if (nativePalette)
    {
        UnrealizeObject(static_cast<HPALETTE>(nativePalette));
        DeleteObject(static_cast<HPALETTE>(nativePalette));
    }
    nativePalette = CreatePalette(reinterpret_cast<const LOGPALETTE*>(&g_logicalPaletteBuffer));
    if (nativeWindow && nativePalette)
    {
        HDC context = GetDC(static_cast<HWND>(nativeWindow));
        SelectPalette(context, static_cast<HPALETTE>(nativePalette), FALSE);
        RealizePalette(context);
        ReleaseDC(static_cast<HWND>(nativeWindow), context);
        isForegroundWindow = GetForegroundWindow() == nativeWindow;
    }
    return PlatformWindow::SetPalette(source, 0, 0, static_cast<unsigned int>(-1));
}

const char* OSWindow::GetPalette(CPalette* target)
{
    if (!target || target->Resize(PaletteSize) != 0)
        return g_variantSelectionError;

    if (!nativePalette)
    {
        HDC context = GetDC(GetDesktopWindow());
        int capabilities = GetDeviceCaps(context, RASTERCAPS);
        GetSystemPaletteEntries(context, 0, PaletteSize, reinterpret_cast<PALETTEENTRY*>(g_paletteEntryBuffer));
        ReleaseDC(GetDesktopWindow(), context);
        if (!(capabilities & RC_PALETTE))
            return g_variantSelectionError;
    }
    else
    {
        GetPaletteEntries(static_cast<HPALETTE>(nativePalette), 0, PaletteSize, reinterpret_cast<PALETTEENTRY*>(g_paletteEntryBuffer));
    }
    if (target->Resize(PaletteSize) != 0 || !target->colorsHandle)
        return g_variantSelectionError;

    RGBQUAD* colors = static_cast<RGBQUAD*>(LockMemory(target->colorsHandle));
    for (unsigned int index = 0; index < PaletteSize; ++index)
    {
        colors[index].rgbBlue = g_paletteEntryBuffer[index].peBlue;
        colors[index].rgbRed = g_paletteEntryBuffer[index].peRed;
        colors[index].rgbGreen = g_paletteEntryBuffer[index].peGreen;
    }
    UnlockMemory(target->colorsHandle);
    return nullptr;
}
