#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "game/CommandRegistry.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/SelectionRequirement.h"
#include "ui/Window.h"
#include "world/MapObject.h"

class CBitmap;
class CVXImage;
class CVXScriptObj;
class CWindow;
class CommandDefinition;
struct DisplaySettings;
class Point16;
struct QueueDisplayItem;
class QueuedActionControl;
class Rect16;
class ResourceReaderInterface;
class SelectionRequirement;
class SharedBitmap;

#pragma pack(push, 2)
// Queue display record containing graphics, progress, numeric label, and command-associated data.
struct QueueDisplayItem
{
    unsigned short GetItemHandle() const
    {
        // Item lists keep the handle of the item where command queues keep the command.
        return static_cast<unsigned short>(reinterpret_cast<unsigned int>(command));
    }

    SharedBitmap* icon;
    unsigned int iconColorKeyEnabled;
    CBitmap* overlayBitmap;
    unsigned int overlayParameter;
    unsigned int progressValue;
    unsigned int progressMaximum;
    int displayCount;
    CommandDefinition* command;
    unsigned int commandId;
    int additionalDisplayValues[2];
};

class QueuedActionControl : public CUIControl
{
public:
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void DrawItem(void* renderer, const QueueDisplayItem* item, int x);
    virtual void HandleItemEvent(unsigned int index, unsigned int event);
    QueuedActionControl(CWindow* parent);
    int HitTestItem(const Point16* point);
    int UpdateCommandQueue(CVXScriptObj* source, CBitmap* overlay, int* changed);
    unsigned int AppendSelectionQueueItem(const QueueDisplayItem* item);
    void RemoveItem(int index);
    int GetItemCount();
    QueueDisplayItem* GetItem(int index);

    unsigned int selectionFlags;
    unsigned long iconYOffset;
    unsigned long progressBarYOffset;
    unsigned long countTextYOffset;
    int hoveredItemIndex;
    unsigned long progressBarWidth;
    unsigned int itemSequence;
    unsigned int countTextColor;
    int pressedItemIndex;
    int drawIconLast;
    unsigned int displayState;
    CBitmap* progressBarBitmap;
    ResourceReaderInterface* countFont;
    unsigned long maximumGap;
    unsigned long minimumGap;
    unsigned long itemWidth;
    unsigned long hitHeight;
    stl::list<QueueDisplayItem> items;
};

class SelectionSplitActionControl : public CUIControl
{
public:
    virtual ~SelectionSplitActionControl();
    virtual int HandleEvent(void* event);
    SelectionSplitActionControl(CWindow* parent);

    DisplaySettings displaySettings;
    QueuedActionControl* firstQueue;
    QueuedActionControl* secondQueue;
    unsigned long firstControlId;
    unsigned long secondControlId;
};

class SelectionBoundActionControl : public QueuedActionControl
{
public:
    virtual ~SelectionBoundActionControl();
    virtual int HandleEvent(void* event);
    virtual void DrawItem(void* renderer, const QueueDisplayItem* item, int x);
    virtual void HandleItemEvent(unsigned int index, unsigned int event);
    void CancelSelectedObjectQueuedAction(unsigned int index);
    SelectionBoundActionControl(CWindow* parent);

    SelectionRequirement selectionRequirement;
    CBitmap* queueOverlay;
    SharedBitmap* firstItemOverlay;
    CVXImage* selectionImage;
    unsigned int nextRefreshFrame;
};
#pragma pack(pop)

void CalculateItemRowLayout(const short* bounds, unsigned int count, int itemWidth, int minimumGap, int maximumGap, int* gap, unsigned int* step, unsigned int* remainder);
