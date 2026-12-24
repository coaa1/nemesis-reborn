#include "game/Exploration.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ScriptMap.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

namespace
{
constexpr int kSpatialCellSize = 256;
constexpr unsigned int kSpatialGridColumns = 128;
constexpr unsigned int kPlayerBitCount = 32;
constexpr unsigned int kOwnerObjectMask = 0xffffu;

enum CellRectangleOverlap
{
    CellPartiallyCovered = 1,
    CellFullyCovered = 2
};

constexpr unsigned int ExplorationSuppressed = 0x08000000u;
}

void AddExplorationFromMatchingOwners(unsigned char owner, unsigned int additionalMask)
{
    ExplorationSourceVisitor visitor;
    visitor.playerMask = 1u << (owner % kPlayerBitCount);
    visitor.objectMask = (visitor.playerMask | additionalMask) & kOwnerObjectMask;

    World* world = g_world;
    RectangleArea area(world->bounds);
    Rect32 clippedBounds = area.bounds;
    clippedBounds.Intersect(&world->bounds);

    const unsigned int objectMask = visitor.objectMask;
    const int firstColumn = clippedBounds.left / kSpatialCellSize;
    const int columnCount = clippedBounds.right / kSpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = static_cast<unsigned int>(clippedBounds.bottom / kSpatialCellSize);

    for (unsigned int row = static_cast<unsigned int>(clippedBounds.top / kSpatialCellSize);
         row <= lastRow; ++row)
    {
        const unsigned int cellLeft = static_cast<unsigned int>(firstColumn) * kSpatialCellSize;
        const unsigned int cellTop = row * kSpatialCellSize;
        Rect32 cellBounds(static_cast<int>(cellLeft), static_cast<int>(cellTop),
                          static_cast<int>(cellLeft + kSpatialCellSize),
                          static_cast<int>(cellTop + kSpatialCellSize));
        SpatialObjectCell* cell = &world->cells[row * kSpatialGridColumns + firstColumn];
        SpatialObjectCell* end = &cell[columnCount];
        for (; cell < end; ++cell)
        {
            if (cell->objectFlags & objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == CellPartiallyCovered || overlap == CellFullyCovered)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == CellPartiallyCovered && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectMask) && !visitor.AddObjectExploration(object))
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

bool ExplorationSourceVisitor::AddObjectExploration(CVXMapObj* object)
{
    CObject* queryObject = object;
    if (!queryObject)
    {
        return true;
    }

    CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(queryObject->CastTo(g_scriptObjClassName));
    if (scriptObject && !(scriptObject->dwFlags & ExplorationSuppressed))
    {
        g_world->explorationMap->AddExploration(scriptObject->position.x, scriptObject->position.y,
                                                scriptObject->sight, playerMask);
    }
    return true;
}
