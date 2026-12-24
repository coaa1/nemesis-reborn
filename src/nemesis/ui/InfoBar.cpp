#include "ui/InfoBar.h"

#include "base/Geometry.h"
#include "engine/ScriptArguments.h"
#include "engine/ScriptObjectList.h"
#include "game/Hero.h"
#include "game/ObjectSelection.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"
#include "world/Visible.h"

#include "stl/deque.h"
#include "stl/string.h"

namespace
{
const unsigned int InfoBarPanelCount = 5;
const unsigned int InitialInfoBarUpdateDelay = 100;
const unsigned int InfoBarUpdateInterval = 400;
const int InfoBarUpdateCategory = 1;
const unsigned short CallbackTargetTag = 3;
const int PanelBitmapWidth = 52;
const int PanelBitmapHeight = 60;
const int PanelBitmapFormat = 3;
const int PanelSpacing = 68;
const int PanelMargin = 8;
const int PanelExtent = 59;
const int AssignmentIndicatorExtent = 15;
const int InfoBarSortOrder = 10000;
const unsigned int HeroFlag = 0x01000000;
const unsigned int SelectedUnitFlag = 0x00010000;
const unsigned int ActorIconFlag = 0x00400000;
const int MixedPlayerCategory = 15;
const int UnsetPanelCategory = -2;
const int NoHealthRatio = -1;
const int HealthRatioScale = 1000;
const int HiddenPanelCount = -1;
const int NoPlayerCategory = -1;

enum InfoBarFaction
{
    RomanFaction = 1,
    CarthaginianFaction = 2,
    IberianFaction = 3
};

int ComputeInfoBarHealthRatio(int health, int maximum)
{
    if (maximum < 1)
    {
        return NoHealthRatio;
    }
    if (health >= maximum)
    {
        return HealthRatioScale;
    }
    unsigned int scaledHealth = static_cast<unsigned int>(maximum / 2)
        + static_cast<unsigned int>(health) * HealthRatioScale;
    return static_cast<int>(scaledHealth) / maximum;
}

SharedBitmap* GetInfoBarPortrait(CVXUnit* unit)
{
    SharedBitmap* portrait = nullptr;
    if (unit && (unit->dwFlags & ActorIconFlag) && unit->icon)
    {
        portrait = unit->icon->portrait;
    }
    return portrait ? portrait : unit->definition->sharedBitmap;
}

void RefreshInfoBarPanelViews(InfoBarManager* manager)
{
    for (InfoBarPanel* panel : manager->panels)
    {
        if (panel)
        {
            panel->RefreshSelection(0);
        }
    }
}

constexpr int kInfoBarRatioScale = 1000;
constexpr unsigned int kFilledBarColor = 0x0fe0;
constexpr unsigned int kEmptyBarColor = 0x7c80;
constexpr unsigned int kFrameTransparentColor = 0x03e0;
constexpr int kEntireBitmapExtent = 32000;
constexpr int kFrameCopyExtent = 1000;
constexpr unsigned int kNoTransparentColor = 0xffffffffu;

bool ContainsInfoBarPoint(const Rect32& bounds, const Point16& point)
{
    return point.x >= bounds.left && point.x <= bounds.right &&
           point.y >= bounds.top && point.y <= bounds.bottom;
}

void DrawInfoBarRatio(CDC& target, short x, short y, const Rect16& localBounds, int ratio)
{
    if (ratio < 0)
    {
        return;
    }

    Rect16 bounds{
        static_cast<short>(x + localBounds.left),
        static_cast<short>(y + localBounds.top),
        static_cast<short>(x + localBounds.right),
        static_cast<short>(y + localBounds.bottom)
    };
    Rect16 filled = bounds;
    Rect16 empty = bounds;
    int width = static_cast<short>(bounds.right - bounds.left + 1);
    int scaledWidth = static_cast<int>(static_cast<unsigned int>(width) * static_cast<unsigned int>(ratio));
    filled.right = static_cast<short>(bounds.left + scaledWidth / kInfoBarRatioScale - 1);
    empty.left = static_cast<short>(filled.right + 1);
    target.FillRect(&filled, kFilledBarColor);
    target.FillRect(&empty, kEmptyBarColor);
}

#pragma pack(push, 1)
struct InfoBarImageDrawingOptions
{
    TaggedArgumentList arguments{};
    unsigned char cleared = 0;
    unsigned char percentage = 100;
    unsigned int flags = 0;
};
#pragma pack(pop)

enum
{
    LeftButtonClick = 0x111,
    LeftButtonDoubleClick = 0x113,
    RightButtonClick = 0x121
};

const unsigned short kInvalidObjectId = 0xffff;

Point32 GetAverageTargetPosition(const stl::deque<unsigned short>& objectIds)
{
    Point32 total(0, 0);
    unsigned int objectCount = objectIds.size();
    for (stl::deque<unsigned short>::const_iterator id = objectIds.begin(); id != objectIds.end(); ++id)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*id));
        if (!object)
        {
            --objectCount;
            continue;
        }
        Point32 targetPosition;
        Point32 sum;
        total = *total.Add(&sum, object->GetTargetPosition(&targetPosition));
    }

    if (objectCount)
    {
        total.x = static_cast<unsigned int>(total.x) / objectCount;
        total.y = static_cast<unsigned int>(total.y) / objectCount;
    }
    return total;
}

