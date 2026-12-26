#include "graphics/MemoryDC.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/Cursor.h"
#include "graphics/Font.h"
#include "graphics/Palette.h"
#include "graphics/PixelBlitter.h"

#include "stl/algorithm.h"

namespace
{
const int LinePatternBits = 16;
const unsigned int LinePatternMask = 0xffffu;
const unsigned int ShiftCountMask = 31;
const int BitmapCopyExtent = 32000;

unsigned int AdvanceLinePattern(unsigned int pattern, short end, short start)
{
    const int distance = (static_cast<short>(end - start + 1) - 1) % LinePatternBits;
    if (distance == 0)
    {
        return pattern;
    }

    const unsigned int wrappedBits = (pattern & LinePatternMask)
        >> ((LinePatternBits - distance) & ShiftCountMask);
    return (pattern << (distance & ShiftCountMask)) | (pattern & ~LinePatternMask) | wrappedBits;
}

void DrawRectangleEdge(CDC& context, unsigned short startX, unsigned short startY,
                              unsigned short endX, unsigned short endY,
                              unsigned int color, unsigned int pattern)
{
    context.DrawLine(startX, startY, endX, endY, color, pattern);
}

const int PixelFormatCount = 8;

unsigned int PackDrawingPoint(short x, short y)
{
    return static_cast<unsigned short>(x) | (static_cast<unsigned int>(static_cast<unsigned short>(y)) << 16);
}

int PixelOffset(const CBitmap& bitmap, short x, short y)
{
    const int row = bitmap.pitch > 0 ? y : y - bitmap.height + 1;
    return bitmap.pitch * row + (bitmap.bitsPerPixel >> 3) * x;
}

struct SignedSliceSpan
{
    short first;
    short last;
};

void SplitIntoSlices(SignedSliceSpan* spans, short first, short last,
                            unsigned int leadingExtent, unsigned int trailingExtent)
{
    spans[0].first = first;
    spans[0].last = static_cast<short>(first + leadingExtent - 1);
    spans[1].first = static_cast<short>(first + leadingExtent);
    spans[1].last = static_cast<short>(last - trailingExtent);
    spans[2].first = static_cast<short>(last - trailingExtent + 1);
    spans[2].last = last;
}

enum PixelFormatCode
{
    IndexedColor = 1,
    Rgb555 = 3,
    Rgb24 = 4,
    Rgb32 = 5,
    Rgb565 = 6
};

constexpr unsigned int InvalidPixel = 0xffffffffu;
constexpr int FixedUnit = 0x10000;
constexpr int FixedHalf = FixedUnit / 2;
constexpr unsigned int PatternBit = 0x8000u;
constexpr unsigned int CoordinateMask = 0xffffu;

struct FixedPoint
{
    int x;
    int y;
};

int CenteredFixedCoordinate(int coordinate)
{
    return static_cast<int>((static_cast<unsigned int>(static_cast<short>(coordinate)) << 16) + FixedHalf);
}

int FixedCoordinate(int coordinate)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) << 16);
}

int WrappedDifference(int first, int second)
{
    return static_cast<int>(static_cast<unsigned int>(first) - static_cast<unsigned int>(second));
}

int UnsignedMagnitude(int value)
{
    return value < 0 ? static_cast<int>(0u - static_cast<unsigned int>(value)) : value;
}

unsigned char* PixelAddress(unsigned char* storage, const CBitmap& bitmap, int x, int y)
{
    const int row = bitmap.pitch <= 0 ? y - bitmap.height + 1 : y;
    return storage + (bitmap.bitsPerPixel >> 3) * x + bitmap.pitch * row;
}

void StorePixel(unsigned char* destination, int bitsPerPixel, unsigned int color)
{
    switch (bitsPerPixel)
    {
    case 8:
        *destination = static_cast<unsigned char>(color);
        break;
    case 16:
    {
        const unsigned short word = static_cast<unsigned short>(color);
        memcpy(destination, &word, sizeof(word));
        break;
    }
    case 24:
        destination[1] = static_cast<unsigned char>(color >> 8);
        destination[2] = static_cast<unsigned char>(color >> 16);
        destination[0] = static_cast<unsigned char>(color);
        break;
    case 32:
        memcpy(destination, &color, sizeof(color));
        break;
    }
}

enum
{
    IndexedBitsPerPixel = 8,
    PackedBitsPerPixel = 16,
    TrueColorBitsPerPixel = 24,
    DirectColorBitsPerPixel = 32,
    CircleRgb555PixelFormat = 3,
    CircleRgb565PixelFormat = 6
};

Rect16 TranslateAndClip(const Rect16& rectangle, short originX, short originY,
    short clipLeft, short clipTop, short clipRight, short clipBottom)
{
    Rect16 visible = rectangle;
    visible.left = static_cast<short>(visible.left + originX);
    visible.top = static_cast<short>(visible.top + originY);
    visible.right = static_cast<short>(visible.right + originX);
    visible.bottom = static_cast<short>(visible.bottom + originY);
    visible.left = stl::max(visible.left, clipLeft);
    visible.top = stl::max(visible.top, clipTop);
    visible.right = stl::min(visible.right, clipRight);
    visible.bottom = stl::min(visible.bottom, clipBottom);
    return visible;
}

unsigned char* BitmapPixelAddress(unsigned char* storage, const CBitmap& bitmap, int x, int y)
{
    const int row = bitmap.pitch > 0 ? y : y - bitmap.height + 1;
    return storage + bitmap.pitch * row + (bitmap.bitsPerPixel >> 3) * x;
}

void WriteCirclePixel(unsigned char* center, int pixelStep, int rowStep, int x, int y,
    unsigned short color, bool clipped, int left, int top, int right, int bottom)
{
    if (!clipped || (left <= x && x <= right && top <= y && y <= bottom))
    {
        *reinterpret_cast<unsigned short*>(center + x * pixelStep + y * rowStep) = color;
    }
}

template<class Pixel>
static void FillPixelRow(unsigned char* destination, unsigned int count, Pixel color)
{
    stl::fill_n(reinterpret_cast<Pixel*>(destination), count, color);
}

int AbsoluteValue(int value)
{
    return value < 0 ? -value : value;
}

// Inclusive range of tile numbers along one axis.
struct TileSpan
{
    int first;
    int last;
};

// Corners arrive packed: x in the low half, y in the high half.
Point16 UnpackPoint(unsigned int packedPoint)
{
    Point16 point;
    point.x = static_cast<short>(packedPoint);
    point.y = static_cast<short>(packedPoint >> 16);
    return point;
}

