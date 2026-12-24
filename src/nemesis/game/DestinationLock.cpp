#include "game/DestinationLock.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "ui/MapView.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"
#include "world/Fog.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum DestinationLockPointKind
{
    SmallDestinationLockPoint = 9,
    MediumDestinationLockPoint = 10,
    DestinationLockRingPoint = 11
};

const int kEntityPointCount = 64;
const int kSmallDestinationLockRadius = 20;
const int kMediumDestinationLockRadius = 40;
const int kDestinationLockRingMarker = 80;
const int kDestinationLockRingCount = 6;
const unsigned int kDestinationLockSpatialFlag = 0x40000;
const unsigned int kSpatialFlagsRefreshMask = 0x80000000;
const unsigned int kAnimationThreadId = 27;
const unsigned int kInvalidThreadId = 0x12345678;

EntityResource* GetDestinationLockResource(CVXMapObj* object)
{
    return object->definition
        ? reinterpret_cast<ScriptClassDefinition*>(object->definition)->GetEntityResource()
        : nullptr;
}

ScriptClassDefinition* FindDestinationLockDefinition()
{
    auto found = g_objectClassRegistry->classes.find(stl::string("DestLock"));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}
}

void CVXDestLock::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kAnimationThreadId)
    {
        ProcessAnimationThread(thread);
        return;
    }
    if (thread->id != kInvalidThreadId)
    {
        CVXScriptable::DispatchThread(context);
        return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

int CVXDestLock::GetEffectiveRadius()
{
    return radius ? radius : owner->definition->stepLength;
}

const char* CVXDestLock::GetClassName()
{
    return g_cvxDestLockClassName;
}

void* CVXDestLock::CastTo(const char* className)
{
    if (className == g_cvxDestLockClassName)
        return this;
    return CVXMapObj::CastTo(className);
}

CVXDestLock::CVXDestLock(ScriptClassDefinition* definition, Point32* position, CVXMapObj* owner)
    : CVXMapObj(static_cast<void*>(definition), false, true, nullptr), owner(owner), radius(0)
{
    CVXMapObj::SetPosition(position, true, true);
    dwFlags |= kDestinationLockSpatialFlag;
    if (spatialCell)
        spatialCell->objectFlags |= kDestinationLockSpatialFlag;
    dwFlags &= ~kSpatialFlagsRefreshMask;
    if (spatialCell)
        RecalculateSpatialCellFlags(spatialCell);
}

CVXDestLock::~CVXDestLock()
{
    if (owner)
    {
        static_cast<CVXPathRetry*>(static_cast<CVXUnit*>(owner)->path)->destinationLock = nullptr;
        if (g_visibleDestinationLocks)
            RefreshVisibleObject();
    }
}

void CVXDestLock::Persist(CVXPersistStream* stream)
{
    CVXMapObj::Persist(stream);
    owner = static_cast<CVXMapObj*>(stream->SerializeObject(owner, "owner", 1));
    stream->SerializeLong(&radius, "radius");
}

int CVXDestLock::WriteDebugInfo(void* output)
{
    int status = CVXMapObj::WriteDebugInfo(output);
    if (status)
        return status;

    char buffer[1024];
    unsigned int ownerId = owner ? owner->Handle : 0;
    int length = sprintf(buffer, "Owner unit = %d\n", ownerId);
    static_cast<CFile*>(output)->Write(buffer, length, nullptr);
    return 0;
}

void SpawnDestinationLocks(CVXMapObj* owner)
{
    if (!GetDestinationLockResource(owner))
        return;

    for (int pointIndex = 0; pointIndex < kEntityPointCount; ++pointIndex)
    {
        EntityResource* resource = GetDestinationLockResource(owner);
        int radius;
        switch (resource->points[pointIndex].kind)
        {
        case SmallDestinationLockPoint:
            radius = kSmallDestinationLockRadius;
            break;
        case MediumDestinationLockPoint:
            radius = kMediumDestinationLockRadius;
            break;
        case DestinationLockRingPoint:
            radius = kDestinationLockRingMarker;
            break;
        default:
            continue;
        }

        Point32 ownerPosition;
        Point32* position = owner->GetPosition(&ownerPosition);
        Point32 projectedPosition;
        Point32* projected = ProjectWorldPosition(&projectedPosition, position->x, position->y);
        resource = GetDestinationLockResource(owner);
        Point32 projectedDestination;
        resource->points[pointIndex].position.Add(&projectedDestination, projected);
        if (projectedDestination.x < 0 || projectedDestination.y < 0)
            continue;

        Point32 destination;
        UnprojectTerrainPoint(&destination, projectedDestination.x, projectedDestination.y);
        if (destination.x < g_world->bounds.left || destination.x > g_world->bounds.right ||
            destination.y < g_world->bounds.top || destination.y > g_world->bounds.bottom)
            continue;

        if (radius != kDestinationLockRingMarker)
        {
            CVXDestLock* lock = new CVXDestLock(FindDestinationLockDefinition(), &destination, nullptr);
            lock->Initialize();
            lock->radius = radius;
            continue;
        }

        for (int ringIndex = 0; ringIndex < kDestinationLockRingCount; ++ringIndex)
        {
            double angle = ringIndex * kEffectRingAngleStep;
            int offsetY = static_cast<int>(sin(angle) * kEffectRingRadius);
            int offsetX = static_cast<int>(cos(angle) * kEffectRingRadius);
            Point32 offset(offsetX, offsetY);
            Point32 ringPosition;
            Point32* ringDestination = offset.Add(&ringPosition, &destination);
            CVXDestLock* lock = new CVXDestLock(FindDestinationLockDefinition(), ringDestination, nullptr);
            lock->Initialize();
            lock->radius = kMediumDestinationLockRadius;
        }
    }
}
