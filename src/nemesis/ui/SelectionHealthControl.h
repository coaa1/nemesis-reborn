#pragma once
#include "base/Geometry.h"
#include "game/Item.h"
#include "graphics/Bitmap.h"
#include "graphics/Cursor.h"
#include "ui/DragDrop.h"
#include "ui/QueuedActionControl.h"
#include "ui/SelectionRequirement.h"
#include "ui/SpecialsControl.h"
#include "ui/Window.h"
#include "world/MapObject.h"

class CBitmap;
class CCursor;
class CDDObject;
class CVXItem;
class CVXMapObj;
class CVXUISpecials;
class CWindow;
struct DisplaySettings;
class InventoryDragSource;
class InventoryDragTarget;
class Point16;

#pragma pack(push, 2)
// Creates item drag objects and forwards inventory drag notifications to the interface root.
class InventoryDragSource : public DragSourceEndpoint
{
public:
    virtual ~InventoryDragSource()
    {
    }
    virtual CDDObject* CreateDragObject(Point16* position);
    virtual void CompleteDrag(void* object);
    virtual void CancelDrag(void* object);
};

class ItemInventoryControl : public QueuedActionControl
{
public:
    virtual ~ItemInventoryControl();
    virtual int HandleEvent(void* event);
    virtual int DispatchToMatchingChild(int query);
    virtual int DispatchToHitChildren(int query);
    virtual const char* GetText(int unused);
    virtual void HandleItemEvent(unsigned int index, unsigned int event);
    ItemInventoryControl(CWindow* parent);
    void PopulateSelectedObjectItems();

    InventoryDragSource selectionDisplayId;
    DisplaySettings displaySettings;
    CCursor dragCursor;
    CBitmap* backImage;
    CBitmap* backGlowImage;
    unsigned long glowInterval;
    unsigned long glowPeriod;
    unsigned int glowStartTime;
    int glowPhase;
    CVXItem* glowSuspended;
    CVXUISpecials* specialsControl;
    char itemDescription[512];
};

// Drag target that gives a dragged inventory item to the unit or item holder under the cursor, or drops it on the ground.
class InventoryDragTarget : public DragTargetEndpoint
{
public:
    virtual ~InventoryDragTarget()
    {
    }
    virtual int CanAcceptDrop(CDDObject* dragObject);
    virtual int UpdateDragFeedback(CDDObject* dragObject);
    InventoryDragTarget()
    {
    }

    CVXMapObj* highlightedObject;
};
#pragma pack(pop)

void InitializeSharedInventoryDragEndpoint();
void DestroySharedInventoryDragEndpointAtExit();

extern InventoryDragTarget g_sharedInventoryDragEndpointVtable;