// Yields the group's average position, and its object when the group holds exactly one that still exists.
unsigned short GetShortcutGroupTarget(int shortcutNumber, Point32* position)
{
    ScriptObjectList groupObjects(1);
    g_game->currentPlayer->selectionShortcuts[shortcutNumber].CopySelectedObjectIds(&groupObjects);

    const unsigned short firstId = groupObjects.objectIds.front();
    const bool firstObjectExists = ResolveHandle(firstId) != nullptr;
    GetAverageObjectPosition(&groupObjects, position);
    return firstObjectExists && groupObjects.objectIds.size() == 1 ? firstId : kInvalidObjectId;
}

stl::string CopyTooltipText(const char* text)
{
    const char* end = text;
    while (*end)
    {
        ++end;
    }
    return stl::string(text, end);
}

enum BitmapPixelFormat
{
    kIndexed8 = 1,
    kRgb555 = 3,
    kRgb24 = 4,
    kRgba32 = 5,
    kRgb565 = 6
};

const int kPanelBitmapWidth = 52;
const int kPanelBitmapHeight = 60;
const int kCountTextBottom = 55;
const int kCountTextColor = 0x7fff;

#pragma pack(push, 1)
struct InfoBarBitmapRebuildDrawingOptions
{
    TaggedArgumentList arguments = {};
    unsigned char clearedByte = 0;
    unsigned char percentage = 100;
    unsigned int flags = 0;
};
#pragma pack(pop)

void DrawCategoryImage(CBitmap* destination, CVXImage* image, int category, SharedBitmap* portrait)
{
    CBitmap surface;
    Rect32 heightBounds;
    Rect32 widthBounds;
    const Rect32* height = image->GetBounds(&heightBounds);
    const Rect32* width = image->GetBounds(&widthBounds);
    int surfaceHeight = static_cast<unsigned short>(height->bottom - height->top) + 1;
    int surfaceWidth = static_cast<unsigned short>(width->right - width->left) + 1;
    surface.Create(surfaceWidth, surfaceHeight, kRgb555, nullptr, 1, 0);

    CMemoryDC surfaceContext(&surface);
    InfoBarBitmapRebuildDrawingOptions options;
    options.arguments.Append(0, category + 1);
    image->DrawWithOptions(&surfaceContext, 0, 0, &options);
    if (portrait)
    {
        // The top left pixel of a portrait holds its transparent color.
        unsigned int transparentColor = portrait->GetBitmap()->GetPixel(0, 0);
        surfaceContext.DrawBitmapRegion(portrait->GetBitmap(), 0, 0, kEntireBitmapExtent, kEntireBitmapExtent, 0, 0,
                                        transparentColor, 0);
    }

    Rect16 sourceBounds;
    surface.GetBounds(&sourceBounds);
    Point16 topLeft = {g_infoBarBitmapBounds.left, g_infoBarBitmapBounds.top};
    Point16 bottomRight = {g_infoBarBitmapBounds.right, g_infoBarBitmapBounds.bottom};
    ResampleRgb555Bitmap(destination, topLeft, bottomRight, &surface, &sourceBounds, &g_infoBarBitmapBounds);
}
}

