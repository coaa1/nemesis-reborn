#include "ui/QueuedActionControl.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptArguments.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "game/SimulationCommand.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/HandleObject.h"
#include "ui/Control.h"
#include "ui/HelpViewer.h"
#include "ui/InterfaceWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/SelectionRequirement.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum RectangleEdge
{
    LeftEdge,
    TopEdge,
    RightEdge,
    BottomEdge
};

const unsigned int QueueRefreshDelay = 2;
const unsigned int AlwaysVisible = 0x80000000;
const unsigned int BuildingObjectFlag = 0x800000;
const unsigned int NoProgress = 0xffffffff;

bool IsQueueVisible(unsigned int requiredDiplomacy)
{
    CVXScriptObj* selection = g_userInput->GetFirstSelectedObject();
    if (selection && (selection->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & requiredDiplomacy))
        return true;
    if (requiredDiplomacy & AlwaysVisible)
        return true;
    if (!selection || !(selection->dwFlags & BuildingObjectFlag))
        return false;

    const CVXBuilding* building = selection->AsBuilding();
    const auto* settlement = static_cast<const CVXSettlement*>(ResolveHandle(building->settlementId));
    return !settlement->canBeCaptured;
}

enum QueueItemEvent
{
    ActivateQueueItem = 0,
    CancelQueueItemsFromHere = 1,
    ShiftActivateQueueItem = 3,
    AltActivateQueueItem = 4,
    HoverQueueItem = 6,
    ShowQueueItemHelp = 7,
    DoubleClickQueueItem = 8
};

enum QueueInputMessage
{
    QueueMouseEnter = 1,
    QueueMouseLeave = 2,
    QueueLeftButtonDown = 0x111,
    QueueLeftButtonUp = 0x112,
    QueueLeftButtonDoubleClick = 0x113,
    QueueRightButtonDown = 0x121,
    QueueRightButtonUp = 0x122
};

const int NoQueueItem = -1;
const unsigned int AnySelectionAllowed = 0x80000000u;
const unsigned int QueueSelectionFlag = 0x100;
const unsigned int QueueRefreshNotification = 0x17050001;
const unsigned int QueueResetNotification = 0x17050002;
const unsigned int IndefiniteProgressEnd = 0x0fffffff;
const unsigned int HiddenProgress = 0xffffffffu;
const int QueueActionsEnabledPlayerState = 1;
const int QueueEnabledBuildingState = 3;
const unsigned int QueueFramePlayerArgument = 0;

#pragma pack(push, 1)
struct QueueFrameOptions
{
    TaggedArgumentList arguments;
    unsigned char flags;
    unsigned char opacity;
    unsigned int renderingParameter;
};
#pragma pack(pop)

CVXScriptObj* GetSelectedQueueScript()
{
    CObject* selected = g_userInput->GetFirstSelectedObject();
    return selected ? static_cast<CVXScriptObj*>(selected->CastTo(g_scriptObjClassName)) : nullptr;
}

const unsigned char OpaqueQueueFrameOpacity = 100;

#pragma pack(push, 1)
struct QueueSelectionFrameOptions
{
    TaggedArgumentList arguments;
    unsigned char flags;
    unsigned char opacity;
    unsigned int renderingParameter;
};
#pragma pack(pop)

DisplaySettings MakeDefaultSelectionDisplaySettings()
    {
        const SelectionRequirement requirement;
        DisplaySettings settings;
        settings.flags = requirement.selectionMask;
        settings.value = requirement.selectionMaskIndex;
        settings.categoryMask = requirement.requiredSelectionFlags;
        return settings;
    }

constexpr unsigned int InitialControlFlags = 2;

#pragma pack(push, 1)
struct SelectionQueueDrawOptions
    {
        TaggedArgumentList arguments;
        unsigned char firstOption;
        unsigned char percentageOption;
        unsigned int finalOption;
    };
#pragma pack(pop)

