#include "ui/HelpViewer.h"

#include "app/Application.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/SortRecords.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "resource/HPFileSystem.h"
#include "ui/Dialog.h"
#include "ui/HelpDatabase.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/ScrollControl.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
enum HelpItemFlags
{
    HelpAlternateFont = 1,
    HelpVerticallyCentered = 2,
    HelpCenteredText = 4,
    HelpThreeFrameImage = 8
};

const int HelpImageSpacing = 10;
const int HelpUnboundedImageExtent = 32000;
const short HelpMeasurementHeight = 0x3fff;
const unsigned int HelpContentListId = 0x1012;
const unsigned int HelpScrollBarId = 0x1014;
const unsigned int HelpTextId = 0x1007f;
const unsigned int HelpLeftControlId = 0x75ee;
const unsigned int HelpRightControlId = 0x75ef;
const unsigned int HelpVisibleFlag = 2;
const unsigned char SavedHistoryReleased = 1;

struct HelpWideText
{
    HelpWideText(const char* text, int length) : characters(new unsigned short[length + 1])
    {
        DecodeUtf8ToUcs2(characters, length, reinterpret_cast<const unsigned char*>(text), length);
        characters[length] = 0;
    }

    HelpWideText(const HelpWideText&) = delete;
    HelpWideText& operator=(const HelpWideText&) = delete;

    ~HelpWideText()
    {
        delete[] characters;
    }

    unsigned short* characters;
};

HelpItemFormat& GetHelpItemFormat(const ListEntry& item)
{
    return *reinterpret_cast<HelpItemFormat*>(item.dataString);
}

short MeasureHelpItemText(const ListEntry& item, CFont* font, short width, int imageWidth)
{
    if (!item.text || !item.text[0] || !font)
    {
        return 0;
    }
    Point16 topLeft = {0, 0};
    Point16 bottomRight = {static_cast<short>(width - imageWidth - 1), HelpMeasurementHeight};
    Point16 extent;
    int length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(item.text));
    HelpWideText text(item.text, length);
    DrawAndMeasureWideText(topLeft, bottomRight, &extent, font, text.characters, length,
        nullptr, -1, -1, false, false, true, true);
    return extent.y;
}

enum
{
    HttpPrefixLength = 7,
    ExternalUrlLengthThreshold = 8,
    NativeWindowHandleProperty = 0x20004
};

short GetHelpTextHeight(const ListEntry& item)
{
    return static_cast<short>(reinterpret_cast<int>(item.containingObject));
}

void AppendTopicToHistory(stl::vector<IntPair>& history, int& historyIndex, int topicId)
{
    history.erase(history.begin() + historyIndex + 1, history.end());
    history.push_back(IntPair{topicId, 0});
    ++historyIndex;
}

enum
{
    helpCloseButton = 0x1011,
    helpBackButton = 0x1021,
    helpForwardButton = 0x1022,
    helpParentButton = 0x1023,
    helpPreviousButton = 0x1024,
    helpNextButton = 0x1025,
    helpHomeButton = 0x1026,
    disabledWindowFlag = 0x200,
    visibleWindowFlag = 2,
    keyReleaseMessage = 0x202,
    escapeKey = 0x1b,
    helpWheelNotification = 0x9200,
    helpLinkNotification = 0xe,
    helpScrollFirstNotification = 0x23432301,
    helpScrollLastNotification = 0x23432303,
    helpButtonNotification = 0x12345604,
    helpAlternateButtonNotification = 0x1234d604,
    helpScrollSmallStep = 20,
    helpWheelSteps = 4,
    helpPageStepNumerator = 9,
    helpPageStepDenominator = 10,
    allHelpListItems = -1,
    appendHelpListItem = -1
};

HelpTopic* FindHelpTopic(HelpDatabase* database, int topicId)
{
    if (topicId <= 0 || topicId > static_cast<int>(database->topics.size()))
        return nullptr;
    return &database->topics[topicId - 1];
}

HelpEntry* FindHelpEntry(HelpDatabase* database, int entryId)
{
    if (entryId <= 0 || entryId > static_cast<int>(database->entries.size()))
        return nullptr;
    return &database->entries[entryId - 1];
}

const char* GetHelpText(HelpDatabase* database, int textOffset)
{
    return textOffset ? database->textStorage.c_str() + textOffset - 1 : nullptr;
}

