#include "ui/HealthBars.h"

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
constexpr int HealthBarSortValue = 1600;
constexpr unsigned int ScriptObjectFlag = 0x400000;

void SynchronizeHealthBarViewport(CVXHealthBars& bars)
{
    bars.x = g_mapView->viewport.left;
    bars.sortNode.cachedX = bars.x;
    bars.y = g_mapView->viewport.top;
    bars.sortNode.cachedY = bars.y;
    bars.SetViewBounds(g_mapView->viewport.left, g_mapView->viewport.top,
                       g_mapView->viewport.right, g_mapView->viewport.bottom);
    bars.updateBounds = g_mapView->viewport;
    ReorderVisibleSortNode(&bars.sortNode);
}

CVXScriptObj* GetHealthBarInventoryOwner(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & ScriptObjectFlag))
    {
        return nullptr;
    }
    return static_cast<CVXScriptObj*>(object);
}

const int kHiddenHealthBarColor = -1;
const unsigned int kHealthBarMarkerColor = 0xffff;
const int kSolidLinePattern = 0xffff;
const unsigned int kEmptyHealthBarColor = 0;
}

bool CVXHealthBars::UpdateView()
{
    SynchronizeHealthBarViewport(*this);
    return false;
}

const char* CVXHealthBars::GetClassName()
{
    return g_cvxHealthBarsClassName;
}

void* CVXHealthBars::CastTo(const char* className)
{
    if (className == g_cvxHealthBarsClassName)
    {
        return this;
    }
    return CVXVisible::CastTo(className);
}

CVXHealthBars::CVXHealthBars()
    : CVXVisible()
{
    sortNode.Register(this, HealthBarSortValue, 0);
    SynchronizeHealthBarViewport(*this);
}

void CVXHealthBars::Draw(void* target, int flags)
{
    if (!g_showHealthBars)
    {
        return;
    }

    CDC* context = static_cast<CDC*>(target);
    MapView* mapView = g_mapView;
    for (unsigned int bucketIndex = 0; bucketIndex < mapView->zBinCount; ++bucketIndex)
    {
        for (VisibleSortNode* node = mapView->zBinLists[bucketIndex]->head; node; node = node->next)
        {
            if (!node->layerIndex)
            {
                continue;
            }

            CObject* object = node->owner;
            if (!object)
            {
                continue;
            }

            CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(object->CastTo(g_cvxVisibleObjClassName));
            if (!visible || visible->healthBarColor == kHiddenHealthBarColor ||
                visible->secondaryHiddenState || visible->hidden)
            {
                continue;
            }

            const int color = visible->healthBarColor;
            const int filledWidth = visible->healthBarFilledWidth;
            const int verticalOffset = visible->healthBarYOffset;
            const int objectY = visible->y;
            const unsigned int halfWidth = static_cast<unsigned short>(visible->owner->definition->stepLength);
            const int right = visible->x + halfWidth - 1;
            const int left = visible->x - halfWidth;

            for (unsigned int itemIndex = 0;
                 itemIndex < GetHealthBarInventoryOwner(visible->owner)->GetItemCount(); ++itemIndex)
            {
                CVXItem* item = GetHealthBarInventoryOwner(visible->owner)->GetItem(itemIndex);
                if (item && item->definition->retainedWhenDropped)
                {
                    Rect16 marker = {
                        static_cast<short>(right - 2),
                        static_cast<short>(verticalOffset + objectY - 1),
                        static_cast<short>(right + 2),
                        static_cast<short>(verticalOffset + objectY + 1)
                    };
                    context->DrawRect(&marker, kHealthBarMarkerColor, kSolidLinePattern);
                    break;
                }
            }

            const int barY = objectY + verticalOffset;
            const int filledRight = left + filledWidth;
            context->DrawLine(left, barY, filledRight, barY, color, kSolidLinePattern);
            context->DrawLine(left, barY + 1, filledRight, barY + 1, color, kSolidLinePattern);
            if (static_cast<short>(left) + static_cast<short>(filledWidth) < static_cast<short>(right))
            {
                context->DrawLine(filledRight, barY, right, barY, kEmptyHealthBarColor, kSolidLinePattern);
                context->DrawLine(filledRight, barY + 1, right, barY + 1, kEmptyHealthBarColor, kSolidLinePattern);
            }
        }
    }
}
