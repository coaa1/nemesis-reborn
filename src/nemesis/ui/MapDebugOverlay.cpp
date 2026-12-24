#include "ui/MapDebugOverlay.h"

#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "game/DestinationLock.h"
#include "game/Gaika.h"
#include "game/GlobalAI.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"

namespace
{
constexpr unsigned int ScriptObjectFlag = 0x400000;
constexpr unsigned int LivenessExclusionFlag = 0x20000;
constexpr unsigned int LivenessOverrideFlag = 0x40000;
constexpr unsigned int BlackDebugColor = 0;
constexpr unsigned int Rgb555ComponentMask = 31;
constexpr unsigned int Rgb555ComponentShift = 5;
constexpr unsigned int RegionGreenMixMask = 1;
constexpr unsigned int RegionGreenMixShift = 4;
constexpr unsigned int RegionBlueMixMask = 3;
constexpr unsigned int RegionBlueMixShift = 3;
constexpr unsigned int WhiteDebugColor = 0x7fff;
constexpr unsigned int FullDebugLineColor = ~0u;
constexpr unsigned int SolidDebugPattern = 0xffff;
constexpr int DebugCellSize = 16;
constexpr int CircleSegmentCount = 20;
constexpr int ObjectDebugRadius = 30;
constexpr unsigned int MapYProjectionScale = 181;
constexpr unsigned int MapYProjectionShift = 8;
constexpr int DebugGridStartPadding = 8;
constexpr int DebugGridEndPadding = 24;
constexpr unsigned int DebugGridCoordinateShift = 4;
constexpr unsigned int DebugWordCoordinateShift = 9;
constexpr unsigned int DebugWordBitMask = 31;
constexpr unsigned int AllObjectCategories = ~0u;
constexpr int BitmaskMarkerNegativeExtent = 6;
constexpr int BitmaskMarkerPositiveExtent = 3;
constexpr int RegionMarkerNegativeExtent = 5;
constexpr int RegionMarkerPositiveExtent = 2;
constexpr int RegionInnerMarkerNegativeExtent = 4;
constexpr int RegionInnerMarkerPositiveExtent = 1;
constexpr int RegionEdgeMarkerNegativeExtent = 2;

int ProjectMapY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * MapYProjectionScale) >> MapYProjectionShift;
}

unsigned int CalculateRegionDebugColor(unsigned int regionId)
{
    if (static_cast<unsigned short>(regionId) == 0)
    {
        return BlackDebugColor;
    }

    const unsigned int red = regionId & Rgb555ComponentMask;
    const unsigned int green = ((regionId & RegionGreenMixMask) << RegionGreenMixShift) ^ red;
    const unsigned int blue = ((regionId & RegionBlueMixMask) << RegionBlueMixShift) ^ red;
    return ((green + (red << Rgb555ComponentShift)) << Rgb555ComponentShift) + blue;
}

int ClampRegionNeighbor(int coordinate, int maximum)
{
    if (coordinate < 0)
    {
        return 0;
    }
    return coordinate > maximum ? maximum : coordinate;
}

Rect16 MakeDebugMarker(int screenX, int screenY, int negativeExtent, int positiveExtent)
{
    return Rect16{static_cast<short>(screenX - negativeExtent), static_cast<short>(screenY - negativeExtent),
                  static_cast<short>(screenX + positiveExtent), static_cast<short>(screenY + positiveExtent)};
}

bool IsRegionBoundary(int x, int y, unsigned short regionIndex)
{
    return static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(
               ClampRegionNeighbor(x - DebugCellSize, g_world->bounds.right), y)) != regionIndex ||
           static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(
               ClampRegionNeighbor(x + DebugCellSize, g_world->bounds.right), y)) != regionIndex ||
           static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(
               x, ClampRegionNeighbor(y - DebugCellSize, g_world->bounds.bottom))) != regionIndex ||
           static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(
               x, ClampRegionNeighbor(y + DebugCellSize, g_world->bounds.bottom))) != regionIndex;
}

const unsigned char kEmptyIteratorInitialized = 1;
}

