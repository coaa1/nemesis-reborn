#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
class Point16;
class Rect16;

#pragma pack(push, 2)
class CUIScroll : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIScroll();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void SetFlags(unsigned int flags, int redraw);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void SetValue(int value, int invalidate);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIScroll(CWindow* parent, const void* initialBounds, unsigned int initialFlags, int id, unsigned long target);
    const char* ConfigureThumb(unsigned int decrementButtonId, unsigned int incrementButtonId, CBitmap* image, int sampleX, int sampleY, const char* stateFrames);
    void SetRange(int minimum, int maximum, int pageStep, int smallStep, unsigned int context);

    int minimum;
    int buttonsImage;
    int value;
    int downButtonPressedImage;
    int smallStep;
    short trackStart;
    short trackEnd;
    short thumbPosition;
    unsigned int decrementButtonId;
    unsigned int incrementButtonId;
    unsigned long backgroundId;
    CBitmap* thumbImage;
    signed char thumbStateFrames[5];
    unsigned int thumbTransparentColor;
    short thumbWidth;
    short thumbState;
    short pressedPart;
    int initialRepeatDelay;
    int repeatInterval;
    int repeatSequence;
};

class CVXUIBmpScrollCtl : public CUIControl, virtual public CObject
{
public:
    virtual ~CVXUIBmpScrollCtl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual const char* StartScrolling(CBitmap* bitmap, unsigned short pixelsPerSecond, unsigned int updateInterval);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIBmpScrollCtl(CWindow* parent, const void* initialBounds, unsigned int style, unsigned int id, unsigned int target);

    CBitmap* bitmap;
    short pixelsPerSecond;
    unsigned int updateInterval;
    unsigned int scrollStartTime;
    unsigned int scrollOffset;
    unsigned int initialScrollOffset;
};

class RepeatingScrollControl : public CUIControl
{
public:
    virtual ~RepeatingScrollControl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    RepeatingScrollControl(CWindow* parent);

    int scrollDirection;
    CBitmap* buttonsImage;
    CBitmap* upButtonPressedImage;
    CBitmap* downButtonPressedImage;
    Point16 previousPosition;
    int dragging;
    CWindow* previousMouseCapture;
    unsigned int transparentColor;
    int pressedButton;
};
#pragma pack(pop)

extern const char* g_cvxUIBmpScrollCtlClassName;
extern short g_scrollThumbDragOffset;
