#include "ui/Control.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "editor/SettlementProperties.h"
#include "engine/ScriptRegistry.h"
#include "graphics/MemoryDC.h"
#include "platform/OSWindow.h"
#include "resource/FileService.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"

namespace
{
constexpr unsigned int ForwardedMessageOffset = 0x8000;
constexpr unsigned int HitTestDisabled = 0x100;
constexpr unsigned int SingleItemPerLine = 0x10000;
constexpr unsigned int HorizontalItemLines = 0x20000;
constexpr unsigned int MultipleVisibleLines = 0x80000;
constexpr unsigned int PageAdjustedScrollRange = 0x280000;
constexpr unsigned int NoItem = ~0u;
constexpr int ImmediateNotification = -1;
constexpr unsigned int QueryControlEvent = 0x02867354;
constexpr unsigned int ParentBoundsChangedEvent = 0x02dfbdfa;
constexpr unsigned int SaveLayoutEvent = 0x02dfbdfb;
constexpr unsigned int RefreshLayoutEvent = 0x02dfbdfc;
constexpr short DefaultItemSpacing = 2;

#pragma pack(push, 1)
struct ControlLayoutEvent
{
    unsigned short sourceKind;
    CWindow* recipient;
    unsigned short type;
    OSWindow* source;
    unsigned int notificationCode;
    const Rect16* newBounds;
    const Rect16* oldBounds;
    unsigned int firstStamp;
    unsigned int secondStamp;
    unsigned int sequence;
};
#pragma pack(pop)

Rect16 ReadWindowBounds(const short (&coordinates)[4])
{
    return {coordinates[0], coordinates[1], coordinates[2], coordinates[3]};
}

short CountItemsAlongAxis(short firstEdge, short lastEdge, int spacing)
{
    const short extent = static_cast<short>(lastEdge - firstEdge);
    return static_cast<short>(static_cast<short>(extent + 1) / spacing);
}

constexpr unsigned int SkipBackground = 0x1;
constexpr unsigned int BackgroundColorDirty = 0x10;
constexpr unsigned int SelectedIndexChanged = 12;
constexpr unsigned int HoveredIndexChanged = 13;
constexpr unsigned int ItemSelectionChanged = 14;
constexpr int InitialNearestDistance = 32000;

enum RectangleCoordinate
{
    Left = 0,
    Top = 1,
    Right = 2,
    Bottom = 3
};

int EdgeDistance(short edge, short coordinate)
{
    const int distance = static_cast<short>(edge - coordinate);
    return distance < 0 ? -distance : distance;
}

constexpr unsigned int ListFlowsVertically = 0x20000;
constexpr unsigned int ScrollByVisiblePage = 0x80000;
constexpr unsigned int StretchItemsToLine = 0x100000;
constexpr unsigned int AdjustScrollRangeForPage = 0x280000;
constexpr unsigned int AllowPartialLastLine = 0x400000;
constexpr unsigned int FirstVisibleItemChanged = 11;
}

const char* CUIControl::GetClassName()
{
    return g_uiControlClassName;
}

void* CUIControl::CastTo(const char* className)
{
    if (className == g_uiControlClassName)
        return this;
    return CWindow::CastTo(className);
}

CUIControl::CUIControl(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags,
                      int id, unsigned long notificationTargetId, void (__cdecl *cleanup)(CUIControl*))
    : CWindow(parentWindow, initialBounds, initialFlags),
      controlId(id),
      targetId(notificationTargetId),
      userData(0),
      leftResizeWeight(0),
      widthResizeWeight(0),
      rightResizeWeight(1),
      topResizeWeight(0),
      heightResizeWeight(0),
      bottomResizeWeight(1),
      layoutReferenceBounds(ReadWindowBounds(bounds)),
      cleanupCallback(cleanup),
      text(nullptr)
{
}

CUIControl::~CUIControl()
{
    if (text)
        GetMemoryPool()->Free(text);
    if (cleanupCallback)
        cleanupCallback(this);
}

unsigned int CUIControl::NotifyControl(int targetControlId, unsigned int notification, unsigned int firstNotificationParameter,
                                     unsigned int secondNotificationParameter, int notificationDelay)
{
    if (g_propertyDialogUpdateInProgress && notificationDelay != ImmediateNotification)
        return 0;

    CWindow* target = nullptr;
    if (targetControlId)
    {
        target = FindChildById(targetControlId);
        if (!target)
            target = parent->FindChildById(targetControlId);
    }
    if (!target)
        target = parent;

    if (notificationDelay == ImmediateNotification)
        return SubmitTimedEvent(reinterpret_cast<unsigned int>(target), notification, firstNotificationParameter, secondNotificationParameter, 0);

    PostNotification(reinterpret_cast<unsigned int>(target), notification, firstNotificationParameter, secondNotificationParameter, notificationDelay);
    return 0;
}

