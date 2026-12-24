#include "ui/MapOutlineRenderer.h"

#include "base/Geometry.h"
#include "editor/ToolWindow.h"
#include "game/ScriptMap.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "ui/ZoomMapView.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
enum
{
    kRectangleBoundarySamples = 16,
    kSmallCircleRadiusLimit = 40,
    kMediumCircleRadiusLimit = 150,
    kSmallCircleSegments = 16,
    kMediumCircleSegments = 32,
    kLargeCircleSegments = 64,
    kIsometricVerticalNumerator = 181,
    kIsometricVerticalShift = 8,
    kSolidOutlinePattern = 65535
};

const unsigned int kScreenCoordinateHighBitsMask = 0xffff0000u;

void ClipOutlineRectangle(int& left, int& top, int& right, int& bottom)
{
    left = stl::max(left, g_world->bounds.left);
    top = stl::max(top, g_world->bounds.top);
    right = stl::min(right, g_world->bounds.right);
    bottom = stl::min(bottom, g_world->bounds.bottom);
}

void ClampOutlinePosition(Point32& position)
{
    position.x = stl::max(position.x, g_world->bounds.left);
    position.x = stl::min(position.x, g_world->bounds.right);
    position.y = stl::max(position.y, g_world->bounds.top);
    position.y = stl::min(position.y, g_world->bounds.bottom);
}

int RectangleBoundarySampleOffset(int width, int index)
{
    int product = width * index;
    return static_cast<int>(product * static_cast<double>(kBoundarySamplingFraction) + kProjectedGeometryHalfUnit);
}

Point32 SampleOutlineHeight(Point32 position)
{
    int height = static_cast<int>(g_world->SampleHeight(&position));
    return Point32(position.x, ((position.y * kIsometricVerticalNumerator) >> kIsometricVerticalShift) - height);
}

int OutlineCircleSegmentCount(int radius)
{
    if (radius < kSmallCircleRadiusLimit)
        return kSmallCircleSegments;
    if (radius < kMediumCircleRadiusLimit)
        return kMediumCircleSegments;
    return kLargeCircleSegments;
}

Point32 ProjectCircleOutlineVertex(Point32 position)
{
    position.ClampToRect(&g_world->bounds);
    Point32 projected;
    ProjectWorldPosition(&projected, position.x, position.y);
    return Point32(static_cast<short>(projected.x), static_cast<short>(projected.y));
}

Rect32 OutlineEdgeBounds(const Point32& first, const Point32& second)
{
    return Rect32(stl::min(first.x, second.x), stl::min(first.y, second.y),
        stl::max(first.x, second.x), stl::max(first.y, second.y));
}

void AppendClosedOutlineEdgeBounds(const stl::vector<Point32>& points, stl::vector<Rect32>& output)
{
    unsigned int lastIndex = points.size() - 1;
    for (unsigned int index = 0; index < lastIndex; ++index)
        output.push_back(OutlineEdgeBounds(points[index], points[index + 1]));
    output.push_back(OutlineEdgeBounds(points[lastIndex], points.front()));
}

void DrawOutlineEdge(CDC* renderer, const Point32& first, const Point32& second, unsigned int color)
{
    renderer->DrawLine(static_cast<unsigned short>(first.x), static_cast<unsigned short>(first.y),
        static_cast<unsigned short>(second.x), static_cast<unsigned short>(second.y), color, kSolidOutlinePattern);
}

void DrawClosedOutline(CDC* renderer, const stl::vector<Point32>& points, unsigned int color)
{
    unsigned int lastIndex = points.size() - 1;
    for (unsigned int index = 0; index < lastIndex; ++index)
        DrawOutlineEdge(renderer, points[index], points[index + 1], color);
    DrawOutlineEdge(renderer, points[lastIndex], points.front(), color);
}

constexpr int kRadiusBoundsHeightNumerator = 104;
constexpr int kRadiusBoundsHeightDenominator = 32;
constexpr int kIsometricVerticalScale = 181;
constexpr int kIsometricVerticalScaleBits = 8;
constexpr int kSolidLinePattern = 0xffff;
}