Rect16 GetHelpContentBounds(CUISList* list)
{
    Rect16 rectangle;
    rectangle.left = list->bounds[0];
    rectangle.top = list->bounds[1];
    rectangle.right = list->bounds[2];
    rectangle.bottom = list->bounds[3];
    return rectangle;
}

void MoveHelpContent(Rect16& rectangle, short left, short top)
{
    rectangle.right = static_cast<short>(rectangle.right + left - rectangle.left);
    rectangle.bottom = static_cast<short>(rectangle.bottom + top - rectangle.top);
    rectangle.left = left;
    rectangle.top = top;
}

void SetHelpNavigationEnabled(HelpViewer* viewer, unsigned int buttonId, bool enabled)
{
    viewer->ModifyChildFlags(buttonId, enabled ? 0 : disabledWindowFlag,
        enabled ? disabledWindowFlag : 0, 1);
}

void RecordHelpNavigation(HelpViewer* viewer)
{
    viewer->AppendNavigationHistory();
    viewer->RefreshContentAndNavigation();
}

const unsigned int kKeyReleaseMessage = 0x202;
const unsigned short kEscapeKey = 27;
const unsigned int kWindowVisibleFlag = 2;
}

void InitializeSavedHelpViewerState()
{
    new (&g_savedHelpNavigationHistory) stl::vector<IntPair>();
    g_savedHelpHistoryIndex = -1;
    g_savedHelpViewerBounds = {0, 0, -1, -1};
    atexit(ReleaseSavedHelpHistoryStorage);
}

void ReleaseSavedHelpHistoryStorage()
{
    if (g_savedHelpHistoryCleanupFlags & SavedHistoryReleased)
    {
        return;
    }
    g_savedHelpHistoryCleanupFlags |= SavedHistoryReleased;
    g_savedHelpNavigationHistory.~vector();
}

HelpViewer::HelpViewer(CWindow* parent)
    : InterfaceDialog(parent), database(nullptr), currentTopicId(0), scrollPosition(0), topicState(0),
      parentTopicId(0), nextTopicId(0), navigationState(0), firstContentNodeId(0), contentState(0),
      contentExtent(0), contentLayoutState(0), contentList(nullptr), scrollbar(nullptr), historyIndex(-1)
{
}

HelpViewer::~HelpViewer()
{
    GetBounds(&g_savedHelpViewerBounds);
    if (historyIndex >= 0 && scrollbar)
    {
        navigationHistory[historyIndex].y = scrollbar->value;
    }
    g_savedHelpHistoryIndex = historyIndex;
    g_savedHelpNavigationHistory = navigationHistory;
    if (g_helpViewer == this)
    {
        g_helpViewer = nullptr;
    }
    delete database;
}

void MeasureHelpListItem(CUISList* list, int index, Point16* result)
{
    const short width = list->itemWidth;
    result->x = width;
    ListEntry& item = list->items[index];
    HelpItemFormat& format = GetHelpItemFormat(item);
    short imageHeight = 0;
    int imageWidth = 0;
    if (item.image)
    {
        imageHeight = item.image->height;
        imageWidth = (format.flags & HelpThreeFrameImage) ? item.image->width / 3 : item.image->width;
        imageWidth += HelpImageSpacing;
    }

    CFont* font = (format.flags & HelpAlternateFont) && list->alternateFont
        ? list->alternateFont : list->font;
    const short textHeight = MeasureHelpItemText(item, font, width, imageWidth);
    result->y = static_cast<short>(static_cast<short>(format.verticalSpacing)
        + stl::max(imageHeight, textHeight));
    item.containingObject = reinterpret_cast<char*>(static_cast<int>(textHeight));
}