void CUIControl::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (parent)
        parent->HandleKeyEvent(message + ForwardedMessageOffset, key, keyData);
}

void CUIControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (parent)
        parent->HandleInputMessage(message + ForwardedMessageOffset, argument);
}

int CUIControl::HandleEvent(void* event)
{
    ControlLayoutEvent& message = *static_cast<ControlLayoutEvent*>(event);
    const unsigned int kind = message.notificationCode;
    if (kind == QueryControlEvent)
        return reinterpret_cast<int>(this);

    if (kind == ParentBoundsChangedEvent)
    {
        const Rect16& newBounds = *message.newBounds;
        const Rect16& oldBounds = *message.oldBounds;
        const int horizontalTotal = static_cast<short>(leftResizeWeight + widthResizeWeight + rightResizeWeight);
        const int verticalTotal = static_cast<short>(topResizeWeight + heightResizeWeight + bottomResizeWeight);
        Rect16 resizedBounds = layoutReferenceBounds;
        const int widthChange = static_cast<short>(
            newBounds.right - oldBounds.right - newBounds.left + oldBounds.left);
        const int heightChange = static_cast<short>(
            newBounds.bottom - oldBounds.bottom - newBounds.top + oldBounds.top);
        const int topChange = topResizeWeight * heightChange / verticalTotal - oldBounds.top + newBounds.top;
        const int leftChange = leftResizeWeight * widthChange / horizontalTotal - oldBounds.left + newBounds.left;
        resizedBounds.top = static_cast<short>(resizedBounds.top + topChange);
        resizedBounds.bottom = static_cast<short>(resizedBounds.bottom + topChange);
        resizedBounds.left = static_cast<short>(resizedBounds.left + leftChange);
        resizedBounds.right = static_cast<short>(resizedBounds.right + leftChange);
        resizedBounds.right = static_cast<short>(
            resizedBounds.right + widthResizeWeight * widthChange / horizontalTotal);
        resizedBounds.bottom = static_cast<short>(
            resizedBounds.bottom + heightResizeWeight * heightChange / verticalTotal);
        SetBounds(&resizedBounds, 0, 1);
        return 1;
    }

    if (kind == SaveLayoutEvent || kind == RefreshLayoutEvent)
    {
        ControlLayoutEvent copy = message;
        for (CWindow* child = lastChild; child; child = child->previousSibling)
        {
            // Recipients observe the copy made before the source is updated.
            message.recipient = child;
            child->HandleEvent(&copy);
        }
        layoutReferenceBounds = ReadWindowBounds(bounds);
        return 0;
    }

    if (parent)
    {
        message.notificationCode = kind + ForwardedMessageOffset;
        parent->HandleEvent(&message);
    }
    return 0;
}

unsigned int CUIControl::GetId()
{
    return controlId;
}

int CUIControl::HitTest(const void* point)
{
    if (HasFlags(HitTestDisabled))
        return 0;
    return CWindow::HitTest(point);
}

const char* CUIControl::GetText(int unused)
{
    return text;
}

void CUIControl::SetText(const char* newText)
{
    const unsigned int size = static_cast<unsigned int>(StringLength(newText)) + 1;
    if (text)
        GetMemoryPool()->Free(text);
    text = static_cast<char*>(GetMemoryPool()->Allocate(size));
    CopyMemory(text, newText, size);
}

SelectableListControl::SelectableListControl(
    CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id,
    unsigned long notificationTargetId, int scrollControlId, unsigned short firstExtent, unsigned short secondExtent)
    : CUIControl(parentWindow, initialBounds, initialFlags, id, notificationTargetId, nullptr),
      itemCount(0),
      firstVisibleIndex(NoItem),
      visibleItemCount(0),
      selectedIndex(-1),
      hoveredIndex(-1),
      lastSelectedIndex(NoItem),
      scrollbarId(scrollControlId),
      itemWidth(static_cast<short>(firstExtent)),
      itemHeight(static_cast<short>(secondExtent)),
      horizontalItemSpacing(DefaultItemSpacing),
      verticalItemSpacing(DefaultItemSpacing),
      itemsPerLine(0),
      layoutState(0, 0),
      scrollbar(nullptr),
      visibleItemBounds(nullptr),
      visibleItemCapacity(0)
{
}

