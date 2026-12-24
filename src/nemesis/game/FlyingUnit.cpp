#include "game/FlyingUnit.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/ScriptMap.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/deque.h"

namespace
{
constexpr unsigned int airborneFlag = 0x400000;
constexpr unsigned int flightThreadId = 0x100;
constexpr unsigned int flightUpdateDelay = 50;
constexpr unsigned int invalidThreadId = 0x12345678;
constexpr unsigned int foodSupplyThreadId = 0x1f;
constexpr unsigned int damageMagicResetThreadId = 0x173;
constexpr unsigned int enemySearchThreadId = 0x3f;
constexpr unsigned int animationThreadId = 0x1b;
constexpr unsigned int extraFlyingThreadCount = 5;
constexpr unsigned int visibleAnimationUpdateInterval = 40;
constexpr int unspecifiedFlightHeight = -15000000;
constexpr int fullTurnDegrees = 360;
constexpr int halfTurnDegrees = 180;
constexpr int nearbyFlyingRadius = 100;
constexpr int nearbyFlyingPenalty = 50;
constexpr int waterTerrainKind = 13;
constexpr unsigned int terrainCellShift = 6;
constexpr unsigned int terrainWordShift = 8;
constexpr unsigned int terrainCellsPerWordMask = 3;
constexpr unsigned int terrainBitsPerCell = 8;
constexpr unsigned int coverageCellShift = 4;
constexpr unsigned int coverageWordShift = 9;
constexpr unsigned int coverageBitsPerWordMask = 31;
constexpr unsigned int landingSampleOffset = 32;
constexpr int elevatedSortValue = 1025;
constexpr int groundedSortValue = 850;
constexpr int elevatedFirstLayerSortValue = 1050;
constexpr int groundedFirstLayerSortValue = 1000;
constexpr int elevatedSecondLayerSortValue = 1010;
constexpr int groundedSecondLayerSortValue = 800;
constexpr int elevatedSortThreshold = 10;

CVXFlyingUnit* GetFlyingUnit(CVXMapObj* object)
{
    CObject* base = object;
    return base ? static_cast<CVXFlyingUnit*>(base->CastTo(g_cvxFlyingUnitClassName)) : nullptr;
}

void ResetSortNode(VisibleSortNode& node, CVXVisible* owner, int sortValue, int flags)
{
    node.Unregister();
    node.Register(owner, sortValue, flags);
}

const unsigned int kFlightOffsetsEnabled = 0x400000;
const unsigned int kFlightThreadId = 0x100;
const unsigned int kFlightUpdateInterval = 50;
}

unsigned int CVXFlyingUnit::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + extraFlyingThreadCount;
}

void* CreateCVXFlyingUnit()
{
    return new CVXFlyingUnit(0u);
}

void CVXFlyingUnit::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case flightThreadId:
        UpdateFlightThread(thread);
        return;
    case invalidThreadId:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case foodSupplyThreadId:
        FindFoodSupply(thread);
        return;
    case damageMagicResetThreadId:
        ClearDamageMagic(thread);
        return;
    case enemySearchThreadId:
        SearchForEnemyUnit(thread);
        return;
    case animationThreadId:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
    }
}

const char* CVXFlyingUnit::GetClassName()
{
    return g_cvxFlyingUnitClassName;
}

void* CVXFlyingUnit::CastTo(const char* className)
{
    if (className == g_cvxFlyingUnitClassName)
        return this;
    return CVXUnit::CastTo(className);
}

CVXFlyingUnit::CVXFlyingUnit(ScriptClassDefinition* source) : CVXUnit(source)
{
    animationTargetZ = 0;
    z = 0;
    targetZFromTerrain = 1;
    if (source->initialFlightHeight != unspecifiedFlightHeight)
    {
        z = source->initialFlightHeight;
        SetUnitFlags(airborneFlag, true);
    }
}

CVXFlyingUnit::~CVXFlyingUnit()
{
}

