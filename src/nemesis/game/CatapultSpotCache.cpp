#include "game/CatapultSpotCache.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Building.h"
#include "game/Gate.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"
#include "world/TerrainPassability.h"
#include "world/World.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int kCatapultRangeInset = 128;
const int kCatapultSamplingSteps = 8;
const int kBuildingStateDestroyed = 3;
const int kUnreachableDistance = 0x7fffffff;
}

int InitializeCatapultSpotCache()
{
    new (&g_catapultSpotCache) CatapultSpotCache;
    return atexit(DestroyCatapultSpotCache);
}

void DestroyCatapultSpotCache()
{
    g_catapultSpotCache.~CatapultSpotCache();
}

int AppendCatapultSpot(stl::vector<CatapultSpot>* spots, int x, int y, CVXBuilding* owner)
{
    spots->push_back(CatapultSpot{x, y, owner});
    return 1;
}

// Compiler gap: not proven equal to the original (different: 263 of 269 trials agree. First difference: memory at 0x10: original leaves 0x00ff746c, rebuilt leaves 0x0000746c). The game runs the original machine code for this function.
void CatapultSpotCache::BuildSettlementSpots(CVXSettlement* settlement)
{
    if (!settlement)
        return;

    CVXMapObj* leader = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    Point32 leaderPosition = leader->position;
    CVXSCRegistry* registry = g_objectClassRegistry;
    auto found = registry->classes.find(stl::string("Catapult"));
    ScriptClassDefinition* definition = found == registry->classes.end() ? nullptr : found->second;
    int radius = definition->attackRange - kCatapultRangeInset;
    begin[settlement->settlementNumber] = new stl::vector<CatapultSpot>();

    bool useLeader = IsSettlementOutpost(settlement) != 0;
    for (auto objectId = settlement->areaObjectIds.begin(); objectId != settlement->areaObjectIds.end(); ++objectId)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
        if (useLeader && object == ResolveHandle(settlement->centralBuildingId))
        {
            double distance = static_cast<double>(radius);
            stl::vector<CatapultSpot>* output = begin[settlement->settlementNumber];
            Point32 center = object->position;
            for (int sample = 0; sample < kCatapultSamplingSteps; ++sample)
            {
                double angle = static_cast<double>(sample) * kCatapultSpotAngularStepRadians;
                int x = static_cast<int>(cos(angle) * distance) + center.x;
                int y = static_cast<int>(sin(angle) * distance) + center.y;
                if (CanPlaceCatapultSpot(x, y, definition))
                    AppendCatapultSpot(output, x, y, static_cast<CVXBuilding*>(object));
            }
            continue;
        }

        CObject* runtimeObject = object;
        if (!runtimeObject)
            continue;
        CVXGate* gate = static_cast<CVXGate*>(runtimeObject->CastTo(kGateRuntimeClassName));
        if (!gate)
            continue;

        stl::vector<CatapultSpot>* output = begin[settlement->settlementNumber];
        Point32 start;
        Point32 finish;
        gate->GetPassageStart(&start);
        gate->GetPassageEnd(&finish);

        Point32 offset(start.y - finish.y, finish.x - start.x);
        int length = static_cast<int>(ComputeVectorLength(offset.x, offset.y));
        offset.x = offset.x * radius / length;
        offset.y = offset.y * radius / length;
        if ((leaderPosition.x - start.x) * offset.x + (leaderPosition.y - start.y) * offset.y > 0)
        {
            offset.x = -offset.x;
            offset.y = -offset.y;
        }

        for (int sample = 0; sample <= kCatapultSamplingSteps; ++sample)
        {
            Point32 candidate(
                start.x + (finish.x - start.x) * sample / kCatapultSamplingSteps,
                start.y + (finish.y - start.y) * sample / kCatapultSamplingSteps);
            candidate.Offset(&offset);
            if (CanPlaceCatapultSpot(candidate.x, candidate.y, definition))
                AppendCatapultSpot(output, candidate.x, candidate.y, gate);
        }
    }
}

int CanPlaceCatapultSpot(int x, int y, ScriptClassDefinition* definition)
{
    const Rect32& bounds = g_world->bounds;
    if (x < bounds.left || x > bounds.right || y < bounds.top || y > bounds.bottom)
        return 0;
    return CanPlaceResourceFootprint(definition->GetEntityResource(), x, y);
}

Point32 FindSettlementCatapultSpot(CVXSettlement* settlement, int targetX, int targetY, CVXBuilding* ownerFilter,
                                   ScriptClassDefinition* definition)
{
    if (settlement && !g_catapultSpotCache.begin[settlement->settlementNumber])
        g_catapultSpotCache.BuildSettlementSpots(settlement);

    stl::vector<CatapultSpot>* spots = g_catapultSpotCache.begin[settlement->settlementNumber];
    if (!spots)
        return Point32(-1, -1);

    int bestX = -1;
    int bestY = -1;
    int bestDistance = kUnreachableDistance;
    for (int index = 0; index < static_cast<int>(spots->size()); ++index)
    {
        const CatapultSpot& spot = (*spots)[index];
        int x = spot.x;
        int y = spot.y;
        if (ownerFilter && ownerFilter != spot.owner)
            continue;
        if (spot.owner->buildingState == kBuildingStateDestroyed)
            continue;

        const Rect32& bounds = g_world->bounds;
        if (x < bounds.left || x > bounds.right || y < bounds.top || y > bounds.bottom)
            continue;
        if (!CanPlaceResourceFootprint(definition->GetEntityResource(), x, y))
            continue;

        int deltaX = targetX - x;
        int deltaY = targetY - y;
        int distance = IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            bestX = x;
            bestY = y;
        }
    }
    return Point32(bestX, bestY);
}

void ResetCatapultSpotCache(unsigned int count)
{
    for (int index = 0; index < static_cast<int>(g_catapultSpotCache.begin.size()); ++index)
        delete g_catapultSpotCache.begin[index];
    g_catapultSpotCache.begin.clear();
    g_catapultSpotCache.begin.resize(count, nullptr);
}
