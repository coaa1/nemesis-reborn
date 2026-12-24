#include "engine/ScriptGeometry.h"

#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "platform/CRuntime.h"

namespace
{
enum RectReferenceDisplacement
{
    RectRightReferenceDisplacement = 8,
    RectBottomReferenceDisplacement = 12
};

int InclusiveExtent(int first, int last)
{
    return static_cast<int>(static_cast<unsigned int>(last) - static_cast<unsigned int>(first) + 1u);
}

int AddCoordinates(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int SubtractCoordinates(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int MultiplyCoordinate(int coordinate, int scale)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) * static_cast<unsigned int>(scale));
}
}

int Script_PushDefaultRect(ScriptStack& stack)
{
    stack.Push(Rect32(0, 0, 0, 0));
    return 0;
}

int Script_PushRect(ScriptStack& stack, const Rect32* source)
{
    stack.Push(*source);
    return 0;
}

int Script_PopRect(ScriptStack& stack)
{
    stack.Pop<Rect32>();
    return 0;
}

int Script_rect_right(ScriptStack& stack)
{
    ScriptObjectReference reference = stack.Pop<ScriptObjectReference>();
    reference.offset += RectRightReferenceDisplacement;
    stack.Push(reference);
    return 0;
}

int Script_rect_bottom(ScriptStack& stack)
{
    ScriptObjectReference reference = stack.Pop<ScriptObjectReference>();
    reference.offset += RectBottomReferenceDisplacement;
    stack.Push(reference);
    return 0;
}

int Script_rect_left(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(rectangle.left);
    return 0;
}

int Script_rect_top(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(rectangle.top);
    return 0;
}

int Script_rect_right_2(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(rectangle.right);
    return 0;
}

int Script_rect_bottom_2(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(rectangle.bottom);
    return 0;
}

int Script_rect_width(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(InclusiveExtent(rectangle.left, rectangle.right));
    return 0;
}

int Script_rect_height(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    stack.Push(InclusiveExtent(rectangle.top, rectangle.bottom));
    return 0;
}

int Script_rect_Set(ScriptStack& stack)
{
    const int bottom = stack.Pop<int>();
    const int right = stack.Pop<int>();
    const int top = stack.Pop<int>();
    const int left = stack.Pop<int>();
    Rect32* rectangle = stack.PopObject<Rect32>();
    rectangle->right = right;
    rectangle->bottom = bottom;
    rectangle->left = left;
    rectangle->top = top;
    return 0;
}

int Script_IntersectRects(ScriptStack& stack)
{
    const Rect32 second = stack.Pop<Rect32>();
    Rect32 intersection = stack.Pop<Rect32>();

    if (second.left > intersection.left)
        intersection.left = second.left;
    if (second.top > intersection.top)
        intersection.top = second.top;
    if (second.right < intersection.right)
        intersection.right = second.right;
    if (second.bottom < intersection.bottom)
        intersection.bottom = second.bottom;

    stack.Push(intersection);
    return 0;
}

int Script_AddRects(ScriptStack& stack)
{
    const Rect32 second = stack.Pop<Rect32>();
    Rect32 bounds = stack.Pop<Rect32>();

    if (second.left > second.right || second.top > second.bottom)
    {
        stack.Push(bounds);
        return 0;
    }

    if (bounds.left > bounds.right || bounds.top > bounds.bottom)
    {
        stack.Push(second);
        return 0;
    }

    if (second.left < bounds.left)
        bounds.left = second.left;
    if (second.top < bounds.top)
        bounds.top = second.top;
    if (second.right > bounds.right)
        bounds.right = second.right;
    if (second.bottom > bounds.bottom)
        bounds.bottom = second.bottom;

    stack.Push(bounds);
    return 0;
}

int Script_rect_Center(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    const Point32 center = {
        AddCoordinates(rectangle.left, rectangle.right) / 2,
        AddCoordinates(rectangle.top, rectangle.bottom) / 2
    };
    stack.Push(center);
    return 0;
}

int Script_rect_Assign(ScriptStack& stack)
{
    const Rect32 rectangle = stack.Pop<Rect32>();
    Rect32* destination = stack.PopObject<Rect32>();
    *destination = rectangle;
    return 0;
}

int Script_Equal_6(ScriptStack& stack)
{
    const Rect32 right = stack.Pop<Rect32>();
    const Rect32 left = stack.Pop<Rect32>();
    stack.Push(left.left == right.left && left.top == right.top &&
               left.right == right.right && left.bottom == right.bottom);
    return 0;
}

int Script_NotEqual_5(ScriptStack& stack)
{
    const Rect32 right = stack.Pop<Rect32>();
    const Rect32 left = stack.Pop<Rect32>();
    stack.Push(left.left != right.left || left.top != right.top ||
               left.right != right.right || left.bottom != right.bottom);
    return 0;
}

int Script_point_DefaultConstruct(ScriptStack& stack)
{
    const Point32 point = {0, 0};
    stack.Push(point);
    return 0;
}

int Script_point_x(ScriptStack& stack)
{
    const ScriptObjectReference reference = stack.Pop<ScriptObjectReference>();
    stack.Push(reference);
    return 0;
}

int Script_point_y(ScriptStack& stack)
{
    ScriptObjectReference reference = stack.Pop<ScriptObjectReference>();
    reference.offset += sizeof(int);
    stack.Push(reference);
    return 0;
}

