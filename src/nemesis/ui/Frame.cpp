#include "ui/Frame.h"

#include "base/Geometry.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/StatisticsWindow.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned int ColorCacheDirty = 0x10;
constexpr unsigned int FilledWindow = 1;
constexpr unsigned int FrameDisabledNotification = 0x08008000;
constexpr unsigned int FrameEnabledNotification = 0x08008001;
constexpr unsigned int FrameRaiseNotification = 0x08008002;
constexpr unsigned int RgbComponents = 0x00ffffff;
constexpr unsigned int FrameEnabledFlag = 2;
const unsigned short rgb555PixelFormat = 3;
const unsigned short halfIntensityMask = 0x7def;

void ClampFrameInsets(short dimension, short requestedLeading, short requestedTrailing,
    short& leading, short& trailing)
{
    if (requestedLeading >= dimension)
    {
        leading = dimension;
        trailing = 0;
        return;
    }

    leading = requestedLeading;
    trailing = requestedLeading + requestedTrailing >= dimension
        ? static_cast<short>(dimension - requestedLeading)
        : requestedTrailing;
}

void DarkenBitmapRectangle(CBitmap* bitmap, const Rect16& rectangle)
{
    for (int y = rectangle.top; y <= rectangle.bottom; ++y)
    {
        unsigned int packedPosition = static_cast<unsigned short>(rectangle.left)
            | (static_cast<unsigned int>(static_cast<unsigned short>(rectangle.top)) << 16);
        unsigned short* pixels = static_cast<unsigned short*>(
            bitmap->GetPixelAddress(static_cast<int>(packedPosition), y));
        if (bitmap->pixelFormat != rgb555PixelFormat)
        {
            continue;
        }

        for (int x = rectangle.left; x <= rectangle.right; ++x)
        {
            unsigned short& pixel = pixels[x - rectangle.left];
            pixel = static_cast<unsigned short>((pixel >> 1) & halfIntensityMask);
        }
    }
}

Rect16 GetDarkenedRectangle(CDC& context, const short (&windowBounds)[4])
{
    Point16 origin;
    Rect16 rectangle;
    context.GetClipRect(&rectangle);
    if (windowBounds[0] > rectangle.left)
    {
        rectangle.left = windowBounds[0];
    }
    if (windowBounds[1] > rectangle.top)
    {
        rectangle.top = windowBounds[1];
    }
    if (windowBounds[2] < rectangle.right)
    {
        rectangle.right = windowBounds[2];
    }
    if (windowBounds[3] < rectangle.bottom)
    {
        rectangle.bottom = windowBounds[3];
    }

    context.GetOrigin(&origin);
    rectangle.left = static_cast<short>(rectangle.left + origin.x);
    rectangle.right = static_cast<short>(rectangle.right + origin.x);
    rectangle.top = static_cast<short>(rectangle.top + origin.y);
    rectangle.bottom = static_cast<short>(rectangle.bottom + origin.y);

    return rectangle;
}
}

const char* CUIFrame::GetClassName()
{
    return g_cuiFrameClassName;
}

void* CUIFrame::CastTo(const char* className)
{
    if (className == g_cuiFrameClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUIFrame::CUIFrame(CWindow* parent, const void* bounds, unsigned int flags, int id, unsigned long targetId)
    : CUIControl(parent, bounds, flags, id, targetId, nullptr), frameState(0), frameIndex(0)
{
}

int CUIFrame::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == FrameDisabledNotification)
        ModifyFlags(FrameEnabledFlag, 0, FilledWindow);
    if (notification->notificationCode == FrameEnabledNotification)
        ModifyFlags(0, FrameEnabledFlag, FilledWindow);
    if (notification->notificationCode == FrameRaiseNotification)
        static_cast<CUIDialog*>(parent)->BringChildToFront(this, 1);
    return CUIControl::HandleEvent(event);
}

void CUIFrame::SetFrame(short frame, int update)
{
    short nextFrame = static_cast<short>(frame % frameCount);
    if (update && nextFrame != frameIndex)
    {
        frameIndex = nextFrame;
        Invalidate(nullptr, 1);
    }
}

void CUIFrame::Draw(void* renderer, Rect16* bounds)
{
    if (!image)
        return;

    Rect16 source;
    image->GetBounds(&source);
    source.top = static_cast<short>(frameIndex * frameHeight);
    source.bottom = static_cast<short>(source.top + frameHeight - 1);
    static_cast<CDC*>(renderer)->DrawNineSlice(
        this->bounds, image, &source,
        static_cast<unsigned short>(leftInset), static_cast<unsigned short>(rightInset),
        static_cast<unsigned short>(topInset), static_cast<unsigned short>(bottomInset), colorKey, 0);
}

int CUIFrame::InitializeImage(CBitmap* bitmap, int colorKeyX, int colorKeyY, short numberOfFrames,
    short requestedLeftInset, short requestedRightInset, short requestedTopInset, short requestedBottomInset)
{
    image = bitmap;
    colorKey = bitmap->GetPixel(colorKeyX, colorKeyY);
    frameResetValue = 0;
    frameResetFlag = 0;
    frameCount = numberOfFrames < 1 ? 1 : numberOfFrames;
    frameState = 0;
    frameIndex = 0;
    frameWidth = bitmap->width;
    frameHeight = static_cast<short>(bitmap->height / frameCount);

    if (static_cast<short>(bounds[2] - bounds[0] + 1) == 0)
    {
        bounds[2] = static_cast<short>(bounds[2] + frameWidth);
    }
    if (static_cast<short>(bounds[3] - bounds[1] + 1) == 0)
    {
        bounds[3] = static_cast<short>(bounds[3] + frameHeight);
    }

    ClampFrameInsets(frameWidth, requestedLeftInset, requestedRightInset, leftInset, rightInset);
    ClampFrameInsets(frameHeight, requestedTopInset, requestedBottomInset, topInset, bottomInset);
    return 0;
}

