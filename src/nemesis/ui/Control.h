#pragma once
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "ui/Window.h"

class CUIScroll;
class CWindow;
class Point16;
class Rect16;

#pragma pack(push, 2)
class CUIControl : public CWindow, virtual public CObject
{
public:
    virtual ~CUIControl();
    virtual unsigned int GetId();
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual const char* GetText(int unused);
    virtual void SetText(const char* text);
    virtual unsigned int NotifyControl(int controlId, unsigned int notification, unsigned int firstNotificationParameter, unsigned int secondNotificationParameter, int mode);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIControl(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId, void (__cdecl *cleanup)(CUIControl*));

    unsigned long controlId;
    unsigned long targetId;
    unsigned long userData;
    short leftResizeWeight;
    short widthResizeWeight;
    short rightResizeWeight;
    short topResizeWeight;
    short heightResizeWeight;
    short bottomResizeWeight;
    Rect16 layoutReferenceBounds;
    void (__cdecl *cleanupCallback)(CUIControl*);
    char* text;
};

class SelectableListControl : public CUIControl
{
public:
    virtual ~SelectableListControl()
    {
        if (visibleItemBounds)
        {
            GetMemoryPool()->Free(visibleItemBounds);
            visibleItemBounds = nullptr;
        }
    }
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void SetFlags(unsigned int flags, int redraw);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void DrawItem(unsigned int index, void* context, const Rect16* bounds);
    virtual const char* EnsureItemVisible(unsigned int index, unsigned int options, unsigned int context);
    virtual void InvalidateItem(unsigned int index);
    virtual int FindItemAtPoint(Point16 point, int* nearestIndex);
    virtual void SetHoveredIndex(unsigned int index, int notify, int invalidateItems);
    virtual void SetSelectedIndex(unsigned int index, int notify, int invalidateItems);
    virtual void SetItemSelected(unsigned int index, int select, int notify, int invalidateItem);
    virtual int IsItemSelected(int index);
    virtual void GetItemSize(unsigned int index, Point16* size);
    virtual const char* SetFirstVisibleItem(unsigned int index, int notify, unsigned int scrollArgument, int updateScrollbar);
    SelectableListControl(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId, int scrollControlId, unsigned short firstExtent, unsigned short secondExtent);
    void SetItemCount(unsigned int count, unsigned int context);

    unsigned int itemCount;
    unsigned int firstVisibleIndex;
    unsigned int visibleItemCount;
    int selectedIndex;
    int hoveredIndex;
    unsigned int lastSelectedIndex;
    unsigned long scrollbarId;
    short itemWidth;
    short itemHeight;
    short horizontalItemSpacing;
    short verticalItemSpacing;
    short itemsPerLine;
    Point16 layoutState;
    unsigned int backgroundColor;
    CUIScroll* scrollbar;
    Rect16* visibleItemBounds;
    unsigned int visibleItemCapacity;
};
#pragma pack(pop)
