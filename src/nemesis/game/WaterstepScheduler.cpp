#include "game/WaterstepScheduler.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/TerrainPassability.h"
#include "world/Visible.h"
#include "world/World.h"

namespace
{
constexpr unsigned int kWaterstepThreadId = 0x42;
constexpr unsigned int kUnitObjectFlag = 0x400000;
constexpr unsigned int kWaterstepSuppressionFlag = 0x400000;
constexpr unsigned int kWaterstepTerrainType = 12;
constexpr unsigned int kTerrainCellSize = 64;
constexpr unsigned int kTerrainCellsPerWord = 4;
constexpr unsigned int kTerrainBitsPerCell = 8;
constexpr int kWaterstepAnimationCount = 4;
constexpr unsigned int kWaterstepThreadManagerIndex = 2;

Logger* GetWaterstepLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const int kMaximumWaterstepsPerPass = 20;
const unsigned int kWaterstepIntervalScale = 350000;
}

WaterstepScheduler::WaterstepScheduler()
    : CVXThreadable(g_game->threadManagers[kWaterstepThreadManagerIndex], 0, 1)
{
}

void WaterstepScheduler::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kWaterstepThreadId)
    {
        SpawnWaterstepEffects(thread);
        return;
    }

    if (GetWaterstepLogger()->reportInvalidThread)
    {
        LogFormatted(GetWaterstepLogger(), "\r\n ");
        Logger* logger = GetWaterstepLogger();
        LogFormattedWithContinuationPrefix(logger, "Invalid thread ID: %d", thread->id);
    }
}

void WaterstepScheduler::StartWaterstepEffects()
{
    InitializeThreads();
    if (g_editorMode == 0)
    {
        ScheduleThread(kWaterstepThreadId, 0);
    }
}

int IsWaterstepTerrainInterior(int x, int y)
{
    const unsigned int centerX = static_cast<unsigned int>(x) + kTerrainCellSize / 2;
    const unsigned int centerY = static_cast<unsigned int>(y) + kTerrainCellSize / 2;
    const Rect32& bounds = g_world->bounds;
    if (static_cast<int>(centerX) < bounds.left || static_cast<int>(centerX) > bounds.right ||
        static_cast<int>(centerY) < bounds.top || static_cast<int>(centerY) > bounds.bottom)
    {
        return false;
    }

    const PackedGrid64x8& terrain = g_world->terrainView->terrainGrid;
    const unsigned int cellIndex =
        (centerY / kTerrainCellSize) * terrain.rowStrideWords +
        centerX / (kTerrainCellSize * kTerrainCellsPerWord);
    const unsigned int shift = (centerX / kTerrainCellSize % kTerrainCellsPerWord) * kTerrainBitsPerCell;
    if (static_cast<unsigned char>(terrain.data[cellIndex] >> shift) != kWaterstepTerrainType)
    {
        return false;
    }

    return IsTerrainTypeBoundary(x, y, kWaterstepTerrainType) == 0;
}

void WaterstepScheduler::SpawnWaterstepEffects(ThreadRecord* thread)
{
    WaterstepUnitCollector candidates;
    MapView* view = g_mapView;
    for (unsigned int bin = 0; bin < view->zBinCount; ++bin)
    {
        for (VisibleSortNode* node = view->zBinLists[bin]->head; node; node = node->next)
        {
            if (node->layerIndex)
                candidates.AppendEligibleUnit(node->owner);
        }
    }

    for (int spawned = 0; spawned < kMaximumWaterstepsPerPass && !candidates.units.empty(); ++spawned)
    {
        int pick = g_game->randomGenerators[1].NextInt(0, static_cast<int>(candidates.units.size()) - 1);
        CVXUnit* unit = candidates.units[pick];
        candidates.units[pick] = candidates.units.back();
        candidates.units.pop_back();

        CVXMapObj* effect;
        g_objectClassRegistry->CreateObjectByName("Watersteps", &effect);
        if (!effect)
            return;
        Point32 position;
        effect->SetPosition(unit->GetInterpolatedPosition(&position), 1, 1);
        effect->SetDirection(unit->direction.x, unit->direction.y);
    }
    ScheduleThread(kWaterstepThreadId, kWaterstepIntervalScale / g_game->gameTime.gameSpeed);
}

void WaterstepUnitCollector::AppendEligibleUnit(void* input)
{
    CVXVisible* object = static_cast<CVXVisible*>(input);
    CObject* interfaceObject = object;
    if (!interfaceObject)
    {
        return;
    }

    CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(interfaceObject->CastTo(g_cvxVisibleObjClassName));
    if (!visible)
    {
        return;
    }

    CVXMapObj* owner = visible->owner;
    if (!owner || !(owner->dwFlags & kUnitObjectFlag))
    {
        return;
    }
    if (visible->animationState < 0 || visible->animationState >= kWaterstepAnimationCount)
    {
        return;
    }
    if (owner->definition->usesWaterApproach != 0)
    {
        return;
    }

    Point32 position;
    Point32* interpolatedPosition = owner->GetInterpolatedPosition(&position);
    if (!IsWaterstepTerrainInterior(interpolatedPosition->x, interpolatedPosition->y))
    {
        return;
    }

    owner = visible->owner;
    if (owner && (owner->dwFlags & kUnitObjectFlag))
    {
        if (static_cast<CVXUnit*>(owner)->GetUnitFlags(kWaterstepSuppressionFlag))
        {
            return;
        }
    }

    units.push_back(static_cast<CVXUnit*>(visible->owner));
}
