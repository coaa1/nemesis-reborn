// The cover grid: one bit for every 16 x 16 pixels of the visible part of the map, set where a building or tree hides what is behind it.
// Units in such places are drawn once more, as outlines. The original's grid was made for a view of 2048 x 2048 pixels, and
// everything further right or down was written outside it.
#include "ui/TranslucentUnits.h"

#include "base/Memory.h"
#include "base/PtrPool.h"
#include "game/ScriptAI.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"

namespace
{
const unsigned int LargestView = 16384;             // 7680 pixels at the smallest zoom of a half, with room to spare
const int TranslucentLayerScale = 25;               // drawn as an outline
const int MinimumTranslucentLayerSortValue = 1000;
}

// The model has SpatialBitGrid's constructors inline. Compiled here they would bring the class's virtual destructors with them, and
// the builder would take those for replacements of the game's; so the game's own constructor is called, under a name the builder's
// table of game addresses lists, and the mod never makes a SpatialBitGrid of its own type. mostDerived: 1 for a complete object.
extern "C" void __fastcall ConstructSpatialBitGrid(SpatialBitGrid* grid, int unusedEdx, unsigned int width, unsigned int height, int mostDerived);

// Constructor of the one grid the game keeps; the size it asks for is the original's. Inline in the model as well, so the builder
// takes its place under a name listed in that table as well.
extern "C" SpatialBitGrid* __fastcall ConstructCoverGrid(SpatialBitGrid* grid, int unusedEdx, unsigned int width, unsigned int height)
{
    ConstructSpatialBitGrid(grid, unusedEdx, LargestView, LargestView, 1);
    return grid;
}

// Finds the hidden units, if something has changed, and draws their outlines.
void CVXTranslucentUnits::Draw(void* target, int drawingContext)
{
    if (unitListDirty) {
        // on a copy of the cover grid: each unit found clears its place in it
        alignas(TranslucentUnitCollector) unsigned char storage[sizeof(TranslucentUnitCollector)];
        TranslucentUnitCollector& collector = *reinterpret_cast<TranslucentUnitCollector*>(storage);
        collector.owner = this;
        collector.currentTime = g_game->commandTime;
        const SpatialBitGrid& coverage = *g_entityCoverageSnapshotSource;
        ConstructSpatialBitGrid(&collector.availableCells, 0, coverage.width, coverage.height, 1);
        const unsigned int words = (coverage.height >> 4) * (coverage.width >> 9);
        for (unsigned int i = 0; i < words; ++i)
            collector.availableCells.words[i] = coverage.words[i];
        MapView* mapView = g_mapView;
        for (unsigned int bin = 0; bin < mapView->zBinCount; ++bin)
            for (VisibleSortNode* node = mapView->zBinLists[bin]->head; node; node = node->next)
                if (node->layerIndex)
                    collector.CollectUnit(node->owner);
        unitListDirty = 0;
        GetMemoryPool()->Free(collector.availableCells.allocation);
    }
    for (CVXVisibleObj** at = translucentUnits.begin(); at != translucentUnits.end(); ++at) {
        CVXVisibleObj* visible = *at;
        const int savedScale = visible->layerIntensityScale;
        visible->layerIntensityScale = TranslucentLayerScale;
        for (int layer = 0; layer < visible->resource->layerCount; ++layer)
            if (visible->layerSortNodes[layer].sortValue >= MinimumTranslucentLayerSortValue)
                visible->Draw(target, reinterpret_cast<int>(&visible->layerSortNodes[layer]));
        visible->layerIntensityScale = savedScale;
    }
}