__declspec(noinline) InfoBarPanel::InfoBarPanel(int groupIndex)
    : CVXVisible(), groupIndex(groupIndex)
{
    bitmap = new CBitmap;
    bitmap->Create(PanelBitmapWidth, PanelBitmapHeight, PanelBitmapFormat, nullptr, 1, 0);
    secondaryHealthRatio = NoHealthRatio;
    primaryHealthRatio = NoHealthRatio;
    visible = false;
    empty = true;
    selected = false;
    portrait = nullptr;
    category = UnsetPanelCategory;
    dirty = true;
    unsigned int top = static_cast<unsigned int>(groupIndex) * PanelSpacing + PanelMargin;
    localBounds = Rect32(PanelMargin, top, PanelExtent, top + PanelExtent);
    assignmentBounds = localBounds;
    assignmentBounds.left = static_cast<unsigned int>(assignmentBounds.right) - AssignmentIndicatorExtent;
    assignmentBounds.bottom = static_cast<unsigned int>(assignmentBounds.top) + AssignmentIndicatorExtent;
    sortNode.Register(this, InfoBarSortOrder, 0);
    UpdateViewBounds();
    RefreshSelection(0);
}

__declspec(noinline) void InfoBarPanel::RefreshSelection(int refreshDetails)
{
    if (refreshDetails && !dirty)
    {
        return;
    }
    if (!g_game->currentPlayer)
    {
        return;
    }
    ScriptObjectList selection;
    PlayerSelection& groupSelection = g_game->currentPlayer->selectionShortcuts[groupIndex + 1];
    groupSelection.CopySelectedObjectIds(&selection);
    bool wasVisible = visible;
    empty = selection.objectIds.empty();
    visible = !(empty && groupIndex > 0 && g_infoBarManager->panels[groupIndex - 1]->empty);
    if ((!wasVisible && !visible) || !refreshDetails)
    {
        if (wasVisible || visible)
        {
            Rect32 bounds = updateBounds;
            g_mapView->InvalidateRectangle(&bounds);
            dirty = true;
        }
        return;
    }
    selected = false;
    unsigned int totalHealth = 0;
    unsigned int totalMaximumHealth = 0;
    int count = 0;
    int playerCategory;
    SharedBitmap* replacementPortrait = nullptr;
    bool allSelected = !selection.objectIds.empty();
    CVXHero* hero = nullptr;
    if (selection.objectIds.size() == 1)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(selection.objectIds.front()));
        if (unit && (unit->dwFlags & HeroFlag))
        {
            hero = static_cast<CVXHero*>(unit);
        }
    }
    if (hero)
    {
        allSelected = (hero->dwFlags & SelectedUnitFlag) != 0;
        playerCategory = hero->player->playerIndex;
        replacementPortrait = GetInfoBarPortrait(hero);
        for (auto position = hero->army.objectIds.begin(); position != hero->army.objectIds.end(); ++position)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*position));
            if (unit)
            {
                ++count;
                totalHealth += static_cast<unsigned int>(unit->health);
                totalMaximumHealth += static_cast<unsigned int>(unit->maxhealth);
            }
        }
        if (count > 0)
        {
            primaryHealthRatio = ComputeInfoBarHealthRatio(totalHealth, totalMaximumHealth);
            secondaryHealthRatio = ComputeInfoBarHealthRatio(hero->health, hero->maxhealth);
        }
        else
        {
            primaryHealthRatio = ComputeInfoBarHealthRatio(hero->health, hero->maxhealth);
            secondaryHealthRatio = NoHealthRatio;
            count = HiddenPanelCount;
        }
    }
    else
    {
        if (selection.objectIds.size() == 1)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(selection.objectIds.front()));
            replacementPortrait = GetInfoBarPortrait(unit);
        }
        else
        {
            ScriptClassDefinition* definition =
                g_game->currentPlayer->selectionShortcuts[groupIndex + 1].GetCommonClass();
            while (definition && !replacementPortrait)
            {
                replacementPortrait = definition->sharedBitmap;
                definition = definition->parent;
            }
        }
        playerCategory = NoPlayerCategory;
        for (auto position = selection.objectIds.begin(); position != selection.objectIds.end(); ++position)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*position));
            if (!unit)
            {
                continue;
            }
            ++count;
            totalHealth += static_cast<unsigned int>(unit->health);
            totalMaximumHealth += static_cast<unsigned int>(unit->maxhealth);
            allSelected = allSelected && (unit->dwFlags & SelectedUnitFlag);
            if (playerCategory == NoPlayerCategory)
            {
                playerCategory = unit->player->playerIndex;
            }
            else if (playerCategory != unit->player->playerIndex)
            {
                playerCategory = MixedPlayerCategory;
            }
        }
        primaryHealthRatio = ComputeInfoBarHealthRatio(totalHealth, totalMaximumHealth);
        secondaryHealthRatio = NoHealthRatio;
        if (count <= 1)
        {
            count = HiddenPanelCount;
        }
    }
    selected = allSelected;
    if (portrait != replacementPortrait || category != playerCategory || displayCount != count)
    {
        displayCount = count;
        category = playerCategory;
        if (portrait)
        {
            ReleaseSharedBitmap(portrait);
        }
        portrait = replacementPortrait;
        if (replacementPortrait)
        {
            replacementPortrait->AddReference();
        }
        RebuildBitmap();
    }
    dirty = false;
}