void DrawMapBitmaskOverlay(void* renderer, Rect32* view)
{
    CDC* drawingContext = static_cast<CDC*>(renderer);
    const int originX = view->left;
    const int originY = ProjectMapY(view->top);
    World* world = g_world;
    for (int x = view->left / DebugCellSize * DebugCellSize - DebugGridStartPadding;
         x <= view->right / DebugCellSize * DebugCellSize + DebugGridEndPadding; x += DebugCellSize)
    {
        for (int y = view->top / DebugCellSize * DebugCellSize - DebugGridStartPadding;
             y <= view->bottom / DebugCellSize * DebugCellSize + DebugGridEndPadding; y += DebugCellSize)
        {
            if (x < world->bounds.left || x > world->bounds.right ||
                y < world->bounds.top || y > world->bounds.bottom)
            {
                continue;
            }

            const int screenX = x - originX;
            const int screenY = ProjectMapY(y) - originY;
            const unsigned int word = world->coverageGrid.words[
                (static_cast<unsigned int>(y) >> DebugGridCoordinateShift) * world->coverageGrid.wordsPerRow +
                (static_cast<unsigned int>(x) >> DebugWordCoordinateShift)];
            Rect16 marker = MakeDebugMarker(
                screenX, screenY, BitmaskMarkerNegativeExtent, BitmaskMarkerPositiveExtent);
            const unsigned int bit = (static_cast<unsigned int>(x) >> DebugGridCoordinateShift) & DebugWordBitMask;
            const bool occupied = ((word >> bit) & 1u) != 0;
            drawingContext->DrawRect(&marker, occupied ? BlackDebugColor : WhiteDebugColor, SolidDebugPattern);
            world = g_world;
        }
    }
}

void DrawTerrainCircle(void* renderer, int centerX, int centerY, int radius)
{
    CDC* drawingContext = static_cast<CDC*>(renderer);
    const double distance = radius;
    for (int segment = 0; segment < CircleSegmentCount; ++segment)
    {
        double angle = segment * kTerrainCircleAngleStep;
        const int startX = centerX + static_cast<int>(cos(angle) * distance);
        const int startY = centerY + static_cast<int>(sin(angle) * distance);
        angle = (segment + 1) * kTerrainCircleAngleStep;
        const int endX = centerX + static_cast<int>(cos(angle) * distance);
        const int endY = centerY + static_cast<int>(sin(angle) * distance);

        Point32 start(startX, startY);
        const int startHeight = g_world->SampleHeight(&start);
        const int screenStartX = start.x - g_mapView->viewport.left;
        const int screenStartY = ProjectMapY(start.y) - startHeight - g_mapView->viewport.top;

        Point32 end(endX, endY);
        const int endHeight = g_world->SampleHeight(&end);
        const int screenEndX = end.x - g_mapView->viewport.left;
        const int screenEndY = ProjectMapY(end.y) - endHeight - g_mapView->viewport.top;
        drawingContext->DrawLine(
            screenStartX, screenStartY, screenEndX, screenEndY, FullDebugLineColor, SolidDebugPattern);
    }
}

int PassesLivenessOrOverrideFlags(CVXMapObj* object, unsigned int unusedContext)
{
    CVXScriptObj* scriptObject = object && (object->dwFlags & ScriptObjectFlag)
        ? static_cast<CVXScriptObj*>(object) : nullptr;
    const bool excluded = IsNullOrDead(scriptObject) != 0 ||
                          (scriptObject->dwFlags & LivenessExclusionFlag) != 0;
    return !excluded || (object->dwFlags & LivenessOverrideFlag) != 0;
}

void DrawQueriedObjectCircles(void* renderer, Rect32* query)
{
    stl::deque<CVXMapObj*> objects;
    g_world->CollectRectangleQueryResults(&objects, query, AllObjectCategories, PassesLivenessOrOverrideFlags, 0, 0);
    for (CVXMapObj*& object : objects)
    {
        if (object && !(object->dwFlags & ScriptObjectFlag))
        {
            object->CastTo(g_cvxDestLockClassName);
        }
        CVXMapObj* mapObject = object;
        DrawTerrainCircle(renderer, mapObject->position.x, mapObject->position.y, ObjectDebugRadius);
    }
}

