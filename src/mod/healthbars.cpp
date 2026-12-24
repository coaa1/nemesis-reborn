// Health bars over the units, drawn anew: a dark case with soft ends, and in it a bar whose colour runs from green through yellow
// to red as the unit is hurt, lit along its top and shaded along its bottom. The game's own (UpdateObjectHealthBar) decides
// which units have one, how full it is and when it is grey; only the drawing is new.
#include "ui/HealthBars.h"

#include "painter.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "graphics/MemoryDC.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/MapObject.h"
#include "world/Visible.h"

namespace
{
using painting::Colour;
using painting::Painter;

const int HiddenBar = -1;                       // CVXVisibleObj::healthBarColor of a unit that shows none
const int GreyBar = 0x4210;                     // the colour UpdateObjectHealthBar gives the side the player chose not to watch
const unsigned int ScriptObjectFlag = 0x400000;

const Colour Healthy = {72, 214, 92};
const Colour Wounded = {242, 206, 64};
const Colour Dying = {228, 58, 44};
const Colour Grey = {168, 168, 160};
const Colour White = {255, 255, 255};
const Colour Black = {0, 0, 0};
const Colour Case = {16, 14, 12};
const Colour Lost = {70, 22, 18};               // what the unit has lost, a dark red behind the bar
const Colour Gold = {246, 206, 96};

const int CaseOpacity = 190, CaseCornerOpacity = 90, LostOpacity = 150;
const int LightOpacity = 90, ShadeOpacity = 70;
const int BarHeight = 3;                        // pixels of colour; the case adds one all round

Colour mixed(const Colour& from, const Colour& to, double part)
{
    return Colour{from.red + static_cast<int>((to.red - from.red) * part), from.green + static_cast<int>((to.green - from.green) * part),
                  from.blue + static_cast<int>((to.blue - from.blue) * part)};
}

// Green when whole, yellow at half, red when nearly gone.
Colour healthColour(double whole)
{
    return whole > 0.5 ? mixed(Wounded, Healthy, (whole - 0.5) * 2) : mixed(Dying, Wounded, whole * 2);
}

CVXScriptObj* scriptObjectOf(CVXMapObj* object)
{
    return object && (object->dwFlags & ScriptObjectFlag) ? static_cast<CVXScriptObj*>(object) : nullptr;
}

bool carriesKeptItem(CVXMapObj* owner)          // an item the unit keeps when it falls: the game marks it on the bar
{
    CVXScriptObj* object = scriptObjectOf(owner);
    if (!object)
        return false;
    for (unsigned int i = 0; i < object->GetItemCount(); ++i) {
        CVXItem* item = object->GetItem(i);
        if (item && item->definition->retainedWhenDropped)
            return true;
    }
    return false;
}

void drawBar(Painter& painter, int left, int right, int top, int filledWidth, int colour, bool marked)
{
    const int width = right - left + 1;
    const double whole = width > 0 ? static_cast<double>(filledWidth) / width : 0;
    const Colour fill = colour == GreyBar ? Grey : healthColour(whole < 0 ? 0 : whole > 1 ? 1 : whole);
    const int filledRight = left + filledWidth - 1;

    // The case, its corners left half open so that its ends look round.
    for (int y = top - 1; y <= top + BarHeight; ++y)
        for (int x = left - 1; x <= right + 1; ++x) {
            const bool corner = (x == left - 1 || x == right + 1) && (y == top - 1 || y == top + BarHeight);
            painter.blend(x, y, Case, corner ? CaseCornerOpacity : CaseOpacity);
        }
    for (int y = top; y < top + BarHeight; ++y)
        for (int x = left; x <= right; ++x) {
            if (x > filledRight) {
                painter.blend(x, y, Lost, LostOpacity);
                continue;
            }
            painter.blend(x, y, fill, 256);
            if (y == top)
                painter.blend(x, y, White, LightOpacity);
            else if (y == top + BarHeight - 1)
                painter.blend(x, y, Black, ShadeOpacity);
        }
    if (marked) {                               // a small gold diamond at the right end
        const int x = right + 3, y = top + 1;
        painter.blend(x, y - 2, Gold, 160);
        painter.blend(x - 1, y - 1, Gold, 200), painter.blend(x, y - 1, Gold, 256), painter.blend(x + 1, y - 1, Gold, 200);
        painter.blend(x - 2, y, Gold, 160), painter.blend(x - 1, y, Gold, 256), painter.blend(x, y, White, 256);
        painter.blend(x + 1, y, Gold, 256), painter.blend(x + 2, y, Gold, 160);
        painter.blend(x - 1, y + 1, Gold, 200), painter.blend(x, y + 1, Gold, 256), painter.blend(x + 1, y + 1, Gold, 200);
        painter.blend(x, y + 2, Gold, 160);
    }
}
}

void CVXHealthBars::Draw(void* target, int unusedFlags)
{
    if (!g_showHealthBars)
        return;
    CDC* surface = static_cast<CDC*>(target);
    // The part being drawn again, in the coordinates the units use.
    const Rect32 area(surface->clipLeft - surface->originX, surface->clipTop - surface->originY,
                      surface->clipRight - surface->originX, surface->clipBottom - surface->originY);
    Painter painter(surface, area);
    const int Reach = 6;                        // pixels a bar's case and mark go beyond the bar
    MapView* mapView = g_mapView;
    for (unsigned int bin = 0; bin < mapView->zBinCount; ++bin)
        for (VisibleSortNode* node = mapView->zBinLists[bin]->head; node; node = node->next) {
            if (!node->layerIndex || !node->owner)
                continue;
            CObject* object = node->owner;
            CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(object->CastTo(g_cvxVisibleObjClassName));
            if (!visible || visible->healthBarColor == HiddenBar || visible->secondaryHiddenState || visible->hidden)
                continue;
            const int halfWidth = static_cast<unsigned short>(visible->owner->definition->stepLength);
            const int left = visible->x - halfWidth, right = visible->x + halfWidth - 1;
            const int top = visible->y + visible->healthBarYOffset;
            if (right + Reach < area.left || left - Reach > area.right || top + Reach < area.top || top - Reach > area.bottom)
                continue;
            drawBar(painter, left, right, top, visible->healthBarFilledWidth, visible->healthBarColor, carriesKeptItem(visible->owner));
        }
}
