#include "ui/GlobalSpellsVisible.h"

#include "base/Geometry.h"
#include "game/GlobalSpells.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/StatusVisible.h"
#include "world/Visible.h"

namespace
{
const int kGlobalSpellTypeCount = 8;
const int kPlayerCount = 16;
const int kSpellPanelWidth = 300;
const int kSpellPanelTopMargin = 10;
const int kSpellPanelSortValue = 100000;
const int kDarkeningSortValue = 99999;
const int kCountedSpellType = 1;
const int kMillisecondsPerSecond = 1000;
const int kSecondsPerMinute = 60;
const int kSpellTextColor = 0x7fff;
const unsigned int kSolidOutlinePattern = 0xffff;

bool IsGlobalSpellType(int spellType)
{
    return spellType >= 0 && spellType < kGlobalSpellTypeCount;
}

int GetSpellRemainingTime(int spellType, unsigned int startTime, unsigned int currentTime)
{
    return static_cast<int>(static_cast<unsigned int>(g_globalSpellDurations[spellType]) - currentTime + startTime);
}

void ClipAndDarkenRectangle(CDC* surface, Rect16 rectangle)
{
    Rect16 clip;
    surface->GetClipRect(&clip);
    if (rectangle.left > rectangle.right || rectangle.top > rectangle.bottom)
        return;

    if (clip.left > rectangle.left)
        rectangle.left = clip.left;
    if (clip.top > rectangle.top)
        rectangle.top = clip.top;
    if (clip.right < rectangle.right)
        rectangle.right = clip.right;
    if (clip.bottom < rectangle.bottom)
        rectangle.bottom = clip.bottom;

    Point16 topLeft = {rectangle.left, rectangle.top};
    Point16 bottomRight = {rectangle.right, rectangle.bottom};
    DarkenRectangle(surface, topLeft, bottomRight);
}
}

ViewDarkeningOverlay::ViewDarkeningOverlay(const Rect16* initialBounds)
    : CVXVisible(), localBounds(*initialBounds)
{
    sortNode.Register(this, kDarkeningSortValue, 0);
    RefreshRectangleFromMapOrigin();
}

void ViewDarkeningOverlay::Draw(void* target, int flags)
{
    if (hidden)
        return;

    Rect16 rectangle = {static_cast<short>(viewBounds.left), static_cast<short>(viewBounds.top),
        static_cast<short>(viewBounds.right), static_cast<short>(viewBounds.bottom)};
    ClipAndDarkenRectangle(static_cast<CDC*>(target), rectangle);
}

void ViewDarkeningOverlay::DarkenOffsetLocalRectangle(void* surface, const Point16* offset)
{
    if (hidden)
        return;

    Rect16 translated = localBounds;
    translated.left = static_cast<short>(translated.left + offset->x);
    translated.top = static_cast<short>(translated.top + offset->y);
    translated.right = static_cast<short>(translated.right + offset->x);
    translated.bottom = static_cast<short>(translated.bottom + offset->y);
    ClipAndDarkenRectangle(static_cast<CDC*>(surface), translated);
}

void ViewDarkeningOverlay::RefreshRectangleFromMapOrigin()
{
    x = localBounds.left + g_mapView->viewport.left;
    sortNode.cachedX = x;
    const int left = x;
    const int top = localBounds.top + g_mapView->viewport.top;
    y = top;
    sortNode.cachedY = top;
    const short width = static_cast<short>(localBounds.right - localBounds.left + 1);
    const short height = static_cast<short>(
        static_cast<unsigned short>(localBounds.bottom - localBounds.top) + 1);
    const int right = left + width - 1;
    const int bottom = top + height - 1;
    SetViewBounds(left, top, right, bottom);
    updateBounds = Rect32(left, top, right, bottom);
    ReorderVisibleSortNode(&sortNode);
}

bool ViewDarkeningOverlay::UpdateView()
{
    Rect32 dirty = updateBounds;
    RefreshRectangleFromMapOrigin();
    const Rect32 current = updateBounds;
    if (current.left <= current.right && current.top <= current.bottom)
    {
        if (dirty.left > dirty.right || dirty.top > dirty.bottom)
        {
            dirty = current;
        }
        else
        {
            if (current.left < dirty.left)
                dirty.left = current.left;
            if (current.top < dirty.top)
                dirty.top = current.top;
            if (current.right > dirty.right)
                dirty.right = current.right;
            if (current.bottom > dirty.bottom)
                dirty.bottom = current.bottom;
        }
    }

    g_mapView->InvalidateRectangle(&dirty);
    return false;
}

CVXGlobalSpellsVisible::CVXGlobalSpellsVisible(CVXGlobalSpells* owner)
    : CVXVisible(), owner(owner), font(g_statusFont)
{
    sortNode.Register(this, kSpellPanelSortValue, 0);
    SetHeight(0);
}

void CVXGlobalSpellsVisible::SetHeight(int height)
{
    unscaledHeight = height;
    ListFontMetrics metrics;
    const float scale = g_statusFont->GetListMetrics(&metrics)->height;
    const int scaledHeight = static_cast<int>(height * static_cast<double>(scale));
    short top = static_cast<short>(static_cast<short>(g_mapView->viewport.top) + kSpellPanelTopMargin);
    const short left = static_cast<short>(static_cast<short>(g_mapView->viewport.right) - kSpellPanelWidth);
    short bottom = static_cast<short>(top + scaledHeight - 1);
    const short right = static_cast<short>(left + kSpellPanelWidth - 1);
    if (g_teamStatus)
    {
        const unsigned int statusHeight = g_teamStatus->GetStatusDisplayHeight();
        bottom = static_cast<short>(bottom + statusHeight);
        top = static_cast<short>(top + statusHeight);
    }

    x = left;
    sortNode.cachedX = left;
    y = top;
    sortNode.cachedY = top;
    SetViewBounds(left, top, right, bottom);
    SetUpdateBounds(left, top, right, bottom);
    ReorderVisibleSortNode(&sortNode);
}

