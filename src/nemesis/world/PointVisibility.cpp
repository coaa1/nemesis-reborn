#include "world/PointVisibility.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "editor/ObjectPlacementTool.h"
#include "game/Building.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "resource/HandleObject.h"
#include "world/Area.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
const int kSpatialCellSize = 256;
const unsigned int kSpatialColumns = 128;
const unsigned int kAllObjectFlags = ~0u;
const unsigned int kBuildingFlag = 0x800000u;
const unsigned char kWaterTerrain = 13;
const unsigned int kProjectionNumerator = 181;
const int kProjectionShift = 8;

enum RectangleOverlap
{
    PartialOverlap = 1,
    CompleteOverlap = 2
};

void IncludeRedrawBounds(Rect32& bounds, const Rect32& imageBounds)
{
    if (imageBounds.left > imageBounds.right || imageBounds.top > imageBounds.bottom)
    {
        return;
    }
    if (bounds.left > bounds.right || bounds.top > bounds.bottom)
    {
        bounds = imageBounds;
        return;
    }
    bounds.left = stl::min(bounds.left, imageBounds.left);
    bounds.top = stl::min(bounds.top, imageBounds.top);
    bounds.right = stl::max(bounds.right, imageBounds.right);
    bounds.bottom = stl::max(bounds.bottom, imageBounds.bottom);
}

void CollectTerrainMismatches(RectangleArea& area, TerrainMismatchCollector& collector)
{
    World* world = g_world;
    Rect32 bounds;
    area.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);
    const unsigned int mask = collector.objectMask;
    const int firstColumn = bounds.left / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    const unsigned int lastRow = static_cast<unsigned int>(bounds.bottom / kSpatialCellSize);
    for (unsigned int row = static_cast<unsigned int>(bounds.top / kSpatialCellSize); row <= lastRow; ++row)
    {
        const int rowTop = static_cast<int>(row * kSpatialCellSize);
        Rect32 cellBounds(firstColumn * kSpatialCellSize, rowTop,
                          (firstColumn + 1) * kSpatialCellSize, rowTop + kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialColumns + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialOverlap || overlap == CompleteOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !collector.CollectObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
}

void RemoveTerrainIncompatibleObjectsInRect(int left, int top, int right, int bottom, Rect32* redrawBounds)
{
    stl::vector<CVXMapObj*> objects;
    TerrainMismatchCollector collector;
    collector.objectMask = kAllObjectFlags;
    collector.redrawBounds = redrawBounds;
    collector.objects = &objects;
    {
        RectangleArea area(Rect32(left, top, right, bottom));
        CollectTerrainMismatches(area, collector);
    }
    for (CVXMapObj* object : objects)
    {
        if (object && (object->dwFlags & kBuildingFlag) && object->definition->requiresGroupedDeletion)
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(object);
            DestroySettlementAndBuildings(static_cast<CVXSettlement*>(ResolveHandle(building->settlementId)));
        }
        else
        {
            DeleteEditorObject(object);
        }
    }
    objects.clear();
}

bool TerrainMismatchCollector::CollectObject(CVXMapObj* object)
{
    CObject* base = object;
    if (base && base->CastTo(g_areaClassName))
    {
        return true;
    }

    const PackedGridCellReference cell =
        g_world->terrainView->terrainGrid.GetCellLocation(object->position.x, object->position.y);
    const bool isWater = static_cast<unsigned char>(*cell.word >> (cell.bitOffset & 31)) == kWaterTerrain;
    const ScriptClassDefinition* definition = object->definition;
    if (!definition->settlementTemplateName.empty() || (definition->usesWaterApproach != 0) == isWater)
    {
        return true;
    }

    objects->push_back(object);
    if (!object->visibleObject)
    {
        return true;
    }

    Point32 projectedPosition = object->position;
    const unsigned int height = g_world->SampleHeight(&projectedPosition);
    projectedPosition.y = (static_cast<int>(static_cast<unsigned int>(projectedPosition.y) *
                                           kProjectionNumerator) >> kProjectionShift) - height;
    Rect32 imageBounds;
    const Rect32* localBounds = object->visibleObject->GetCurrentAnimationBounds(&imageBounds);
    const Rect32 worldBounds(localBounds->left + projectedPosition.x, localBounds->top + projectedPosition.y,
                             localBounds->right + projectedPosition.x, localBounds->bottom + projectedPosition.y);
    IncludeRedrawBounds(*redrawBounds, worldBounds);
    return true;
}
