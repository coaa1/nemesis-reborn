#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Item.h"
#include "graphics/Bitmap.h"
#include "graphics/Cursor.h"
#include "platform/CRuntime.h"
#include "platform/OSWindow.h"
#include "ui/Window.h"

class CBitmap;
class CCursor;
class CDDObject;
class CVXItem;
class CWindow;
class DragDropManager;
class DragSourceEndpoint;
class DragTargetEndpoint;
class OSWindow;
class Point16;

#pragma pack(push, 2)
// Provisional polymorphic drag source whose destruction removes its active attachment; minimum observed size.
class DragSourceEndpoint
{
public:
    virtual ~DragSourceEndpoint();
    virtual CDDObject* CreateDragObject(Point16* position);
    virtual void CompleteDrag(void* object);
    virtual void CancelDrag(void* object);
};

// Provisional polymorphic drag target cleared from active attachments during destruction; minimum observed size.
class DragTargetEndpoint
{
public:
    virtual ~DragTargetEndpoint();
    virtual int CanAcceptDrop(CDDObject* dragObject);
    virtual void AcceptDrop(void* object);
    virtual int UpdateDragFeedback(CDDObject* dragObject);
    virtual void ClearDragFeedback(void* object);
};

class CDDObject : virtual public CObject
{
public:
    virtual unsigned int GetDragPayload();
    virtual unsigned int ReadFirstStoredDragWord();
    virtual unsigned int GetDragType();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CDDObject(unsigned int payload, CCursor* previewCursor, unsigned int storedWord, unsigned int type);
    Point16 GetCursorPosition() const
    {
        Point16 cursor;
        cursor.x = static_cast<short>(currentPosition);
        cursor.y = static_cast<short>(currentPosition >> 16);
        return cursor;
    }
    CDDObject(const char* typeName, CCursor* previewCursor, CVXItem* item, unsigned int ownerHandle)
        : CDDObject(reinterpret_cast<unsigned int>(typeName), previewCursor, reinterpret_cast<unsigned int>(item),
                    ownerHandle)
    {
    }

    unsigned int dragPayload;
    unsigned int storedDragWord;
    unsigned int dragType;
    DragSourceEndpoint* completionHandler;
    DragTargetEndpoint* dropTarget;
    int dropAccepted;
    unsigned int initialPosition;
    unsigned int currentPosition;
    int noTargetCursor;
    int acceptedDropCursor;
    int rejectedDropCursor;
    int targetCursor;
    CCursor* payloadArgument;
};

// Packed drag state containing active object, button, feedback defaults, and activation thresholds.
class DragDropManager
{
public:
    virtual void BeginDrag(CDDObject* object, unsigned int buttons);
    virtual void CreateAndAttachEntry(DragSourceEndpoint* owner, Point16* initialPosition, unsigned int buttons);
    virtual void UpdateDropTarget(CDDObject* object, DragTargetEndpoint* target, const Point16* position);
    virtual void GetDragCursor(int* output);
    virtual void ProcessMouseEvent(DragSourceEndpoint* source, DragTargetEndpoint* target, int message, Point16* position, unsigned int time);
    DragDropManager()
        : dragObject(nullptr), pressedButton(0), activationArgument(0),
          noTargetCursor(0), acceptedDropCursor(0), rejectedDropCursor(0),
          pressPosition{0, 0}, dragDelay(2000), horizontalDragThreshold(5), verticalDragThreshold(5)
    {
    }

    CDDObject* dragObject;
    short pressedButton;
    unsigned int activationArgument;
    int noTargetCursor;
    int acceptedDropCursor;
    int rejectedDropCursor;
    unsigned int pressTime;
    Point16 pressPosition;
    unsigned int dragDelay;
    short horizontalDragThreshold;
    short verticalDragThreshold;
};

// Bitmap and cursor position used to place drag feedback.
struct DragBitmapPlacement
{

    void** virtualTable;
    CBitmap* bitmap;
    Point16 cursorPosition;
};

// Mouse notification containing source, owner, position, and timestamp.
struct DragMouseEvent
{

    unsigned short sourceKind;
    CWindow* source;
    unsigned short category;
    OSWindow* owner;
    unsigned int message;
    Point16 position;
    unsigned char reserved[4];   // second event parameter of the shared 36-byte event record; not read by DispatchDragDropMouseEvent
    unsigned char reserved2[4];   // first time stamp of the shared 36-byte event record; not read by DispatchDragDropMouseEvent
    unsigned int time;
};
#pragma pack(pop)

int DispatchDragDropMouseEvent(void* event);
int InitializeDragDrop(void* receiver);
int ShutdownDragDrop();

extern const char* const kCDDObjectRuntimeClassName;
extern OSWindow* g_dragMouseOwner;
extern DragDropManager* g_dragDropManager;