constexpr unsigned int kCreateChildrenEvent = 0x02dfbdfb;
constexpr unsigned int kFirstLayoutUpdateEvent = 0x17050001;
constexpr unsigned int kLastLayoutUpdateEvent = 0x17050002;
constexpr unsigned int kChildControlNotification = 0x02867354;
constexpr unsigned int kFlagUpdateArgument = 0x100;
constexpr unsigned int kFlagsToSetAfterCreation = 2;
constexpr unsigned int kFlagsToClearAfterCreation = 1;
constexpr int kChildNotificationMode = -1;

QueuedActionControl* QueueControlFromNotification(unsigned int notificationResult)
{
    return reinterpret_cast<QueuedActionControl*>(notificationResult);
}

bool EqualControlBounds(const short (&left)[4], const short (&right)[4])
{
    return left[0] == right[0] && left[1] == right[1] &&
           left[2] == right[2] && left[3] == right[3];
}

enum RectangleCoordinate
{
    RectangleLeft,
    RectangleTop,
    RectangleRight,
    RectangleBottom
};

constexpr unsigned int MinimumReusableQueueSize = 2;
}

void SelectionBoundActionControl::CancelSelectedObjectQueuedAction(unsigned int index)
{
    CObject* selected = g_userInput->GetFirstSelectedObject();
    CVXScriptObj* source = selected
        ? static_cast<CVXScriptObj*>(selected->CastTo(g_scriptObjClassName)) : nullptr;

    CVXCmdCancelCmd* command = new CVXCmdCancelCmd;
    command->Submit(g_game->currentPlayer);
    command->target = source->Handle;
    command->cmdid = GetItem(index)->commandId;
    g_game->EnqueueLocalCommand(command);

    RemoveItem(index);
    nextRefreshFrame = g_game->interfaceFrame + QueueRefreshDelay;
}

void SelectionBoundActionControl::HandleItemEvent(unsigned int index, unsigned int event)
{
    if (event == HoverQueueItem || HasEnabledGameSettingsFlag() ||
        g_game->currentPlayer->status != QueueActionsEnabledPlayerState)
    {
        return;
    }

    CVXScriptObj* script = GetSelectedQueueScript();
    if (!script || index >= items.size())
    {
        return;
    }

    stl::string state(script->method);
    if (state == "idle" || state == "broken")
    {
        return;
    }

    if (event == ShowQueueItemHelp)
    {
        CommandDefinition* command = GetItem(index)->command;
        CObject* owner = parent;
        CVXInterfaceWnd* interfaceWindow =
            owner ? static_cast<CVXInterfaceWnd*>(owner->CastTo(g_cvxInterfaceWndClassName)) : nullptr;
        if (!interfaceWindow || !interfaceWindow->IsInputIdle())
        {
            return;
        }

        if (!command->helpKey.empty())
        {
            ShowHelp(command->helpKey.c_str(), nullptr);
            return;
        }

        stl::string helpKey;
        const char* configuredHelp = g_gameplayConfiguration->GetString("GamePlay", "UpperInterfaceHelp");
        if (configuredHelp)
        {
            helpKey = configuredHelp;
            ShowHelp(helpKey.c_str(), nullptr);
        }
        else
        {
            helpKey.clear();
        }
        return;
    }

    if (event == CancelQueueItemsFromHere)
    {
        for (int itemIndex = static_cast<int>(items.size()) - 1; itemIndex >= static_cast<int>(index); --itemIndex)
        {
            CancelSelectedObjectQueuedAction(itemIndex);
        }
        return;
    }

    CancelSelectedObjectQueuedAction(index);
}

SelectionBoundActionControl::SelectionBoundActionControl(CWindow* parent)
    : QueuedActionControl(parent), selectionImage(nullptr), nextRefreshFrame(0)
{
}