// Both edges are inclusive.
short GetExtent(short start, short end)
{
    return static_cast<short>(end - start + 1);
}

// Tile 0 is always drawn clipped; numbering starts at 1 when the first tile is not cut off.
TileSpan GetTileSpan(short visibleSize, int hiddenSize, short tileSize)
{
    TileSpan span = {0, (visibleSize + hiddenSize - 1) / tileSize};
    if (hiddenSize == 0 && span.last > 0)
    {
        ++span.first;
        ++span.last;
    }
    return span;
}

bool IsInside(const TileSpan& span, int tile)
{
    return tile != 0 && tile < span.last;
}

const unsigned short IndexedPixelFormat = 1;
const unsigned short Rgb565PixelFormat = 6;

// What the colour table behind the shared DIB header holds; the two bits are combined.
const unsigned char PaletteIndicesReady = 1;

const unsigned char ChannelMasksReady = 2;
const unsigned char ChannelMasksOverPalette = PaletteIndicesReady | ChannelMasksReady;

struct UnsignedSliceSpan
{
    unsigned short first;
    unsigned short last;
};

// Cuts an inclusive range into a leading border, a middle part and a trailing border.
void SplitIntoSlices(UnsignedSliceSpan (&slices)[3], int first, int last, int leadingSize, int trailingSize)
{
    slices[0].first = static_cast<unsigned short>(first);
    slices[0].last = static_cast<unsigned short>(first + leadingSize - 1);
    slices[1].first = static_cast<unsigned short>(first + leadingSize);
    slices[1].last = static_cast<unsigned short>(last - trailingSize);
    slices[2].first = static_cast<unsigned short>(last - trailingSize + 1);
    slices[2].last = static_cast<unsigned short>(last);
}

void SetChannelMasks(BITMAPINFO& bitmapInfo, DWORD red, DWORD green, DWORD blue)
{
    DWORD* channelMasks = reinterpret_cast<DWORD*>(bitmapInfo.bmiColors);
    channelMasks[0] = red;
    channelMasks[1] = green;
    channelMasks[2] = blue;
}

void PrepareDibColorTable(BITMAPINFO& bitmapInfo, bool useRgb565)
{
    if (useRgb565)
    {
        bitmapInfo.bmiHeader.biCompression = BI_BITFIELDS;
        if (g_dibColorTableState < ChannelMasksReady)
        {
            SetChannelMasks(bitmapInfo, 0xf800, 0x07e0, 0x001f);
            g_dibColorTableState += ChannelMasksReady;
        }
        return;
    }

    if (g_dibColorTableState == 0 || g_dibColorTableState == ChannelMasksReady)
    {
        WORD* paletteIndices = reinterpret_cast<WORD*>(bitmapInfo.bmiColors);
        for (int index = 0; index < 256; ++index)
        {
            paletteIndices[index] = static_cast<WORD>(index);
        }
        g_dibColorTableState = PaletteIndicesReady;
    }
    else if (g_dibColorTableState == ChannelMasksOverPalette)
    {
        // The masks only overwrote the first six palette indices.
        SetChannelMasks(bitmapInfo, 0, 1, 2);
        g_dibColorTableState = PaletteIndicesReady;
    }
}
}

const char* CDC::GetClassName()
{
    return g_dcClassName;
}

void* CDC::CastTo(const char* name)
{
    if (name == g_dcClassName)
    {
        return this;
    }
    return CObject::CastTo(name);
}

CDC::CDC() : clipLeft(0), clipTop(0), clipRight(0), clipBottom(0), originX(0), originY(0)
{
}

void CDC::GetOrigin(Point16* origin)
{
    origin->x = originX;
    origin->y = originY;
}

void CDC::OffsetOrigin(short deltaX, short deltaY)
{
    originX += deltaX;
    originY += deltaY;
}

void CDC::GetClipRect(Rect16* rectangle)
{
    rectangle->left = clipLeft;
    rectangle->top = clipTop;
    rectangle->right = clipRight;
    rectangle->bottom = clipBottom;

    const short offsetX = originX;
    const short offsetY = originY;
    rectangle->top = static_cast<short>(rectangle->top - offsetY);
    rectangle->bottom = static_cast<short>(rectangle->bottom - offsetY);
    rectangle->left = static_cast<short>(rectangle->left - offsetX);
    rectangle->right = static_cast<short>(rectangle->right - offsetX);
}

void CDC::SetClipRect(const void* input)
{
    const Rect16& rectangle = *static_cast<const Rect16*>(input);
    clipLeft = rectangle.left;
    clipTop = rectangle.top;
    clipRight = rectangle.right;
    clipBottom = rectangle.bottom;

    const short offsetX = originX;
    const short offsetY = originY;
    clipLeft = static_cast<short>(clipLeft + offsetX);
    clipTop = static_cast<short>(clipTop + offsetY);
    clipRight = static_cast<short>(clipRight + offsetX);
    clipBottom = static_cast<short>(clipBottom + offsetY);

    if (clipLeft < boundsLeft)
    {
        clipLeft = boundsLeft;
    }
    if (clipTop < boundsTop)
    {
        clipTop = boundsTop;
    }
    if (clipRight > boundsRight)
    {
        clipRight = boundsRight;
    }
    if (clipBottom > boundsBottom)
    {
        clipBottom = boundsBottom;
    }
}

void* CDC::GetBounds(void* output)
{
    Rect16& rectangle = *static_cast<Rect16*>(output);
    rectangle.left = boundsLeft;
    rectangle.top = boundsTop;
    rectangle.right = boundsRight;
    rectangle.bottom = boundsBottom;
    return output;
}

void CDC::GetDirtyRect(Rect16* rectangle)
{
    rectangle->left = 1;
    rectangle->top = 1;
    rectangle->right = 0;
    rectangle->bottom = 0;
}

void CDC::DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth, short copyHeight,
                           short sourceX, short sourceY, unsigned int options, unsigned int transparentColor)
{
}

void CDC::IgnoreTenDrawingArguments(CBitmap* sourceBitmap, PixelBlitter* blitTable, short destinationX,
    short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY, unsigned int options,
    unsigned int transparentColor)
{
}