int Script_Point(ScriptStack& stack)
{
    const int y = stack.Pop<int>();
    const int x = stack.Pop<int>();
    const Point32 point = {x, y};
    stack.Push(point);
    return 0;
}

int Script_point_x_2(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    stack.Push(point.x);
    return 0;
}

int Script_point_y_2(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    stack.Push(point.y);
    return 0;
}

int Script_point_Set(ScriptStack& stack)
{
    const int y = stack.Pop<int>();
    const int x = stack.Pop<int>();
    Point32* point = stack.PopObject<Point32>();
    point->x = x;
    point->y = y;
    stack.Push(x);
    stack.Push(point->y);
    return 0;
}

int Script_Point_Add(ScriptStack& stack)
{
    const Point32 right = stack.Pop<Point32>();
    const Point32 left = stack.Pop<Point32>();
    const Point32 sum = {AddCoordinates(left.x, right.x), AddCoordinates(left.y, right.y)};
    stack.Push(sum);
    return 0;
}

int Script_Point_Subtract(ScriptStack& stack)
{
    const Point32 right = stack.Pop<Point32>();
    const Point32 left = stack.Pop<Point32>();
    const Point32 difference = {SubtractCoordinates(left.x, right.x), SubtractCoordinates(left.y, right.y)};
    stack.Push(difference);
    return 0;
}

int Script_Point_Multiply(ScriptStack& stack)
{
    const int scale = stack.Pop<int>();
    const Point32 point = stack.Pop<Point32>();
    const Point32 scaled = {MultiplyCoordinate(point.x, scale), MultiplyCoordinate(point.y, scale)};
    stack.Push(scaled);
    return 0;
}

int Script_Point_Divide(ScriptStack& stack)
{
    const int divisor = stack.Pop<int>();
    Point32 point = stack.Pop<Point32>();
    point.x /= divisor;
    point.y /= divisor;
    stack.Push(point);
    return 0;
}

int Script_point_InRect(ScriptStack& stack)
{
    const Rect32 bounds = stack.Pop<Rect32>();
    const Point32 point = stack.Pop<Point32>();
    stack.Push(point.x >= bounds.left && point.x <= bounds.right &&
               point.y >= bounds.top && point.y <= bounds.bottom);
    return 0;
}

int Script_point_IntoRect(ScriptStack& stack)
{
    const Rect32 bounds = stack.Pop<Rect32>();
    Point32* point = stack.PopObject<Point32>();
    if (point->x < bounds.left)
        point->x = bounds.left;
    if (point->x > bounds.right)
        point->x = bounds.right;
    if (point->y < bounds.top)
        point->y = bounds.top;
    if (point->y > bounds.bottom)
        point->y = bounds.bottom;
    return 0;
}

int Script_Point_Assign(ScriptStack& stack)
{
    const Point32 value = stack.Pop<Point32>();
    Point32* destination = stack.PopObject<Point32>();
    *destination = value;
    return 0;
}

int Script_Equal_7(ScriptStack& stack)
{
    const Point32 right = stack.Pop<Point32>();
    const Point32 left = stack.Pop<Point32>();
    stack.Push(right.x == left.x && right.y == left.y);
    return 0;
}

int Script_NotEqual_6(ScriptStack& stack)
{
    const Point32 right = stack.Pop<Point32>();
    const Point32 left = stack.Pop<Point32>();
    stack.Push(right.x != left.x || right.y != left.y);
    return 0;
}

int Script_Dist(ScriptStack& stack)
{
    const Point32 second = stack.Pop<Point32>();
    const Point32 first = stack.Pop<Point32>();
    const unsigned int dx = static_cast<unsigned int>(second.x) - static_cast<unsigned int>(first.x);
    const unsigned int dy = static_cast<unsigned int>(second.y) - static_cast<unsigned int>(first.y);
    stack.Push(IntegerSquareRoot(dx * dx + dy * dy));
    return 0;
}

int Script_point_SetLen(ScriptStack& stack)
{
    const int requestedLength = stack.Pop<int>();
    Point32* point = stack.PopObject<Point32>();
    const unsigned int x = static_cast<unsigned int>(point->x);
    const unsigned int y = static_cast<unsigned int>(point->y);
    const int currentLength = static_cast<int>(IntegerSquareRoot(x * x + y * y));
    if (currentLength == 0)
    {
        point->y = requestedLength;
        point->x = 0;
        return 0;
    }

    const int scaledX = static_cast<int>(
        static_cast<unsigned int>(point->x) * static_cast<unsigned int>(requestedLength)) / currentLength;
    const int scaledY = static_cast<int>(
        static_cast<unsigned int>(point->y) * static_cast<unsigned int>(requestedLength)) / currentLength;
    point->x = scaledX;
    point->y = scaledY;
    return 0;
}

int Script_point_Len(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    const unsigned int x = static_cast<unsigned int>(point.x);
    const unsigned int y = static_cast<unsigned int>(point.y);
    stack.Push(IntegerSquareRoot(y * y + x * x));
    return 0;
}

int Script_point_Rot(ScriptStack& stack)
{
    const int degrees = stack.Pop<int>();
    Point32* point = stack.PopObject<Point32>();
    const double radians = degrees * kRadiansPerDegree;
    const double sine = sin(radians);
    const double oldY = point->y;
    const double cosine = cos(radians);
    const double oldX = point->x;
    const int newX = static_cast<int>(oldX * cosine + oldY * sine);
    const int newY = static_cast<int>(oldY * cosine - oldX * sine);
    point->x = newX;
    point->y = newY;
    return 0;
}