__declspec(noinline) void InfoBarPanel::UpdateViewBounds()
{
    x = static_cast<unsigned int>(g_mapView->viewport.left) + localBounds.left;
    sortNode.cachedX = x;
    y = static_cast<unsigned int>(g_mapView->viewport.top) + localBounds.top;
    sortNode.cachedY = y;
    unsigned int offsetY = g_mapView->viewport.top;
    unsigned int offsetX = g_mapView->viewport.left;
    SetViewBounds(localBounds.left + offsetX, localBounds.top + offsetY,
                  localBounds.right + offsetX, localBounds.bottom + offsetY);
    updateBounds = viewBounds;
    ReorderVisibleSortNode(&sortNode);
}

bool InfoBarPanel::UpdateView()
{
    Rect32 previousBounds = updateBounds;
    g_mapView->InvalidateRectangle(&previousBounds);
    UpdateViewBounds();
    Rect32 currentBounds = updateBounds;
    g_mapView->InvalidateRectangle(&currentBounds);
    return false;
}

bool InfoBarPanel::HandleMouseEvent(int event, Point16* mouse)
{
    if (!visible || !ContainsInfoBarPoint(localBounds, *mouse))
    {
        return true;
    }

    const int shortcutNumber = groupIndex + 1;
    if (event == LeftButtonClick)
    {
        if (empty || ContainsInfoBarPoint(assignmentBounds, *mouse))
        {
            if (!g_userInput->pendingCommand && g_userInput->CanControlSelection())
            {
                g_userInput->CommitPendingSelectionAndSendCommand(static_cast<unsigned char>(shortcutNumber));
            }
            return false;
        }
        if (!g_userInput->pendingCommand)
        {
            const int preserveSelection = g_keyboardInput->IsKeyDown(VK_SHIFT);
            g_userInput->SelectShortcutGroup(static_cast<unsigned char>(shortcutNumber), preserveSelection);
            return false;
        }
        if (g_userInput->HasPlacementPreview())
        {
            return false;
        }
    }
    else if (event == LeftButtonDoubleClick)
    {
        g_userInput->SetPendingCommand(nullptr);

        ScriptObjectList selectedObjects;
        const int preserveSelection = g_keyboardInput->IsKeyDown(VK_SHIFT);
        g_userInput->SelectShortcutGroup(static_cast<unsigned char>(shortcutNumber), preserveSelection);
        g_userInput->GetSelection()->CopySelectedObjectIds(&selectedObjects);
        if (selectedObjects.objectIds.empty())
        {
            return false;
        }

        Point32 center = GetAverageTargetPosition(selectedObjects.objectIds);
        if (!g_viewLocked)
        {
            const int height = g_world->SampleHeight(&center);
            const int projectedY = (static_cast<int>(center.y * 181u) >> 8) - height;
            g_mapView->CenterOn(center.x, projectedY, 0);
        }
        return false;
    }
    else if (event != RightButtonClick || empty)
    {
        return false;
    }

    Point32 targetPosition;
    unsigned short targetId = GetShortcutGroupTarget(shortcutNumber, &targetPosition);
    if (event == LeftButtonClick)
    {
        g_userInput->IssuePendingCommandAt(&targetPosition, &targetId);
    }
    else
    {
        g_userInput->IssueDefaultCommandAt(&targetPosition, &targetId);
    }
    return false;
}