void CDC::DrawRect(const void* input, unsigned int color, unsigned int pattern)
{
    const Rect16& rectangle = *static_cast<const Rect16*>(input);
    DrawRectangleEdge(*this, rectangle.left, rectangle.top, rectangle.right, rectangle.top, color, pattern);
    pattern = AdvanceLinePattern(pattern, rectangle.right, rectangle.left);
    DrawRectangleEdge(*this, rectangle.right, rectangle.top, rectangle.right, rectangle.bottom, color, pattern);
    pattern = AdvanceLinePattern(pattern, rectangle.bottom, rectangle.top);
    DrawRectangleEdge(*this, rectangle.right, rectangle.bottom, rectangle.left, rectangle.bottom, color, pattern);
    pattern = AdvanceLinePattern(pattern, rectangle.right, rectangle.left);
    DrawRectangleEdge(*this, rectangle.left, rectangle.bottom, rectangle.left, rectangle.top, color, pattern);
}

void CDC::DrawBeveledRect(const void* input, unsigned int topLeftColor, unsigned int bottomRightColor)
{
    const Rect16& rectangle = *static_cast<const Rect16*>(input);
    DrawRectangleEdge(*this, rectangle.left, rectangle.top, rectangle.right, rectangle.top,
                      topLeftColor, LinePatternMask);
    DrawRectangleEdge(*this, rectangle.right, rectangle.top, rectangle.right, rectangle.bottom,
                      bottomRightColor, LinePatternMask);
    DrawRectangleEdge(*this, rectangle.right, rectangle.bottom, rectangle.left, rectangle.bottom,
                      bottomRightColor, LinePatternMask);
    DrawRectangleEdge(*this, rectangle.left, rectangle.bottom, rectangle.left, rectangle.top,
                      topLeftColor, LinePatternMask);
}

void CDC::DrawImageAtAnchor(const void* image, const void* position)
{
    const CCursor& cursor = *static_cast<const CCursor*>(image);
    if (!cursor.image)
    {
        return;
    }

    const Point16& anchor = *static_cast<const Point16*>(position);
    const unsigned short x = static_cast<unsigned short>(anchor.x - cursor.hotspotX);
    const unsigned short y = static_cast<unsigned short>(anchor.y - cursor.hotspotY);
    DrawBitmapRegion(cursor.image, x, y, BitmapCopyExtent, BitmapCopyExtent, 0, 0, cursor.transparentIndex, 0);
}

void CDC::TileImageRegion(unsigned int first, unsigned int last, CBitmap* image, const void* sourceRect,
                         unsigned int transparentColor, unsigned int drawOptions, short phaseX, short phaseY)
{
    const Rect16& source = *static_cast<const Rect16*>(sourceRect);
    const Rect16 savedClip = {clipLeft, clipTop, clipRight, clipBottom};
    const unsigned int tileWidth = static_cast<unsigned short>(source.right - source.left) + 1u;
    const unsigned int tileHeight = static_cast<unsigned short>(source.bottom - source.top) + 1u;
    if (static_cast<short>(tileWidth) == 0 || static_cast<short>(tileHeight) == 0)
    {
        return;
    }

    const short right = static_cast<short>(static_cast<short>(last) + originX);
    const short bottom = static_cast<short>(static_cast<short>(last >> 16) + originY);
    const short left = static_cast<short>(static_cast<short>(first) + originX);
    const short top = static_cast<short>(static_cast<short>(first >> 16) + originY);
    const short anchorX = static_cast<short>(left - (phaseX < 0 ? -static_cast<int>(phaseX) : phaseX));
    const short anchorY = static_cast<short>(top - (phaseY < 0 ? -static_cast<int>(phaseY) : phaseY));
    if (clipLeft < left) clipLeft = left;
    if (clipTop < top) clipTop = top;
    if (clipRight > right) clipRight = right;
    if (clipBottom > bottom) clipBottom = bottom;

    Rect16 area = {clipLeft, clipTop, clipRight, clipBottom};
    const int remainderX = static_cast<short>((clipLeft - anchorX) % static_cast<short>(tileWidth));
    const int remainderY = static_cast<short>((clipTop - anchorY) % static_cast<short>(tileHeight));
    area.left = static_cast<short>(area.left - (remainderX < 0 ? -remainderX : remainderX));
    area.top = static_cast<short>(area.top - (remainderY < 0 ? -remainderY : remainderY));
    const short columns = static_cast<short>(
        (static_cast<short>(area.right - area.left + 1) - 1) / static_cast<short>(tileWidth) + 1);
    const short rows = static_cast<short>(
        (static_cast<short>(area.bottom - area.top + 1) - 1) / static_cast<short>(tileHeight) + 1);

    unsigned int rowOffset = 0;
    for (int row = rows; row > 0; --row, rowOffset += tileHeight)
    {
        unsigned int columnOffset = 0;
        for (int column = columns; column > 0; --column, columnOffset += tileWidth)
        {
            const unsigned int x = static_cast<unsigned short>(columnOffset - originX) +
                                   PackDrawingPoint(area.left, area.top);
            const unsigned int y = static_cast<unsigned short>(rowOffset - originY) +
                                   PackDrawingPoint(area.top, area.right);
            DrawBitmapRegion(image, x, y, tileWidth, tileHeight, static_cast<unsigned short>(source.left),
                             static_cast<unsigned short>(source.top), transparentColor, drawOptions);
        }
    }

    clipLeft = savedClip.left;
    clipTop = savedClip.top;
    clipRight = savedClip.right;
    clipBottom = savedClip.bottom;
}

