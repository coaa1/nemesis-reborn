#include "game/ObjectSelection.h"

#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "engine/ScriptObjectList.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/ObjectPicking.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"

namespace
{
enum InitializationFlag
{
    EmptyIteratorInitialized = 1
};
}

NearestObjectDistance FindNearestObjectSquaredDistance(
    stl::list<unsigned short>::iterator first, stl::list<unsigned short>::iterator last,
    Point32 position, int distanceSquared)
{
    const Point32 origin = position;
    for (; first != last; ++first)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*first));
        if (!object)
        {
            continue;
        }

        object->GetTargetPosition(&position);
        const unsigned int dx = static_cast<unsigned int>(origin.x) - static_cast<unsigned int>(position.x);
        const unsigned int dy = static_cast<unsigned int>(origin.y) - static_cast<unsigned int>(position.y);
        const int candidateDistance = static_cast<int>(dx * dx + dy * dy);
        if (candidateDistance < distanceSquared)
        {
            distanceSquared = candidateDistance;
        }
    }

    return {origin, distanceSquared};
}

int ObjectSelection::IsObjectSelected(const unsigned short* objectId)
{
    return stl::find(selection.unitHandles.begin(), selection.unitHandles.end(), *objectId)
        != selection.unitHandles.end();
}

int ObjectSelection::GetObjectCount()
{
    return static_cast<int>(selection.unitHandles.size());
}

void RegisterSelectionDequeIteratorCleanup()
{
    if ((g_emptyUintDequeIteratorInitializationFlags & EmptyIteratorInitialized) == 0)
    {
        g_emptyUintDequeIteratorInitializationFlags |= EmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

void GetAverageObjectPosition(ScriptObjectList* objects, Point32* result)
{
    stl::deque<unsigned short>& objectIds = objects->objectIds;
    unsigned int objectCount = static_cast<unsigned int>(objectIds.size());
    result->x = 0;
    result->y = 0;
    if (objectCount == 0)
    {
        return;
    }

    Point32 positionBuffer;
    for (auto current = objectIds.begin(); current != objectIds.end(); ++current)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*current));
        if (!object)
        {
            --objectCount;
            continue;
        }

        const Point32* position = object->GetTargetPosition(&positionBuffer);
        result->x = static_cast<int>(static_cast<unsigned int>(result->x) + static_cast<unsigned int>(position->x));
        result->y = static_cast<int>(static_cast<unsigned int>(result->y) + static_cast<unsigned int>(position->y));
    }

    if (objectCount != 0)
    {
        result->x = static_cast<int>(static_cast<unsigned int>(result->x) / objectCount);
        result->y = static_cast<int>(static_cast<unsigned int>(result->y) / objectCount);
    }
}