// Compiler gap: not proven equal to the original (different: 119 of 248 trials agree. First difference: call #1 to 10006700: stack argument 2 is 0x10018200 in the original, 0xffff8200 in the rebuilt). The game runs the original machine code for this function.
void DrawHelpListItem(CUISList* list, int index, void* renderer, void* itemBounds)
{
    const Rect16& bounds = *static_cast<const Rect16*>(itemBounds);
    ListEntry& item = list->items[index];
    HelpItemFormat& format = GetHelpItemFormat(item);
    const bool alternateFont = (format.flags & HelpAlternateFont) != 0;
    const bool verticallyCentered = (format.flags & HelpVerticallyCentered) != 0;
    const bool centeredText = (format.flags & HelpCenteredText) != 0;
    short textLeft = bounds.left;
    if (item.image)
    {
        short imageTop = static_cast<short>(bounds.top + static_cast<short>(format.verticalSpacing));
        if (verticallyCentered)
        {
            int height = static_cast<short>(bounds.bottom - bounds.top + 1);
            imageTop = static_cast<short>(imageTop + (height - item.image->height - format.verticalSpacing) / 2);
        }
        unsigned int transparentColor = item.image->GetPixel(0, 0);
        if (format.flags & HelpThreeFrameImage)
        {
            int frameWidth = item.image->width / 3;
            static_cast<CDC*>(renderer)->DrawBitmapRegion(item.image, textLeft, imageTop,
                frameWidth, HelpUnboundedImageExtent, 0, 0, transparentColor, 0);
            textLeft = static_cast<short>(textLeft + frameWidth + HelpImageSpacing);
        }
        else
        {
            static_cast<CDC*>(renderer)->DrawBitmapRegion(item.image, textLeft, imageTop,
                HelpUnboundedImageExtent, HelpUnboundedImageExtent, 0, 0, transparentColor, 0);
            textLeft = static_cast<short>(textLeft + static_cast<unsigned short>(item.image->width + HelpImageSpacing));
        }
    }

    CFont* font = alternateFont ? list->alternateFont : nullptr;
    if (!font)
    {
        font = list->font;
    }
    if (!item.text || !item.text[0] || !font)
    {
        return;
    }
    Rect16 textBounds = bounds;
    textBounds.top = static_cast<short>(textBounds.top + static_cast<short>(format.verticalSpacing));
    textBounds.left = textLeft;
    if (verticallyCentered)
    {
        int height = static_cast<short>(bounds.bottom - bounds.top + 1);
        textBounds.top = static_cast<short>(textBounds.top
            + (height - GetHelpTextHeight(item) - format.verticalSpacing) / 2);
    }
    const unsigned char* utf8Text = reinterpret_cast<const unsigned char*>(item.text);
    int length = CountUtf8Characters(utf8Text);
    unsigned short* text = new unsigned short[length + 1];
    DecodeUtf8ToUcs2(text, length, utf8Text, length);
    text[length] = 0;
    Point16 topLeft = {textBounds.left, textBounds.top};
    Point16 bottomRight = {textBounds.right, textBounds.bottom};
    DrawAndMeasureWideText(topLeft, bottomRight, nullptr, font, text, length, renderer,
        list->textColors[0], -1, centeredText, false, true, true);
    delete[] text;
}

const char* HelpViewer::Initialize(const char* configuration)
{
    if (g_helpDisabled)
    {
        return g_variantSelectionError;
    }
    database = new HelpDatabase(configuration);
    if (!database->parseFailed)
    {
        return g_variantSelectionError;
    }
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(HelpContentListId, g_cUISListClassName));
    if (list)
    {
        list->measureItemCallback = MeasureHelpListItem;
        list->drawRowCallback = DrawHelpListItem;
    }
    PositionControlsBesideText(this,
        static_cast<CUITextW*>(FindChildOfClass(HelpTextId, g_cUITextWClassName)),
        static_cast<CWindow*>(FindChildOfClass(HelpLeftControlId, g_uiControlClassName)),
        static_cast<CWindow*>(FindChildOfClass(HelpRightControlId, g_uiControlClassName)));
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    const char* error = reinterpret_cast<const char*>(InterfaceDialog::Initialize());
    if (error)
    {
        return error;
    }
    historyIndex = g_savedHelpHistoryIndex;
    navigationHistory = g_savedHelpNavigationHistory;
    GetBounds(&g_savedHelpViewerBounds);
    g_savedHelpViewerBounds.CenterIn(&g_applicationWindowInterface->localBounds);
    SetBounds(&g_savedHelpViewerBounds, true, true);
    scrollbar = static_cast<CUIScroll*>(FindChildOfClass(HelpScrollBarId, g_cUIScrollClassName));
    contentList = static_cast<CUISList*>(FindChildOfClass(HelpContentListId, g_cUISListClassName));
    viewport = new HelpViewport(this, contentList->bounds);
    contentList->SetParent(viewport, true);
    desktop->SetFocus(contentList);
    return nullptr;
}