void CDC::DrawNineSlice(const void* destinationRect, CBitmap* image, const void* sourceRect,
                              unsigned int leftWidth, unsigned int middleWidth, unsigned int topHeight,
                              unsigned int middleHeight, unsigned int option1, int option2)
{
    const Rect16& destination = *static_cast<const Rect16*>(destinationRect);
    const Rect16& source = *static_cast<const Rect16*>(sourceRect);
    const unsigned int rightWidth = static_cast<unsigned short>(source.right - source.left)
                                    - leftWidth - middleWidth + 1;
    const unsigned int bottomHeight = static_cast<unsigned short>(source.bottom - source.top)
                                      - topHeight - middleHeight + 1;
    const unsigned int columnWidths[3] = {leftWidth, middleWidth, rightWidth};
    const unsigned int rowHeights[3] = {topHeight, middleHeight, bottomHeight};

    SignedSliceSpan sourceColumns[3];
    SignedSliceSpan sourceRows[3];
    SignedSliceSpan destinationColumns[3];
    SignedSliceSpan destinationRows[3];
    SplitIntoSlices(sourceColumns, source.left, source.right, leftWidth, rightWidth);
    SplitIntoSlices(sourceRows, source.top, source.bottom, topHeight, bottomHeight);
    SplitIntoSlices(destinationColumns, destination.left, destination.right, leftWidth, rightWidth);
    SplitIntoSlices(destinationRows, destination.top, destination.bottom, topHeight, bottomHeight);

    for (int row = 0; row < 3; ++row)
    {
        for (int column = 0; column < 3; ++column)
        {
            const SignedSliceSpan& sourceX = sourceColumns[column];
            const SignedSliceSpan& sourceY = sourceRows[row];
            const SignedSliceSpan& destinationX = destinationColumns[column];
            const SignedSliceSpan& destinationY = destinationRows[row];

            if (row != 1 && column != 1)
            {
                const int destinationColumn = column == 0 ? static_cast<unsigned short>(destination.left)
                    : static_cast<unsigned short>(destination.right - rightWidth) + 1;
                const int destinationRow = row == 0 ? static_cast<unsigned short>(destination.top)
                    : static_cast<unsigned short>(destination.bottom - bottomHeight) + 1;
                const int sourceColumn = column == 0 ? static_cast<unsigned short>(source.left)
                    : static_cast<unsigned short>(source.left + leftWidth + middleWidth);
                const unsigned int sourceRow = row == 0 ? static_cast<unsigned short>(source.top)
                    : static_cast<unsigned short>(source.top + topHeight) + middleHeight;
                DrawBitmapRegion(image, destinationColumn, destinationRow, columnWidths[column], rowHeights[row],
                                 sourceColumn, sourceRow, option1, option2);
                continue;
            }

            Rect16 sourceTile;
            sourceTile.left = sourceX.first;
            sourceTile.top = sourceY.first;
            sourceTile.right = sourceX.last;
            sourceTile.bottom = sourceY.last;
            TileImageRegion(PackDrawingPoint(destinationX.first, destinationY.first),
                            PackDrawingPoint(destinationX.last, destinationY.last), image, &sourceTile,
                            option1, option2, 0, 0);
        }
    }
}

CBitmap* CMemoryDC::GetBackingBitmap()
{
    return bitmap;
}

const char* CMemoryDC::GetClassName()
{
    return g_memoryDCClassName;
}

void* CMemoryDC::CastTo(const char* className)
{
    if (className == g_memoryDCClassName)
    {
        return this;
    }
    return CDC::CastTo(className);
}

CMemoryDC::CMemoryDC(CBitmap* backingBitmap)
    : CDC(), bitmap(backingBitmap), pixels(static_cast<unsigned char*>(LockMemory(backingBitmap->pixelsHandle)))
{
    originX = 0;
    originY = 0;
    boundsLeft = 0;
    boundsTop = 0;
    boundsRight = static_cast<short>(bitmap->width - 1);
    boundsBottom = static_cast<short>(bitmap->height - 1);
    clipLeft = boundsLeft;
    clipTop = boundsTop;
    clipRight = boundsRight;
    clipBottom = boundsBottom;

    if (!g_pixelBlitTable)
    {
        InitializePixelBlitTable(g_defaultPixelBlitTable);
        g_pixelBlitTable = g_defaultPixelBlitTable;
    }
}

CMemoryDC::~CMemoryDC()
{
    if (static_cast<unsigned char>(ReleaseSharedScratchBuffer(bitmap->pixelsHandle)))
    {
        UnlockMemory(bitmap->pixelsHandle);
    }
}

void CMemoryDC::LocalToSurface(const void* localPoint, void* surfacePoint)
{
    const unsigned char* color = static_cast<const unsigned char*>(localPoint);
    unsigned int* pixel = static_cast<unsigned int*>(surfacePoint);
    switch (bitmap->pixelFormat)
    {
    case IndexedColor:
        if (bitmap->palette)
        {
            bitmap->palette->FindNearestColor(color, pixel);
        }
        else
        {
            *pixel = 0;
        }
        return;
    case Rgb555:
        *pixel = (color[0] >> 3) + (((color[2] & 0xf8u) << 5) + (color[1] & 0xf8u)) * 4;
        return;
    case Rgb24:
    case Rgb32:
        *pixel = (static_cast<unsigned int>(color[2]) * 256 + color[1]) * 256 + color[0];
        return;
    case Rgb565:
        *pixel = (color[0] >> 3) + (((color[2] & 0xf8u) << 5) + (color[1] & 0xfcu)) * 8;
        return;
    default:
        return;
    }
}

void CMemoryDC::SurfaceToLocal(const void* surfacePoint, void* localPoint)
{
    const unsigned int* pixel = static_cast<const unsigned int*>(surfacePoint);
    unsigned char* color = static_cast<unsigned char*>(localPoint);
    switch (bitmap->pixelFormat)
    {
    case IndexedColor:
    {
        CPalette* palette = bitmap->palette;
        if (!palette || *pixel >= palette->colorCount)
        {
            color[0] = 0;
            color[1] = 0;
            color[2] = 0;
            return;
        }
        if (palette->colorsHandle)
        {
            const unsigned int* entries = static_cast<const unsigned int*>(LockMemory(palette->colorsHandle));
            if (entries)
            {
                memcpy(color, &entries[*pixel], sizeof(*entries));
            }
            UnlockMemory(bitmap->palette->colorsHandle);
        }
        return;
    }
    case Rgb555:
        color[2] = static_cast<unsigned char>((*pixel >> 7) & 0xfbu) | 3;
        color[1] = static_cast<unsigned char>((*pixel >> 2) & 0xfbu) | 3;
        color[0] = static_cast<unsigned char>(*pixel << 3) | 3;
        return;
    case Rgb24:
    case Rgb32:
        color[2] = static_cast<unsigned char>(*pixel >> 16);
        color[1] = static_cast<unsigned char>(*pixel >> 8);
        color[0] = static_cast<unsigned char>(*pixel);
        return;
    case Rgb565:
        color[2] = static_cast<unsigned char>((*pixel >> 8) & 0xfbu) | 3;
        color[1] = static_cast<unsigned char>((*pixel >> 3) & 0xfdu) | 1;
        color[0] = static_cast<unsigned char>(*pixel << 3) | 3;
        return;
    default:
        return;
    }
}

unsigned int CMemoryDC::GetPixel(int x, int y)
{
    const short pixelX = static_cast<short>(static_cast<unsigned int>(x) + static_cast<unsigned short>(originX));
    const short pixelY = static_cast<short>(static_cast<unsigned int>(y) + static_cast<unsigned short>(originY));
    if (pixelX < boundsLeft || pixelX > boundsRight || pixelY < boundsTop || pixelY > boundsBottom || !pixels)
    {
        return InvalidPixel;
    }

    const unsigned char* pixel = PixelAddress(pixels, *bitmap, pixelX, pixelY);
    switch (bitmap->bitsPerPixel)
    {
    case 8:
        return *pixel;
    case 16:
    {
        unsigned short color;
        memcpy(&color, pixel, sizeof(color));
        return color;
    }
    case 24:
        return (static_cast<unsigned int>(pixel[2]) << 16) +
               (static_cast<unsigned int>(pixel[1]) << 8) + pixel[0];
    case 32:
    {
        unsigned int color;
        memcpy(&color, pixel, sizeof(color));
        return color;
    }
    default:
        return InvalidPixel;
    }
}

