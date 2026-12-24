#include "ui/List.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/TextParsing.h"
#include "engine/ScriptRegistry.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "resource/FileService.h"
#include "ui/Control.h"
#include "ui/ProfileMenu.h"
#include "ui/ScrollControl.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned int NoItem = ~0u;
constexpr unsigned int FitItemWidth = 0x10000;
constexpr unsigned int VerticalLayout = 0x20000;
constexpr unsigned int MultipleSelection = 0x40000;
constexpr unsigned int ScrollByVisibleItems = 0x80000;
constexpr unsigned int PagedScroll = 0x280000;
constexpr unsigned int PreserveFocusOnClick = 0x800000;
constexpr unsigned int KeyPressed = 0x201;
constexpr unsigned int CharacterEntered = 0x203;
constexpr unsigned int ClearKeyboardSelection = 0x205;
constexpr unsigned int InitializeList = 0x02dfbdfb;
constexpr unsigned int FindScrollControl = 0x02867354;
constexpr unsigned int ScrollWheel = 0x1200;
constexpr unsigned int FirstScrollNotification = 0x23432301;
constexpr unsigned int LastScrollNotification = 0x23432304;
constexpr unsigned int ClearPointerSelection = 2;
constexpr unsigned int PointerSelect = 0x111;
constexpr unsigned int PointerActivate = 0x113;
constexpr unsigned int ItemClicked = 15;
constexpr unsigned int ItemActivated = 16;

enum RectangleCoordinate
{
    Left = 0,
    Top = 1,
    Right = 2,
    Bottom = 3
};

const unsigned int NoListItem = ~0u;
const unsigned int ListColorsDirty = 0x10;
const unsigned int ListHorizontalLayout = 0x20000;
const unsigned int ListMultipleSelection = 0x40000;
const unsigned int ListMeasureInsertedItems = 0x4000000;
const unsigned int ListSelectionChanged = 14;
const unsigned int ListColorStateCount = 8;
const unsigned char ListItemSelected = 1;

void ExpandListItemDimensions(CUISList& list, unsigned int index)
{
    Point16 measuredSize;
    list.GetItemSize(index, &measuredSize);
    const bool horizontal = list.HasFlags(ListHorizontalLayout) != 0;
    short& maximum = horizontal ? list.itemWidth : list.itemHeight;
    const short measured = horizontal ? measuredSize.x : measuredSize.y;
    if (maximum <= measured)
        maximum = measured;
}

enum
{
    kFontResource = 13,
    kBitmapResource = 25,
    kImageStateCount = 3,
    kPropertyCapacity = 512,
    kComboHeaderId = 8,
    kComboListFrameId = 7,
    kComboTextId = 2,
    kComboListId = 1,
    kComboScrollId = 3,
    kComboScrollUpId = 4,
    kComboScrollDownId = 5,
    kComboTrackId = 9,
    kReadOnlyTextFlag = 0x400000,
    kReadOnlyTextFlags = 0x580000,
    kHeaderStyle = 0x32,
    kTextStyle = 0x33,
    kListFrameStyle = 0x132,
    kListStyle = 0x22b0033,
    kScrollStyle = 0x190002,
    kDefaultPlayerCount = 16,
    kHeaderPadding = 4,
    kTextInset = 3,
    kEditCapacity = 256,
    kUndoBytes = 2048,
    kDefaultListGrowth = 32,
    kListColorStateCount = 8,
    kDefaultListSpacing = 2
};

const IniColor kDefaultListFontColor = {0, 0, 0, 0};
const IniColor kDefaultListBackgroundColor = {255, 255, 255, 1};
const unsigned int NoSelectedItem = static_cast<unsigned int>(-1);

enum ListDrawingFlags : unsigned int
{
    DrawListImages = 0x01000000,
    DrawListText = 0x02000000,
    UseSelectedImageHalf = 0x08000000
};

enum ListItemState : unsigned int
{
    ItemSelected = 1,
    HoveredColor = 1,
    CurrentColor = 2,
    SelectedColor = 4
};

constexpr int MaximumImageCopyHeight = 32000;
constexpr unsigned int NoTextBackground = 0xffffffff;
constexpr unsigned int DefaultImageOptions = 0xffffffff;

enum : unsigned int
{
    DrawItemImage = 0x01000000,
    DrawItemText = 0x02000000,
    UseSplitItemImage = 0x08000000
};

constexpr unsigned char SelectedImageFlag = 1;

