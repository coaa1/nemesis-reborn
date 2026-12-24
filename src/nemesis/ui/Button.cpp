#include "ui/Button.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/ObjectProperties.h"
#include "game/GameSoundManager.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int UnresolvedButtonColor = 0xffffffffu;
const unsigned int UiClickNotification = 0x12345604u;
const unsigned int FontResourceType = 13;
const unsigned int UiSoundPriority = 300;
const unsigned int UiSoundCategory = 6;
const unsigned int FullUiSoundVolume = 100;
const int SolidButtonBorder = 0xffff;
constexpr unsigned int Disabled = 0x200;
constexpr unsigned int RepeatPress = 0x01000000;
constexpr unsigned int CycleValues = 0x02000000;
constexpr unsigned int RaiseOnHover = 0x04000000;
constexpr unsigned int AlternateClick = 0x08000000;
constexpr unsigned int ToggleValue = 0x10000000;
constexpr unsigned int ClickNotification = 0x12345604;
constexpr unsigned int RepeatNotification = 0x12345605;
constexpr unsigned int StateNotification = 0x12345606;
constexpr unsigned int AlternateNotification = 0x12345607;
constexpr int DefaultInitialRepeatDelay = 1000;
constexpr int DefaultRepeatInterval = 300;

enum ButtonState
{
    Idle = 0,
    Hovered = 1,
    PressedOutside = 2,
    PressedInside = 3,
    DisabledFrame = 4
};

enum ButtonMessage
{
    PointerEnter = 1,
    PointerLeave = 2,
    ResetInteraction = 3,
    HoverMessage = 0x101,
    PrimaryPress = 0x111,
    ReleasePress = 0x112,
    AlternatePress = 0x113
};

constexpr int InitialRepeatDelay = 1000;
constexpr int RepeatInterval = 300;
const unsigned int DisabledButtonWindow = 0x200;
const unsigned int CenterButtonText = 0x20000000;
const int DisabledButtonState = 4;
const int UnboundedButtonImageExtent = 32000;
const unsigned int CoordinateBits = 16;
const unsigned int kDisabledWindowFlag = 0x200;
const unsigned int kImageDependentWindowFlag = 1;
const unsigned int kFrameColumnSignExtension = 0xffff0000u;
const int kDisabledButtonState = 4;
const int kInitialButtonRepeatDelay = 1000;
const int kButtonRepeatInterval = 300;
const int kButtonStateCount = 5;

short DecodeButtonStateFrames(unsigned char (&stateFrames)[kButtonStateCount], const char* mapping)
{
    stl::fill(stateFrames, stateFrames + kButtonStateCount, 0);
    short frameCount = 1;
    if (!mapping)
    {
        return frameCount;
    }

    unsigned int position = static_cast<unsigned int>(strlen(mapping)) - 1;
    for (;; --position)
    {
        const unsigned short lowPosition = static_cast<unsigned short>(position);
        const short index = static_cast<short>(lowPosition);
        const signed char character = static_cast<signed char>(mapping[index]);
        const short frame = static_cast<short>(isdigit(character) ? character - '1' : toupper(character) - 'A');
        if (frameCount <= frame)
        {
            frameCount = static_cast<short>(frame + 1);
        }
        if (lowPosition < kButtonStateCount)
        {
            stateFrames[index] = static_cast<unsigned char>(frame);
        }
        if (lowPosition == 0)
        {
            return frameCount;
        }
    }
}

const int StateCount = 5;
}

const char* CButtonImage::GetClassName()
{
    return g_buttonImageClassName;
}