const char* CUIBkgnd::GetClassName()
{
    return g_cUIBkgndClassName;
}

void* CUIBkgnd::CastTo(const char* className)
{
    if (className == g_cUIBkgndClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUIBkgnd::CUIBkgnd(CWindow* parent, const void* bounds, unsigned int flags, int id, unsigned long targetId)
    : CUIControl(parent, bounds, flags, id, targetId, nullptr),
      fillEnabled(0), borderEnabled(0), innerBorderEnabled(0)
{
}

void CUIBkgnd::Draw(void* renderer, Rect16*)
{
    CDC* context = static_cast<CDC*>(renderer);
    if (flags & ColorCacheDirty)
    {
        if (fillEnabled)
            context->LocalToSurface(&fillColor, &cachedFillColor);
        if (borderEnabled)
        {
            context->LocalToSurface(&borderColors[0], &cachedBorderColors[0]);
            if ((borderColors[0] & RgbComponents) == (borderColors[1] & RgbComponents))
                cachedBorderColors[1] = cachedBorderColors[0];
            else
                context->LocalToSurface(&borderColors[1], &cachedBorderColors[1]);
        }
        if (innerBorderEnabled)
        {
            context->LocalToSurface(&innerBorderColors[0], &cachedInnerBorderColors[0]);
            context->LocalToSurface(&innerBorderColors[1], &cachedInnerBorderColors[1]);
        }
        flags &= ~ColorCacheDirty;
    }
    if (fillEnabled)
        context->FillRect(bounds, cachedFillColor);
    if (borderEnabled)
        context->DrawBeveledRect(bounds, cachedBorderColors[0], cachedBorderColors[1]);
    if (innerBorderEnabled)
    {
        Rect16 inner = {static_cast<short>(bounds[0] + 1), static_cast<short>(bounds[1] + 1),
                        static_cast<short>(bounds[2] - 1), static_cast<short>(bounds[3] - 1)};
        context->DrawBeveledRect(&inner, cachedInnerBorderColors[0], cachedInnerBorderColors[1]);
    }
}

int CUIBkgnd::InitializeColors(const unsigned int* fill, const unsigned int* borderStart,
    const unsigned int* borderEnd, const unsigned int* innerStart, const unsigned int* innerEnd)
{
    if (fill)
    {
        fillColor = *fill;
        fillEnabled = 1;
        ModifyFlags(0, FilledWindow, FilledWindow);
    }
    else
    {
        ModifyFlags(FilledWindow, 0, FilledWindow);
    }
    if (borderStart)
    {
        borderColors[0] = *borderStart;
        borderColors[1] = borderColors[0];
        borderEnabled = 1;
    }
    if (borderEnd)
    {
        borderColors[1] = *borderEnd;
        borderEnabled = 1;
    }
    if (innerStart)
    {
        innerBorderColors[1] = *innerStart;
        innerBorderColors[0] = innerBorderColors[1];
        innerBorderEnabled = 1;
    }
    if (innerEnd)
    {
        innerBorderColors[1] = *innerEnd;
        innerBorderEnabled = 1;
    }
    return 0;
}

void CUIBkgnd::SetColors(const unsigned int* fill, const unsigned int* borderStart,
    const unsigned int* borderEnd, const unsigned int* innerStart, const unsigned int* innerEnd)
{
    if (fill)
    {
        fillColor = *fill;
        fillEnabled = 1;
        ModifyFlags(0, FilledWindow, FilledWindow);
    }
    else
    {
        ModifyFlags(FilledWindow, 0, FilledWindow);
    }
    if (borderStart)
    {
        borderColors[0] = *borderStart;
        borderColors[1] = borderColors[0];
        borderEnabled = 1;
    }
    if (borderEnd)
    {
        borderColors[1] = *borderEnd;
        borderEnabled = 1;
    }
    if (innerStart)
    {
        innerBorderColors[1] = *innerStart;
        innerBorderColors[0] = innerBorderColors[1];
        innerBorderEnabled = 1;
    }
    if (borderEnd)
    {
        innerBorderColors[1] = *innerEnd;
        innerBorderEnabled = 1;
    }
    flags |= ColorCacheDirty;
    Invalidate(nullptr, 1);
}

const char* CUIDarkFrame::GetClassName()
{
    return g_classNameCUIDarkFrame;
}

void* CUIDarkFrame::CastTo(const char* className)
{
    if (className == g_classNameCUIDarkFrame)
        return this;
    return CUIControl::CastTo(className);
}

CUIDarkFrame::CUIDarkFrame(CWindow* parent, const void* bounds, unsigned int flags,
    int id, unsigned long targetId)
    : CUIControl(parent, bounds, flags | FilledWindow, id, targetId, nullptr)
{
}

void CUIDarkFrame::Draw(void* renderer, Rect16*)
{
    CDC* context = static_cast<CDC*>(renderer);
    CBitmap* surface = context->GetBackingBitmap();
    if (!surface)
    {
        return;
    }

    Rect16 rectangle = GetDarkenedRectangle(*context, bounds);
    DarkenBitmapRectangle(surface, rectangle);
}