CVXMapObj* CVXFlyingUnit::Clone(CVXMapObj** result)
{
    *result = new CVXFlyingUnit(definition);
    (*result)->Initialize();
    CVXUnit::CopyTo(*result);

    CVXFlyingUnit* clone = GetFlyingUnit(*result);
    clone->z = z;
    clone->animationTargetZ = animationTargetZ;
    clone->targetZFromTerrain = targetZFromTerrain;
    return *result;
}

void CVXFlyingUnit::Initialize()
{
    CVXUnit::Initialize();
    ScheduleThread(flightThreadId, flightUpdateDelay);
}

int CVXFlyingUnit::GetZ()
{
    if (!GetUnitFlags(airborneFlag))
    {
        Point32 interpolated;
        return g_world->SampleHeight(GetInterpolatedPosition(&interpolated));
    }
    if (!IsAnimationFinished())
    {
        unsigned int times[4];
        GetAnimationTimes(times);
        unsigned int currentTime = threadManager->currentTime;
        if (currentTime >= times[1] && currentTime <= times[3])
        {
            unsigned int difference = static_cast<unsigned int>(animationTargetZ) - static_cast<unsigned int>(z);
            int product = static_cast<int>(difference * (currentTime - times[1]));
            return static_cast<int>(static_cast<unsigned int>(product / static_cast<int>(AnimDuration)) +
                static_cast<unsigned int>(z));
        }
    }
    return z;
}

void CVXFlyingUnit::UpdateFlightLayerOffsets()
{
    if (!visibleObject)
        return;
    int adjustment = 0;
    if (GetUnitFlags(airborneFlag))
    {
        Point32 interpolated;
        adjustment = g_world->SampleHeight(GetInterpolatedPosition(&interpolated));
        adjustment -= GetZ();
        if (adjustment > 0)
            adjustment = 0;
    }
    CVXVisibleObj* entity = static_cast<CVXVisibleObj*>(visibleObject);
    for (int index = 0; index < static_cast<CVXVisibleObj*>(visibleObject)->resource->layerCount; ++index)
    {
        entity = static_cast<CVXVisibleObj*>(visibleObject);
        int sortValue = entity->layerSortNodes[index].sortValue;
        if (sortValue == elevatedFirstLayerSortValue || sortValue == groundedFirstLayerSortValue)
            entity->SetLayerOffset(index, 0, adjustment);
    }
    entity = static_cast<CVXVisibleObj*>(visibleObject);
    entity->selectionCircleOffsetX = 0;
    entity->selectionCircleOffsetY = adjustment;
}

void CVXFlyingUnit::UpdateVisibleObject()
{
    CVXUnit::UpdateVisibleObject();
    UpdateFlightLayerOffsets();
    if (!visibleObject)
        return;

    unsigned int enabled = GetUnitFlags(airborneFlag);
    CVXVisibleObj* entity = static_cast<CVXVisibleObj*>(visibleObject);
    entity->flightEnabled = enabled != 0;
    entity->maxAnimationUpdateInterval = visibleAnimationUpdateInterval;

    VisibleSortNode& primary = entity->flightSortNode;
    VisibleSortNode& firstLayer = entity->layerSortNodes[0];
    VisibleSortNode& secondLayer = entity->layerSortNodes[1];
    Point32 interpolated;
    int terrainHeight = g_world->SampleHeight(GetInterpolatedPosition(&interpolated));
    int height = GetZ();
    int difference = static_cast<int>(static_cast<unsigned int>(height) - static_cast<unsigned int>(terrainHeight));
    bool elevated = difference > elevatedSortThreshold;
    int sortValue = elevated ? elevatedSortValue : groundedSortValue;
    if (primary.sortValue == sortValue)
        return;

    ResetSortNode(primary, visibleObject, sortValue, -1);
    ResetSortNode(firstLayer, visibleObject,
        elevated ? elevatedFirstLayerSortValue : groundedFirstLayerSortValue, 0);
    ResetSortNode(secondLayer, visibleObject,
        elevated ? elevatedSecondLayerSortValue : groundedSecondLayerSortValue, 1);
}