void CMemoryDC::DrawPixel(short x, short y, unsigned int color)
{
    const short pixelX = static_cast<short>(static_cast<unsigned int>(x) + static_cast<unsigned short>(originX));
    const short pixelY = static_cast<short>(static_cast<unsigned int>(y) + static_cast<unsigned short>(originY));
    if (pixelX < clipLeft || pixelX > clipRight || pixelY < clipTop || pixelY > clipBottom || !pixels)
    {
        return;
    }
    StorePixel(PixelAddress(pixels, *bitmap, pixelX, pixelY), bitmap->bitsPerPixel, color);
}

void CMemoryDC::DrawLine(short startX, short startY, short endX, short endY, unsigned int color, int style)
{
    if (clipLeft > clipRight || clipTop > clipBottom)
    {
        return;
    }
    if (static_cast<short>(startX) == static_cast<short>(endX) &&
        static_cast<short>(startY) == static_cast<short>(endY))
    {
        DrawPixel(startX, startY, color);
        return;
    }

    startX += static_cast<unsigned short>(originX);
    endX += static_cast<unsigned short>(originX);
    startY += static_cast<unsigned short>(originY);
    endY += static_cast<unsigned short>(originY);
    FixedPoint start = {CenteredFixedCoordinate(startX), CenteredFixedCoordinate(startY)};
    FixedPoint end = {CenteredFixedCoordinate(endX), CenteredFixedCoordinate(endY)};
    const int deltaX = WrappedDifference(start.x, end.x);
    const int deltaY = WrappedDifference(start.y, end.y);

    FixedPoint* left = start.x < end.x ? &start : &end;
    FixedPoint* right = start.x < end.x ? &end : &start;
    FixedPoint* top = start.y < end.y ? &start : &end;
    FixedPoint* bottom = start.y < end.y ? &end : &start;

    const int fixedLeft = FixedCoordinate(clipLeft);
    const int fixedTop = FixedCoordinate(clipTop);
    const int fixedRight = FixedCoordinate(clipRight + 1);
    const int fixedBottom = FixedCoordinate(clipBottom + 1);
    if (left->x > fixedRight || right->x < fixedLeft || top->y > fixedBottom || bottom->y < fixedTop)
    {
        return;
    }

    if (left->x < fixedLeft)
    {
        left->y += MultiplyDivide(fixedLeft - left->x, deltaY, deltaX);
        left->x = fixedLeft + 1;
    }
    if (right->x > fixedRight)
    {
        right->y += MultiplyDivide(fixedRight - right->x, deltaY, deltaX);
        right->x = fixedRight - 1;
    }
    if (top->y > bottom->y)
    {
        return;
    }
    if (top->y < fixedTop)
    {
        top->x += MultiplyDivide(fixedTop - top->y, deltaX, deltaY);
        top->y = fixedTop + 1;
    }
    if (bottom->y > fixedBottom)
    {
        bottom->x += MultiplyDivide(fixedBottom - bottom->y, deltaX, deltaY);
        bottom->y = fixedBottom - 1;
    }
    if (left->x > right->x)
    {
        return;
    }

    const int absoluteDeltaX = UnsignedMagnitude(deltaX);
    const int absoluteDeltaY = UnsignedMagnitude(deltaY);
    const bool xMajor = absoluteDeltaX > absoluteDeltaY;
    const int skipped = xMajor ? (start.x >> 16) - static_cast<short>(startX)
                               : (start.y >> 16) - static_cast<short>(startY);
    const unsigned int phase = static_cast<unsigned int>(UnsignedMagnitude(skipped)) & 15u;
    unsigned int pattern = static_cast<unsigned int>(style);
    if (phase)
    {
        pattern = (pattern & ~CoordinateMask) |
                  (static_cast<unsigned short>(pattern) >> (16 - phase)) | (pattern << phase);
    }

    int slope;
    int fraction;
    int majorStep;
    int minorStep;
    int majorStart;
    int majorEnd;
    int bitsPerPixel;
    int bytesPerPixel;
    int pitch;
    if (xMajor)
    {
        slope = MultiplyDivide(FixedUnit, absoluteDeltaY, absoluteDeltaX);
        bitsPerPixel = bitmap->bitsPerPixel;
        bytesPerPixel = bitsPerPixel >> 3;
        majorStep = bytesPerPixel;
        if (static_cast<short>(endX) < static_cast<short>(startX))
        {
            majorStep = -majorStep;
        }
        pitch = bitmap->pitch;
        minorStep = pitch;
        fraction = start.y & CoordinateMask;
        if (static_cast<short>(endY) < static_cast<short>(startY))
        {
            fraction = FixedUnit - fraction;
            minorStep = -minorStep;
        }
        majorStart = start.x;
        majorEnd = end.x;
    }
    else
    {
        slope = MultiplyDivide(FixedUnit, absoluteDeltaX, absoluteDeltaY);
        pitch = bitmap->pitch;
        majorStep = pitch;
        if (static_cast<short>(endY) < static_cast<short>(startY))
        {
            majorStep = -majorStep;
        }
        bitsPerPixel = bitmap->bitsPerPixel;
        bytesPerPixel = bitsPerPixel >> 3;
        minorStep = bytesPerPixel;
        fraction = start.x & CoordinateMask;
        if (static_cast<short>(endX) < static_cast<short>(startX))
        {
            fraction = FixedUnit - fraction;
            minorStep = -minorStep;
        }
        majorStart = start.y;
        majorEnd = end.y;
    }

    const int count = (UnsignedMagnitude(WrappedDifference(majorStart, majorEnd)) >> 16) + 1;
    const int diagonalStep = minorStep + majorStep;
    if (!pixels)
    {
        return;
    }
    int row = start.y >> 16;
    if (bitmap->pitch <= 0)
    {
        row = row - bitmap->height + 1;
    }
    unsigned char* pixel = pixels + pitch * row + (start.x >> 16) * bytesPerPixel;
    switch (bitsPerPixel)
    {
    case 8:
    case 16:
    case 24:
    case 32:
        for (int remaining = count; remaining != 0; --remaining)
        {
            if (pattern & PatternBit)
            {
                StorePixel(pixel, bitsPerPixel, color);
            }
            pattern = pattern * 2 + ((pattern >> 15) & 1);
            fraction += slope;
            if (fraction > FixedUnit)
            {
                fraction -= FixedUnit;
                pixel += diagonalStep;
            }
            else
            {
                pixel += majorStep;
            }
        }
        break;
    }
}