int SelectionBoundActionControl::HandleEvent(void* event)
{
    CVXScriptObj* script = GetSelectedQueueScript();
    int changed = 0;
    if (!script)
    {
        items.clear();
        return CUIControl::HandleEvent(event);
    }

    unsigned int notification = static_cast<WindowEvent*>(event)->notificationCode;
    if (notification != QueueRefreshNotification && notification != QueueResetNotification)
    {
        return CUIControl::HandleEvent(event);
    }
    if (notification == QueueResetNotification)
    {
        nextRefreshFrame = 0;
    }
    if (nextRefreshFrame > g_game->interfaceFrame)
    {
        return CUIControl::HandleEvent(event);
    }

    changed = 1;
    items.clear();
    if (selectionRequirement.MatchesSelection() ||
        ((script->dwFlags & BuildingObjectFlag) &&
         static_cast<CVXBuilding*>(script)->buildingState == QueueEnabledBuildingState))
    {
        ModifyFlags(0, QueueSelectionFlag, 0);
        UpdateCommandQueue(script, queueOverlay, &changed);
        unsigned int time = g_game->commandTime;
        if (!items.empty())
        {
            QueueDisplayItem* item = GetItem(0);
            unsigned int previousProgress = item->progressValue;
            item->icon = firstItemOverlay;
            unsigned int endTime = script->progressfinishtime;
            if (endTime == IndefiniteProgressEnd || endTime <= script->progressstarttime)
            {
                item->progressValue = HiddenProgress;
            }
            else
            {
                item->progressValue = ((time - script->progressstarttime) * itemWidth) /
                                      (endTime - script->progressstarttime);
            }
            item->progressMaximum = itemWidth;
            if (previousProgress != item->progressValue)
            {
                changed = 1;
            }
        }
    }
    else
    {
        ModifyFlags(QueueSelectionFlag, 0, 1);
    }

    if (changed)
    {
        Invalidate(nullptr, 1);
    }
    return CUIControl::HandleEvent(event);
}

void SelectionBoundActionControl::DrawItem(void* renderer, const QueueDisplayItem* item, int x)
{
    CVXScriptObj* script = GetSelectedQueueScript();
    if (selectionImage && script)
    {
        QueueSelectionFrameOptions options = {};
        options.opacity = OpaqueQueueFrameOpacity;
        options.arguments.Append(QueueFramePlayerArgument, script->player->playerIndex + 1);
        selectionImage->DrawWithOptions(renderer, x, 0, &options);
    }
    QueuedActionControl::DrawItem(renderer, item, x);
}

SelectionSplitActionControl::SelectionSplitActionControl(CWindow* parent)
    : CUIControl(parent, nullptr, InitialControlFlags, 0, 0, nullptr),
      displaySettings(MakeDefaultSelectionDisplaySettings()),
      firstQueue(nullptr),
      secondQueue(nullptr)
{
}

