#pragma once
// Colours laid over a 16-bit picture of the game (555 or 565) through its drawing context, with soft edges: polygons, lines,
// ellipses. Only the part `area` of the picture (the drawing context's own coordinates) is touched.
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"

#include <math.h>

namespace painting
{
struct Vector
{
    int x;
    int y;
};

struct Colour
{
    int red, green, blue;
};

inline double lengthOf(double x, double y)
{
    return sqrt(x * x + y * y);
}

class Painter
{
public:
    Painter(CDC* surface, const Rect32& area) : surface(surface), is565(false)
    {
        CBitmap* bitmap = surface->GetBackingBitmap();
        is565 = bitmap && bitmap->pixelFormat == Format565;
        // Only the part of the map being drawn again: DrawPixel would clip the rest, but every pixel costs a call.
        left = area.left, top = area.top, right = area.right, bottom = area.bottom;
    }

    // Lays `colour` over the pixel at `opacity` out of 256.
    void blend(int x, int y, const Colour& colour, int opacity)
    {
        if (opacity <= 0 || x < left || x > right || y < top || y > bottom)
            return;
        const unsigned int pixel = surface->GetPixel(x, y);
        if (pixel > 0xffff)
            return;
        if (opacity > 256)
            opacity = 256;
        int red, green, blue;
        if (is565) {
            red = (pixel >> 11) & 31, green = (pixel >> 5) & 63, blue = pixel & 31;
            red = red << 3 | red >> 2, green = green << 2 | green >> 4, blue = blue << 3 | blue >> 2;
        } else {
            red = (pixel >> 10) & 31, green = (pixel >> 5) & 31, blue = pixel & 31;
            red = red << 3 | red >> 2, green = green << 3 | green >> 2, blue = blue << 3 | blue >> 2;
        }
        red += (colour.red - red) * opacity >> 8;
        green += (colour.green - green) * opacity >> 8;
        blue += (colour.blue - blue) * opacity >> 8;
        const unsigned int mixed = is565 ? (red >> 3) << 11 | (green >> 2) << 5 | blue >> 3 : (red >> 3) << 10 | (green >> 3) << 5 | blue >> 3;
        surface->DrawPixel(x, y, mixed);
    }

    // A polygon, its edges smoothed by four samples a pixel; its opacity grows from `fromOpacity` at `from` to `toOpacity` at `to`.
    void fill(const Vector* corners, int count, int offsetX, int offsetY, const Colour& colour,
              Vector from, int fromOpacity, Vector to, int toOpacity)
    {
        int minX = corners[0].x, maxX = minX, minY = corners[0].y, maxY = minY;
        for (int i = 1; i < count; ++i) {
            minX = corners[i].x < minX ? corners[i].x : minX;
            maxX = corners[i].x > maxX ? corners[i].x : maxX;
            minY = corners[i].y < minY ? corners[i].y : minY;
            maxY = corners[i].y > maxY ? corners[i].y : maxY;
        }
        minX += offsetX, maxX += offsetX, minY += offsetY, maxY += offsetY;
        minX = minX < left ? left : minX, maxX = maxX > right ? right : maxX;
        minY = minY < top ? top : minY, maxY = maxY > bottom ? bottom : maxY;
        const double axisX = to.x - from.x, axisY = to.y - from.y, axisLength = axisX * axisX + axisY * axisY;
        for (int y = minY; y <= maxY; ++y)
            for (int x = minX; x <= maxX; ++x) {
                int inside = 0;
                for (int sample = 0; sample < 4; ++sample)
                    inside += contains(corners, count, x - offsetX + 0.25 + 0.5 * (sample & 1), y - offsetY + 0.25 + 0.5 * (sample >> 1));
                if (!inside)
                    continue;
                double along = axisLength > 0 ? ((x - offsetX - from.x) * axisX + (y - offsetY - from.y) * axisY) / axisLength : 0;
                along = along < 0 ? 0 : along > 1 ? 1 : along;
                const int opacity = fromOpacity + static_cast<int>((toOpacity - fromOpacity) * along);
                blend(x, y, colour, opacity * inside / 4);
            }
    }