void CMemoryDC::FillRect(const void* rectangle, unsigned int color)
{
    Rect16 visible = TranslateAndClip(*static_cast<const Rect16*>(rectangle), originX, originY,
        clipLeft, clipTop, clipRight, clipBottom);
    if (visible.left > visible.right || visible.top > visible.bottom || !pixels)
    {
        return;
    }

    unsigned char* destination = BitmapPixelAddress(pixels, *bitmap, visible.left, visible.top);
    const short width = static_cast<short>(visible.right + 1 - visible.left);
    switch (bitmap->bitsPerPixel)
    {
    case IndexedBitsPerPixel:
        do
        {
            FillMemory(destination, static_cast<unsigned char>(color), static_cast<unsigned int>(width));
            destination += bitmap->pitch;
            visible.top = static_cast<short>(visible.top + 1);
        } while (visible.top <= visible.bottom);
        break;

    case PackedBitsPerPixel:
        do
        {
            FillPixelRow(destination, static_cast<unsigned int>(width),
                static_cast<unsigned short>(color));
            destination += bitmap->pitch;
            visible.top = static_cast<short>(visible.top + 1);
        } while (visible.top <= visible.bottom);
        break;

    case TrueColorBitsPerPixel:
        do
        {
            unsigned char* pixel = destination;
            for (unsigned int remaining = static_cast<unsigned int>(width); remaining != 0; --remaining)
            {
                *reinterpret_cast<unsigned short*>(pixel) = static_cast<unsigned short>(color);
                pixel[2] = static_cast<unsigned char>(color >> 16);
                pixel += 3;
            }
            destination += bitmap->pitch;
            visible.top = static_cast<short>(visible.top + 1);
        } while (visible.top <= visible.bottom);
        break;

    case DirectColorBitsPerPixel:
        do
        {
            FillPixelRow(destination, static_cast<unsigned int>(width), color);
            destination += bitmap->pitch;
            visible.top = static_cast<short>(visible.top + 1);
        } while (visible.top <= visible.bottom);
        break;
    }
}

void CMemoryDC::DrawCircle(int centerX, int centerY, short radius, unsigned int color)
{
    if (radius <= 0)
    {
        if (radius == 0)
        {
            DrawPixel(centerX, centerY, color);
        }
        return;
    }
    if (bitmap->pixelFormat != CircleRgb555PixelFormat && bitmap->pixelFormat != CircleRgb565PixelFormat)
    {
        return;
    }

    centerX = static_cast<short>(centerX + originX);
    centerY = static_cast<short>(centerY + originY);
    const int pixelStep = bitmap->bitsPerPixel >> 3;
    const int rowStep = bitmap->pitch;
    const int left = static_cast<short>(clipLeft - centerX);
    const int top = static_cast<short>(clipTop - centerY);
    const int right = static_cast<short>(clipRight - centerX);
    const int bottom = static_cast<short>(clipBottom - centerY);
    unsigned char* center = BitmapPixelAddress(pixels, *bitmap, centerX, centerY);
    const unsigned short ink = static_cast<unsigned short>(color);
    const bool clipped = -radius < top || radius > bottom || -radius < left || radius > right;
    auto plot = [&](int x, int y)
    {
        WriteCirclePixel(center, pixelStep, rowStep, x, y, ink, clipped, left, top, right, bottom);
    };

    int x = 0;
    int y = radius;
    int error = 0;
    plot(y, 0);
    plot(-y, 0);
    plot(0, y);
    plot(0, -y);
    do
    {
        error += 2 * x + 1;
        const int diagonalError = error - 2 * y + 1;
        ++x;
        if (AbsoluteValue(diagonalError) < AbsoluteValue(error))
        {
            --y;
            error = diagonalError;
        }
        plot(y, x);
        plot(-y, x);
        plot(y, -x);
        plot(-y, -x);
        plot(x, y);
        plot(-x, y);
        plot(x, -y);
        plot(-x, -y);
    } while (x < y);
}

void CMemoryDC::DrawText(CBitmap* source, short destinationX, short destinationY,
    short width, short height, short sourceX, short sourceY)
{
    if (bitmap->bitsPerPixel != source->bitsPerPixel)
    {
        return;
    }

    if (sourceX < 0)
    {
        width = static_cast<short>(width + sourceX);
        destinationX = static_cast<short>(destinationX - sourceX);
        sourceX = 0;
    }
    if (sourceY < 0)
    {
        height = static_cast<short>(height + sourceY);
        destinationY = static_cast<short>(destinationY - sourceY);
        sourceY = 0;
    }
    if (width + sourceX > source->width)
    {
        width = static_cast<short>(source->width - sourceX);
    }
    if (height + sourceY > source->height)
    {
        height = static_cast<short>(source->height - sourceY);
    }

    destinationX = static_cast<short>(destinationX + originX);
    destinationY = static_cast<short>(destinationY + originY);
    if (destinationX < clipLeft)
    {
        width = static_cast<short>(width + destinationX - clipLeft);
        sourceX = static_cast<short>(sourceX + clipLeft - destinationX);
        destinationX = clipLeft;
    }
    if (destinationY < clipTop)
    {
        height = static_cast<short>(height + destinationY - clipTop);
        sourceY = static_cast<short>(sourceY + clipTop - destinationY);
        destinationY = clipTop;
    }
    if (destinationX + width - 1 > clipRight)
    {
        width = static_cast<short>(clipRight - destinationX + 1);
    }
    if (destinationY + height - 1 > clipBottom)
    {
        height = static_cast<short>(clipBottom - destinationY + 1);
    }
    if (width <= 0 || height <= 0 || !pixels)
    {
        return;
    }

    auto* sourcePixels = static_cast<unsigned char*>(LockMemory(source->pixelsHandle));
    if (!sourcePixels)
    {
        return;
    }
    unsigned char* read = BitmapPixelAddress(sourcePixels, *source, sourceX, sourceY);
    unsigned char* write = BitmapPixelAddress(pixels, *bitmap, destinationX, destinationY);
    const int rowBytes = static_cast<short>((source->bitsPerPixel >> 3) * width);
    for (int rows = height; rows != 0; --rows)
    {
        CopyMemory(read, write, static_cast<unsigned int>(rowBytes));
        read += source->pitch;
        write += bitmap->pitch;
    }
    UnlockMemory(source->pixelsHandle);
}