void BuildProjectedWorldRectangleOutline(int left, int top, int right, int bottom, stl::vector<Point32>* points)
{
    ClipOutlineRectangle(left, top, right, bottom);
    points->clear();

    Point32 upperLeft = SampleOutlineHeight(Point32(left, top));
    Point32 lowerLeft = SampleOutlineHeight(Point32(left, bottom));
    points->push_back(lowerLeft);
    points->push_back(upperLeft);

    for (int index = 0; index < kRectangleBoundarySamples; ++index)
    {
        Point32 position(left + RectangleBoundarySampleOffset(right - left + 1, index), top);
        ClampOutlinePosition(position);
        points->push_back(SampleOutlineHeight(position));
    }

    Point32 upperRight = SampleOutlineHeight(Point32(right, top));
    Point32 lowerRight = SampleOutlineHeight(Point32(right, bottom));
    points->push_back(upperRight);
    points->push_back(lowerRight);

    Rect32 rectangle(left, top, right, bottom);
    for (int index = 0; index < kRectangleBoundarySamples; ++index)
    {
        Point32 corner;
        Point32 position = *rectangle.GetBottomRight(&corner);
        position.x -= RectangleBoundarySampleOffset(right - left + 1, index);
        position.ClampToRect(&g_world->bounds);
        Point32 projected;
        points->push_back(*ProjectWorldPosition(&projected, position.x, position.y));
    }
}

void BuildProjectedWorldCircleOutline(int centerX, int centerY, int radius, stl::vector<Point32>* points)
{
    points->clear();
    points->push_back(ProjectCircleOutlineVertex(Point32(centerX + radius, centerY)));
    int segments = OutlineCircleSegmentCount(radius);
    double segmentCount = static_cast<double>(segments);
    double distance = static_cast<double>(radius);
    for (int index = 1; index < segments; ++index)
    {
        double angle = index * kCircleSweepRadians / segmentCount;
        int offsetX = static_cast<int>(cos(angle) * distance);
        int offsetY = static_cast<int>(sin(angle) * distance);
        points->push_back(ProjectCircleOutlineVertex(Point32(centerX + offsetX, centerY + offsetY)));
    }
}

void BuildProjectedWorldCircleEdgeBounds(int centerX, int centerY, int radius, stl::vector<Rect32>* output)
{
    output->clear();
    stl::vector<Point32> points;
    BuildProjectedWorldCircleOutline(centerX, centerY, radius, &points);
    AppendClosedOutlineEdgeBounds(points, *output);
}

void BuildProjectedWorldRectangleEdgeBounds(int left, int top, int right, int bottom, stl::vector<Rect32>* output)
{
    output->clear();
    stl::vector<Point32> points;
    BuildProjectedWorldRectangleOutline(left, top, right, bottom, &points);
    AppendClosedOutlineEdgeBounds(points, *output);
}

void DrawClosedPolylineAndReleasePoints(CDC* renderer, stl::vector<Point32> points, unsigned int color)
{
    unsigned int lastIndex = points.size() - 1;
    for (unsigned int index = 0; index < lastIndex; ++index)
        DrawOutlineEdge(renderer, points[index], points[index + 1], color);

    unsigned int closingX = (lastIndex & kScreenCoordinateHighBitsMask)
        | static_cast<unsigned short>(points.back().x);
    renderer->DrawLine(closingX, static_cast<unsigned short>(points.back().y),
        static_cast<unsigned short>(points.front().x), static_cast<unsigned short>(points.front().y),
        color, kSolidOutlinePattern);
}

void DrawProjectedWorldRectangleOutline(void* renderer, int left, int top, int right, int bottom, int color)
{
    stl::vector<Point32> points;
    BuildProjectedWorldRectangleOutline(left, top, right, bottom, &points);
    DrawClosedOutline(static_cast<CDC*>(renderer), points, color);
}