void CVXGlobalSpellsVisible::DrawSpellEntries(void* surface, const Point32* origin)
{
    if (hidden || !font)
        return;

    CDC* drawingSurface = static_cast<CDC*>(surface);
    const int targetHandle = reinterpret_cast<int>(surface);
    unsigned int row = 0;
    for (unsigned int index = 0; index < owner->spellEntries.size(); ++index)
    {
        const GlobalSpell& spell = owner->spellEntries[index];
        if (!IsGlobalSpellType(spell.spellType) || !g_game)
            continue;

        const int remaining = GetSpellRemainingTime(spell.spellType, spell.startTime, g_game->commandTime);
        if (remaining <= 0)
            continue;

        ListFontMetrics metrics;
        const int rowHeight = static_cast<int>(font->GetListMetrics(&metrics)->height);
        const int spellType = owner->spellEntries[index].spellType;
        if (!IsGlobalSpellType(spellType) || !g_game)
            continue;

        char text[256];
        char countText[64];
        char timeText[64];
        strcpy(text, g_globalSpellNames[spellType].c_str());
        if (owner->spellEntries[index].spellType == kCountedSpellType)
        {
            sprintf(countText, " (%u)", owner->spellEntries[index].data);
            strcat(text, countText);
        }
        strcat(text, g_globalSpellTimeSeparator);
        const int seconds = (remaining + kMillisecondsPerSecond / 2) / kMillisecondsPerSecond;
        sprintf(timeText, "%d:%02d", seconds / kSecondsPerMinute, seconds % kSecondsPerMinute);
        strcat(text, timeText);
        strcat(text, kTimeAndPluralSuffix);

        const int rowOffset = rowHeight * row;
        DrawText(targetHandle, font, origin->x + rowHeight + 3, origin->y + rowOffset - 1,
            text, strlen(text), 0);
        DrawText(targetHandle, font, origin->x + rowHeight + 5, origin->y + rowOffset + 1,
            text, strlen(text), 0);
        DrawText(targetHandle, font, origin->x + rowHeight + 4, origin->y + rowOffset,
            text, strlen(text), kSpellTextColor);

        int markerLeft = origin->x + 1;
        int markerTop = origin->y + rowOffset + 1;
        short markerRight = static_cast<short>(origin->x + rowHeight - 2);
        short markerBottom = static_cast<short>(origin->y + rowOffset + rowHeight - 2);
        Rect16 outline = {static_cast<short>(markerLeft), static_cast<short>(markerTop),
            markerRight, markerBottom};
        drawingSurface->DrawRect(&outline, 0, kSolidOutlinePattern);

        ++markerLeft;
        ++markerTop;
        --markerRight;
        --markerBottom;
        Rect16 innerOutline = {static_cast<short>(markerLeft), static_cast<short>(markerTop),
            markerRight, markerBottom};
        drawingSurface->DrawRect(&innerOutline, 0, kSolidOutlinePattern);

        Rect16 fill = {static_cast<short>(markerLeft + 1), static_cast<short>(markerTop + 1),
            static_cast<short>(markerRight - 1), static_cast<short>(markerBottom - 1)};
        const int playerId = owner->spellEntries[index].playerId;
        const PlayerState* player = playerId < kPlayerCount ? &g_game->players[playerId] : nullptr;
        drawingSurface->FillRect(&fill, player->minimapColor);
        ++row;
    }
}

void CVXGlobalSpellsVisible::Draw(void* target, int flags)
{
    if (hidden != 0 || font == nullptr)
    {
        return;
    }

    Rect16 clipBounds;
    static_cast<CDC*>(target)->GetClipRect(&clipBounds);
    if (clipBounds.left > static_cast<short>(viewBounds.right)
        || clipBounds.right < static_cast<short>(viewBounds.left)
        || clipBounds.top > static_cast<short>(viewBounds.bottom)
        || clipBounds.bottom < static_cast<short>(viewBounds.top))
    {
        return;
    }

    DrawSpellEntries(target, reinterpret_cast<const Point32*>(&x));
}

bool CVXGlobalSpellsVisible::UpdateView()
{
    if (hidden)
        return false;

    Rect32 bounds = updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    SetHeight(unscaledHeight);
    bounds = updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    return false;
}

const char* CVXGlobalSpellsVisible::GetClassName()
{
    return kGlobalSpellsVisibleClassToken;
}

void* CVXGlobalSpellsVisible::CastTo(const char* className)
{
    if (className == kGlobalSpellsVisibleClassToken)
        return this;

    return CVXVisible::CastTo(className);
}

void __fastcall RefreshGlobalSpellsDisplay()
{
    CVXGlobalSpells* controller = g_globalSpells;
    if (!controller)
        return;

    int activeCount = 0;
    CVXBasicGame* game = g_game;
    for (unsigned int index = 0; index < controller->spellEntries.size(); ++index)
    {
        const GlobalSpell& spell = controller->spellEntries[index];
        if (IsGlobalSpellType(spell.spellType) && game &&
            GetSpellRemainingTime(spell.spellType, spell.startTime, game->commandTime) > 0)
        {
            ++activeCount;
        }
    }

    Rect32 bounds = controller->visible->updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    if (!activeCount)
    {
        controller->visible->SetHiddenState(1);
        controller->is_thread_running = 0;
        return;
    }

    controller->visible->SetHiddenState(0);
    controller->visible->SetHeight(activeCount);
    bounds = controller->visible->updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
}
