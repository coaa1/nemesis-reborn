#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "graphics/TextImage.h"
#include "graphics/VXImage.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CBitmap;
class CImage;
class CTextImage;
class CUIControl;
class CWindow;
struct PropertyColor;
class Rect16;
struct WindowEvent;

#pragma pack(push, 2)
class CButtonImage : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CButtonImage();
    virtual void Draw(void* renderer, int x, int y, int unusedWidth, int unusedHeight, int offsetX, int offsetY);
    virtual unsigned short GetWidth();
    virtual unsigned short GetImageHeight();
    virtual int SetImageDimensions(unsigned short width, unsigned short height);
    virtual int SetImageColorTableLayout(unsigned int column, unsigned int stride);
    virtual int SetImageColorTableColumn(unsigned int column);
    virtual int SetImageColorTableStride(unsigned int stride);
    virtual unsigned int GetImageColorTableColumn();
    virtual unsigned int GetImageColorTableStride();
    virtual int SetImageColorTableRowPair(int row, int rowCompanion);
    virtual unsigned int GetImageColorTableRow();
    virtual unsigned int GetImageColorTableRowCompanion();
    virtual const char* LoadImage(const char* filename, unsigned int flags);
    virtual void* GetImageData(unsigned int imageIndex);
    virtual int ReleaseImage();
    virtual void ConfigureImageDimensionsAndRows(unsigned int width, unsigned int height, unsigned int row, unsigned int rowCompanion);
    virtual void SetColors(unsigned int lightColor, unsigned int darkColor, unsigned int fillColor);
    CButtonImage();

    PropertyColor lightColors[10];
    PropertyColor darkColors[10];
    PropertyColor fillColors[10];
    unsigned int resolvedLightColor;
    unsigned int resolvedDarkColor;
    unsigned int resolvedFillColor;
    unsigned short width;
    unsigned short height;
    unsigned int colorTableColumn;
    unsigned int colorTableStride;
    unsigned int colorTableRow;
    unsigned int colorTableRowCompanion;
};

class CUIButton : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIButton() {}
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void SetValue(short value, int invalidate);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIButton(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId);
    int SetImage(CBitmap* image, int transparentSampleX, int transparentSampleY, const char* frameMapping, short valueCount);

    short interactionState;
    unsigned char stateFrameMap[5];
    CBitmap* image;
    int transparentColor;
    short frameWidth;
    short frameHeight;
    int initialRepeatDelay;
    int repeatInterval;
    unsigned int repeatToken;
    int alternatePress;
    short valueCount;
    short value;
};

class CUIImgButton : public CUIButton, virtual public CObject
{
public:
    virtual ~CUIImgButton();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIImgButton(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId);
    void ConfigureImageStateCodes(CImage* source, const char* text);

    CTextImage* contentImage;
};
#pragma pack(pop)

void ReleaseImageButtonDrawable(CUIControl* owner);
int PlayUiClickSound(const WindowEvent* event);

extern const char* g_buttonImageClassName;