    void fill(const Vector* corners, int count, const Colour& colour, int opacity)
    {
        fill(corners, count, 0, 0, colour, corners[0], opacity, corners[0], opacity);
    }

    // A line `width` pixels wide with soft sides.
    void line(Vector from, Vector to, double width, const Colour& colour, int opacity)
    {
        const int reach = static_cast<int>(width / 2 + 2);
        const int minX = (from.x < to.x ? from.x : to.x) - reach, maxX = (from.x > to.x ? from.x : to.x) + reach;
        const int minY = (from.y < to.y ? from.y : to.y) - reach, maxY = (from.y > to.y ? from.y : to.y) + reach;
        const double dx = to.x - from.x, dy = to.y - from.y, lengthSquared = dx * dx + dy * dy;
        for (int y = minY < top ? top : minY; y <= maxY && y <= bottom; ++y)
            for (int x = minX < left ? left : minX; x <= maxX && x <= right; ++x) {
                double along = lengthSquared > 0 ? ((x - from.x) * dx + (y - from.y) * dy) / lengthSquared : 0;
                along = along < 0 ? 0 : along > 1 ? 1 : along;
                const double distance = lengthOf(x - (from.x + dx * along), y - (from.y + dy * along));
                blend(x, y, colour, static_cast<int>(opacity * coverage(width / 2 - distance)));
            }
    }

    void outline(const Vector* corners, int count, double width, const Colour& colour, int opacity)
    {
        for (int i = 0; i < count; ++i)
            line(corners[i], corners[(i + 1) % count], width, colour, opacity);
    }

    // A flat ellipse on the ground, filled, with soft edges.
    void disc(int centerX, int centerY, double radiusX, double radiusY, const Colour& colour, int opacity)
    {
        ellipse(centerX, centerY, radiusX, radiusY, -1, colour, opacity);
    }

    // The rim of one, `width` pixels wide.
    void ring(int centerX, int centerY, double radiusX, double radiusY, double width, const Colour& colour, int opacity)
    {
        ellipse(centerX, centerY, radiusX, radiusY, width, colour, opacity);
    }

private:
    static const unsigned short Format565 = 6;  // CBitmap::pixelFormat

    // How much of a pixel is covered, from how far inside an edge its center lies.
    static double coverage(double inside)
    {
        inside += 0.5;
        return inside < 0 ? 0 : inside > 1 ? 1 : inside;
    }

    static int contains(const Vector* corners, int count, double x, double y)
    {
        bool inside = false;
        for (int i = 0, j = count - 1; i < count; j = i++) {
            const Vector& a = corners[i];
            const Vector& b = corners[j];
            if ((a.y > y) != (b.y > y) && x < a.x + (y - a.y) * (b.x - a.x) / static_cast<double>(b.y - a.y))
                inside = !inside;
        }
        return inside;
    }

    void ellipse(int centerX, int centerY, double radiusX, double radiusY, double width, const Colour& colour, int opacity)
    {
        const int reachX = static_cast<int>(radiusX + 2), reachY = static_cast<int>(radiusY + 2);
        for (int y = -reachY; y <= reachY; ++y)
            for (int x = -reachX; x <= reachX; ++x) {
                // Distance from the rim in pixels, nearly: the ellipse's own equation, scaled by its smaller radius.
                const double scaled = lengthOf(x / radiusX, y / radiusY);
                const double fromRim = (1 - scaled) * (radiusX < radiusY ? radiusX : radiusY);
                const double inside = width < 0 ? fromRim : width / 2 - (fromRim < 0 ? -fromRim : fromRim);
                blend(centerX + x, centerY + y, colour, static_cast<int>(opacity * coverage(inside)));
            }
    }

    CDC* surface;
    bool is565;
    int left, top, right, bottom;
};
}  // namespace painting