int FindWrappedLineEnd(const char* text, int fittedLength)
{
    int wordEnd = fittedLength;
    while (wordEnd && text[wordEnd - 1] != ' ')
        --wordEnd;
    while (wordEnd && text[wordEnd - 1] == ' ')
        --wordEnd;
    return wordEnd && text[fittedLength] ? wordEnd : fittedLength;
}

enum
{
    DrawItemImages = 0x01000000,
    UsePairedImages = 0x08000000
};

enum ListDrawingLimits
{
    ImageCopyHeight = 32000,
    WideTextHeightLimit = 0x6fff,
    TextExtentLimit = 0x7ffe,
    SolidSeparatorPattern = 0xffff,
    AlternateFontToggle = 2,
    ItemTextInset = 2,
    ItemTextHorizontalPadding = 4
};

const unsigned int NoImageOptions = ~0u;
const int NoTextColor = -1;

int GetListItemColorIndex(const CUISList& list, const ListEntry& item, int index)
{
    return (list.hoveredIndex == index ? 1 : 0)
        + (list.selectedIndex == index ? 2 : 0)
        + ((item.flags & SelectedImageFlag) ? 4 : 0);
}

class ListItemWideText
{
public:
    explicit ListItemWideText(const char* text)
        : length(CountUtf8Characters(reinterpret_cast<const unsigned char*>(text))),
          characters(new unsigned short[length + 1])
    {
        DecodeUtf8ToUcs2(characters, length, reinterpret_cast<const unsigned char*>(text), length);
        characters[length] = 0;
    }

    ~ListItemWideText()
    {
        delete[] characters;
    }

    int length;
    unsigned short* characters;

private:
    ListItemWideText(const ListItemWideText&);
    ListItemWideText& operator=(const ListItemWideText&);
};

int GetListImageWidth(const ListEntry& item, int index)
{
    return (index & ~0xffff) | static_cast<unsigned short>(item.image->width);
}

void SelectListItemFonts(const CUISList& list, CFont*& primary, CFont*& alternate)
{
    primary = list.font;
    alternate = list.alternateFont;
    if (!primary)
        primary = alternate;
    if (!alternate)
        alternate = primary;
}
}

void SelectableListControl::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    CWindow::SetBounds(newBounds, redraw, moveChildren);
    if (HasFlags(FitItemWidth))
    {
        itemWidth = static_cast<short>(bounds[Right] - horizontalItemSpacing - bounds[Left] + 1);
    }
    SetItemCount(itemCount, redraw);
}

void SelectableListControl::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == ClearKeyboardSelection)
    {
        SetHoveredIndex(NoItem, 1, 1);
    }
    else if (message == CharacterEntered)
    {
        if (static_cast<unsigned short>(keyData) == VK_SPACE &&
            static_cast<unsigned int>(hoveredIndex) < itemCount)
        {
            if (!HasFlags(MultipleSelection))
            {
                SetItemSelected(NoItem, 0, 0, 0);
            }
            SetItemSelected(hoveredIndex, 1, 1, 1);
        }
    }
    else if (message == KeyPressed)
    {
        int step = 0;
        switch (static_cast<unsigned short>(key))
        {
        case VK_LEFT:
            if (!HasFlags(VerticalLayout))
                step = -itemsPerLine;
            else if (!HasFlags(FitItemWidth))
                step = -1;
            break;
        case VK_UP:
            if (HasFlags(VerticalLayout))
                step = -itemsPerLine;
            else if (!HasFlags(FitItemWidth))
                step = -1;
            break;
        case VK_RIGHT:
            if (!HasFlags(VerticalLayout))
                step = itemsPerLine;
            else if (!HasFlags(FitItemWidth))
                step = 1;
            break;
        case VK_DOWN:
            if (HasFlags(VerticalLayout))
                step = itemsPerLine;
            else if (!HasFlags(FitItemWidth))
                step = 1;
            break;
        }
        if (step != 0)
        {
            unsigned int nextIndex = static_cast<unsigned int>(hoveredIndex) + step;
            if (static_cast<int>(nextIndex) < 0)
                nextIndex = 0;
            if (nextIndex >= itemCount)
                nextIndex = itemCount - 1;
            if (nextIndex != static_cast<unsigned int>(hoveredIndex))
            {
                if (!HasFlags(MultipleSelection) || !desktop->inputDispatcher->IsKeyDown(VK_CONTROL))
                    SetItemSelected(NoItem, 0, 0, 1);
                SetHoveredIndex(nextIndex, 1, 1);
                SetItemSelected(hoveredIndex, 1, 1, 1);
                EnsureItemVisible(hoveredIndex, 1, 1);
            }
        }
    }
    CUIControl::HandleKeyEvent(message, key, keyData);
}

