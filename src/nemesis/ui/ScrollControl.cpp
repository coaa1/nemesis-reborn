#include "ui/ScrollControl.h"

#include "base/Geometry.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/OSWindow.h"
#include "resource/IndexedHandlePool.h"
#include "ui/Control.h"
#include "ui/OptionsDialog.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"

#include "stl/algorithm.h"

namespace
{
enum ScrollDefaults
{
    ScrollInitialFlags = 1,
    ScrollInitialMaximum = 100,
    ScrollInitialPageStep = 10,
    ScrollInitialSmallStep = 1,
    ScrollInitialRepeatDelay = 1000,
    ScrollRepeatInterval = 300,
    ScrollFrameCount = 5
};

enum ScrollFlags
{
    ScrollVisible = 0x2,
    ScrollDisabled = 0x200,
    ScrollUpdateValue = 0x10000,
    ScrollRepeat = 0x20000,
    ScrollDisableWhenEmpty = 0x40000,
    ScrollVertical = 0x80000,
    ScrollHideWhenEmpty = 0x100000
};

enum ScrollState
{
    ScrollIdle,
    ScrollHover,
    ScrollPressedOutside,
    ScrollPressed,
    ScrollInactive
};

enum ScrollPart
{
    ScrollNoPart,
    ScrollBeforeThumb,
    ScrollThumb,
    ScrollAfterThumb
};

enum ScrollNotification
{
    ScrollButtonActivated = 0x12345604,
    ScrollPageChanged = 0x23432301,
    ScrollStepChanged = 0x23432302,
    ScrollDragging = 0x23432303,
    ScrollDragFinished = 0x23432304,
    ScrollRepeatTick = 0x23432315,
    ScrollFindRelatedControl = 0x2867354
};

enum ScrollInput
{
    ScrollMouseEnter = 1,
    ScrollMouseLeave = 2,
    ScrollCancel = 3,
    ScrollMouseMove = 0x101,
    ScrollMouseDown = 0x111,
    ScrollMouseUp = 0x112,
    ScrollMouseDoubleClick = 0x113
};

short DecodeScrollStateFrame(char character)
{
    const int value = static_cast<signed char>(character);
    if (isdigit(value))
        return static_cast<short>(value - '1');
    return static_cast<short>(toupper(value) - 'A');
}

CWindow* FindScrollRelatedControl(CUIControl& control, unsigned int id)
{
    return reinterpret_cast<CWindow*>(control.NotifyControl(id, ScrollFindRelatedControl, 0, 0, -1));
}

void UpdateScrollTrack(CUIScroll& scroll, short left, short top, short right, short bottom)
{
    if (scroll.HasFlags(ScrollVertical))
    {
        scroll.trackStart = top;
        scroll.trackEnd = static_cast<short>(bottom - scroll.thumbImage->height + 1);
    }
    else
    {
        scroll.trackStart = left;
        scroll.trackEnd = static_cast<short>(right - scroll.thumbWidth + 1);
    }
    scroll.SetValue(scroll.value, 0);
}

short ScrollPositionFromValue(int value, int minimum, int maximum, short start, short end)
{
    int range = static_cast<int>(static_cast<unsigned int>(maximum) - static_cast<unsigned int>(minimum));
    if (!range)
        range = 1;
    const unsigned int offset = static_cast<unsigned int>(value) - static_cast<unsigned int>(minimum);
    const int product = static_cast<int>(static_cast<unsigned int>(end - start) * offset);
    return static_cast<short>(static_cast<unsigned int>(product / range) + start);
}

int ScrollValueFromPosition(short position, short start, short end, int minimum, int maximum, int fallback)
{
    const int span = end - start;
    return span ? (position - start) * (maximum - minimum) / span + minimum : fallback;
}

constexpr unsigned int BitmapScrollTick = 0x01304857;
constexpr unsigned int ScrollDeltaNotification = 0x1a000000;
constexpr unsigned int ScrollRepeatNotification = 0x1a000001;
constexpr unsigned int ScrollRepeatDelay = 200;
constexpr unsigned int MillisecondsPerSecond = 1000;
constexpr int ScrollAccelerationDivisor = 100;
constexpr int BitmapScrollDrawExtent = 30000;
constexpr int ScrollButtonDrawExtent = 32000;
constexpr unsigned int AllBitmapOptions = 0xffffffffu;
constexpr unsigned int InvalidBitmapPixel = 0xffffffffu;
constexpr unsigned int MouseMoveMessage = 0x101;
constexpr unsigned int MousePressMessage = 0x111;
constexpr unsigned int MouseReleaseMessage = 0x112;
constexpr unsigned int MouseDoubleClickMessage = 0x113;
constexpr unsigned int ScrollControlFlags = 2;

enum ScrollButtonState
{
    NoScrollButton = 0,
    UpScrollButton = 1,
    DownScrollButton = 2
};
}