int MakeRegionDebugColor(unsigned int regionId)
{
    return static_cast<int>(CalculateRegionDebugColor(regionId));
}

void DrawRegionDebugOverlay(void* renderer, Rect32* view)
{
    CDC* drawingContext = static_cast<CDC*>(renderer);
    const int originX = view->left;
    const int originY = ProjectMapY(view->top);
    if (!g_globalAI)
    {
        return;
    }

    World* world = g_world;
    for (int x = view->left / DebugCellSize * DebugCellSize - DebugGridStartPadding;
         x <= view->right / DebugCellSize * DebugCellSize + DebugGridEndPadding; x += DebugCellSize)
    {
        for (int y = view->top / DebugCellSize * DebugCellSize - DebugGridStartPadding;
             y <= view->bottom / DebugCellSize * DebugCellSize + DebugGridEndPadding; y += DebugCellSize)
        {
            if (x < world->bounds.left || x > world->bounds.right ||
                y < world->bounds.top || y > world->bounds.bottom)
            {
                continue;
            }

            const int screenX = x - originX;
            const int screenY = ProjectMapY(y) - originY;
            const unsigned int regionId = CVXGlobalAI::GetGaikaAtPosition(x, y);
            const unsigned short regionIndex = static_cast<unsigned short>(regionId);
            const unsigned int color = CalculateRegionDebugColor(regionIndex);
            Rect16 outer = MakeDebugMarker(
                screenX, screenY, RegionMarkerNegativeExtent, RegionMarkerPositiveExtent);
            drawingContext->DrawRect(&outer, color, SolidDebugPattern);
            Rect16 inner = MakeDebugMarker(
                screenX, screenY, RegionInnerMarkerNegativeExtent, RegionInnerMarkerPositiveExtent);
            drawingContext->DrawRect(&inner, color, SolidDebugPattern);

            if (regionIndex != 0)
            {
                GaikaRegion* region = g_globalAI->GetGaika(regionId);
                if (region->seedPosition.x / DebugCellSize == x / DebugCellSize &&
                    region->seedPosition.y / DebugCellSize == y / DebugCellSize)
                {
                    Rect16 marker = MakeDebugMarker(
                        screenX, screenY, RegionMarkerNegativeExtent, RegionMarkerPositiveExtent);
                    drawingContext->FillRect(&marker, WhiteDebugColor);
                }

                if (IsRegionBoundary(x, y, regionIndex))
                {
                    Rect16 marker = MakeDebugMarker(screenX, screenY, RegionEdgeMarkerNegativeExtent, 0);
                    drawingContext->FillRect(&marker, WhiteDebugColor);
                }
            }
            world = g_world;
        }
    }
}

void AddFDEntry(void (*entry)(void*, Rect32*))
{
    if (!g_terrainRegionCallbacks)
    {
        g_terrainRegionCallbacks = new stl::list<TerrainRegionCallback>;
    }
    g_terrainRegionCallbacks->push_back(TerrainRegionCallback{entry});
}

void RemoveFDEntries(void (*entry)(void*, Rect32*))
{
    if (!g_terrainRegionCallbacks)
    {
        return;
    }

    g_terrainRegionCallbacks->remove_if(
        [entry](const TerrainRegionCallback& callback) { return callback.invoke == entry; });
    if (g_terrainRegionCallbacks->empty())
    {
        delete g_terrainRegionCallbacks;
        g_terrainRegionCallbacks = nullptr;
    }
}

int ContainsFdEntry(void (*entry)(void*, Rect32*))
{
    if (!g_terrainRegionCallbacks)
    {
        return 0;
    }
    return stl::find_if(g_terrainRegionCallbacks->begin(), g_terrainRegionCallbacks->end(),
        [entry](const TerrainRegionCallback& callback) { return callback.invoke == entry; })
        != g_terrainRegionCallbacks->end();
}

void InitializeEmptyUintDequeIteratorAndRegisterCleanup()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kEmptyIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kEmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}