void CMemoryDC::DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth,
    short copyHeight, short sourceX, short sourceY, unsigned int options, unsigned int transparentColor)
{
    IgnoreTenDrawingArguments(sourceBitmap, g_pixelBlitTable, destinationX, destinationY, copyWidth, copyHeight,
        sourceX, sourceY, options, transparentColor);
}

// Compiler gap: not proven equal to the original (different: 262 of 269 trials agree. First difference: call #1 to 1001e700: stack argument 5 is 0xffff0002 in the original, 0x2 in the rebuilt). The game runs the original machine code for this function.
void CMemoryDC::IgnoreTenDrawingArguments(CBitmap* sourceBitmap, PixelBlitter* blitTable, short destinationX,
                                          short destinationY, short copyWidth, short copyHeight, short sourceX, short sourceY,
                                          unsigned int options, unsigned int transparentColor)
{
    if (!sourceBitmap->pixelsHandle)
    {
        return;
    }

    if (static_cast<short>(sourceX) < 0)
    {
        copyWidth += sourceX;
        destinationX -= sourceX;
        sourceX = 0;
    }
    if (static_cast<short>(sourceY) < 0)
    {
        copyHeight += sourceY;
        destinationY -= sourceY;
        sourceY = 0;
    }
    if (static_cast<short>(sourceX) + static_cast<short>(copyWidth) > sourceBitmap->width)
    {
        copyWidth = static_cast<unsigned short>(sourceBitmap->width) - sourceX;
    }
    if (static_cast<short>(sourceY) + static_cast<short>(copyHeight) > sourceBitmap->height)
    {
        copyHeight = static_cast<unsigned short>(sourceBitmap->height) - sourceY;
    }

    destinationX += static_cast<unsigned short>(originX);
    destinationY += static_cast<unsigned short>(originY);
    if (static_cast<short>(destinationX) < clipLeft)
    {
        const int visibleLeft = static_cast<unsigned short>(clipLeft);
        copyWidth -= visibleLeft - destinationX;
        sourceX += visibleLeft - destinationX;
        destinationX = visibleLeft;
    }
    if (static_cast<short>(destinationY) < clipTop)
    {
        const int visibleTop = static_cast<unsigned short>(clipTop);
        copyHeight -= visibleTop - destinationY;
        sourceY += visibleTop - destinationY;
        destinationY = visibleTop;
    }
    if (static_cast<short>(destinationX) + static_cast<short>(copyWidth) - 1 > clipRight)
    {
        copyWidth = static_cast<unsigned short>(clipRight) - destinationX + 1;
    }
    if (static_cast<short>(destinationY) + static_cast<short>(copyHeight) - 1 > clipBottom)
    {
        copyHeight = static_cast<unsigned short>(clipBottom) - destinationY + 1;
    }
    if (static_cast<short>(copyWidth) <= 0 || static_cast<short>(copyHeight) <= 0 || !pixels)
    {
        return;
    }

    const PixelBlitter& blitter = blitTable[static_cast<short>(sourceBitmap->pixelFormat) * PixelFormatCount
                                            + static_cast<short>(bitmap->pixelFormat)];
    if (!blitter.draw)
    {
        return;
    }

    const unsigned char* sourcePixels = static_cast<const unsigned char*>(LockMemory(sourceBitmap->pixelsHandle));
    if (!sourcePixels)
    {
        return;
    }

    blitter.draw(sourcePixels + PixelOffset(*sourceBitmap, static_cast<short>(sourceX), static_cast<short>(sourceY)),
                 pixels + PixelOffset(*bitmap, static_cast<short>(destinationX), static_cast<short>(destinationY)),
                 sourceBitmap->pitch, bitmap->pitch, copyWidth, copyHeight, options, transparentColor,
                 sourceBitmap->palette, bitmap->palette);
    UnlockMemory(sourceBitmap->pixelsHandle);
}

void CMemoryDC::TileImageRegion(unsigned int first, unsigned int last, CBitmap* image, const void* sourceRectangle,
                                unsigned int option1, unsigned int option2, short phaseX, short phaseY)
{
    const Rect16& tile = *static_cast<const Rect16*>(sourceRectangle);
    const short tileWidth = static_cast<short>(tile.right - tile.left + 1);
    const short tileHeight = static_cast<short>(tile.bottom - tile.top + 1);
    if (tileWidth < 1 || tileHeight < 1)
    {
        return;
    }

    const Point16 topLeft = UnpackPoint(first);
    const Point16 bottomRight = UnpackPoint(last);
    const short regionLeft = static_cast<short>(topLeft.x + originX);
    const short regionTop = static_cast<short>(topLeft.y + originY);
    const short regionRight = static_cast<short>(bottomRight.x + originX);
    const short regionBottom = static_cast<short>(bottomRight.y + originY);
    const short patternLeft = static_cast<short>(regionLeft - abs(phaseX));
    const short patternTop = static_cast<short>(regionTop - abs(phaseY));

    const Rect16 visible = {stl::max(regionLeft, clipLeft), stl::max(regionTop, clipTop),
                            stl::min(regionRight, clipRight), stl::min(regionBottom, clipBottom)};
    const int hiddenWidth = (visible.left - patternLeft) % tileWidth;
    const int hiddenHeight = (visible.top - patternTop) % tileHeight;
    if (visible.right < visible.left || visible.bottom < visible.top)
    {
        return;
    }

    const auto blit = g_pixelBlitTable[image->pixelFormat * PixelFormatCount + bitmap->pixelFormat].draw;
    if (!blit)
    {
        return;
    }

    const TileSpan columns = GetTileSpan(GetExtent(visible.left, visible.right), hiddenWidth, tileWidth);
    const TileSpan rows = GetTileSpan(GetExtent(visible.top, visible.bottom), hiddenHeight, tileHeight);

    if (!static_cast<unsigned char>(ReleaseSharedScratchBuffer(bitmap->pixelsHandle)))
    {
        return;
    }
    if (!LockMemory(image->pixelsHandle))
    {
        return;
    }

    const unsigned char* sourcePixels = static_cast<const unsigned char*>(image->GetPixelAddress(tile.left, tile.top));

    Rect16 savedClip;
    GetClipRect(&savedClip);
    clipLeft = visible.left;
    clipTop = visible.top;
    clipRight = visible.right;
    clipBottom = visible.bottom;

    short y = static_cast<short>(visible.top - hiddenHeight);
    for (int row = rows.first; row <= rows.last; ++row)
    {
        short x = static_cast<short>(visible.left - hiddenWidth);
        for (int column = columns.first; column <= columns.last; ++column)
        {
            // Tiles away from the edges need no clipping and go straight to the pixel blitter.
            if (IsInside(columns, column) && IsInside(rows, row))
            {
                unsigned char* destinationPixels = static_cast<unsigned char*>(bitmap->GetPixelAddress(x, y));
                blit(sourcePixels, destinationPixels, image->pitch, bitmap->pitch, tileWidth, tileHeight, option1,
                     option2, image->palette, bitmap->palette);
            }
            else
            {
                DrawBitmapRegion(image, x - originX, y - originY, tileWidth, tileHeight, tile.left, tile.top, option1,
                                 option2);
            }
            x = static_cast<short>(x + tileWidth);
        }
        y = static_cast<short>(y + tileHeight);
    }

    SetClipRect(&savedClip);
    UnlockMemory(image->pixelsHandle);
}