int SelectionSplitActionControl::HandleEvent(void* event)
{
    const unsigned int code = static_cast<const WindowEvent*>(event)->notificationCode;
    if (code == kCreateChildrenEvent)
    {
        firstQueue = QueueControlFromNotification(
            NotifyControl(firstControlId, kChildControlNotification, 0, 0, kChildNotificationMode));
        secondQueue = QueueControlFromNotification(
            NotifyControl(secondControlId, kChildControlNotification, 0, 0, kChildNotificationMode));
        ModifyFlags(kFlagUpdateArgument, kFlagsToSetAfterCreation, kFlagsToClearAfterCreation);
    }
    else if (code < kFirstLayoutUpdateEvent || code > kLastLayoutUpdateEvent)
    {
        return CUIControl::HandleEvent(event);
    }

    if (!reinterpret_cast<SelectionRequirement&>(displaySettings).MatchesSelection())
    {
        QueuedActionControl* first = firstQueue;
        if (!EqualControlBounds(bounds, first->bounds))
        {
            first->SetBounds(bounds, 1, 0);
        }

        QueuedActionControl* second = secondQueue;
        if (!EqualControlBounds(bounds, second->bounds))
        {
            second->SetBounds(bounds, 1, 0);
        }
        return CUIControl::HandleEvent(event);
    }

    if (!firstQueue->GetItemCount())
    {
        Rect16 childBounds;
        childBounds.left = childBounds.right = bounds[0];
        childBounds.top = childBounds.bottom = bounds[1];
        QueuedActionControl* first = firstQueue;
        first->SetBounds(&childBounds, 1, 0);
        QueuedActionControl* second = secondQueue;
        second->SetBounds(bounds, 1, 0);
        return CUIControl::HandleEvent(event);
    }

    unsigned int totalCount = firstQueue->GetItemCount();
    totalCount += secondQueue->GetItemCount();
    if (!totalCount)
    {
        return CUIControl::HandleEvent(event);
    }

    int gap;
    unsigned int step;
    unsigned int remainder;
    QueuedActionControl* first = firstQueue;
    CalculateItemRowLayout(bounds, totalCount, first->itemWidth, first->minimumGap, first->maximumGap,
                           &gap, &step, &remainder);

    first = firstQueue;
    unsigned int splitOffset = (static_cast<unsigned int>(first->GetItemCount() - 1) * remainder) /
                               (totalCount - 1);
    splitOffset += static_cast<unsigned int>(firstQueue->GetItemCount() - 1) * step;
    splitOffset += first->itemWidth;

    Rect16 childBounds;
    childBounds.top = bounds[1];
    childBounds.bottom = bounds[3];
    childBounds.left = bounds[0];
    childBounds.right = static_cast<short>(static_cast<unsigned short>(bounds[0]) + splitOffset);
    first->SetBounds(&childBounds, 1, 0);

    QueuedActionControl* second = secondQueue;
    childBounds.top = bounds[1];
    childBounds.bottom = bounds[3];
    childBounds.left = static_cast<short>(static_cast<unsigned short>(bounds[0]) -
        static_cast<unsigned short>(second->itemWidth) + step + splitOffset);
    childBounds.right = bounds[2];
    second->SetBounds(&childBounds, 1, 0);
    return CUIControl::HandleEvent(event);
}

QueuedActionControl::QueuedActionControl(CWindow* parent)
    : CUIControl(parent, nullptr, 2, 0, 0, nullptr),
      itemSequence(0), countTextColor(0), displayState(0)
{
}

int QueuedActionControl::HitTestItem(const Point16* point)
{
    int index = -1;
    if (point->y > static_cast<short>(bounds[RectangleTop] + iconYOffset) &&
        point->y < static_cast<short>(bounds[RectangleTop] + iconYOffset + hitHeight))
    {
        const unsigned int count = items.size();
        int gap;
        unsigned int step = 0;
        unsigned int remainder = 0;
        CalculateItemRowLayout(bounds, count, itemWidth, minimumGap, maximumGap, &gap, &step, &remainder);
        const int relativeX = point->x - bounds[RectangleLeft];
        if (static_cast<int>(static_cast<unsigned int>(relativeX) - static_cast<unsigned int>(gap)) < itemWidth)
        {
            index = 0;
        }
        else if (count > 1)
        {
            const unsigned int intervals = count - 1;
            const unsigned int distance = static_cast<unsigned int>(relativeX) -
                static_cast<unsigned int>(itemWidth) - static_cast<unsigned int>(gap);
            index = static_cast<int>(distance * intervals / (intervals * step + remainder) + 1);
        }
    }

    const int count = items.size();
    return index >= count || index < 0 ? -1 : index;
}