int HelpViewport::HandleEvent(void* event)
{
    return parent->HandleEvent(event);
}

void HelpViewport::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    parent->HandleKeyEvent(message, key, keyData);
}

void HelpViewer::RefreshContentAndNavigation()
{
    if (contentList)
    {
        contentList->RemoveItems(0, allHelpListItems, 1);
        for (HelpContentItem& item : contentItems)
            contentList->InsertItem(item.text, item.image, reinterpret_cast<unsigned int>(&item), 0, appendHelpListItem, 0);
        contentList->SetFirstVisibleItem(0, 1, 1, 1);
    }

    int contentHeight = database->defaultVerticalSpacing;
    int viewportHeight = static_cast<short>(viewport->bounds[3] - viewport->bounds[1] + 1);
    for (unsigned int index = 0; index < contentList->itemCount; ++index)
    {
        Point16 itemSize;
        MeasureHelpListItem(contentList, index, &itemSize);
        contentHeight += itemSize.y + contentList->verticalItemSpacing;
    }

    Rect16 rectangle = GetHelpContentBounds(contentList);
    rectangle.top = viewport->bounds[1];
    rectangle.bottom = static_cast<short>(contentHeight + rectangle.top - 1);
    short top = static_cast<short>(viewport->bounds[1] - static_cast<short>(scrollPosition));
    MoveHelpContent(rectangle, viewport->bounds[0], top);
    contentList->SetBounds(&rectangle, 1, 0);

    int excessHeight = contentHeight - viewportHeight;
    scrollbar->SetRange(0, excessHeight < 0 ? 0 : excessHeight, viewportHeight * helpPageStepNumerator / helpPageStepDenominator,
        helpScrollSmallStep, 1);
    scrollbar->SetValue(scrollPosition, 1);

    bool enabled = historyIndex > 0 && navigationHistory[historyIndex - 1].x != 0;
    SetHelpNavigationEnabled(this, helpBackButton, enabled);
    enabled = historyIndex + 1 < static_cast<int>(navigationHistory.size()) &&
        navigationHistory[historyIndex + 1].x != 0;
    SetHelpNavigationEnabled(this, helpForwardButton, enabled);
    SetHelpNavigationEnabled(this, helpParentButton, parentTopicId != 0);

    HelpDatabase* topicDatabase = database;
    int topicId = parentTopicId == 0 ? topicDatabase->firstRootTopic :
        FindHelpTopic(topicDatabase, parentTopicId)->firstChild;
    enabled = false;
    while (topicId != currentTopicId && topicId != 0)
    {
        int nextId = FindHelpTopic(topicDatabase, topicId)->nextSibling;
        if (nextId == currentTopicId)
        {
            enabled = topicId != 0;
            break;
        }
        topicId = nextId;
    }
    SetHelpNavigationEnabled(this, helpPreviousButton, enabled);
    SetHelpNavigationEnabled(this, helpNextButton, nextTopicId != 0);

    topicDatabase = database;
    topicId = topicDatabase->firstRootTopic;
    enabled = currentTopicId != topicId && FindHelpTopic(topicDatabase, topicId) != nullptr && topicId != 0;
    SetHelpNavigationEnabled(this, helpHomeButton, enabled);
}

void HelpViewer::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == kKeyReleaseMessage && static_cast<unsigned short>(key) == kEscapeKey)
    {
        ModifyFlags(0, kWindowVisibleFlag, 1);
        Invalidate(nullptr, 1);
        delete this;
        return;
    }
    HandleTabNavigation(message, key, keyData);
}

