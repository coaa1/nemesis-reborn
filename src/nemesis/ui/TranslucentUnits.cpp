#include "ui/TranslucentUnits.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "game/ScriptAI.h"
#include "game/Unit.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/DecorObject.h"
#include "world/Path.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"

#include "stl/algorithm.h"

namespace
{
constexpr int TranslucentSortValue = 1070;
constexpr int TranslucentLayerScale = 25;
constexpr int MinimumTranslucentLayerSortValue = 1000;
constexpr unsigned int CollectionGridExtent = 2048;
constexpr unsigned int CoverageAllocationAlignment = 32;
constexpr unsigned int SpatialCellCoordinateShift = 4;
constexpr unsigned int SpatialWordBitMask = 31;
constexpr unsigned int MinimumDestinationDistance = 500;

void CopyCoverageMask(SpatialBitGrid& destination, const SpatialBitGrid& source)
{
    const unsigned int bytes = ((destination.height >> SpatialCellCoordinateShift) * destination.width) >> 7;
    GetMemoryPool()->Free(destination.allocation);
    destination.allocation = GetMemoryPool()->Allocate(bytes + CoverageAllocationAlignment);
    destination.words = reinterpret_cast<unsigned int*>(
        (reinterpret_cast<unsigned int>(destination.allocation) + CoverageAllocationAlignment) &
        ~(CoverageAllocationAlignment - 1));
    const unsigned char* sourceBytes = reinterpret_cast<const unsigned char*>(source.words);
    unsigned char* destinationBytes = reinterpret_cast<unsigned char*>(destination.words);
    stl::copy(sourceBytes, sourceBytes + bytes, destinationBytes);
}

constexpr unsigned int TranslucentCandidateFlag = 0x400000;
constexpr unsigned int ExcludedTranslucentUnitFlag = 0x2000000;
constexpr unsigned int CheckDestinationDistanceFlag = 0x100000;
constexpr unsigned int TranslucentCooldown = 5000;
constexpr unsigned int TranslucentTimeUnset = static_cast<unsigned int>(-162);
constexpr unsigned int SpatialCellShift = 4;
constexpr unsigned int SpatialWordShift = 9;

void ConsumeSpatialCell(SpatialBitGrid& grid, unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y >> SpatialCellShift) * grid.wordsPerRow + (x >> SpatialWordShift);
    const unsigned int bitIndex = (x >> SpatialCellShift) & SpatialWordBitMask;
    grid.words[wordIndex] &= ~(1u << bitIndex);
}
}

const char* CVXTranslucentUnits::GetClassName()
{
    return g_translucentUnitsClassName;
}

void* CVXTranslucentUnits::CastTo(const char* className)
{
    if (className == g_translucentUnitsClassName)
        return this;
    return CVXVisible::CastTo(className);
}

CVXTranslucentUnits::CVXTranslucentUnits()
    : CVXVisible()
{
    sortNode.Register(this, TranslucentSortValue, 0);
    x = g_mapView->viewport.left;
    sortNode.cachedX = x;
    y = g_mapView->viewport.top;
    sortNode.cachedY = y;
    SetViewBounds(g_mapView->viewport.left, g_mapView->viewport.top,
                  g_mapView->viewport.right, g_mapView->viewport.bottom);
    updateBounds = g_mapView->viewport;
    ReorderVisibleSortNode(&sortNode);
}

void CVXTranslucentUnits::Draw(void* target, int flags)
{
    if (unitListDirty)
    {
        TranslucentUnitCollector collector{this, 0, SpatialBitGrid(CollectionGridExtent, CollectionGridExtent)};
        collector.currentTime = g_game->commandTime;
        CopyCoverageMask(collector.availableCells, *g_entityCoverageSnapshotSource);
        MapView* mapView = g_mapView;
        for (unsigned int bin = 0; bin < mapView->zBinCount; ++bin)
        {
            for (VisibleSortNode* node = mapView->zBinLists[bin]->head; node; node = node->next)
            {
                if (node->layerIndex)
                    collector.CollectUnit(node->owner);
            }
        }
        unitListDirty = 0;
    }

    const unsigned int count = translucentUnits.size();
    for (unsigned int index = 0; index < count; ++index)
    {
        CVXVisibleObj* visible = translucentUnits[index];
        const int savedScale = visible->layerIntensityScale;
        visible->layerIntensityScale = TranslucentLayerScale;
        for (int layer = 0; layer < visible->resource->layerCount; ++layer)
        {
            if (visible->layerSortNodes[layer].sortValue >= MinimumTranslucentLayerSortValue)
                visible->Draw(target, reinterpret_cast<int>(&visible->layerSortNodes[layer]));
        }
        visible->layerIntensityScale = savedScale;
    }
}

void TranslucentUnitCollector::CollectUnit(CVXVisible* object)
{
    CObject* castableObject = object;
    if (!castableObject)
    {
        return;
    }

    CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(castableObject->CastTo(g_cvxVisibleObjClassName));
    if (!visible || !visible->owner || !(visible->owner->dwFlags & TranslucentCandidateFlag))
    {
        return;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(visible->owner);
    if (unit->GetUnitFlags(ExcludedTranslucentUnitFlag))
    {
        return;
    }

    if (unit->GetUnitFlags(CheckDestinationDistanceFlag) && unit->path)
    {
        const unsigned int unitX = static_cast<unsigned int>(unit->position.x);
        const unsigned int unitY = static_cast<unsigned int>(unit->position.y);
        const Point32 destination = static_cast<CVXPathRetry*>(unit->path)->GetDestinationPosition();
        const unsigned int deltaX = unitX - static_cast<unsigned int>(destination.x);
        const unsigned int deltaY = unitY - static_cast<unsigned int>(destination.y);
        if (IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY) < MinimumDestinationDistance)
        {
            return;
        }
    }

    if (visible->lastTranslucentTime != TranslucentTimeUnset &&
        currentTime - visible->lastTranslucentTime <= TranslucentCooldown)
    {
        return;
    }

    visible->lastTranslucentTime = TranslucentTimeUnset;
    const Rect32& viewport = g_mapView->viewport;
    if (visible->x < viewport.left || visible->x > viewport.right ||
        visible->y < viewport.top || visible->y > viewport.bottom)
    {
        return;
    }

    SpatialBitReference cell;
    availableCells.GetBitReference(&cell,
        static_cast<unsigned int>(visible->x) - static_cast<unsigned int>(viewport.left),
        static_cast<unsigned int>(visible->y) - static_cast<unsigned int>(viewport.top));
    if (((*cell.word >> (cell.bitIndex & SpatialWordBitMask)) & 1u) == 0)
    {
        return;
    }

    ConsumeSpatialCell(availableCells,
        static_cast<unsigned int>(visible->x) - static_cast<unsigned int>(g_mapView->viewport.left),
        static_cast<unsigned int>(visible->y) - static_cast<unsigned int>(g_mapView->viewport.top));
    owner->translucentUnits.push_back(visible);
}

void CVXTranslucentUnits::InvalidateUnitList()
{
    translucentUnits.clear();
    unitListDirty = 1;
}
