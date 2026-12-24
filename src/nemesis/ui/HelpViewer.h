#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/SortRecords.h"
#include "graphics/Bitmap.h"
#include "ui/Dialog.h"
#include "ui/HelpDatabase.h"
#include "ui/List.h"
#include "ui/ScrollControl.h"
#include "ui/Window.h"

class CBitmap;
class CUISList;
class CUIScroll;
class CWindow;
struct HelpContentItem;
class HelpDatabase;
class HelpViewer;
class HelpViewport;
struct IntPair;
class Point16;
class Rect16;

#pragma pack(push, 2)
// A cached help content record with no owned resources.
struct HelpContentItem
{

    CBitmap* image;
    const char* text;
    const char* link;
    int verticalSpacing;
    unsigned int flags;
};

class HelpViewport : public CWindow
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    HelpViewport(CWindow* parent, const void* bounds) : CWindow(parent, bounds, 3)
    {
    }
};

class HelpViewer : public InterfaceDialog
{
public:
    virtual ~HelpViewer();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    HelpViewer(CWindow* parent);
    const char* Initialize(const char* configuration);
    void RefreshContentAndNavigation();
    void AppendNavigationHistory();
    int GetPreviousTopicId();
    bool LoadTopic(int topicId, int scrollPosition);
    bool Navigate(const char* filename);
    bool NavigateToDocument(unsigned int document);

    HelpDatabase* database;
    int currentTopicId;
    int scrollPosition;
    int topicState;
    int parentTopicId;
    int nextTopicId;
    int navigationState;
    int firstContentNodeId;
    int contentState;
    int contentExtent;
    stl::vector<HelpContentItem> contentItems;
    int contentLayoutState;
    CUISList* contentList;
    CUIScroll* scrollbar;
    HelpViewport* viewport;
    int historyIndex;
    stl::vector<IntPair> navigationHistory;
};

// Document identifier paired with a saved document position.
struct HelpNavigationEntry
{

    unsigned int document;
    unsigned int position;
};

// Help row formatting containing content values, vertical spacing, and drawing flags.
struct HelpItemFormat
{

    int contentValues[3];
    int verticalSpacing;
    unsigned int flags;
};

// A visited help topic and the scroll position to restore when returning to it.
struct HelpHistoryEntry
{

    int topicId;
    int scrollPosition;
};
#pragma pack(pop)

void InitializeSavedHelpViewerState();
void ReleaseSavedHelpHistoryStorage();
void MeasureHelpListItem(CUISList* list, int index, Point16* result);
void DrawHelpListItem(CUISList* list, int index, void* renderer, void* itemBounds);
const char* ShowHelp(const char* key, const char* path);
const char* ShowHelpWithConfiguration(const char* key, const char* layoutPath, const char* configurationPath);

extern unsigned char g_savedHelpHistoryCleanupFlags;
extern int g_savedHelpHistoryIndex;
extern stl::vector<IntPair> g_savedHelpNavigationHistory;
extern void* g_savedHelpHistoryEnd;
extern void* g_savedHelpHistoryAllocationEnd;
extern Rect16 g_savedHelpViewerBounds;
extern short g_savedHelpViewerTop;
extern short g_savedHelpViewerRight;
extern short g_savedHelpViewerBottom;
extern HelpViewer* g_helpViewer;
extern int g_helpDisabled;