int HelpViewer::HandleEvent(void* event)
{
    if (!database)
        return InterfaceDialog::HandleEvent(event);

    WindowEvent* notification = static_cast<WindowEvent*>(event);
    unsigned int code = notification->notificationCode;
    if (code == helpWheelNotification)
    {
        if (scrollbar)
        {
            unsigned int position = static_cast<unsigned int>(scrollbar->value) -
                static_cast<unsigned int>(scrollbar->smallStep) * notification->secondParameter * helpWheelSteps;
            scrollbar->SetValue(static_cast<int>(position), 1);
            Rect16 rectangle = GetHelpContentBounds(contentList);
            short top = static_cast<short>(viewport->bounds[1] - static_cast<short>(scrollbar->value));
            MoveHelpContent(rectangle, viewport->bounds[0], top);
            contentList->SetBounds(&rectangle, 1, 0);
        }
    }
    else if (code == helpLinkNotification)
    {
        unsigned int index = contentList->lastSelectedIndex;
        if (index < contentItems.size())
        {
            const char* link = contentItems[index].link;
            if (link)
                Navigate(link);
        }
    }
    else if (code >= helpScrollFirstNotification && code <= helpScrollLastNotification)
    {
        Rect16 rectangle = GetHelpContentBounds(contentList);
        short top = static_cast<short>(viewport->bounds[1] -
            static_cast<short>(notification->firstParameter));
        MoveHelpContent(rectangle, viewport->bounds[0], top);
        contentList->SetBounds(&rectangle, 1, 0);
    }
    else if (code == helpButtonNotification || code == helpAlternateButtonNotification)
    {
        switch (notification->firstParameter)
        {
        case helpCloseButton:
            ModifyFlags(0, visibleWindowFlag, 1);
            Invalidate(nullptr, 1);
            delete this;
            return 0;

        case helpBackButton:
            if (historyIndex > 0)
            {
                const IntPair& entry = navigationHistory[historyIndex - 1];
                if (entry.x && LoadTopic(entry.x, entry.y))
                {
                    --historyIndex;
                    RefreshContentAndNavigation();
                }
            }
            break;

        case helpForwardButton:
            if (historyIndex + 1 < static_cast<int>(navigationHistory.size()))
            {
                const IntPair& entry = navigationHistory[historyIndex + 1];
                if (entry.x && LoadTopic(entry.x, entry.y))
                {
                    ++historyIndex;
                    RefreshContentAndNavigation();
                }
            }
            break;

        case helpParentButton:
            if (parentTopicId && LoadTopic(parentTopicId, 0))
            {
                RecordHelpNavigation(this);
            }
            break;

        case helpPreviousButton:
        {
            int topicId = GetPreviousTopicId();
            if (topicId && LoadTopic(topicId, 0))
            {
                RecordHelpNavigation(this);
            }
            break;
        }

        case helpNextButton:
            if (nextTopicId && LoadTopic(nextTopicId, 0))
            {
                RecordHelpNavigation(this);
            }
            break;

        case helpHomeButton:
        {
            HelpDatabase* topicDatabase = database;
            int topicId = topicDatabase->firstRootTopic;
            if (currentTopicId == topicId || !topicDatabase->GetTopic(topicId))
                topicId = 0;
            else
                topicId = database->firstRootTopic;
            NavigateToDocument(topicId);
            break;
        }
        }
    }

    return InterfaceDialog::HandleEvent(event);
}

void HelpViewer::AppendNavigationHistory()
{
    int topicId = currentTopicId;
    navigationHistory.erase(navigationHistory.begin() + historyIndex + 1, navigationHistory.end());
    navigationHistory.push_back(IntPair{topicId, 0});
    ++historyIndex;
}

int HelpViewer::GetPreviousTopicId()
{
    HelpDatabase* topicDatabase = database;
    int topicId = parentTopicId;
    if (topicId == 0)
        topicId = topicDatabase->firstRootTopic;
    else
        topicId = FindHelpTopic(topicDatabase, topicId)->firstChild;

    int targetId = currentTopicId;
    if (topicId == targetId)
        return 0;

    while (topicId != 0)
    {
        int nextId = FindHelpTopic(topicDatabase, topicId)->nextSibling;
        if (nextId == targetId)
            return topicId;
        topicId = nextId;
    }
    return 0;
}