void SelectableListControl::SetItemCount(unsigned int count, unsigned int context)
{
    itemCount = count;
    if (HasFlags(SingleItemPerLine))
    {
        itemsPerLine = 1;
    }
    else
    {
        short perLine;
        if (HasFlags(HorizontalItemLines))
            perLine = CountItemsAlongAxis(bounds[0], bounds[2], horizontalItemSpacing + itemWidth);
        else
            perLine = CountItemsAlongAxis(bounds[1], bounds[3], verticalItemSpacing + itemHeight);
        itemsPerLine = perLine ? perLine : 1;
    }

    short visibleItems;
    if (HasFlags(MultipleVisibleLines))
    {
        short lines;
        if (!HasFlags(HorizontalItemLines))
            lines = CountItemsAlongAxis(bounds[0], bounds[2], horizontalItemSpacing + itemWidth);
        else
            lines = CountItemsAlongAxis(bounds[1], bounds[3], verticalItemSpacing + itemHeight);
        if (!lines)
            lines = 1;
        visibleItems = static_cast<short>(itemsPerLine * lines);
    }
    else
    {
        visibleItems = itemsPerLine;
    }

    if (scrollbar)
    {
        unsigned int lastItem;
        short perLine;
        if (HasFlags(PageAdjustedScrollRange))
        {
            perLine = itemsPerLine;
            const unsigned int remainder = perLine == 1
                ? 0u : itemCount % static_cast<unsigned int>(perLine) + 1u;
            lastItem = remainder - static_cast<int>(visibleItems) + itemCount;
        }
        else
        {
            perLine = itemsPerLine;
            lastItem = itemCount - 1u;
        }
        scrollbar->SetRange(0, static_cast<int>(lastItem), visibleItems, perLine, 1);
    }

    const unsigned int updatedCount = itemCount;
    const unsigned int previousFirstVisible = firstVisibleIndex;
    firstVisibleIndex = NoItem;
    if (static_cast<unsigned int>(hoveredIndex) >= updatedCount)
        hoveredIndex = -1;
    if (static_cast<unsigned int>(selectedIndex) >= updatedCount)
        selectedIndex = -1;
    if (lastSelectedIndex >= updatedCount)
        lastSelectedIndex = NoItem;
    SetFirstVisibleItem(previousFirstVisible, 1, context, 1);
}

void SelectableListControl::SetFlags(unsigned int newFlags, int redraw)
{
    CWindow::SetFlags(newFlags, redraw);
    SetItemCount(itemCount, redraw);
}

void SelectableListControl::Draw(void* renderer, Rect16* clip)
{
    CDC* context = static_cast<CDC*>(renderer);
    if (!HasFlags(SkipBackground))
    {
        if (flags & BackgroundColorDirty)
        {
            context->LocalToSurface(&layoutState, &backgroundColor);
            flags &= ~BackgroundColorDirty;
        }
        context->FillRect(bounds, backgroundColor);
    }
    context->OffsetOrigin(static_cast<unsigned short>(bounds[Left]), static_cast<unsigned short>(bounds[Top]));
    for (unsigned int index = 0; index < visibleItemCount; ++index)
    {
        Rect16 localClip = *clip;
        localClip.left = static_cast<short>(localClip.left - static_cast<unsigned short>(bounds[Left]));
        localClip.top = static_cast<short>(localClip.top - static_cast<unsigned short>(bounds[Top]));
        localClip.right = static_cast<short>(localClip.right - static_cast<unsigned short>(bounds[Left]));
        localClip.bottom = static_cast<short>(localClip.bottom - static_cast<unsigned short>(bounds[Top]));
        const Rect16& itemBounds = visibleItemBounds[index];
        localClip.left = stl::max(localClip.left, itemBounds.left);
        localClip.top = stl::max(localClip.top, itemBounds.top);
        localClip.right = stl::min(localClip.right, itemBounds.right);
        localClip.bottom = stl::min(localClip.bottom, itemBounds.bottom);
        context->SetClipRect(&localClip);
        DrawItem(firstVisibleIndex + index, context, &visibleItemBounds[index]);
    }
    context->SetClipRect(clip);
    context->OffsetOrigin(static_cast<unsigned short>(-bounds[Left]), static_cast<unsigned short>(-bounds[Top]));
}

void SelectableListControl::InvalidateItem(unsigned int index)
{
    Rect16 rectangle;
    if (index == NoItem)
        Invalidate(nullptr, 1);
    if (index >= firstVisibleIndex && index - firstVisibleIndex < visibleItemCount)
    {
        rectangle = visibleItemBounds[index - firstVisibleIndex];
        rectangle.left = static_cast<short>(rectangle.left + bounds[Left]);
        rectangle.top = static_cast<short>(rectangle.top + bounds[Top]);
        rectangle.right = static_cast<short>(rectangle.right + bounds[Left]);
        rectangle.bottom = static_cast<short>(rectangle.bottom + bounds[Top]);
    }
    else if (g_outOfBoundsError)
    {
        return;
    }
    Invalidate(&rectangle, 1);
}