int SelectableListControl::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    const unsigned int code = notification.notificationCode;
    if (code == InitializeList)
    {
        if (scrollbarId != 0)
        {
            scrollbar = reinterpret_cast<CUIScroll*>(NotifyControl(scrollbarId, FindScrollControl, 0, 0, -1));
            if (scrollbar)
                scrollbar->ModifyFlags(FitItemWidth, 0, 1);
        }
        const unsigned int count = itemCount;
        if (count != 0 && firstVisibleIndex >= count)
            firstVisibleIndex = 0;
        SetItemCount(count, 1);
    }
    else if (code == ScrollWheel)
    {
        if (scrollbar)
        {
            unsigned short pageSize;
            if (HasFlags(ScrollByVisibleItems))
            {
                int cellExtent;
                short extent;
                if (!HasFlags(VerticalLayout))
                {
                    cellExtent = horizontalItemSpacing + itemWidth;
                    extent = static_cast<short>(bounds[Right] - bounds[Left]);
                }
                else
                {
                    cellExtent = verticalItemSpacing + itemHeight;
                    extent = static_cast<short>(bounds[Bottom] - bounds[Top]);
                }
                int visible = static_cast<short>(extent + 1) / cellExtent;
                if (static_cast<short>(visible) == 0)
                    visible = 1;
                pageSize = static_cast<unsigned short>(visible * itemsPerLine);
            }
            else
            {
                pageSize = static_cast<unsigned short>(itemsPerLine);
            }
            const bool paged = HasFlags(PagedScroll) != 0;
            unsigned int position = firstVisibleIndex - notification.secondParameter;
            if (static_cast<int>(position) < 0)
            {
                position = 0;
            }
            else if (paged)
            {
                const unsigned int extra = itemsPerLine == 1 ? 0 :
                    itemCount % static_cast<unsigned int>(itemsPerLine) + 1;
                const unsigned int last = itemCount - pageSize + extra;
                if (position > last)
                    position = last;
            }
            else
            {
                const unsigned int last = itemCount - 1;
                if (position > last)
                    position = last;
            }
            SetFirstVisibleItem(position, 1, 1, 1);
        }
    }
    else if (code >= FirstScrollNotification && code <= LastScrollNotification &&
        scrollbar && static_cast<void*>(notification.source) == static_cast<void*>(scrollbar))
    {
        SetFirstVisibleItem(notification.firstParameter, 1, 1, 0);
    }
    return CUIControl::HandleEvent(event);
}

void SelectableListControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* position = reinterpret_cast<const Point16*>(argument);
    const int index = FindItemAtPoint(*position, nullptr);
    SetSelectedIndex(index, 1, 1);
    if (index != -1)
    {
        if (message == ClearPointerSelection)
        {
            SetSelectedIndex(NoItem, 1, 1);
        }
        else if (message == PointerSelect || message == PointerActivate)
        {
            if (message == PointerActivate && IsItemSelected(index))
            {
                NotifyControl(targetId, ItemActivated, index, 0, 0);
            }
            else
            {
                SetHoveredIndex(index, 1, 1);
                if (!HasFlags(MultipleSelection) || !desktop->inputDispatcher->IsKeyDown(VK_CONTROL))
                    SetItemSelected(NoItem, 0, 1, 1);
                SetItemSelected(index, 1, 1, 1);
                NotifyControl(targetId, ItemClicked, index, 0, 0);
                if (!HasFlags(PreserveFocusOnClick))
                    desktop->SetFocus(this);
            }
        }
    }
    CUIControl::HandleInputMessage(message, argument);
}

const char* SelectableListControl::EnsureItemVisible(unsigned int index, unsigned int options, unsigned int context)
{
    if (index >= firstVisibleIndex)
    {
        if (index < firstVisibleIndex + visibleItemCount)
            return nullptr;
        if (HasFlags(ScrollByVisibleItems))
            index += 1u - visibleItemCount;
    }
    return SetFirstVisibleItem(index, options, context, 1);
}

