#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/Palette.h"
#include "platform/WindowEventDispatcher.h"
#include "platform/Win32.h"

class CBitmap;
class CPalette;
struct PixelBlitter;
class Point16;
class Rect16;
class WindowEventDispatcher;

#pragma pack(push, 2)
// A pixel rectangle conversion dispatch entry.
struct PixelBlitter
{

    void (__cdecl *draw)(const unsigned char*, unsigned char*, short, short, short, short, unsigned int, unsigned int, CPalette*, CPalette*);
};

class CDC : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CDC()
    {
    }
    virtual void GetOrigin(Point16* origin);
    virtual void OffsetOrigin(short deltaX, short deltaY);
    virtual void GetClipRect(Rect16* rectangle);
    virtual void SetClipRect(const void* rectangle);
    virtual void* GetBounds(void* bounds);
    virtual void GetDirtyRect(Rect16* rectangle);
    virtual void InvalidateRect(Rect16* rectangle);
    virtual void LocalToSurface(const void* localPoint, void* surfacePoint);
    virtual void SurfaceToLocal(const void* surfacePoint, void* localPoint);
    virtual unsigned int GetPixel(int x, int y);
    virtual void DrawPixel(short x, short y, unsigned int color);
    virtual void DrawLine(short startX, short startY, short endX, short endY, unsigned int color, int style);
    virtual void FillRect(const void* rectangle, unsigned int color);
    virtual void DrawCircle(int centerX, int centerY, short radius, unsigned int color);
    virtual void DrawText(CBitmap* source, short destinationX, short destinationY, short width, short height, short sourceX, short sourceY);
    virtual void DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor);
    virtual void BlitTransparentBitmap(CBitmap* bitmap, const void* position);
    virtual void IgnoreTenDrawingArguments(CBitmap* sourceBitmap, PixelBlitter* blitTable, short destinationX, short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor);
    virtual void StretchBitmap(CBitmap* bitmap, const void* sourceRect, const void* destinationRect, unsigned int flags);
    virtual void SetColorTable(const void* colorTable);
    virtual CBitmap* GetBackingBitmap();
    virtual void DrawRect(const void* rectangle, unsigned int color, unsigned int pattern);
    virtual void DrawBeveledRect(const void* rectangle, unsigned int topLeftColor, unsigned int bottomRightColor);
    virtual void DrawImageAtAnchor(const void* image, const void* position);
    virtual void TileImageRegion(unsigned int first, unsigned int last, CBitmap* image, const void* sourceRectangle, unsigned int option1, unsigned int option2, short phaseX, short phaseY);
    virtual void DrawNineSlice(const void* destinationRect, CBitmap* image, const void* sourceRect, unsigned int leftWidth, unsigned int middleWidth, unsigned int topHeight, unsigned int middleHeight, unsigned int option1, int option2);
    CDC();

    short clipLeft;
    short clipTop;
    short clipRight;
    short clipBottom;
    short boundsLeft;
    short boundsTop;
    short boundsRight;
    short boundsBottom;
    short originX;
    short originY;
};

class CMemoryDC : public CDC
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CMemoryDC();
    virtual void LocalToSurface(const void* localPoint, void* surfacePoint);
    virtual void SurfaceToLocal(const void* surfacePoint, void* localPoint);
    virtual unsigned int GetPixel(int x, int y);
    virtual void DrawPixel(short x, short y, unsigned int color);
    virtual void DrawLine(short startX, short startY, short endX, short endY, unsigned int color, int style);
    virtual void FillRect(const void* rectangle, unsigned int color);
    virtual void DrawCircle(int centerX, int centerY, short radius, unsigned int color);
    virtual void DrawText(CBitmap* source, short destinationX, short destinationY, short width, short height, short sourceX, short sourceY);
    virtual void DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor);
    virtual void IgnoreTenDrawingArguments(CBitmap* sourceBitmap, PixelBlitter* blitTable, short destinationX, short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor);
    virtual CBitmap* GetBackingBitmap();
    virtual void TileImageRegion(unsigned int first, unsigned int last, CBitmap* image, const void* sourceRectangle, unsigned int option1, unsigned int option2, short phaseX, short phaseY);
    CMemoryDC(CBitmap* bitmap);

    CBitmap* bitmap;
    unsigned char* pixels;
};

class GdiDrawingContext : public CDC
{
public:
    virtual ~GdiDrawingContext();
    virtual void DrawPixel(short x, short y, unsigned int color);
    virtual void DrawLine(short startX, short startY, short endX, short endY, unsigned int color, int style);
    virtual void FillRect(const void* rectangle, unsigned int color);
    virtual void DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor);
    GdiDrawingContext(HDC dc, const Rect16& bounds, WindowEventDispatcher& dispatcher, unsigned int& startStamp)
    {
        deviceContext = dc;
        boundsLeft = bounds.left;
        boundsTop = bounds.top;
        boundsRight = bounds.right;
        boundsBottom = bounds.bottom;
        clipLeft = bounds.left;
        clipTop = bounds.top;
        clipRight = bounds.right;
        clipBottom = bounds.bottom;
        OffsetOrigin(static_cast<unsigned short>(bounds.left), static_cast<unsigned short>(bounds.top));
        startStamp = dispatcher.GetEventStamp();
    }
    GdiDrawingContext(HDC dc, const Rect16& bounds)
    {
        deviceContext = dc;
        boundsLeft = bounds.left;
        boundsTop = bounds.top;
        boundsRight = bounds.right;
        boundsBottom = bounds.bottom;
        clipLeft = bounds.left;
        clipTop = bounds.top;
        clipRight = bounds.right;
        clipBottom = bounds.bottom;
    }

    void* deviceContext;
};
#pragma pack(pop)

extern const char* g_dcClassName;
extern const char* g_memoryDCClassName;
extern PixelBlitter g_defaultPixelBlitTable[64];
extern PixelBlitter* g_pixelBlitTable;
extern int g_dibInfoBuffer;
extern unsigned char g_dibColorTableState;
