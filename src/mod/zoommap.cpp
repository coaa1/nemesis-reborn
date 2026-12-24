// Draws an outlined area (what a unit or town can see, on the maps) over a picture. The original kept a table of 1600 screen columns,
// part of it on the stack, and overwrote its own return address on anything wider.

#include "ui/ZoomMapView.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "world/World.h"

#include "stl/vector.h"

namespace
{
const int MaximumColumns = 8192;
const int NoMoreBoundaries = 99999;
const int TerrainProjectionScale = 181;             // the map is seen at 45 degrees: rows times 181/256

// Zero-filled storage is an empty vector. A real stl::vector here would need a static constructor, which a mod cannot have.
struct VectorStorage
{
    unsigned int* first;
    unsigned int* last;
    unsigned int* capacityEnd;
};
VectorStorage boundaryStorage[MaximumColumns];      // where each column crosses the outline, from the top down
unsigned int* nextBoundary[MaximumColumns];
unsigned char insideOutline[MaximumColumns];

stl::vector<unsigned int>& Boundaries(int column)
{
    return reinterpret_cast<stl::vector<unsigned int>&>(boundaryStorage[column]);
}

int OutputRow(ZoomMapView* view, Point32 position)
{
    Point32 projected = position, output;
    int elevation = g_world->SampleHeight(&projected);
    projected.y = (position.y * TerrainProjectionScale >> 8) - elevation;
    projected.x = position.x;
    view->ScalePointToZoomMap(&output, &projected);
    return output.y;
}
}

void ZoomMapView::ApplyTerrainIntervalMask(int left, int top, int right, int bottom)
{
    if (left < 0)
        left = 0;
    if (right >= MaximumColumns)
        right = MaximumColumns - 1;
    LockMemory(mapBitmap->pixelsHandle);
    LockMemory(terrainSourceBitmap->pixelsHandle);

    for (int x = left; x <= right; ++x) {
        stl::vector<unsigned int>& boundaries = Boundaries(x);
        boundaries.clear();
        Point32 screenTop = {x, top}, screenBottom = {x, bottom};
        Point32 start = UnscalePoint(screenTop), finish = UnscalePoint(screenBottom);
        if (finish.y >= g_world->bounds.bottom)
            finish.y = g_world->bounds.bottom;
        while (start.y < finish.y) {
            Point32 end = start;
            if (!FindTerrainLayerBoundaryDown(&end, finish.y)) {
                boundaries.push_back(OutputRow(this, start));
                boundaries.push_back(OutputRow(this, end));
            }
            start.y = end.y + 1;
        }
        boundaries.push_back(NoMoreBoundaries);
        nextBoundary[x] = boundaries.data();
        insideOutline[x] = 0;
    }

    for (int y = top; y <= bottom; ++y) {
        unsigned short* destination = static_cast<unsigned short*>(mapBitmap->GetPixelAddress(0, y));
        unsigned short* source = static_cast<unsigned short*>(terrainSourceBitmap->GetPixelAddress(0, y));
        for (int x = left; x <= right; ++x) {
            destination[x] = insideOutline[x] ? static_cast<unsigned short>(minimapEmptyColor) : source[x];
            if (static_cast<int>(*nextBoundary[x]) <= y) {
                ++nextBoundary[x];
                insideOutline[x] = !insideOutline[x];
            }
        }
    }
    UnlockMemory(mapBitmap->pixelsHandle);
    UnlockMemory(terrainSourceBitmap->pixelsHandle);
}