// Compiler gap: not proven equal to the original (different: 265 of 269 trials agree. First difference: call #2 to 004a0320: stack argument 3 is 0x1001e537 in the original, 0x1001e536 in the rebuilt). The game runs the original machine code for this function.
void InfoBarPanel::UpdateTooltip(const Point16* point)
{
    if (!visible || !ContainsInfoBarPoint(localBounds, *point))
    {
        return;
    }

    g_game->helpText->SetText(kEmptyTextLiteral);

    if (!empty && !ContainsInfoBarPoint(assignmentBounds, *point))
    {
        if (!g_userInput->GetFirstSelectedObject() || g_userInput->pendingCommand ||
            !g_userInput->CanControlSelection())
        {
            return;
        }

        g_game->helpText->SetText(g_gameLocalization->TranslateNoteText(
            CopyTooltipText("Click to select, right-click to perform default action"),
            CopyTooltipText(kEmptyTextLiteral)).c_str());
        return;
    }

    if (g_userInput->HasPlacementPreview() || !g_userInput->CanControlSelection())
    {
        return;
    }

    g_game->helpText->SetText(g_gameLocalization->TranslateNoteText(
        CopyTooltipText("Click to assign the selection to this icon"),
        CopyTooltipText(kEmptyTextLiteral)).c_str());
}

void InfoBarPanel::RebuildBitmap()
{
    if (!(g_infoBarBitmapRectangleInitializationFlags & 1))
    {
        g_infoBarBitmapRectangleInitializationFlags |= 1;
        g_infoBarBitmapBounds = Rect16{0, 0, kPanelBitmapWidth - 1, kPanelBitmapHeight - 1};
        atexit(FinishInfoBarBitmapRectangleLifetime);
    }

    CMemoryDC destination(bitmap);
    if (!visible || !g_infoBarManager)
    {
        return;
    }

    if (g_infoBarManager->backgroundImage && !empty)
    {
        DrawCategoryImage(bitmap, g_infoBarManager->backgroundImage, category, portrait);
    }
    else if (g_infoBarManager->emptyPanelImage)
    {
        g_infoBarManager->emptyPanelImage->ForwardDrawToTarget(&destination, 0, 0, kEntireBitmapExtent,
                                                               kEntireBitmapExtent, 0, 0, kNoTransparentColor, 0);
    }

    CFont* font = g_infoBarManager->font;
    if (displayCount < 0 || !font)
    {
        return;
    }
    char countText[16];
    sprintf(countText, "%d", displayCount);
    int textWidth = MeasureTextWidth(font, countText, -1);
    ListFontMetrics metrics;
    int textY = kCountTextBottom - static_cast<int>(font->GetListMetrics(&metrics)->height);
    DrawText(reinterpret_cast<int>(&destination), font, (kPanelBitmapWidth - textWidth) / 2, textY, countText, -1,
             kCountTextColor);
}

