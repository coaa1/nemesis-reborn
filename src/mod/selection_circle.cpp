// Selection circles that lie far outside the surface are not drawn.
//
// CMemoryDC::DrawLine works in 16.16 fixed point, so a line whose end lies more than 32767 pixels from the surface origin
// wraps around, slips past the clipping and writes outside the surface's pixels. The original screen was small enough that
// this never happened; with large resolutions and the zoomed-out camera a unit's projected circle can reach that far
// and crash the game. The circle is drawn by the game's own code when every point of it is within reach of the clip rectangle.
#include "graphics/MemoryDC.h"
#include "ui/MapOutlineRenderer.h"

namespace
{
const int SafeDistance = 16384;                 // well inside the 16-bit range DrawLine can clip correctly

bool withinReach(const CDC& surface, const Point32& point)
{
    const int x = point.x + surface.originX;
    const int y = point.y + surface.originY;
    return x >= surface.clipLeft - SafeDistance && x <= surface.clipRight + SafeDistance &&
           y >= surface.clipTop - SafeDistance && y <= surface.clipBottom + SafeDistance;
}
}

// CVXVisibleObj::Draw drawing a unit's selection circle on the ground.
extern "C" void __cdecl DrawSelectionCircleOutline(void* renderer, int centerX, int centerY, int radius, int color)
{
    const CDC& surface = *static_cast<CDC*>(renderer);
    stl::vector<Point32> points;
    BuildProjectedWorldCircleOutline(centerX, centerY, radius, &points);
    if (points.empty())
        return;
    for (const Point32& point : points)
        if (!withinReach(surface, point))
            return;
    DrawProjectedWorldCircleOutline(renderer, centerX, centerY, radius, color);
}