const char* CUISList::GetItemBounds(unsigned int index, Rect16* rectangle)
{
    if (index < firstVisibleIndex)
        return g_outOfBoundsError;
    index -= firstVisibleIndex;
    if (index >= visibleItemCount)
        return g_outOfBoundsError;

    *rectangle = visibleItemBounds[index];
    const short originX = bounds[0];
    const short originY = bounds[1];
    rectangle->left = static_cast<short>(rectangle->left + originX);
    rectangle->top = static_cast<short>(rectangle->top + originY);
    rectangle->right = static_cast<short>(rectangle->right + originX);
    rectangle->bottom = static_cast<short>(rectangle->bottom + originY);
    return nullptr;
}

const char* CUISList::GetClassName()
{
    return g_cUISListClassName;
}

void* CUISList::CastTo(const char* className)
{
    if (className == g_cUISListClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUISList::CUISList(CWindow* parent, const Rect16* bounds, int flags, int id, int target,
    int scrollId, int width, int height)
    : SelectableListControl(parent, bounds, flags, id, target, scrollId, width, height),
      items(nullptr), itemCapacity(0), itemGrowth(kDefaultListGrowth),
      imageSpacing(kDefaultListSpacing), textSpacing(kDefaultListSpacing),
      font(nullptr), alternateFont(nullptr), drawRowCallback(DrawCenteredNarrowListItem),
      measureItemCallback(MeasureNarrowListItem), destroyItemCallback(nullptr)
{
    for (unsigned int index = 0; index < kListColorStateCount; ++index)
    {
        fontColors[index] = kDefaultListFontColor;
        itemBackgroundColors[index] = kDefaultListBackgroundColor;
    }
}

CUISList::~CUISList()
{
    if (destroyItemCallback)
    {
        for (unsigned int index = 0; index < itemCount; ++index)
        {
            destroyItemCallback(this, &items[index]);
        }
    }
    if (items)
    {
        GetMemoryPool()->Free(items);
        items = nullptr;
    }
}

void CUISList::Draw(void* renderer, Rect16* bounds)
{
    if (flags & ListColorsDirty)
    {
        CDC* context = static_cast<CDC*>(renderer);
        for (unsigned int index = 0; index < ListColorStateCount; ++index)
        {
            context->LocalToSurface(&fontColors[index], &textColors[index]);
            if (itemBackgroundColors[index].reserved == 0)
                context->LocalToSurface(&itemBackgroundColors[index], &textBackgroundColors[index]);
            else
                textBackgroundColors[index] = ~0u;
        }
    }
    SelectableListControl::Draw(renderer, bounds);
    if (flags & ListColorsDirty)
        flags &= ~ListColorsDirty;
}

void CUISList::SetItemSelected(unsigned int index, int select, int notify, int invalidateItem)
{
    if (select)
    {
        lastSelectedIndex = index;
        if (index < itemCount && items)
            items[index].flags |= ListItemSelected;

        if (index == NoListItem && HasFlags(ListMultipleSelection) && items)
        {
            for (index = 0; index < itemCount; ++index)
                items[index].flags |= ListItemSelected;
        }
    }
    else
    {
        if (index < itemCount && items)
        {
            if (items[index].flags & ListItemSelected)
                InvalidateItem(index);
            items[index].flags &= ~ListItemSelected;
            if (lastSelectedIndex == index)
                lastSelectedIndex = NoListItem;
        }
        else
        {
            lastSelectedIndex = NoListItem;
        }

        if (index == NoListItem && items)
        {
            for (index = 0; index < itemCount; ++index)
            {
                if (items[index].flags & ListItemSelected)
                    InvalidateItem(index);
                items[index].flags &= ~ListItemSelected;
            }
        }
    }

    if (invalidateItem && index < itemCount)
        InvalidateItem(index);
    if (notify)
        NotifyControl(targetId, ListSelectionChanged, 0, 0, 0);
}

int CUISList::IsItemSelected(int index)
{
    if (static_cast<unsigned int>(index) < itemCount && items)
        return items[index].flags & ListItemSelected;
    return 0;
}

void CUISList::DrawItem(unsigned int index, void* context, const Rect16* bounds)
{
    if (items && index < itemCount && drawRowCallback)
        drawRowCallback(this, index, context, const_cast<Rect16*>(bounds));
}

void CUISList::GetItemSize(unsigned int index, Point16* size)
{
    if (items && index < itemCount && measureItemCallback)
        measureItemCallback(this, index, size);
}

const char* CUISList::InsertItem(const char* text, CBitmap* image, unsigned int itemData,
                                unsigned int valueE, unsigned int index, int notify)
{
    if (itemCount >= itemCapacity)
    {
        const unsigned int newCapacity = (itemCount / itemGrowth + 1) * itemGrowth;
        ListEntry* newItems;
        if (items)
        {
            newItems = static_cast<ListEntry*>(
                GetMemoryPool()->Reallocate(items, newCapacity * sizeof(ListEntry)));
        }
        else
        {
            newItems = static_cast<ListEntry*>(GetMemoryPool()->Allocate(newCapacity * sizeof(ListEntry)));
        }
        if (!newItems)
            return g_outOfMemoryError;
        items = newItems;
        itemCapacity = newCapacity;
    }

    if (index < itemCount)
        MoveMemory(&items[index + 1], &items[index], (itemCount - index) * sizeof(ListEntry));
    else
        index = itemCount;

    items[index].text = const_cast<char*>(text);
    items[index].image = image;
    items[index].flags = 0;
    items[index].stateExtension = 0;
    items[index].dataString = itemData;
    items[index].containingObject = reinterpret_cast<char*>(valueE);
    ++itemCount;

    if (HasFlags(ListMeasureInsertedItems))
        ExpandListItemDimensions(*this, index);

    if (notify)
        SetItemCount(itemCount, index < firstVisibleIndex + visibleItemCount);
    return nullptr;
}

int CUISList::RemoveItems(unsigned int first, unsigned int amount, int resize)
{
    if (first >= itemCount)
    {
        return 0;
    }

    if (first + amount > itemCount)
    {
        amount = itemCount - first;
    }

    if (destroyItemCallback)
    {
        for (unsigned int removed = 0; removed < amount; ++removed)
        {
            destroyItemCallback(this, &items[first + removed]);
        }
    }

    const unsigned int end = first + amount;
    MoveMemory(&items[first], &items[end], (itemCount - end) * sizeof(ListEntry));
    itemCount -= amount;
    if (resize)
    {
        SetItemCount(itemCount, 1);
    }
    return 0;
}

unsigned int CUISList::FindFirstSelectedItem()
{
    for (unsigned int index = 0; index < itemCount; ++index)
    {
        if (IsItemSelected(index))
        {
            return index;
        }
    }
    return NoSelectedItem;
}

unsigned int CUISList::SelectOnlyItem(unsigned int selectedIndex, unsigned int notify, unsigned int invalidateItem)
{
    for (unsigned int index = 0; index < itemCount; ++index)
    {
        SetItemSelected(index, index == selectedIndex, notify, invalidateItem);
    }
    return itemCount;
}

void DrawCenteredNarrowListItem(CUISList* list, int index, void* surface, void* bounds)
{
    auto* renderer = static_cast<CMemoryDC*>(surface);
    auto* rectangle = static_cast<Rect16*>(bounds);
    ListEntry& item = list->items[index];
    unsigned int verticalOffset = 0;

    if (list->HasFlags(DrawListImages) && item.image)
    {
        int imageWidth = item.image->width;
        int sourceX = 0;
        if (list->HasFlags(UseSelectedImageHalf))
        {
            imageWidth /= 2;
            if (item.flags & ItemSelected)
            {
                sourceX = imageWidth;
            }
        }

        int destinationX = rectangle->left +
            (static_cast<short>(rectangle->right - rectangle->left + 1) - imageWidth) / 2;
        unsigned short destinationY = rectangle->top + static_cast<unsigned short>(list->imageSpacing);
        renderer->DrawBitmapRegion(item.image, destinationX, destinationY, imageWidth, MaximumImageCopyHeight,
            sourceX, 0, DefaultImageOptions, 0);
        verticalOffset = static_cast<unsigned short>(item.image->height + list->imageSpacing);
    }

    if (!list->HasFlags(DrawListText) || !item.text || !list->font)
    {
        return;
    }

    unsigned int state = (list->hoveredIndex == index ? HoveredColor : 0) +
        (list->selectedIndex == index ? CurrentColor : 0) + (item.flags & ItemSelected ? SelectedColor : 0);
    char* lineText = item.text;
    verticalOffset += static_cast<unsigned short>(list->textSpacing);
    CFont* lineFont = list->font;

    while (*lineText)
    {
        unsigned int background = list->textBackgroundColors[state];
        if (background != NoTextBackground)
        {
            Rect16 lineBounds = *rectangle;
            lineBounds.top = static_cast<short>(rectangle->top + verticalOffset);
            lineBounds.bottom = static_cast<short>(lineBounds.top +
                static_cast<unsigned short>(lineFont->lineSpacing + lineFont->height));
            renderer->FillRect(&lineBounds, background);
        }

        lineFont = list->font;
        int length = lineFont->CountCharactersThatFit(
            static_cast<short>(static_cast<unsigned short>(rectangle->right - rectangle->left) - 3),
            lineText, -1);
        int wordEnd = length;
        while (wordEnd && lineText[wordEnd - 1] != ' ')
        {
            --wordEnd;
        }
        while (wordEnd && lineText[wordEnd - 1] == ' ')
        {
            --wordEnd;
        }
        if (wordEnd && lineText[length])
        {
            length = wordEnd;
        }

        lineFont = list->font;
        unsigned short textWidth = lineFont->MeasureTextWidth(
            reinterpret_cast<const unsigned char*>(lineText), length);
        int destinationX = rectangle->left +
            (static_cast<short>(rectangle->right - rectangle->left + 1) - textWidth) / 2;
        list->font->DrawColoredText(renderer, destinationX,
            static_cast<unsigned short>(rectangle->top + verticalOffset),
            reinterpret_cast<const unsigned char*>(lineText), length, &list->textColors[state], 1);

        lineFont = list->font;
        verticalOffset += static_cast<unsigned short>(lineFont->lineSpacing + lineFont->height);
        lineText += length;
        while (*lineText == ' ')
        {
            ++lineText;
        }
    }
}

void MeasureNarrowListItem(CUISList* list, int index, Point16* extent)
{
    ListEntry& item = list->items[index];
    extent->x = list->itemWidth;
    extent->y = 0;
    if (list->HasFlags(DrawItemImage) && item.image)
        extent->y += item.image->height + list->imageSpacing;
    if (!list->HasFlags(DrawItemText) || !item.text || !list->font)
        return;

    extent->y += list->textSpacing;
    const char* text = item.text;
    while (*text)
    {
        int count = list->font->CountCharactersThatFit(list->itemWidth, text, -1);
        count = FindWrappedLineEnd(text, count);
        text += count;
        extent->y += list->font->lineSpacing + list->font->height;
        while (*text == ' ')
            ++text;
    }
}

void DrawCenteredWideListItem(CUISList* list, int index, CMemoryDC* surface, const Rect16* bounds)
{
    const ListEntry& item = list->items[index];
    short textOffset = 0;
    if (list->HasFlags(DrawItemImages) && item.image)
    {
        int imageWidth = GetListImageWidth(item, index);
        int sourceX = 0;
        if (list->HasFlags(UsePairedImages))
        {
            imageWidth = static_cast<short>(imageWidth) / 2;
            if (item.flags & SelectedImageFlag)
                sourceX = imageWidth;
        }
        const int x = static_cast<unsigned short>(bounds->left)
            + (static_cast<short>(bounds->right - bounds->left + 1) - static_cast<short>(imageWidth)) / 2;
        const int y = static_cast<unsigned short>(bounds->top + list->imageSpacing);
        surface->DrawBitmapRegion(item.image, static_cast<short>(x), y, imageWidth, ImageCopyHeight,
            sourceX, 0, NoImageOptions, 0);
        textOffset = static_cast<short>(item.image->height + list->imageSpacing);
    }
    if (!list->HasFlags(DrawItemText) || !item.text || !*item.text || !list->font)
        return;

    const int state = GetListItemColorIndex(*list, item, index);
    ListItemWideText text(item.text);
    const Point16 origin = {bounds->left, static_cast<short>(bounds->top + textOffset)};
    const Point16 limit = {bounds->right, bounds->bottom};
    DrawAndMeasureWideText(origin, limit, nullptr, list->font, text.characters, text.length, surface,
        list->textColors[state], list->textBackgroundColors[state], true, false, true, true);
}

void DrawLeftAlignedWideListItem(CUISList* list, int index, CMemoryDC* surface, const Rect16* bounds)
{
    const ListEntry& item = list->items[index];
    short textOffset = 0;
    if (list->HasFlags(DrawItemImages) && item.image)
    {
        int imageWidth = GetListImageWidth(item, index);
        int sourceX = 0;
        if (list->HasFlags(UsePairedImages))
        {
            imageWidth = static_cast<short>(imageWidth) / 2;
            if (item.flags & SelectedImageFlag)
                sourceX = imageWidth;
        }
        const int x = static_cast<unsigned short>(bounds->left)
            + (static_cast<short>(bounds->right - bounds->left + 1) - static_cast<short>(imageWidth)) / 2;
        const int y = static_cast<unsigned short>(bounds->top + list->imageSpacing);
        surface->DrawBitmapRegion(item.image, x, y, imageWidth, ImageCopyHeight, sourceX, 0, NoImageOptions, 0);
        textOffset = static_cast<short>(item.image->height + list->imageSpacing);
    }
    if (!list->HasFlags(DrawItemText) || !item.text || !*item.text || !list->font)
        return;

    const int state = GetListItemColorIndex(*list, item, index);
    ListItemWideText text(item.text);
    const Point16 origin = {bounds->left, static_cast<short>(bounds->top + textOffset)};
    const Point16 limit = {bounds->right, bounds->bottom};
    DrawAndMeasureWideText(origin, limit, nullptr, list->font, text.characters, text.length, surface,
        list->textColors[state], list->textBackgroundColors[state], false, false, true, true);
}

void MeasureWideListItem(CUISList* list, int index, Point16* extent)
{
    const ListEntry& item = list->items[index];
    extent->x = 0;
    extent->y = 0;
    extent->x = list->itemWidth;
    if (list->HasFlags(DrawItemImages) && item.image)
        extent->y += item.image->height + list->imageSpacing;
    if (!list->HasFlags(DrawItemText) || !item.text || !list->font)
        return;

    ListItemWideText text(item.text);
    extent->y += list->textSpacing;
    const Point16 origin = {0, 0};
    const Point16 limit = {static_cast<short>(extent->x - 1), WideTextHeightLimit};
    Point16 measured;
    DrawAndMeasureWideText(origin, limit, &measured, list->font, text.characters, text.length, nullptr,
        NoTextColor, NoTextColor, false, false, true, true);
    extent->y += measured.y;
}

void DrawListItem(CUISList* list, int index, CMemoryDC* surface, const Rect16* bounds)
{
    const ListEntry& item = list->items[index];
    short imageSpace = 0;
    if (item.image && list->HasFlags(DrawItemImages))
    {
        int imageWidth = GetListImageWidth(item, index);
        int sourceX = 0;
        if (list->HasFlags(UsePairedImages))
        {
            imageWidth = static_cast<short>(imageWidth) / 2;
            if (item.flags & SelectedImageFlag)
                sourceX = imageWidth;
        }
        const int x = static_cast<unsigned short>(bounds->left + list->imageSpacing);
        const int y = static_cast<unsigned short>(bounds->top)
            + (static_cast<short>(bounds->bottom - bounds->top + 1) - item.image->height) / 2;
        surface->DrawBitmapRegion(item.image, x, y, imageWidth, ImageCopyHeight, sourceX, 0, NoImageOptions, 0);
        imageSpace = static_cast<short>(imageWidth + list->imageSpacing);
    }
    if (!list->HasFlags(DrawItemText) || !item.text || !list->font)
        return;

    const int state = GetListItemColorIndex(*list, item, index);
    ListFontMetrics metrics;
    metrics = *list->font->GetListMetrics(&metrics);
    ListItemWideText text(item.text);
    Rect16 textBounds = *bounds;
    textBounds.left += static_cast<short>(list->textSpacing + imageSpace) + ItemTextInset;
    const int fontHeight = static_cast<int>(metrics.height);
    textBounds.top += (static_cast<short>(bounds->bottom - bounds->top + 1) - fontHeight) / 2;
    const Point16 origin = {textBounds.left, textBounds.top};
    const Point16 limit = {textBounds.right, textBounds.bottom};
    DrawAndMeasureWideText(origin, limit, nullptr, list->font, text.characters, text.length, surface,
        list->textColors[state], list->textBackgroundColors[state], false, false, false, false);
}

void MeasureListItem(CUISList* control, int index, Point16* extent)
{
    const ListEntry& item = control->items[index];
    extent->x = 0;
    extent->y = 0;
    if (control->HasFlags(DrawItemImages) && item.image)
    {
        const int imageWidth = control->HasFlags(UsePairedImages) ? item.image->width / 2 : item.image->width;
        extent->x += imageWidth + control->imageSpacing;
        extent->y = item.image->height;
    }
    if (!control->HasFlags(DrawItemText) || !item.text || !control->font)
        return;

    {
        ListItemWideText text(item.text);
        const Point16 origin = {0, 0};
        const Point16 limit = {TextExtentLimit, TextExtentLimit};
        struct TextMeasurement
        {
            Point16 extent;
            unsigned int additionalOutput;
        } measured;
        DrawAndMeasureWideText(origin, limit, &measured.extent, control->font, text.characters, text.length, nullptr,
            NoTextColor, NoTextColor, false, false, false, false);
        extent->y += measured.extent.y;
        extent->x += control->textSpacing + measured.extent.x + ItemTextHorizontalPadding;
    }
    ListFontMetrics metrics;
    metrics = *control->font->GetListMetrics(&metrics);
    const short fontHeight = static_cast<short>(static_cast<int>(metrics.height));
    if (extent->y < fontHeight)
        extent->y = fontHeight;
    if (extent->x > control->itemWidth)
        extent->x = control->itemWidth;
}

void DrawWrappedListItem(CUISList* control, int index, CMemoryDC* surface, const Rect16* bounds)
{
    const ListEntry& item = control->items[index];
    if (control->HasFlags(DrawItemText) && item.text && control->font)
    {
        const int state = GetListItemColorIndex(*control, item, index);
        ListItemWideText text(item.text);
        CFont* primary;
        CFont* alternate;
        SelectListItemFonts(*control, primary, alternate);
        const Point16 origin = {bounds->left, bounds->top};
        const Point16 limit = {bounds->right, bounds->bottom};
        DrawAndMeasureDualFontWideText(origin, limit, nullptr, primary, alternate, AlternateFontToggle,
            text.characters, text.length, surface, control->textColors[state], control->textBackgroundColors[state],
            false, false, 1, true);
    }
    surface->DrawLine(static_cast<unsigned short>(bounds->left), static_cast<unsigned short>(bounds->bottom),
        static_cast<unsigned short>(bounds->right), static_cast<unsigned short>(bounds->bottom),
        control->textColors[1], SolidSeparatorPattern);
}

void MeasureWrappedListItem(CUISList* control, int index, Point16* extent)
{
    const ListEntry& item = control->items[index];
    extent->x = 0;
    extent->y = 0;
    extent->x = control->itemWidth;
    if (!control->HasFlags(DrawItemText) || !item.text || !control->font)
        return;

    ListItemWideText text(item.text);
    CFont* primary;
    CFont* alternate;
    SelectListItemFonts(*control, primary, alternate);
    const Point16 origin = {0, 0};
    const Point16 limit = {static_cast<short>(extent->x - 1), TextExtentLimit};
    Point16 measured;
    DrawAndMeasureDualFontWideText(origin, limit, &measured, primary, alternate, AlternateFontToggle,
        text.characters, text.length, nullptr, NoTextColor, NoTextColor, false, false, 1, true);
    extent->y += measured.y;
}

void SelectListItem(CUISList* control, unsigned int selectedItem, int ensureVisible)
{
    for (unsigned int index = 0; index < control->itemCount; ++index)
    {
        if (control->IsItemSelected(index))
            control->SetItemSelected(index, 0, 1, 1);
    }
    control->SetItemSelected(selectedItem, 1, 1, 1);
    if (!ensureVisible)
        return;

    for (unsigned int index = selectedItem; selectedItem < control->firstVisibleIndex; --index)
        control->SetFirstVisibleItem(index, 1, 1, 1);

    for (unsigned int index = control->firstVisibleIndex + 1;
         selectedItem >= control->firstVisibleIndex + control->visibleItemCount; ++index)
    {
        control->SetFirstVisibleItem(index, 1, 1, 1);
    }
}

int SelectListItemByText(CUISList* list, const char* text, unsigned int selectionFlags, unsigned int notify)
{
    for (int index = 0; index < static_cast<int>(list->itemCount); ++index)
    {
        if (_stricmp(list->items[index].text, text) == 0)
        {
            list->SelectOnlyItem(index, selectionFlags, notify);
            return index;
        }
    }
    list->SelectOnlyItem(0, selectionFlags, notify);
    return -1;
}

int SelectListItemByDataString(CUISList* list, const char* key, unsigned int selectionFlags, unsigned int notify)
{
    for (int index = 0; index < static_cast<int>(list->itemCount); ++index)
    {
        if (_stricmp(reinterpret_cast<const char*>(list->items[index].dataString), key) == 0)
        {
            list->SelectOnlyItem(index, selectionFlags, notify);
            return index;
        }
    }
    list->SelectOnlyItem(0, selectionFlags, notify);
    return -1;
}