int SelectableListControl::FindItemAtPoint(Point16 point, int* nearestIndex)
{
    point.x = static_cast<short>(point.x - bounds[Left]);
    point.y = static_cast<short>(point.y - bounds[Top]);
    int containingIndex = -1;
    int bestDistance = InitialNearestDistance;
    if (nearestIndex)
        *nearestIndex = -1;
    for (unsigned int index = 0; index < visibleItemCount; ++index)
    {
        const Rect16& rectangle = visibleItemBounds[index];
        if (point.x >= rectangle.left && point.x <= rectangle.right &&
            point.y >= rectangle.top && point.y <= rectangle.bottom)
            containingIndex = static_cast<int>(firstVisibleIndex + index);
        if (nearestIndex)
        {
            const int horizontalDistance = stl::min(EdgeDistance(rectangle.left, point.x),
                EdgeDistance(rectangle.right, point.x));
            const int verticalDistance = stl::min(EdgeDistance(rectangle.top, point.y),
                EdgeDistance(rectangle.bottom, point.y));
            const int distance = stl::max(horizontalDistance, verticalDistance);
            if (static_cast<short>(distance) <= static_cast<short>(bestDistance))
            {
                *nearestIndex = static_cast<int>(firstVisibleIndex + index);
                bestDistance = distance;
            }
        }
    }
    return containingIndex;
}

void SelectableListControl::SetHoveredIndex(unsigned int index, int notify, int invalidateItems)
{
    const unsigned int oldIndex = hoveredIndex;
    if (oldIndex == index)
        return;
    if (oldIndex < itemCount && invalidateItems)
        InvalidateItem(oldIndex);
    if (index >= itemCount)
        index = NoItem;
    hoveredIndex = static_cast<int>(index);
    if (invalidateItems && index != NoItem)
        InvalidateItem(index);
    if (notify)
        NotifyControl(targetId, HoveredIndexChanged, hoveredIndex, 0, 0);
}

void SelectableListControl::SetSelectedIndex(unsigned int index, int notify, int invalidateItems)
{
    const unsigned int oldIndex = selectedIndex;
    if (oldIndex == index)
        return;
    if (oldIndex < itemCount && invalidateItems)
        InvalidateItem(oldIndex);
    if (index >= itemCount)
        index = NoItem;
    selectedIndex = static_cast<int>(index);
    if (invalidateItems && index != NoItem)
        InvalidateItem(index);
    if (notify)
        NotifyControl(targetId, SelectedIndexChanged, selectedIndex, 0, 0);
}

void SelectableListControl::SetItemSelected(unsigned int index, int select, int notify, int invalidateItem)
{
    if (invalidateItem)
        InvalidateItem(index);
    if (notify)
        NotifyControl(targetId, ItemSelectionChanged, 0, 0, 0);
    if (select)
    {
        if (index < itemCount)
            lastSelectedIndex = index;
    }
    else if (index == lastSelectedIndex || index == NoItem)
    {
        lastSelectedIndex = NoItem;
    }
}

int SelectableListControl::IsItemSelected(int index)
{
    return static_cast<unsigned int>(index) == lastSelectedIndex;
}