void CVXFlyingUnit::OnAnimationFinished()
{
    if (targetZFromTerrain == 0)
    {
        z = animationTargetZ;
    }
    else
    {
        SetUnitFlags(kFlightOffsetsEnabled, 0);
        if (visibleObject != nullptr)
        {
            static_cast<CVXVisibleObj*>(visibleObject)->flightEnabled = 0;
        }
    }
    UpdateFlightLayerOffsets();
    CVXUnit::OnAnimationFinished();
}

void CVXFlyingUnit::UpdateFlightThread(ThreadRecord* thread)
{
    if (GetUnitFlags(kFlightOffsetsEnabled) != 0)
    {
        UpdateFlightLayerOffsets();
    }
    ScheduleThread(kFlightThreadId, kFlightUpdateInterval);
}

void CVXFlyingUnit::Persist(CVXPersistStream* stream)
{
    CVXUnit::Persist(stream);
    stream->SerializeLong(&z, kLayerZAttributeName);
    stream->SerializeLong(&animationTargetZ, "targetz");
    stream->SerializeUnsignedInt(&targetZFromTerrain, "targetonground");
}

int ScoreFlyingDestination(CVXFlyingUnit* flying, int dx, int dy)
{
    Point32 destination = {flying->position.x + dx, flying->position.y + dy};
    int facing = GetVectorAngleDegrees(flying->direction.x, flying->direction.y);
    int angle = GetVectorAngleDegrees(dx, dy) - facing;
    if (angle < 0)
        angle += fullTurnDegrees;
    if (angle > halfTurnDegrees)
        angle = fullTurnDegrees - angle;

    stl::deque<CVXMapObj*> nearby;
    g_world->CollectObjectsInCircle(&nearby, &destination, nearbyFlyingRadius, airborneFlag, nullptr, 0, 0);
    return angle + static_cast<int>(nearby.size()) * nearbyFlyingPenalty;
}

int IsValidLandingPoint(CVXUnit* unit, unsigned int x, unsigned int y)
{
    World* world = g_world;
    unsigned int centerX = x + landingSampleOffset;
    unsigned int centerY = y + landingSampleOffset;
    const Rect32& bounds = world->bounds;
    if (static_cast<int>(centerX) < bounds.left || static_cast<int>(centerX) > bounds.right ||
        static_cast<int>(centerY) < bounds.top || static_cast<int>(centerY) > bounds.bottom)
        return false;
    if (static_cast<int>(x) < bounds.left || static_cast<int>(x) > bounds.right ||
        static_cast<int>(y) < bounds.top || static_cast<int>(y) > bounds.bottom)
        return false;

    const PackedGrid64x8& terrain = world->terrainView->terrainGrid;
    unsigned int terrainWord = terrain.data[(centerY >> terrainCellShift) * terrain.rowStrideWords + (centerX >> terrainWordShift)];
    unsigned int water = static_cast<unsigned char>(terrainWord >> (((centerX >> terrainCellShift) & terrainCellsPerWordMask) * terrainBitsPerCell))
        == waterTerrainKind;
    if (unit->definition->usesWaterApproach != water)
        return false;

    const SpatialBitGrid& coverage = world->coverageGrid;
    unsigned int blocked = coverage.words[(y >> coverageCellShift) * coverage.wordsPerRow + (x >> coverageWordShift)];
    return ((blocked >> ((x >> coverageCellShift) & coverageBitsPerWordMask)) & 1u) == 0;
}

bool NearbyBirdSearch::SelectMatchingBird(CVXMapObj* candidate)
{
    if (candidate->definition != source->definition || candidate == source)
    {
        return true;
    }
    selected = candidate;
    return false;
}
