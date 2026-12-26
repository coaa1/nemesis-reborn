// CMemoryDC::DrawLine, with every line clipped to the clip rectangle in 64-bit arithmetic before the game's own drawing.
//
// The game's DrawLine works in 16.16 fixed point: a coordinate beyond 32767 once the origin is added, or a line spanning more
// than 32767 pixels, wraps around, slips past its own clipping and writes outside the surface's pixels (access violation
// at 0x41e068). The original screen was small enough that this never happened; with large resolutions and the zoomed-out
// camera a selection circle or outline can reach that far and crash the game. Below the clipping step the function is the
// game's own, so every line that was already on the surface is drawn pixel for pixel as before.
#include <string.h>

#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"

namespace
{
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

enum OutCode
{
    Inside = 0,
    LeftOf = 1,
    RightOf = 2,
    Above = 4,
    Below = 8
};

struct ClipBox
{
    long long left;
    long long top;
    long long right;
    long long bottom;
};

int OutCodeOf(const ClipBox& box, long long x, long long y)
{
    int code = Inside;
    if (x < box.left)
        code |= LeftOf;
    else if (x > box.right)
        code |= RightOf;
    if (y < box.top)
        code |= Above;
    else if (y > box.bottom)
        code |= Below;
    return code;
}

// Cohen-Sutherland: cuts the segment down to the part inside the box; false when none of it is.
bool ClipSegment(const ClipBox& box, long long& x0, long long& y0, long long& x1, long long& y1)
{
    int code0 = OutCodeOf(box, x0, y0);
    int code1 = OutCodeOf(box, x1, y1);
    for (;;)
    {
        if (!(code0 | code1))
            return true;
        if (code0 & code1)
            return false;
        const int outside = code0 ? code0 : code1;
        long long x;
        long long y;
        if (outside & Below)
        {
            x = x0 + (x1 - x0) * (box.bottom - y0) / (y1 - y0);
            y = box.bottom;
        }
        else if (outside & Above)
        {
            x = x0 + (x1 - x0) * (box.top - y0) / (y1 - y0);
            y = box.top;
        }
        else if (outside & RightOf)
        {
            y = y0 + (y1 - y0) * (box.right - x0) / (x1 - x0);
            x = box.right;
        }
        else
        {
            y = y0 + (y1 - y0) * (box.left - x0) / (x1 - x0);
            x = box.left;
        }
        if (outside == code0)
        {
            x0 = x;
            y0 = y;
            code0 = OutCodeOf(box, x0, y0);
        }
        else
        {
            x1 = x;
            y1 = y;
            code1 = OutCodeOf(box, x1, y1);
        }
    }
}

// The line's ends are 16-bit coordinates relative to the origin, as the game passes them; the clip rectangle is in surface
// pixels. Leaves the ends inside the clip rectangle, or returns false when the line misses it.
bool ClipLineToSurface(const CMemoryDC& surface, int& startX, int& startY, int& endX, int& endY)
{
    const ClipBox box = {surface.clipLeft, surface.clipTop, surface.clipRight, surface.clipBottom};
    long long x0 = static_cast<long long>(static_cast<short>(startX)) + surface.originX;
    long long y0 = static_cast<long long>(static_cast<short>(startY)) + surface.originY;
    long long x1 = static_cast<long long>(static_cast<short>(endX)) + surface.originX;
    long long y1 = static_cast<long long>(static_cast<short>(endY)) + surface.originY;
    if (!ClipSegment(box, x0, y0, x1, y1))
        return false;
    startX = static_cast<int>(x0 - surface.originX);
    startY = static_cast<int>(y0 - surface.originY);
    endX = static_cast<int>(x1 - surface.originX);
    endY = static_cast<int>(y1 - surface.originY);
    return true;
}
}

void CMemoryDC::DrawLine(short fromX, short fromY, short toX, short toY, unsigned int color, int style)
{
    if (clipLeft > clipRight || clipTop > clipBottom)
    {
        return;
    }
    int startX = fromX;
    int startY = fromY;
    int endX = toX;
    int endY = toY;
    if (!ClipLineToSurface(*this, startX, startY, endX, endY))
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