const char* CUIScroll::GetClassName()
{
    return g_cUIScrollClassName;
}

void* CUIScroll::CastTo(const char* className)
{
    if (className == g_cUIScrollClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUIScroll::CUIScroll(CWindow* parent, const void* initialBounds, unsigned int initialFlags, int id,
    unsigned long target)
    : CUIControl(parent, initialBounds, initialFlags | ScrollInitialFlags, id, target, nullptr)
{
    thumbImage = nullptr;
    thumbState = ScrollIdle;
    pressedPart = ScrollNoPart;
    initialRepeatDelay = ScrollInitialRepeatDelay;
    repeatInterval = ScrollRepeatInterval;
    repeatSequence = 0;
    thumbWidth = 0;
    if (HasFlags(ScrollVertical))
    {
        trackStart = bounds[1];
        trackEnd = bounds[3];
    }
    else
    {
        trackStart = bounds[0];
        trackEnd = bounds[2];
    }
    minimum = 0;
    value = 0;
    decrementButtonId = 0;
    incrementButtonId = 0;
    backgroundId = 0;
    thumbPosition = trackStart;
    buttonsImage = ScrollInitialMaximum;
    downButtonPressedImage = ScrollInitialPageStep;
    smallStep = ScrollInitialSmallStep;
}

const char* CUIScroll::ConfigureThumb(unsigned int decrementId, unsigned int incrementId,
    CBitmap* image, int sampleX, int sampleY, const char* stateFrames)
{
    decrementButtonId = decrementId;
    incrementButtonId = incrementId;
    thumbImage = image;
    if (!image || !stateFrames)
        return g_invalidCompressionArgumentError;

    stl::fill(thumbStateFrames, thumbStateFrames + ScrollFrameCount, 0);
    short frameCount = 1;
    unsigned int position = strlen(stateFrames) - 1;
    for (;; --position)
    {
        const short index = static_cast<short>(position);
        const short frame = DecodeScrollStateFrame(stateFrames[index]);
        if (frameCount <= frame)
            frameCount = static_cast<short>(frame + 1);
        if (static_cast<unsigned short>(position) < ScrollFrameCount)
            thumbStateFrames[index] = static_cast<signed char>(frame);
        if (static_cast<unsigned short>(position) == 0)
            break;
    }

    thumbWidth = static_cast<short>(thumbImage->width / frameCount);
    thumbTransparentColor = thumbImage->GetPixel(sampleX, sampleY);
    SetBounds(bounds, 0, 0);
    return nullptr;
}

void CUIScroll::SetRange(int minimumValue, int maximumValue, int pageIncrement, int smallIncrement,
    unsigned int context)
{
    if (maximumValue < minimumValue)
        maximumValue = minimumValue;
    buttonsImage = maximumValue;
    minimum = minimumValue;
    downButtonPressedImage = pageIncrement;
    smallStep = smallIncrement;
    SetValue(value, context);

    if (!HasFlags(ScrollDisableWhenEmpty) && !HasFlags(ScrollHideWhenEmpty))
        return;

    unsigned int setFlags = 0;
    unsigned int clearFlags = 0;
    if (minimum == buttonsImage)
        setFlags = ScrollDisabled;
    else
        clearFlags = ScrollDisabled;

    if (HasFlags(ScrollHideWhenEmpty))
    {
        if (minimum == buttonsImage)
            clearFlags = ScrollVisible;
        else
            setFlags = ScrollVisible;
    }

    CWindow* decrement = FindScrollRelatedControl(*this, decrementButtonId);
    CWindow* increment = FindScrollRelatedControl(*this, incrementButtonId);
    CWindow* background = FindScrollRelatedControl(*this, backgroundId);
    if (decrement)
        decrement->ModifyFlags(setFlags, clearFlags, context);
    if (increment)
        increment->ModifyFlags(setFlags, clearFlags, context);
    if (background)
        background->ModifyFlags(setFlags, clearFlags, context);
    ModifyFlags(setFlags, clearFlags, context);
}

void CUIScroll::SetValue(int requestedValue, int invalidate)
{
    const int maximum = buttonsImage;
    if (requestedValue > maximum)
        requestedValue = maximum;
    const int minimumValue = minimum;
    if (requestedValue < minimumValue)
        requestedValue = minimumValue;

    const short position = ScrollPositionFromValue(requestedValue, minimumValue, maximum, trackStart, trackEnd);
    if (thumbPosition == position && value == requestedValue)
        return;
    thumbPosition = position;
    value = requestedValue;
    if (invalidate)
        Invalidate(nullptr, 1);
}

void CUIScroll::SetBounds(const void* bounds, int redraw, int moveChildren)
{
    if (thumbImage)
    {
        const Rect16& rectangle = *static_cast<const Rect16*>(bounds);
        UpdateScrollTrack(*this, rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
    }
    CWindow::SetBounds(bounds, redraw, moveChildren);
}

void CUIScroll::SetFlags(unsigned int flags, int redraw)
{
    if (thumbImage)
        UpdateScrollTrack(*this, bounds[0], bounds[1], bounds[2], bounds[3]);
    CWindow::SetFlags(flags, redraw);
}

void CUIScroll::Draw(void* renderer, Rect16* clip)
{
    if (HasFlags(ScrollDisabled))
        thumbState = ScrollInactive;
    else if (thumbState == ScrollInactive)
        thumbState = ScrollIdle;

    if (!thumbImage)
        return;
    const bool vertical = HasFlags(ScrollVertical) != 0;
    const unsigned int transparentColor = thumbTransparentColor;
    CBitmap* image = thumbImage;
    const unsigned int frame = static_cast<unsigned char>(thumbStateFrames[thumbState]);
    const unsigned int width = static_cast<unsigned short>(thumbWidth);
    static_cast<CDC*>(renderer)->DrawBitmapRegion(image,
        vertical ? static_cast<unsigned short>(bounds[0]) : static_cast<unsigned short>(thumbPosition),
        vertical ? static_cast<unsigned short>(thumbPosition) : static_cast<unsigned short>(bounds[1]),
        width, static_cast<unsigned short>(image->height), frame * width, 0, transparentColor, 0);
}

int CUIScroll::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    int nextValue = value;
    if (notification.notificationCode == ScrollButtonActivated && notification.source)
    {
        if (notification.source->GetId() == decrementButtonId)
            nextValue -= smallStep;
        if (notification.source->GetId() == incrementButtonId)
            nextValue += smallStep;
    }
    if (notification.notificationCode == ScrollRepeatTick &&
        repeatSequence == notification.firstParameter && thumbState == ScrollPressed &&
        (pressedPart == ScrollBeforeThumb || pressedPart == ScrollAfterThumb))
    {
        nextValue = pressedPart == ScrollBeforeThumb ? value - downButtonPressedImage : downButtonPressedImage + value;
        if (HasFlags(ScrollRepeat))
            PostNotification(this, ScrollRepeatTick, repeatSequence, 0, repeatInterval);
    }

    if (nextValue >= buttonsImage)
        nextValue = buttonsImage;
    if (nextValue < minimum)
        nextValue = minimum;
    if (nextValue != value)
    {
        NotifyControl(targetId, ScrollStepChanged, nextValue, value, 0);
        if (HasFlags(ScrollUpdateValue))
            SetValue(nextValue, 1);
    }
    return CUIControl::HandleEvent(event);
}

void CUIScroll::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (HasFlags(ScrollDisabled) || !thumbImage)
    {
        CUIControl::HandleInputMessage(message, argument);
        return;
    }

    const Point16& point = *reinterpret_cast<const Point16*>(argument);
    const short oldState = thumbState;
    unsigned int pixel;
    short offset;
    if (HasFlags(ScrollVertical))
    {
        pixel = thumbImage->GetPixel(static_cast<unsigned short>(point.x - bounds[0]), static_cast<unsigned short>(point.y - thumbPosition));
        offset = static_cast<short>(point.y - thumbImage->height / 2 - thumbPosition);
    }
    else
    {
        pixel = point.x - thumbPosition < thumbWidth ?
            thumbImage->GetPixel(point.x - thumbPosition, static_cast<unsigned short>(point.y - bounds[1])) : ~0u;
        offset = static_cast<short>(point.x - thumbWidth / 2 - thumbPosition);
    }

    const short part = pixel == ~0u || pixel == thumbTransparentColor ?
        (offset < 0 ? ScrollBeforeThumb : ScrollAfterThumb) : ScrollThumb;
    switch (message)
    {
    case ScrollMouseEnter:
        if (thumbState == ScrollIdle || thumbState == ScrollInactive)
            thumbState = ScrollHover;
        if (thumbState == ScrollHover && pressedPart == ScrollNoPart)
            pressedPart = part;
        if (thumbState == ScrollPressedOutside && pressedPart == part)
            thumbState = ScrollPressed;
        if (thumbState == ScrollPressed && pressedPart != part)
            thumbState = ScrollPressedOutside;
        break;

    case ScrollMouseLeave:
        if (thumbState == ScrollHover)
        {
            pressedPart = ScrollNoPart;
            thumbState = ScrollIdle;
        }
        if (thumbState == ScrollPressed)
            thumbState = ScrollPressedOutside;
        break;

    case ScrollCancel:
        thumbState = ScrollIdle;
        pressedPart = ScrollNoPart;
        break;

    case ScrollMouseMove:
        if (thumbState == ScrollIdle || thumbState == ScrollInactive)
            thumbState = ScrollHover;
        if (thumbState == ScrollHover && pressedPart == ScrollNoPart)
            pressedPart = part;
        if ((thumbState == ScrollPressedOutside || thumbState == ScrollPressed) && pressedPart == ScrollThumb)
        {
            thumbPosition = static_cast<short>(thumbPosition + offset - g_scrollThumbDragOffset);
            if (thumbPosition < trackStart)
                thumbPosition = trackStart;
            if (thumbPosition > trackEnd)
                thumbPosition = trackEnd;
            Invalidate(nullptr, 1);

            const int oldValue = value;
            const int newValue = ScrollValueFromPosition(
                thumbPosition, trackStart, trackEnd, minimum, buttonsImage, oldValue);
            if (newValue != oldValue)
            {
                NotifyControl(targetId, ScrollDragging, newValue, oldValue, 0);
                if (HasFlags(ScrollUpdateValue))
                    value = newValue;
            }
        }
        break;

    case ScrollMouseUp:
        if (thumbState == ScrollPressedOutside || (thumbState == ScrollPressed && pressedPart == ScrollThumb))
        {
            const int oldValue = value;
            pressedPart = part;
            const int newValue = ScrollValueFromPosition(
                thumbPosition, trackStart, trackEnd, minimum, buttonsImage, oldValue);
            NotifyControl(targetId, ScrollDragFinished, newValue, value, 0);
            if (HasFlags(ScrollUpdateValue))
                value = newValue;
        }
        Invalidate(nullptr, 1);
        thumbState = thumbState == ScrollPressed;
        desktop->SetMouseCapture(nullptr);
        break;

    case ScrollMouseDown:
    case ScrollMouseDoubleClick:
        if (thumbState == ScrollHover)
        {
            thumbState = ScrollPressed;
            pressedPart = part;
            g_scrollThumbDragOffset = offset;
            desktop->SetMouseCapture(this);
            if (pressedPart != ScrollThumb)
            {
                const int oldValue = value;
                int newValue = pressedPart == ScrollBeforeThumb ? oldValue - downButtonPressedImage : oldValue + downButtonPressedImage;
                if (newValue >= buttonsImage)
                    newValue = buttonsImage;
                if (newValue < minimum)
                    newValue = minimum;
                if (newValue != oldValue)
                    NotifyControl(targetId, ScrollPageChanged, newValue, oldValue, 0);
                if (HasFlags(ScrollUpdateValue))
                    SetValue(newValue, 1);
                if (HasFlags(ScrollRepeat))
                {
                    ++repeatSequence;
                    PostNotification(this, ScrollRepeatTick, repeatSequence, 0, initialRepeatDelay);
                }
            }
        }
        break;
    }

    if (oldState != thumbState)
        Invalidate(nullptr, 1);
    CUIControl::HandleInputMessage(message, argument);
}

RepeatingScrollControl::RepeatingScrollControl(CWindow* parent)
    : CUIControl(parent, nullptr, ScrollControlFlags, 0, 0, nullptr),
      dragging(0),
      previousMouseCapture(nullptr)
{
}

void RepeatingScrollControl::Draw(void* renderer, Rect16* clipBounds)
{
    CMemoryDC* context = static_cast<CMemoryDC*>(renderer);
    if (buttonsImage)
    {
        context->DrawBitmapRegion(buttonsImage, static_cast<unsigned short>(bounds[0]),
            static_cast<unsigned short>(bounds[1]), ScrollButtonDrawExtent, ScrollButtonDrawExtent,
            0, 0, transparentColor, 0);
    }

    CBitmap* pressedImage = nullptr;
    if (pressedButton == UpScrollButton)
    {
        pressedImage = upButtonPressedImage;
    }
    else if (pressedButton == DownScrollButton)
    {
        pressedImage = downButtonPressedImage;
    }

    if (pressedImage)
    {
        context->DrawBitmapRegion(pressedImage, static_cast<unsigned short>(bounds[0]),
            static_cast<unsigned short>(bounds[1]), ScrollButtonDrawExtent, ScrollButtonDrawExtent,
            0, 0, transparentColor, 0);
    }
}

void RepeatingScrollControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16& position = *reinterpret_cast<const Point16*>(argument);
    switch (message)
    {
    case MouseMoveMessage:
        if (dragging)
        {
            const int delta = previousPosition.y - position.y - position.x + previousPosition.x;
            NotifyControl(targetId, ScrollDeltaNotification, delta, 0, 0);
            previousPosition = position;
        }
        break;

    case MousePressMessage:
    case MouseDoubleClickMessage:
        if (!dragging)
        {
            scrollDirection = 0;
            pressedButton = NoScrollButton;
            unsigned int pixel = upButtonPressedImage->GetPixel(
                static_cast<unsigned short>(position.x - bounds[0]),
                static_cast<unsigned short>(position.y - bounds[1]));
            if (pixel != InvalidBitmapPixel && pixel != transparentColor)
            {
                scrollDirection = 1;
                pressedButton = UpScrollButton;
            }
            else
            {
                pixel = downButtonPressedImage->GetPixel(
                    static_cast<unsigned short>(position.x - bounds[0]),
                    static_cast<unsigned short>(position.y - bounds[1]));
                if (pixel != InvalidBitmapPixel && pixel != transparentColor)
                {
                    scrollDirection = -1;
                    pressedButton = DownScrollButton;
                }
            }

            previousPosition = position;
            if (scrollDirection)
            {
                dragging = 1;
                previousMouseCapture = desktop->GetMouseCapture();
                desktop->SetMouseCapture(this);
                NotifyControl(targetId, ScrollDeltaNotification, scrollDirection, 0, 0);
                PostNotification(this, ScrollRepeatNotification, 0, 0, ScrollRepeatDelay);
            }
        }
        Invalidate(nullptr, 1);
        break;

    case MouseReleaseMessage:
        if (dragging)
        {
            desktop->SetMouseCapture(previousMouseCapture);
            dragging = 0;
        }
        pressedButton = NoScrollButton;
        Invalidate(nullptr, 1);
        break;
    }
}

