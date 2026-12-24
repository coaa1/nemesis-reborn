#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "graphics/Bitmap.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
struct IniColor;
class Rect16;

#pragma pack(push, 2)
class CUIBkgnd : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIBkgnd();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIBkgnd(CWindow* parent, const void* bounds, unsigned int flags, int id, unsigned long targetId);
    int InitializeColors(const unsigned int* fillColor, const unsigned int* borderColor1, const unsigned int* borderColor2, const unsigned int* innerBorderColor1, const unsigned int* innerBorderColor2);
    void SetColors(const unsigned int* fillColor, const unsigned int* borderColor1, const unsigned int* borderColor2, const unsigned int* innerBorderColor1, const unsigned int* innerBorderColor2);
    void SetColors(const IniColor* fillColor, const unsigned int* borderColor1,
        const unsigned int* borderColor2, const unsigned int* innerBorderColor1, const unsigned int* innerBorderColor2)
    {
        unsigned int packedColor = 0;
        if (fillColor)
        {
            packedColor = fillColor->blue | (fillColor->green << 8) |
                (fillColor->red << 16) | (fillColor->reserved << 24);
        }
        SetColors(fillColor ? &packedColor : nullptr,
            borderColor1, borderColor2, innerBorderColor1, innerBorderColor2);
    }

    int fillEnabled;
    int borderEnabled;
    int innerBorderEnabled;
    unsigned int fillColor;
    unsigned int borderColors[2];
    unsigned int innerBorderColors[2];
    unsigned int cachedFillColor;
    unsigned int cachedBorderColors[2];
    unsigned int cachedInnerBorderColors[2];
};

class CUIDarkFrame : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIDarkFrame();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIDarkFrame(CWindow* parent, const void* bounds, unsigned int flags, int id, unsigned long targetId);
};

class CUIFrame : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIFrame();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void SetFrame(short frame, int update);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIFrame(CWindow* parent, const void* bounds, unsigned int flags, int id, unsigned long targetId);
    int InitializeImage(CBitmap* image, int colorKeyX, int colorKeyY, short frameCount, short leftInset, short rightInset, short topInset, short bottomInset);

    unsigned short frameState;
    unsigned int frameResetValue;
    unsigned char frameResetFlag;
    short frameCount;
    short frameIndex;
    short leftInset;
    short rightInset;
    short topInset;
    short bottomInset;
    CBitmap* image;
    unsigned int colorKey;
    short frameWidth;
    short frameHeight;
    unsigned char reserved[16];   // allocated by the original, never read or written
};
#pragma pack(pop)

extern const char* g_cuiFrameClassName;
extern const char* g_classNameCUIDarkFrame;
