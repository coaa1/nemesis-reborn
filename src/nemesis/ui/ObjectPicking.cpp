#include "ui/ObjectPicking.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ScriptObjects.h"
#include "game/Unit.h"
#include "world/MapObject.h"
#include "world/Visible.h"

namespace
{
// The unit search starts over from this distance whenever a visual hit is accepted.
const int visualHitDistanceSquared = 200000000;

// Only the low byte of a filter's result is its answer.
const unsigned int filterAnswerMask = 0xff;

bool PassesFilter(const ObjectPickState& pick, CVXMapObj* object)
{
    return !pick.filter || (pick.filter(object) & filterAnswerMask) != 0;
}

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

int SquaredDistance(const Point32& from, int toX, int toY)
{
    const int deltaX = from.x - toX;
    const int deltaY = from.y - toY;
    return deltaX * deltaX + deltaY * deltaY;
}

// Higher priority wins, then the larger y, then the larger x.
bool IsBetterHit(const ObjectPickState& pick, int hitPriority, const Point32& position)
{
    if (pick.bestHitPriority != hitPriority)
    {
        return pick.bestHitPriority < hitPriority;
    }
    if (pick.bestHitY != position.y)
    {
        return pick.bestHitY < position.y;
    }
    return pick.bestHitX < position.x;
}
}

bool ObjectPickState::ConsiderObject(CVXMapObj* object)
{
    auto* visible = static_cast<CVXVisibleEntity*>(CastObject(object->visibleObject, g_cvxVisibleEntityClassName));
    if (!visible || !PassesFilter(*this, object))
    {
        return true;
    }

    const Point32& position = object->position;
    int hitPriority;
    if (visible->HitTest(screenX, screenY, &hitPriority, true) &&
        (IsBetterHit(*this, hitPriority, position) || distanceSquared > visualHitDistanceSquared))
    {
        bestHitPriority = hitPriority;
        bestHitY = position.y;
        bestHitX = position.x;
        bestVisualHit = object;
        distanceSquared = visualHitDistanceSquared;
    }

    if (CastObject(object, g_unitClassName))
    {
        const int unitDistanceSquared = SquaredDistance(position, worldX, worldY);
        const int radius = object->definition->stepLength;
        if (unitDistanceSquared < radius * radius && unitDistanceSquared < distanceSquared)
        {
            distanceSquared = unitDistanceSquared;
            nearestUnit = static_cast<CVXUnit*>(object);
        }
    }
    return true;
}