void FinishInfoBarBitmapRectangleLifetime()
{
}

void InfoBarPanel::Draw(void* target, int flags)
{
    if (!(g_infoBarIndicatorRectangleInitializationFlags & 1))
    {
        g_infoBarIndicatorRectangleInitializationFlags |= 1;
        g_infoBarLowerBarBounds = Rect16{2, 56, 49, 58};
        atexit(FinishInfoBarLowerIndicatorRectangleLifetime);
    }
    if (!(g_infoBarIndicatorRectangleInitializationFlags & 2))
    {
        g_infoBarIndicatorRectangleInitializationFlags |= 2;
        g_infoBarUpperBarBounds = Rect16{2, 53, 49, 55};
        atexit(ReturnWithoutChangingCallerState);
    }
    const Rect16& lowerBarBounds = g_infoBarLowerBarBounds;
    const Rect16& upperBarBounds = g_infoBarUpperBarBounds;
    RefreshSelection(1);
    if (!bitmap || !visible)
    {
        return;
    }

    CDC* renderer = static_cast<CDC*>(target);
    renderer->DrawBitmapRegion(bitmap, static_cast<unsigned short>(x), static_cast<unsigned short>(y),
                               kEntireBitmapExtent, kEntireBitmapExtent, 0, 0, kNoTransparentColor, 0);
    SharedBitmap* frame = selected ? g_infoBarManager->selectedFrame : g_infoBarManager->normalFrame;
    if (frame)
    {
        frame->ForwardDrawToTarget(renderer, static_cast<short>(x), static_cast<short>(y),
                                   kFrameCopyExtent, kFrameCopyExtent, 0, 0, kFrameTransparentColor, 0);
    }
    DrawInfoBarRatio(*renderer, static_cast<short>(x), static_cast<short>(y), lowerBarBounds, primaryHealthRatio);
    DrawInfoBarRatio(*renderer, static_cast<short>(x), static_cast<short>(y), upperBarBounds, secondaryHealthRatio);
}

void ReturnWithoutChangingCallerState()
{
}

void FinishInfoBarLowerIndicatorRectangleLifetime()
{
}

__declspec(noinline) InfoBarManager::InfoBarManager(CFont* context)
    : font(context), backgroundImage(nullptr), normalFrame(nullptr), selectedFrame(nullptr),
      emptyPanelImage(nullptr), failedPanelIndex(0)
{
    ReloadImages();
    ApplicationCallbackEvent event = {};
    event.category = InfoBarUpdateCategory;
    event.target = this;
    event.targetTag = CallbackTargetTag;
    event.deadline = g_keyboardInput->GetEventStamp() + InitialInfoBarUpdateDelay;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
}

int InfoBarManager::HandleEvent(void* event)
{
    ApplicationCallbackEvent* updateEvent = static_cast<ApplicationCallbackEvent*>(event);
    if (updateEvent->category != InfoBarUpdateCategory)
    {
        return 0;
    }
    RefreshInfoBarPanelViews(this);
    updateEvent->deadline = g_keyboardInput->GetEventStamp() + InfoBarUpdateInterval;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(updateEvent);
    return 0;
}

