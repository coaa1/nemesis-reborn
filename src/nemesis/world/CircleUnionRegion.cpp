#include "world/CircleUnionRegion.h"

#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"

namespace
{
enum RegionPointClassification
{
    OutsideRegion = 0,
    InsideRegion = 2
};
}

CircleUnionRegion::CircleUnionRegion(ScriptObjectList objects)
    : circles(objects.objectIds.size()), bounds(0, 0, -1, -1)
{
    unsigned int circleIndex = 0;
    for (unsigned short objectId : objects.objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
        if (object)
        {
            const int radius = object->sight;
            Point32 position;
            const Point32 center = *object->GetTargetPosition(&position);
            Circle& circle = circles[circleIndex];
            circle.center.x = center.x;
            circle.center.y = center.y;
            circle.radius = radius;
            circle.radiusSquared = static_cast<int>(
                static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius));

            const Rect32 area(center.x - radius, center.y - radius, center.x + radius, center.y + radius);
            bounds.UnionWith(&area);
        }
        ++circleIndex;
    }
}

Rect32* CircleUnionRegion::GetBounds(Rect32* destination)
{
    *destination = bounds;
    return destination;
}

int CircleUnionRegion::ClassifyPoint(const Point32* point)
{
    const int x = point->x;
    if (x < bounds.left || x > bounds.right)
    {
        return OutsideRegion;
    }

    const int y = point->y;
    if (y < bounds.top || y > bounds.bottom)
    {
        return OutsideRegion;
    }

    for (unsigned int index = 0; index < circles.size(); ++index)
    {
        const Circle& circle = circles[index];
        const unsigned int dx = static_cast<unsigned int>(x) - static_cast<unsigned int>(circle.center.x);
        const unsigned int dy = static_cast<unsigned int>(y) - static_cast<unsigned int>(circle.center.y);
        const int distanceSquared = static_cast<int>(dy * dy + dx * dx);
        if (distanceSquared <= circle.radiusSquared)
        {
            return InsideRegion;
        }
    }
    return OutsideRegion;
}

bool CircleUnionRegion::IntersectsBounds(const Rect32* rectangle)
{
    if (rectangle->left >= bounds.left && rectangle->right <= bounds.right
        && rectangle->top >= bounds.top && rectangle->bottom <= bounds.bottom)
    {
        return true;
    }
    return bounds.right >= rectangle->left && rectangle->right >= bounds.left
        && bounds.bottom >= rectangle->top && rectangle->bottom >= bounds.top;
}