void CDC::StretchBitmap(CBitmap* bitmap, const void* sourceRect, const void* destinationRect, unsigned int flags)
{
}

void GdiDrawingContext::DrawPixel(short x, short y, unsigned int color)
{
    SetPixel(static_cast<HDC>(deviceContext), originX + static_cast<short>(x), originY + static_cast<short>(y),
        PALETTEINDEX(static_cast<unsigned short>(color)));
}

void GdiDrawingContext::DrawLine(short startX, short startY, short endX, short endY, unsigned int color, int style)
{
    HPEN pen = CreatePen(static_cast<short>(style) == -1 ? PS_SOLID : PS_DOT, 1,
        PALETTEINDEX(static_cast<unsigned short>(color)));
    SelectObject(static_cast<HDC>(deviceContext), pen);
    MoveToEx(static_cast<HDC>(deviceContext), static_cast<short>(startX) + originX, static_cast<short>(startY) + originY, nullptr);
    LineTo(static_cast<HDC>(deviceContext), static_cast<short>(endX) + originX, static_cast<short>(endY) + originY);
    HGDIOBJ stockPen = GetStockObject(NULL_PEN);
    SelectObject(static_cast<HDC>(deviceContext), stockPen);
    DeleteObject(pen);
}

void GdiDrawingContext::FillRect(const void* rectangle, unsigned int color)
{
    HBRUSH brush = CreateSolidBrush(PALETTEINDEX(static_cast<unsigned short>(color)));
    Rect16 translated = *static_cast<const Rect16*>(rectangle);
    translated.top = static_cast<short>(translated.top + originY);
    translated.bottom = static_cast<short>(translated.bottom + originY);
    translated.right = static_cast<short>(translated.right + originX);
    translated.left = static_cast<short>(translated.left + originX);

    SelectObject(static_cast<HDC>(deviceContext), brush);
    SelectObject(static_cast<HDC>(deviceContext), GetStockObject(NULL_PEN));
    Rectangle(static_cast<HDC>(deviceContext), translated.left - 1, translated.top - 1, translated.right + 2, translated.bottom + 2);
    SelectObject(static_cast<HDC>(deviceContext), GetStockObject(BLACK_BRUSH));
    DeleteObject(brush);
}

void GdiDrawingContext::DrawBitmapRegion(CBitmap* sourceBitmap, short destinationX, short destinationY, short copyWidth,
                                         short copyHeight, short sourceX, short sourceY, unsigned int options,
                                         unsigned int transparentColor)
{
    if (!deviceContext || !sourceBitmap->pixelsHandle)
    {
        return;
    }

    // Callers only define the low sixteen bits of the coordinates and sizes.
    short targetX = static_cast<short>(destinationX);
    short targetY = static_cast<short>(destinationY);
    short width = static_cast<short>(copyWidth);
    short height = static_cast<short>(copyHeight);
    short bitmapX = static_cast<short>(sourceX);
    short bitmapY = static_cast<short>(sourceY);

    if (bitmapX < 0)
    {
        width += bitmapX;
        targetX -= bitmapX;
        bitmapX = 0;
    }
    if (bitmapY < 0)
    {
        height += bitmapY;
        targetY -= bitmapY;
        bitmapY = 0;
    }
    if (bitmapX + width > sourceBitmap->width)
    {
        width = sourceBitmap->width - bitmapX;
    }
    if (bitmapY + height > sourceBitmap->height)
    {
        height = sourceBitmap->height - bitmapY;
    }

    targetX += originX;
    targetY += originY;
    if (targetX < clipLeft)
    {
        width += targetX - clipLeft;
        bitmapX += clipLeft - targetX;
        targetX = clipLeft;
    }
    if (targetY < clipTop)
    {
        height += targetY - clipTop;
        bitmapY += clipTop - targetY;
        targetY = clipTop;
    }
    if (targetX + width - 1 > clipRight)
    {
        width = clipRight - targetX + 1;
    }
    if (targetY + height - 1 > clipBottom)
    {
        height = clipBottom - targetY + 1;
    }
    if (width <= 0 || height <= 0)
    {
        return;
    }

    const void* sourcePixels = LockMemory(sourceBitmap->pixelsHandle);
    if (!sourcePixels)
    {
        return;
    }

    BITMAPINFO& bitmapInfo = reinterpret_cast<BITMAPINFO&>(g_dibInfoBuffer);
    BITMAPINFOHEADER& header = bitmapInfo.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = sourceBitmap->width;
    // A negative height marks a DIB whose first row in memory is the top one.
    header.biHeight = sourceBitmap->pitch < 0 ? sourceBitmap->height : -sourceBitmap->height;
    header.biPlanes = 1;
    header.biBitCount = sourceBitmap->bitsPerPixel;
    header.biCompression = BI_RGB;
    header.biSizeImage = sourceBitmap->pixelBytes;
    header.biXPelsPerMeter = 0;
    header.biYPelsPerMeter = 0;
    header.biClrUsed = 0;
    header.biClrImportant = 0;
    PrepareDibColorTable(bitmapInfo, sourceBitmap->pixelFormat == Rgb565PixelFormat);

    // GDI counts the source rows of a DIB from the bottom.
    const int sourceBottomRow = sourceBitmap->height - bitmapY - height;
    SetDIBitsToDevice(static_cast<HDC>(deviceContext), targetX, targetY, width, height, bitmapX, sourceBottomRow, 0,
                      sourceBitmap->height, sourcePixels, &bitmapInfo,
                      sourceBitmap->pixelFormat == IndexedPixelFormat ? DIB_PAL_COLORS : DIB_RGB_COLORS);
    UnlockMemory(sourceBitmap->pixelsHandle);
}