int RepeatingScrollControl::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == ScrollRepeatNotification && dragging &&
        previousPosition.x >= bounds[0] && previousPosition.x <= bounds[2] &&
        previousPosition.y >= bounds[1] && previousPosition.y <= bounds[3])
    {
        const int amount = scrollDirection / ScrollAccelerationDivisor + (scrollDirection > 0 ? 1 : -1);
        NotifyControl(targetId, ScrollDeltaNotification, amount, 0, 0);
        scrollDirection = static_cast<int>(static_cast<unsigned int>(scrollDirection) << 1);
        PostNotification(this, ScrollRepeatNotification, 0, 0, ScrollRepeatDelay);
    }
    return CUIControl::HandleEvent(event);
}

const char* CVXUIBmpScrollCtl::GetClassName()
{
    return g_cvxUIBmpScrollCtlClassName;
}

void* CVXUIBmpScrollCtl::CastTo(const char* className)
{
    if (className == g_cvxUIBmpScrollCtlClassName)
    {
        return this;
    }
    return CUIControl::CastTo(className);
}

CVXUIBmpScrollCtl::CVXUIBmpScrollCtl(
    CWindow* parent, const void* initialBounds, unsigned int style, unsigned int id, unsigned int target)
    : CUIControl(parent, initialBounds, style, id, target, nullptr),
      bitmap(nullptr),
      pixelsPerSecond(0),
      updateInterval(0),
      scrollStartTime(0)
{
}

