#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/VXImage.h"
#include "ui/UserInput.h"
#include "world/Visible.h"

class ApplicationCallback;
class CBitmap;
class CFont;
class CVXImage;
class InfoBarManager;
class InfoBarPanel;
class Point16;
class Rect16;
class Rect32;
class SharedBitmap;
class VisibleSortNode;

#pragma pack(push, 2)
class InfoBarPanel : public CVXVisible
{
public:
    virtual ~InfoBarPanel();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    InfoBarPanel(int groupIndex);
    void RefreshSelection(int refreshDetails);
    void UpdateViewBounds();
    bool HandleMouseEvent(int event, Point16* mouse);
    void UpdateTooltip(const Point16* point);
    void RebuildBitmap();

    int groupIndex;
    VisibleSortNode sortNode;
    Rect32 localBounds;
    Rect32 assignmentBounds;
    CBitmap* bitmap;
    SharedBitmap* portrait;
    bool selected;
    bool visible;
    bool empty;
    int primaryHealthRatio;
    int secondaryHealthRatio;
    int displayCount;
    int category;
    bool dirty;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};

// Polymorphic infobar owner containing five panels, images, and periodic update state.
class InfoBarManager : public ApplicationCallback
{
public:
    virtual ~InfoBarManager();
    virtual int HandleEvent(void* event);
    InfoBarManager(CFont* context);
    void RefreshPanels();
    void ReloadImages();
    bool DispatchPanelMouseEvent(int message, int* eventArgument);
    void RefreshSelectedPanelTooltip();

    InfoBarPanel* panels[5];
    CFont* font;
    CVXImage* backgroundImage;
    SharedBitmap* normalFrame;
    SharedBitmap* selectedFrame;
    SharedBitmap* emptyPanelImage;
    unsigned int failedPanelIndex;
    Point16 failedMousePosition;
};

// A tagged event addressed to an application callback and ordered by a deadline.
struct ApplicationCallbackEvent
{

    unsigned short targetTag;
    ApplicationCallback* target;
    unsigned short argumentTag;
    int argument;
    int category;
    unsigned int parameters[2];
    unsigned int timestamp;
    unsigned int deadline;
    unsigned int secondaryOrderingKey;
};
#pragma pack(pop)

void FinishInfoBarBitmapRectangleLifetime();
void ReturnWithoutChangingCallerState();
void FinishInfoBarLowerIndicatorRectangleLifetime();
void CreateInfoBarManager(CFont* context);
void DestroyInfoBarManager();
InfoBarManager* GetInfoBarManager();

extern const void* const kInfoBarPanelVirtualTable[];
extern unsigned char g_infoBarBitmapRectangleInitializationFlags;
extern Rect16 g_infoBarLowerBarBounds;
extern Rect16 g_infoBarUpperBarBounds;
extern unsigned char g_infoBarIndicatorRectangleInitializationFlags;
extern Rect16 g_infoBarBitmapBounds;
extern InfoBarManager* g_infoBarManager;