const char* SelectableListControl::SetFirstVisibleItem(
    unsigned int index, int notify, unsigned int scrollArgument, int updateScrollbar)
{
    if (itemWidth <= 0 || itemHeight <= 0 || bounds[0] > bounds[2] || bounds[1] > bounds[3])
        return nullptr;

    short extent;
    short lineCount;
    if (HasFlags(ListFlowsVertically))
    {
        extent = static_cast<short>(bounds[3] - bounds[1] + 1);
        lineCount = static_cast<short>(extent / (verticalItemSpacing + itemHeight) + 1);
    }
    else
    {
        extent = static_cast<short>(bounds[2] - bounds[0] + 1);
        lineCount = static_cast<short>(extent / (horizontalItemSpacing + itemWidth) + 1);
    }

    if (index >= itemCount - 1)
        index = itemCount - 1;
    const unsigned int lineSize = static_cast<unsigned int>(itemsPerLine);
    index = index / lineSize * lineSize;
    const unsigned int requiredCapacity = lineCount * itemsPerLine;
    if (visibleItemCapacity != requiredCapacity)
    {
        if (visibleItemBounds)
        {
            GetMemoryPool()->Free(visibleItemBounds);
            visibleItemBounds = nullptr;
        }
        visibleItemCapacity = lineCount * itemsPerLine;
        visibleItemBounds = static_cast<Rect16*>(
            GetMemoryPool()->Allocate(visibleItemCapacity * sizeof(Rect16)));
    }
    if (!visibleItemBounds)
        return g_outOfMemoryError;

    short position = 0;
    firstVisibleIndex = index;
    visibleItemCount = 0;
    while (visibleItemCount < visibleItemCapacity && index < itemCount)
    {
        short used = 0;
        short advance;
        if (HasFlags(ListFlowsVertically))
        {
            short maximumHeight = itemHeight;
            for (; used < itemsPerLine && index < itemCount; ++used, ++index)
            {
                Point16 size;
                GetItemSize(index, &size);
                if (maximumHeight <= size.y)
                    maximumHeight = size.y;

                Rect16& rectangle = visibleItemBounds[visibleItemCount + used];
                const short top = static_cast<short>(position + verticalItemSpacing / 2);
                const short left = static_cast<short>(
                    (itemWidth + horizontalItemSpacing) * used + horizontalItemSpacing / 2);
                rectangle.top = top;
                rectangle.bottom = static_cast<short>(top + size.y - 1);
                rectangle.left = left;
                rectangle.right = static_cast<short>(left + itemWidth - 1);
            }
            if (HasFlags(StretchItemsToLine))
            {
                for (used = 0; used < itemsPerLine; ++used)
                    visibleItemBounds[visibleItemCount + used].bottom =
                        static_cast<short>(maximumHeight + position);
            }
            advance = static_cast<short>(maximumHeight + verticalItemSpacing);
        }
        else
        {
            short maximumWidth = itemWidth;
            for (; used < itemsPerLine && index < itemCount; ++used, ++index)
            {
                Point16 size;
                GetItemSize(index, &size);
                const short height = itemHeight;
                if (size.y > height)
                    return nullptr;
                if (maximumWidth <= size.x)
                    maximumWidth = size.x;

                const short top = static_cast<short>(
                    (height + verticalItemSpacing) * used + verticalItemSpacing / 2);
                Rect16& rectangle = visibleItemBounds[visibleItemCount + used];
                const short left = static_cast<short>(position + horizontalItemSpacing / 2);
                rectangle.left = left;
                rectangle.top = top;
                rectangle.bottom = static_cast<short>(top + height - 1);
                rectangle.right = static_cast<short>(left + size.x - 1);
            }
            if (HasFlags(StretchItemsToLine))
            {
                for (used = 0; used < itemsPerLine; ++used)
                    visibleItemBounds[visibleItemCount + used].right =
                        static_cast<short>(maximumWidth + position);
            }
            advance = static_cast<short>(maximumWidth + horizontalItemSpacing);
        }

        if (visibleItemCount)
        {
            if (HasFlags(AllowPartialLastLine))
            {
                if (position > extent)
                    break;
            }
            else if (position + advance > extent)
            {
                break;
            }
        }
        position = static_cast<short>(position + advance);
        visibleItemCount += used;
    }

    Invalidate(nullptr, 1);
    if (notify)
        NotifyControl(targetId, FirstVisibleItemChanged, 0, 0, 0);
    if (updateScrollbar && scrollbar)
    {
        unsigned short page;
        if (HasFlags(ScrollByVisiblePage))
        {
            short lines;
            if (HasFlags(ListFlowsVertically))
                lines = static_cast<short>(
                    static_cast<short>(bounds[3] - bounds[1] + 1) / (verticalItemSpacing + itemHeight));
            else
                lines = static_cast<short>(
                    static_cast<short>(bounds[2] - bounds[0] + 1) / (horizontalItemSpacing + itemWidth));
            if (lines == 0)
                lines = 1;
            page = static_cast<unsigned short>(itemsPerLine * lines);
        }
        else
        {
            page = static_cast<unsigned short>(itemsPerLine);
        }

        unsigned int limit;
        if (HasFlags(AdjustScrollRangeForPage))
        {
            const unsigned int tail = itemsPerLine == 1
                ? 0 : itemCount % static_cast<unsigned int>(itemsPerLine) + 1;
            limit = tail - page + itemCount;
        }
        else
        {
            limit = itemCount - 1;
        }
        scrollbar->SetRange(0, limit, page, itemsPerLine, 1);
        scrollbar->SetValue(firstVisibleIndex, scrollArgument);
    }
    return nullptr;
}
