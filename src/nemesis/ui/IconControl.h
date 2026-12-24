#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "ui/Control.h"
#include "ui/SelectionRequirement.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
struct DisplaySettings;
class Rect16;

#pragma pack(push, 2)
class SentinelIndexIconControl : public CUIControl
{
public:
    virtual ~SentinelIndexIconControl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    SentinelIndexIconControl(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId);

    DisplaySettings displaySettings;
    int sampledPixelEnabled;
    unsigned int sampledPixel;
    CBitmap* image;
};

class SentinelIndexControl : public CUIControl
{
public:
    virtual ~SentinelIndexControl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    SentinelIndexControl(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int unusedArgument);

    DisplaySettings displaySettings;
};
#pragma pack(pop)