void* CButtonImage::CastTo(const char* className)
{
    if (className == g_buttonImageClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CButtonImage::CButtonImage()
    : lightColors{}, darkColors{}, fillColors{},
      resolvedLightColor(UnresolvedButtonColor),
      resolvedDarkColor(UnresolvedButtonColor),
      resolvedFillColor(UnresolvedButtonColor),
      width(0), height(0),
      colorTableColumn(0), colorTableStride(0), colorTableRow(1), colorTableRowCompanion(1)
{
}

void CButtonImage::ConfigureImageDimensionsAndRows(
    unsigned int imageWidth, unsigned int imageHeight, unsigned int row, unsigned int rowCompanion)
{
    width = static_cast<unsigned short>(imageWidth);
    height = static_cast<unsigned short>(imageHeight);
    colorTableRow = row;
    colorTableRowCompanion = rowCompanion;
}

void CButtonImage::SetColors(unsigned int lightColor, unsigned int darkColor, unsigned int fillColor)
{
    const unsigned int index = colorTableRow * colorTableStride + colorTableColumn;
    lightColors[index] = lightColor;
    darkColors[index] = darkColor;
    fillColors[index] = fillColor;
}

void CButtonImage::Draw(void* renderer, int x, int y, int unusedWidth, int unusedHeight, int offsetX, int offsetY)
{
    CDC* context = static_cast<CDC*>(renderer);
    if (resolvedLightColor == UnresolvedButtonColor)
    {
        const unsigned int index = colorTableRow * colorTableStride + colorTableColumn;
        context->LocalToSurface(&lightColors[index], &resolvedLightColor);
        context->LocalToSurface(&darkColors[index], &resolvedDarkColor);
        context->LocalToSurface(&fillColors[index], &resolvedFillColor);
    }

    --width;
    --height;
    const int left = x - offsetX;
    const int top = y - offsetY;
    context->DrawLine(left, top, width - offsetX + x - 1, top, resolvedLightColor, SolidButtonBorder);
    context->DrawLine(left, top, left, y + static_cast<unsigned short>(height - offsetY),
        resolvedLightColor, SolidButtonBorder);
    context->DrawLine(left + 1, y + static_cast<unsigned short>(height - offsetY),
        x + static_cast<unsigned short>(width - offsetX),
        y + static_cast<unsigned short>(height - offsetY), resolvedDarkColor, SolidButtonBorder);
    const int right = x + static_cast<unsigned short>(width - offsetX);
    context->DrawLine(right, top, right, y + static_cast<unsigned short>(height - offsetY) - 1,
        resolvedDarkColor, SolidButtonBorder);
    Rect16 interior;
    interior.left = static_cast<short>(left + 1);
    interior.top = static_cast<short>(top + 1);
    interior.right = static_cast<short>(x + static_cast<unsigned short>(width - offsetX) - 1);
    interior.bottom = static_cast<short>(y + static_cast<unsigned short>(height - offsetY) - 1);
    context->FillRect(&interior, resolvedFillColor);
    ++width;
    ++height;
}

unsigned short CButtonImage::GetWidth()
{
    return width;
}

unsigned short CButtonImage::GetImageHeight()
{
    return height;
}

int CButtonImage::SetImageDimensions(unsigned short imageWidth, unsigned short imageHeight)
{
    width = imageWidth;
    height = imageHeight;
    return 0;
}

int CButtonImage::SetImageColorTableLayout(unsigned int column, unsigned int stride)
{
    colorTableColumn = column;
    colorTableStride = stride;
    resolvedLightColor = UnresolvedButtonColor;
    return 0;
}

int CButtonImage::SetImageColorTableColumn(unsigned int column)
{
    colorTableColumn = column;
    resolvedLightColor = UnresolvedButtonColor;
    return 0;
}

int CButtonImage::SetImageColorTableStride(unsigned int stride)
{
    colorTableStride = stride;
    resolvedLightColor = UnresolvedButtonColor;
    return 0;
}

unsigned int CButtonImage::GetImageColorTableColumn()
{
    return colorTableColumn;
}

unsigned int CButtonImage::GetImageColorTableStride()
{
    return colorTableStride;
}

unsigned int CButtonImage::GetImageColorTableRow()
{
    return colorTableRow;
}

unsigned int CButtonImage::GetImageColorTableRowCompanion()
{
    return colorTableRowCompanion;
}

int CButtonImage::SetImageColorTableRowPair(int row, int rowCompanion)
{
    colorTableRow = row;
    colorTableRowCompanion = rowCompanion;
    SetImageColorTableLayout(0, 0);
    return 0;
}

const char* CUIButton::GetClassName()
{
    return g_cUIButtonClassName;
}

void* CUIButton::CastTo(const char* className)
{
    if (className == g_cUIButtonClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUIButton::CUIButton(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags,
                    int id, unsigned long notificationTargetId)
    : CUIControl(parentWindow, initialBounds, initialFlags, id, notificationTargetId, nullptr)
{
    interactionState = Idle;
    value = 0;
    repeatToken = 0;
    image = nullptr;
    transparentColor = -1;
    initialRepeatDelay = DefaultInitialRepeatDelay;
    repeatInterval = DefaultRepeatInterval;
    valueCount = 1;
}

CUIImgButton::~CUIImgButton()
{
}

void CUIButton::SetValue(short newValue, int invalidate)
{
    if (valueCount == 0)
        valueCount = 1;
    const short remainder = static_cast<short>(newValue % valueCount);
    if (invalidate && remainder != value)
        Invalidate(nullptr, 1);
    value = remainder;
}

int CUIButton::HitTest(const void* point)
{
    if (!CUIControl::HitTest(point))
    {
        return 0;
    }
    if (transparentColor == -1 || !image)
    {
        return 1;
    }

    const Point16& position = *static_cast<const Point16*>(point);
    const short x = static_cast<short>(position.x - bounds[0]);
    const short y = static_cast<short>(position.y - bounds[1]);
    if (y > frameHeight || x > frameWidth)
    {
        return 0;
    }

    const unsigned short sampleY = static_cast<unsigned short>(y + value * frameHeight);
    const unsigned int packedSample = static_cast<unsigned short>(x) |
        (static_cast<unsigned int>(sampleY) << CoordinateBits);
    const unsigned int pixel = image->GetPixel(packedSample, sampleY);
    return pixel != static_cast<unsigned int>(transparentColor) && pixel != ~0u;
}

void CUIButton::Draw(void* renderer, Rect16* unusedBounds)
{
    short state = interactionState;
    if (HasFlags(kDisabledWindowFlag))
    {
        state = kDisabledButtonState;
    }
    if (!image)
    {
        return;
    }

    CDC* drawingContext = static_cast<CDC*>(renderer);
    const unsigned int columnSign = state < 0 ? kFrameColumnSignExtension : 0;
    const unsigned int column = columnSign | stateFrameMap[state];
    const int sourceX = column * static_cast<unsigned short>(frameWidth);
    const int sourceY = static_cast<unsigned short>(value * frameHeight);
    drawingContext->DrawBitmapRegion(image, static_cast<unsigned short>(bounds[0]),
        static_cast<unsigned short>(bounds[1]), static_cast<unsigned short>(frameWidth),
        static_cast<unsigned short>(frameHeight), sourceX, sourceY, transparentColor, 0);
}

int CUIButton::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (repeatToken == notification.firstParameter &&
        notification.notificationCode == RepeatNotification && interactionState == PressedInside)
    {
        if (!HasFlags(Disabled))
        {
            PostNotification(reinterpret_cast<unsigned int>(this), RepeatNotification, repeatToken, 0, repeatInterval);
            NotifyControl(targetId, ClickNotification, controlId, value, 0);
        }
    }
    return CUIControl::HandleEvent(event);
}

void CUIButton::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const short oldState = interactionState;
    switch (message)
    {
    case PointerEnter:
        if (oldState == PressedOutside)
            interactionState = PressedInside;
        // Entering also applies hover behavior.
    case HoverMessage:
        if (interactionState == Idle)
            interactionState = Hovered;
        if (HasFlags(RaiseOnHover))
        {
            if (!HasFlags(Disabled) && nextSibling)
                static_cast<CUIDialog*>(parent)->BringChildToFront(this, 1);
        }
        break;
    case PointerLeave:
        if (oldState == Hovered)
            interactionState = Idle;
        if (interactionState == PressedInside)
            interactionState = PressedOutside;
        break;
    case ResetInteraction:
        interactionState = Idle;
        break;
    case PrimaryPress:
    case AlternatePress:
        if (!HasFlags(Disabled) && interactionState == Hovered)
        {
            interactionState = PressedInside;
            desktop->SetMouseCapture(this);
            if (HasFlags(RepeatPress))
            {
                ++repeatToken;
                PostNotification(reinterpret_cast<unsigned int>(this), RepeatNotification, repeatToken, 0,
                                 initialRepeatDelay);
            }
            if (HasFlags(AlternateClick))
                alternatePress = message == AlternatePress;
        }
        break;
    case ReleasePress:
        if (!HasFlags(Disabled))
        {
            if (interactionState == PressedInside)
            {
                desktop->SetMouseCapture(nullptr);
                interactionState = Hovered;
                if (HasFlags(CycleValues))
                    value = static_cast<short>((value + 1) % valueCount);
                else if (HasFlags(ToggleValue))
                    value = static_cast<short>((value + 1) % 2);
                if (HasFlags(AlternateClick) && alternatePress)
                    NotifyControl(targetId, AlternateNotification, controlId, value, 0);
                else
                    NotifyControl(targetId, ClickNotification, controlId, value, 0);
            }
            if (interactionState == PressedOutside)
            {
                desktop->SetMouseCapture(nullptr);
                interactionState = Idle;
            }
        }
        break;
    }
    if (interactionState != oldState && !HasFlags(Disabled))
    {
        Invalidate(nullptr, 1);
        NotifyControl(targetId, StateNotification, interactionState, oldState, 0);
    }
    CUIControl::HandleInputMessage(message, argument);
}

int CUIButton::SetImage(CBitmap* buttonImage, int transparentSampleX, int transparentSampleY,
                       const char* frameMapping, short numberOfValues)
{
    transparentColor = -1;
    image = buttonImage;
    if (buttonImage)
    {
        transparentColor = buttonImage->GetPixel(transparentSampleX, transparentSampleY);
    }

    const short frameColumnCount = DecodeButtonStateFrames(stateFrameMap, frameMapping);
    const short effectiveValueCount = numberOfValues < 1 ? 1 : numberOfValues;
    valueCount = effectiveValueCount;
    interactionState = 0;
    value = 0;
    if (image)
    {
        frameWidth = static_cast<short>(buttonImage->width / frameColumnCount);
        frameHeight = static_cast<short>(buttonImage->height / effectiveValueCount);
        if (static_cast<short>(bounds[2] - bounds[0] + 1) == 0)
        {
            bounds[2] = static_cast<short>(bounds[2] + frameWidth);
        }
        if (static_cast<short>(bounds[3] - bounds[1] + 1) == 0)
        {
            bounds[3] = static_cast<short>(bounds[3] + frameHeight);
        }
    }

    const bool matchesImageBounds = transparentColor == -1 &&
        static_cast<short>(bounds[2] - bounds[0] + 1) == frameWidth &&
        static_cast<short>(bounds[3] - bounds[1] + 1) == frameHeight;
    ModifyFlags(matchesImageBounds ? 0 : kImageDependentWindowFlag,
        matchesImageBounds ? kImageDependentWindowFlag : 0, 0);
    repeatToken = 0;
    initialRepeatDelay = kInitialButtonRepeatDelay;
    repeatInterval = kButtonRepeatInterval;
    return 0;
}

const char* CUIImgButton::GetClassName()
{
    return g_classNameCUIImgButton;
}

void* CUIImgButton::CastTo(const char* className)
{
    if (className == g_classNameCUIImgButton)
    {
        return this;
    }
    return CUIButton::CastTo(className);
}

CUIImgButton::CUIImgButton(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags,
                         int id, unsigned long notificationTargetId)
    : CUIButton(parentWindow, initialBounds, initialFlags, id, notificationTargetId), contentImage(nullptr)
{
}

void CUIImgButton::Draw(void* renderer, Rect16* unusedBounds)
{
    if (HasFlags(CenterButtonText))
    {
        CTextImage* textImage = contentImage
            ? static_cast<CTextImage*>(contentImage->CastTo(g_classNameCTextImage)) : nullptr;
        textImage->CenterText();
        ModifyFlags(0, CenterButtonText, 1);
    }

    short state = interactionState;
    if (HasFlags(DisabledButtonWindow))
    {
        state = DisabledButtonState;
    }
    if (!contentImage)
    {
        return;
    }

    contentImage->SetOffset(stateFrameMap[state], value);
    contentImage->Draw(renderer, static_cast<unsigned short>(bounds[0]),
        static_cast<unsigned short>(bounds[1]), UnboundedButtonImageExtent, UnboundedButtonImageExtent, 0, 0);
}

void CUIImgButton::ConfigureImageStateCodes(CImage* source, const char* text)
{
    stl::fill(stateFrameMap, stateFrameMap + StateCount, 0);
    if (text)
    {
        // The index wraps, so an empty text is walked down from -1.
        unsigned short index = static_cast<unsigned short>(strlen(text) - 1);
        do
        {
            const int character = text[static_cast<short>(index)];
            const int frame = isdigit(character) ? character - '1' : toupper(character) - 'A';
            if (index < StateCount)
            {
                stateFrameMap[index] = static_cast<unsigned char>(frame);
            }
        } while (index-- != 0);
    }

    if (source)
    {
        valueCount = static_cast<short>(source->GetCellHeight());
        frameWidth = static_cast<short>(source->GetWidth());
        frameHeight = static_cast<short>(source->GetRows());
        // Text and bitmap images share the CImage interface but have no common image base class.
        contentImage = reinterpret_cast<CTextImage*>(source);
        const bool transparent = source->HasTransparency() != 0;
        ModifyFlags(transparent, !transparent, 0);
    }

    interactionState = 0;
    value = 0;
    initialRepeatDelay = InitialRepeatDelay;
    repeatInterval = RepeatInterval;
    repeatToken = 0;
}

void ReleaseImageButtonDrawable(CUIImgButton* owner)
{
    if (owner->contentImage)
    {
        CTextImage* textImage = static_cast<CTextImage*>(owner->contentImage->CastTo(g_classNameCTextImage));
        if (textImage && textImage->font)
        {
            g_resourceManager->ReleaseResource(FontResourceType,
                reinterpret_cast<unsigned int*>(&textImage->font));
        }
    }

    if (owner->contentImage)
    {
        delete owner->contentImage;
        owner->contentImage = nullptr;
    }
}

int PlayUiClickSound(const WindowEvent* event)
{
    if (event->notificationCode == UiClickNotification)
    {
        g_soundManager->PlaySound("Sounds/UI/click.wav", UiSoundPriority, UiSoundCategory,
            -1, -1, 0, FullUiSoundVolume);
    }
    return 1;
}