int QueuedActionControl::UpdateCommandQueue(CVXScriptObj* source, CBitmap* overlay, int* changed)
{
    unsigned int desired = 0;
    if (source->GetCommand(0)->method != "idle" && source->GetCommand(0)->method != "broken")
        desired = source->GetCommandCount();

    unsigned int count = items.size();
    if (desired < count || desired < MinimumReusableQueueSize)
    {
        items.clear();
        count = 0;
        *changed = 1;
    }

    if (desired == count && *changed == 0)
        return *changed;

    const int additional = static_cast<int>(desired - count);
    for (int added = 0; added < additional; ++added, ++count)
    {
        if (!source->GetCommand(count)->command)
        {
            items.clear();
            return 1;
        }

        CommandDefinition* definition = source->GetCommand(count)->command;
        QueueDisplayItem item;
        item.icon = definition->queueIcon;
        item.iconColorKeyEnabled = definition->queueIconColorKeyEnabled;
        item.overlayBitmap = overlay;
        item.overlayParameter = 0;
        item.progressValue = NoProgress;
        item.progressMaximum = NoProgress;
        item.displayCount = -1;
        item.command = definition;
        item.commandId = source->GetCommand(count)->id;
        item.additionalDisplayValues[0] = -1;
        item.additionalDisplayValues[1] = -1;
        items.push_back(item);
    }

    *changed = 1;
    return *changed;
}

void CalculateItemRowLayout(const short* bounds, unsigned int count, int itemWidth,
    int minimumGap, int maximumGap, int* gap, unsigned int* step, unsigned int* remainder)
{
    int calculatedGap = 1;
    if (count > 1)
    {
        const int width = static_cast<short>(bounds[RectangleRight] - bounds[RectangleLeft] + 1);
        const int unusedWidth = static_cast<int>(static_cast<unsigned int>(width) -
            count * static_cast<unsigned int>(itemWidth));
        calculatedGap = unusedWidth / static_cast<int>(count - 1);
    }

    *gap = calculatedGap;
    if (calculatedGap > maximumGap)
        *gap = maximumGap;
    else if (calculatedGap < minimumGap)
        *gap = minimumGap;

    if (count > 1)
    {
        *step = (static_cast<unsigned int>(static_cast<int>(static_cast<short>(bounds[RectangleRight] - bounds[RectangleLeft] + 1))) -
            static_cast<unsigned int>(itemWidth)) / (count - 1);
        *remainder = (static_cast<unsigned int>(static_cast<int>(static_cast<short>(bounds[RectangleRight] - bounds[RectangleLeft] + 1))) -
            static_cast<unsigned int>(itemWidth)) % (count - 1);
    }

    const int maximumStep = static_cast<int>(static_cast<unsigned int>(*gap) +
        static_cast<unsigned int>(itemWidth));
    if (static_cast<int>(*step) > maximumStep)
    {
        *step = maximumStep;
        *remainder = 0;
    }
}

void QueuedActionControl::Draw(void* renderer, Rect16* drawBounds)
{
    if (!IsQueueVisible(selectionFlags))
        return;

    const unsigned int count = items.size();
    if (count == 0)
        return;

    int gap;
    unsigned int step;
    unsigned int remainder;
    CalculateItemRowLayout(bounds, count, itemWidth, minimumGap, maximumGap, &gap, &step, &remainder);

    CDC* context = static_cast<CDC*>(renderer);
    auto item = items.begin();
    const short firstRight = static_cast<short>(bounds[LeftEdge] + itemWidth);
    Rect16 clip = {bounds[LeftEdge], bounds[TopEdge], firstRight, bounds[BottomEdge]};
    context->SetClipRect(&clip);
    DrawItem(renderer, &*item, bounds[LeftEdge]);

    // The pixels left over by the division are spread over the row, one extra pixel at a time.
    const int gapCount = count - 1;
    int extraPixel = 0;
    int accumulatedRemainder = 0;
    clip.left = static_cast<short>(bounds[LeftEdge] + itemWidth + gap);
    clip.right = static_cast<short>(bounds[LeftEdge] + itemWidth + step);
    clip.top = bounds[TopEdge];
    clip.bottom = bounds[BottomEdge];
    for (unsigned int index = 1; index < count; ++index)
    {
        ++item;
        context->SetClipRect(&clip);
        DrawItem(renderer, &*item, clip.right - itemWidth);

        clip.left = static_cast<short>(clip.left + step + extraPixel);
        clip.right = static_cast<short>(clip.right + step);
        accumulatedRemainder += remainder;
        extraPixel = 0;
        if (accumulatedRemainder > gapCount)
        {
            accumulatedRemainder -= gapCount;
            ++clip.right;
            extraPixel = 1;
        }
    }
}

void QueuedActionControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const unsigned int interactionFlags = selectionFlags;
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if ((!selected ||
         !(selected->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & interactionFlags)) &&
        !(interactionFlags & AnySelectionAllowed))
    {
        if (!selected || !(selected->dwFlags & BuildingObjectFlag))
        {
            CUIControl::HandleInputMessage(message, argument);
            return;
        }

        CVXBuilding* building = static_cast<CVXBuilding*>(selected);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (settlement->canBeCaptured)
        {
            CUIControl::HandleInputMessage(message, argument);
            return;
        }
    }

    int itemIndex = HitTestItem(reinterpret_cast<const Point16*>(argument));
    if (hoveredItemIndex != itemIndex)
    {
        hoveredItemIndex = itemIndex;
        HandleItemEvent(itemIndex, HoverQueueItem);
    }

    switch (message)
    {
    case QueueMouseEnter:
        hoveredItemIndex = itemIndex;
        HandleItemEvent(itemIndex, HoverQueueItem);
        break;
    case QueueMouseLeave:
        hoveredItemIndex = NoQueueItem;
        HandleItemEvent(NoQueueItem, HoverQueueItem);
        break;
    case QueueLeftButtonDown:
    case QueueRightButtonDown:
        pressedItemIndex = itemIndex;
        desktop->SetMouseCapture(this);
        break;
    case QueueLeftButtonUp:
        if (pressedItemIndex == itemIndex && itemIndex != NoQueueItem)
        {
            unsigned int itemEvent = ActivateQueueItem;
            if (g_keyboardInput->IsKeyDown(VK_SHIFT))
            {
                itemEvent = ShiftActivateQueueItem;
            }
            else if (g_keyboardInput->IsKeyDown(VK_CONTROL))
            {
                itemEvent = CancelQueueItemsFromHere;
            }
            else if (g_keyboardInput->IsKeyDown(VK_MENU))
            {
                itemEvent = AltActivateQueueItem;
            }
            HandleItemEvent(itemIndex, itemEvent);
        }
        desktop->SetMouseCapture(nullptr);
        pressedItemIndex = NoQueueItem;
        break;
    case QueueRightButtonUp:
        if (pressedItemIndex == itemIndex && itemIndex != NoQueueItem)
        {
            HandleItemEvent(itemIndex, ShowQueueItemHelp);
        }
        desktop->SetMouseCapture(nullptr);
        pressedItemIndex = NoQueueItem;
        break;
    case QueueLeftButtonDoubleClick:
        if (itemIndex != NoQueueItem)
        {
            HandleItemEvent(itemIndex, DoubleClickQueueItem);
        }
        break;
    }

    CUIControl::HandleInputMessage(message, argument);
}

unsigned int QueuedActionControl::AppendSelectionQueueItem(const QueueDisplayItem* item)
{
    items.push_back(*item);
    return ++itemSequence;
}

void QueuedActionControl::RemoveItem(int index)
{
    auto item = items.begin();
    for (int remaining = index; remaining > 0; --remaining)
    {
        ++item;
    }
    items.erase(item);
    --itemSequence;
}

int QueuedActionControl::GetItemCount()
{
    return static_cast<int>(items.size());
}

QueueDisplayItem* QueuedActionControl::GetItem(int index)
{
    auto item = items.begin();
    for (int position = 0; item != items.end() && position < index; ++position)
    {
        ++item;
    }
    return &*item;
}