void DrawProjectedWorldCircleOutline(void* renderer, int centerX, int centerY, int radius, int color)
{
    stl::vector<Point32> points;
    BuildProjectedWorldCircleOutline(centerX, centerY, radius, &points);
    DrawClosedOutline(static_cast<CDC*>(renderer), points, color);
}

Rect32* ComputeProjectedWorldRectangleBounds(Rect32* result, int left, int top, int right, int bottom)
{
    const Rect32& worldBounds = g_world->bounds;
    left = stl::max(left, worldBounds.left);
    top = stl::max(top, worldBounds.top);
    right = stl::min(right, worldBounds.right);
    bottom = stl::min(bottom, worldBounds.bottom);

    Point32 projectedTop;
    Point32 projectedBottom;
    const Point32 topLeft = *ProjectWorldPosition(&projectedTop, left, top);
    const Point32 topRight = *ProjectWorldPosition(&projectedTop, right, top);
    const Point32 bottomLeft = *ProjectWorldPosition(&projectedBottom, left, bottom);
    const Point32 bottomRight = *ProjectWorldPosition(&projectedBottom, right, bottom);

    Rect32 bounds(left, stl::min(topLeft.y, topRight.y), right, stl::max(bottomLeft.y, bottomRight.y));

    stl::vector<Point32> outline;
    BuildProjectedWorldRectangleOutline(left, top, right, bottom, &outline);
    for (const Point32& point : outline)
    {
        bounds.left = stl::min(bounds.left, point.x);
        bounds.top = stl::min(bounds.top, point.y);
        bounds.right = stl::max(bounds.right, point.x);
        bounds.bottom = stl::max(bounds.bottom, point.y);
    }
    *result = bounds;
    return result;
}

Rect32* ComputeProjectedRadiusBounds(Rect32* result, int centerX, int centerY, int radius)
{
    const int width = radius * 2;
    const int height = radius * kRadiusBoundsHeightNumerator / kRadiusBoundsHeightDenominator;

    const Rect32& worldBounds = g_world->bounds;
    const int clampedX = stl::min(stl::max(centerX, worldBounds.left), worldBounds.right);
    const int clampedY = stl::min(stl::max(centerY, worldBounds.top), worldBounds.bottom);
    Point32 center(centerX, centerY);
    ProjectWorldPosition(&center, clampedX, clampedY);

    const int left = center.x - width / 2;
    const int top = center.y - height / 2;
    *result = Rect32(left, top, left + width, top + height);
    return result;
}

// Compiler gap: not proven equal to the original (different: 25 of 268 trials agree. First difference: call #0 to 00000000: stack argument 1 is 0x16001d in the original, 0x1d in the rebuilt). The game runs the original machine code for this function.
void DrawIsometricCircleOutline(void* target, int centerX, int centerY, int radius, int color)
{
    CDC* renderer = static_cast<CDC*>(target);
    const int segments = radius < kSmallCircleRadiusLimit ? kSmallCircleSegments
        : radius < kMediumCircleRadiusLimit ? kMediumCircleSegments : kLargeCircleSegments;
    Point16 previous;
    previous.x = static_cast<short>(centerX + radius);
    previous.y = static_cast<short>(centerY);
    const double radiusValue = static_cast<double>(radius);
    const double segmentCount = static_cast<double>(segments);
    for (int segment = 1; segment <= segments; ++segment)
    {
        const double angle = static_cast<double>(segment) * kCircleSweepRadians / segmentCount;
        const int offsetX = static_cast<int>(cos(angle) * radiusValue);
        const int offsetY = static_cast<int>(sin(angle) * radiusValue);
        const int x = offsetX + centerX;
        const int y = ((offsetY * kIsometricVerticalScale) >> kIsometricVerticalScaleBits) + centerY;
        renderer->DrawLine(previous.x, previous.y, x, y, color, kSolidLinePattern);
        previous.x = static_cast<short>(x);
        previous.y = static_cast<short>(y);
    }
}