bool HelpViewer::LoadTopic(int topicId, int requestedScrollPosition)
{
    if (!database)
        return false;
    if (currentTopicId == topicId)
        return true;

    if (historyIndex >= 0 && historyIndex < static_cast<int>(navigationHistory.size()))
        navigationHistory[historyIndex].y = scrollbar->value;

    HelpTopic* topic = FindHelpTopic(database, topicId);
    if (!topic)
        return false;

    if (contentList)
        contentList->RemoveItems(0, allHelpListItems, 1);

    for (HelpContentItem& item : contentItems)
    {
        if (item.image)
        {
            delete item.image;
            item.image = nullptr;
        }
    }
    contentItems.clear();

    currentTopicId = topicId;
    scrollPosition = requestedScrollPosition;
    topicState = topic->idTextOffset;
    parentTopicId = topic->parentTopic;
    nextTopicId = topic->nextSibling;
    navigationState = topic->firstChild;
    firstContentNodeId = topic->firstEntry;
    contentState = topic->flags;

    HelpEntry* entry = FindHelpEntry(database, firstContentNodeId);
    while (entry)
    {
        HelpContentItem item;
        item.text = GetHelpText(database, entry->textOffset);
        item.link = GetHelpText(database, entry->linkTextOffset);
        item.verticalSpacing = entry->verticalSpacing;
        item.flags = entry->flags;
        item.image = nullptr;

        if (entry->imageTextOffset)
        {
            const char* filename = database->textStorage.c_str() + entry->imageTextOffset - 1;
            if (filename)
                item.image = LoadBitmapFromFile(filename, nullptr, 0);
        }
        contentItems.push_back(item);
        entry = FindHelpEntry(database, entry->nextEntry);
    }
    return true;
}

bool HelpViewer::Navigate(const char* filename)
{
    if (!database)
    {
        return false;
    }

    unsigned int document;
    int position = 0;
    if (filename)
    {
        if (StringLength(filename) > ExternalUrlLengthThreshold)
        {
            char prefix[HttpPrefixLength + 1];
            CopyStringBoundedAndGetEnd(prefix, filename, HttpPrefixLength);
            prefix[HttpPrefixLength] = '\0';
            if (CompareStrings(reinterpret_cast<const unsigned char*>(prefix),
                               reinterpret_cast<const unsigned char*>("http://")) == 0)
            {
                HWND owner;
                g_applicationWindowInterface->GetProperty(NativeWindowHandleProperty, &owner);
                ShellExecuteA(owner, "open", filename, nullptr, nullptr, SW_SHOWNORMAL);
                return true;
            }
        }
        document = database->FindTopicByPath(currentTopicId, filename);
    }
    else if (historyIndex >= 0)
    {
        const IntPair& entry = navigationHistory[historyIndex];
        position = entry.y;
        document = entry.x;
    }
    else
    {
        document = database->FindTopicByPath(0, kEmptyTextLiteral);
    }

    if (!document || !LoadTopic(document, position))
    {
        return false;
    }

    if (filename || historyIndex < 0)
    {
        navigationHistory.erase(navigationHistory.begin() + historyIndex + 1, navigationHistory.end());
        IntPair entry = {currentTopicId, 0};
        navigationHistory.push_back(entry);
        ++historyIndex;
    }
    RefreshContentAndNavigation();
    return true;
}

bool HelpViewer::NavigateToDocument(unsigned int document)
{
    if (!document || !LoadTopic(document, 0))
    {
        return false;
    }

    AppendTopicToHistory(navigationHistory, historyIndex, currentTopicId);
    RefreshContentAndNavigation();
    return true;
}

const char* ShowHelp(const char* key, const char* path)
{
    if (!path)
    {
        path = "gameini/Help/Help.ini";
    }
    if (!g_helpViewer)
    {
        g_helpViewer = new HelpViewer(g_uiRootWindow);
        const char* error = g_helpViewer->LoadFromFile(path, nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
        if (!error)
        {
            error = g_helpViewer->Initialize("CurrentLang/help.xml");
        }
        if (error)
        {
            delete g_helpViewer;
            g_helpViewer = nullptr;
            return error;
        }
        g_helpViewer->ModifyFlags(HelpVisibleFlag, 0, true);
    }
    if (!g_helpViewer->Navigate(key) && !g_helpViewer->Navigate(kEmptyTextLiteral))
    {
        return g_variantSelectionError;
    }
    return nullptr;
}

const char* ShowHelpWithConfiguration(const char* key, const char* layoutPath, const char* configurationPath)
{
    if (!g_helpViewer)
    {
        g_helpViewer = new HelpViewer(g_uiRootWindow);
        const char* error = g_helpViewer->LoadFromFile(layoutPath, nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
        if (!error)
        {
            error = g_helpViewer->Initialize(configurationPath);
        }
        if (error)
        {
            delete g_helpViewer;
            g_helpViewer = nullptr;
            return error;
        }
        g_helpViewer->ModifyFlags(HelpVisibleFlag, 0, true);
    }
    if (g_helpViewer->Navigate(key) || g_helpViewer->Navigate(kEmptyTextLiteral))
    {
        return nullptr;
    }
    return g_variantSelectionError;
}