void InfoBarManager::RefreshPanels()
{
    RefreshInfoBarPanelViews(this);
}

void InfoBarManager::ReloadImages()
{
    if (backgroundImage)
    {
        delete backgroundImage;
        backgroundImage = nullptr;
    }
    ReleaseSharedBitmap(normalFrame);
    ReleaseSharedBitmap(selectedFrame);
    ReleaseSharedBitmap(emptyPanelImage);
    LoadRLEImage("gameres/infobar/common/back.rle", &backgroundImage);
    if (g_game && g_game->currentPlayer)
    {
        const char* selectedFrameFilename;
        switch (g_game->currentPlayer->race)
        {
        case RomanFaction:
            normalFrame = AcquireSharedBitmap("gameres/infobar/rome/qi_frame1.hi.bmp", nullptr);
            selectedFrameFilename = "gameres/infobar/rome/qi_frame2.hi.bmp";
            break;
        case CarthaginianFaction:
            normalFrame = AcquireSharedBitmap("gameres/infobar/carthage/qi_frame1.hi.bmp", nullptr);
            selectedFrameFilename = "gameres/infobar/carthage/qi_frame2.hi.bmp";
            break;
        case IberianFaction:
            normalFrame = AcquireSharedBitmap("gameres/infobar/iberia/qi_frame1.hi.bmp", nullptr);
            selectedFrameFilename = "gameres/infobar/iberia/qi_frame2.hi.bmp";
            break;
        default:
            normalFrame = AcquireSharedBitmap("gameres/infobar/gaul/qi_frame1.hi.bmp", nullptr);
            selectedFrameFilename = "gameres/infobar/gaul/qi_frame2.hi.bmp";
            break;
        }
        selectedFrame = AcquireSharedBitmap(selectedFrameFilename, nullptr);
    }
    emptyPanelImage = AcquireSharedBitmap("gameres/infobar/common/qi_empty.hi.bmp", nullptr);
    if (g_infoBarManager)
    {
        for (int panelIndex = 0; panelIndex < 5; ++panelIndex)
        {
            InfoBarPanel* panel = g_infoBarManager->panels[panelIndex];
            if (panel)
            {
                panel->RefreshSelection(0);
            }
        }
    }
}

bool InfoBarManager::DispatchPanelMouseEvent(int message, int* eventArgument)
{
    Point16* mouse = reinterpret_cast<Point16*>(eventArgument);
    failedPanelIndex = 0;
    for (unsigned int index = 0; index < InfoBarPanelCount; ++index)
    {
        InfoBarPanel* panel = panels[index];
        if (!panel)
        {
            continue;
        }
        if (!panel->HandleMouseEvent(message, mouse))
        {
            failedMousePosition = *mouse;
            failedPanelIndex = index + 1;
            g_userInput->SetCatapultPlacementPreviewEnabled(1);
            return false;
        }
        g_userInput->SetCatapultPlacementPreviewEnabled(0);
    }
    return true;
}

void CreateInfoBarManager(CFont* context)
{
    if (g_infoBarManager)
    {
        return;
    }
    g_infoBarManager = new InfoBarManager(context);
    for (unsigned int index = 0; index < InfoBarPanelCount; ++index)
    {
        g_infoBarManager->panels[index] = new InfoBarPanel(index);
    }
}

void DestroyInfoBarManager()
{
    if (g_infoBarManager)
    {
        delete g_infoBarManager;
        g_infoBarManager = nullptr;
    }
}

InfoBarManager* GetInfoBarManager()
{
    return g_infoBarManager;
}

void InfoBarManager::RefreshSelectedPanelTooltip()
{
    if (failedPanelIndex == 0 || failedPanelIndex >= 5)
    {
        return;
    }
    InfoBarPanel* panel = panels[failedPanelIndex - 1];
    if (panel)
    {
        panel->UpdateTooltip(&failedMousePosition);
    }
}
