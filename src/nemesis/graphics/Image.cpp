#include "graphics/Image.h"

#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/TextImage.h"

namespace
{
enum ImageProperty
{
    ImagePropertyPixelBytes = 1,
    ImagePropertyTransparentColor = 2,
    ImagePropertyStoredValue = 3,
    ImagePropertyPalette = 4,
    ImagePropertyPixelFormat = 5,
    ImagePropertyPixelsHandle = 6
};

const int NoTransparentColor = -1;

enum BitmapImageProperty
{
    BitmapImageTransparentColor = 2,
    BitmapImageDrawingOptions = 3,
    BitmapImagePalette = 4
};
}

const char* CImage::GetClassName()
{
    return g_imageClassName;
}

void* CImage::CastTo(const char* className)
{
    if (className == g_imageClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

unsigned short CImage::GetWidth()
{
    return 0;
}

const char* CImage::SetOffsetX(unsigned int x)
{
    return SetOffset(x, GetOffsetY());
}

const char* CImage::SetOffsetY(unsigned int y)
{
    return SetOffset(GetOffsetX(), y);
}

int CImage::GetCellWidth()
{
    return 1;
}

const char* CBitmapImage::GetClassName()
{
    return g_bitmapImageClassName;
}

void* CBitmapImage::CastTo(const char* className)
{
    if (className == g_bitmapImageClassName || className == g_imageClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CBitmapImage::CBitmapImage()
    : rowCount(1), cellWidth(0), cellHeight(0), drawingOptions(0)
{
    imageKind = 0;
    ownsBitmap = 1;
    transparentColor = -1;
    columnCount = 1;
    row = 0;
    column = 0;
}

CBitmapImage::~CBitmapImage()
{
    if (imageKind && ownsBitmap)
    {
        delete imageKind;
        imageKind = nullptr;
    }
}

const char* CBitmapImage::LoadFromFile(const char* filename, int columns, int rows)
{
    const char* error = filename;
    CBitmap* loadedBitmap = LoadBitmapFromFile(filename, &error, 0);
    if (error)
    {
        return error;
    }
    return SetBitmap(loadedBitmap, columns, rows, 1);
}

const char* CBitmapImage::SetBitmap(CBitmap* bitmap, int columns, int rows, int ownership)
{
    if (ownsBitmap && imageKind)
    {
        delete imageKind;
        imageKind = nullptr;
    }

    ownsBitmap = ownership;
    columnCount = columns;
    rowCount = rows;
    imageKind = bitmap;
    column = 1;
    row = 1;
    cellWidth = static_cast<short>(bitmap->width / columns);
    cellHeight = static_cast<short>(bitmap->height / rows);
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 124 of 269 trials agree. First difference: call #0 to 00000000: stack argument 4 is 0x29e02 in the original, 0xeffe9e02 in the rebuilt). The game runs the original machine code for this function.
void CBitmapImage::Draw(void* target, int destinationX, int destinationY, int width, int height,
                        int sourceX, int sourceY)
{
    if (static_cast<short>(width) > cellWidth - static_cast<short>(sourceX))
    {
        width = cellWidth - sourceX;
    }
    if (static_cast<short>(height) > cellHeight - static_cast<short>(sourceY))
    {
        height = cellHeight - sourceY;
    }

    const int bitmapX = static_cast<unsigned short>(column * cellWidth) + sourceX;
    const int bitmapY = static_cast<unsigned short>(row * cellHeight) + sourceY;
    static_cast<CDC*>(target)->DrawBitmapRegion(imageKind, destinationX, destinationY, width, height,
                                               bitmapX, bitmapY, transparentColor, drawingOptions);
}

unsigned short CBitmapImage::GetWidth()
{
    return cellWidth;
}

unsigned short CBitmapImage::GetRows()
{
    return cellHeight;
}

const char* CBitmapImage::SetOffset(int x, int y)
{
    column = x;
    row = y;
    return nullptr;
}

int CBitmapImage::GetOffsetY()
{
    return row;
}

const char* CBitmapImage::SetCellSize(int columns, int rows)
{
    columnCount = columns;
    rowCount = rows;
    if (imageKind)
    {
        cellWidth = static_cast<short>(imageKind->width / columns);
        cellHeight = static_cast<short>(imageKind->height / rows);
    }
    column %= columns;
    row %= rows;
    return nullptr;
}

int CBitmapImage::GetCellHeight()
{
    return rowCount;
}

const char* CBitmapImage::SetProperty(unsigned int property, unsigned int value)
{
    switch (property)
    {
    case BitmapImageTransparentColor:
        transparentColor = value;
        return nullptr;
    case BitmapImageDrawingOptions:
        drawingOptions = value;
        return nullptr;
    case BitmapImagePalette:
        imageKind->palette = reinterpret_cast<CPalette*>(value);
        return nullptr;
    default:
        return g_missingScriptValueSerializerError;
    }
}

int CBitmapImage::GetProperty(int property)
{
    switch (property)
    {
    case ImagePropertyPixelBytes:
        return imageKind->pixelBytes;
    case ImagePropertyTransparentColor:
        return transparentColor;
    case ImagePropertyStoredValue:
        return drawingOptions;
    case ImagePropertyPalette:
        return reinterpret_cast<int>(imageKind->palette);
    case ImagePropertyPixelFormat:
        return static_cast<short>(imageKind->pixelFormat);
    case ImagePropertyPixelsHandle:
        return imageKind->pixelsHandle;
    default:
        return 0;
    }
}

int CBitmapImage::HasTransparency()
{
    return transparentColor != NoTransparentColor;
}