const char* CVXUIBmpScrollCtl::StartScrolling(
    CBitmap* scrollBitmap, unsigned short speed, unsigned int interval)
{
    bitmap = scrollBitmap;
    pixelsPerSecond = static_cast<short>(speed);
    updateInterval = interval;

    if (desktop && desktop->owner && desktop->owner->dispatcher)
    {
        scrollStartTime = desktop->owner->dispatcher->GetEventStamp();
    }

    initialScrollOffset = g_keyboardInput->GetEventStamp() %
        static_cast<unsigned int>(bitmap->width);
    SubmitTimedEvent(this, BitmapScrollTick, 0, 0, 0);
    PostNotification(this, BitmapScrollTick, 0, 0, 0);
    return nullptr;
}

int CVXUIBmpScrollCtl::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode != BitmapScrollTick)
    {
        return CUIControl::HandleEvent(event);
    }

    const unsigned int elapsed = notification.secondStamp - scrollStartTime;
    const unsigned int advance = elapsed * static_cast<unsigned int>(pixelsPerSecond) / MillisecondsPerSecond;
    scrollOffset = (advance + initialScrollOffset) % static_cast<unsigned int>(bitmap->width);
    Invalidate(nullptr, 1);
    PostNotification(this, BitmapScrollTick, 0, 0, updateInterval);
    return 0;
}

void CVXUIBmpScrollCtl::Draw(void* renderer, Rect16* clipBounds)
{
    if (!bitmap)
    {
        return;
    }

    CMemoryDC* context = static_cast<CMemoryDC*>(renderer);
    context->DrawBitmapRegion(bitmap, static_cast<unsigned short>(bounds[0] - scrollOffset),
        static_cast<unsigned short>(bounds[1]), BitmapScrollDrawExtent, BitmapScrollDrawExtent,
        0, 0, AllBitmapOptions, 0);
    CBitmap* nextBitmap = bitmap;
    context->DrawBitmapRegion(nextBitmap,
        static_cast<unsigned short>(nextBitmap->width - scrollOffset + bounds[0]),
        static_cast<unsigned short>(bounds[1]), BitmapScrollDrawExtent, BitmapScrollDrawExtent,
        0, 0, AllBitmapOptions, 0);
}
