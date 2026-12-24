#include "ui/DragDrop.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/TaggedRecordQueue.h"
#include "graphics/Cursor.h"
#include "platform/OSWindow.h"
#include "ui/Window.h"

namespace
{
enum DragMouseMessage
{
    MouseMoved = 0x101,
    PrimaryButtonPressed = 0x111,
    PrimaryButtonReleased = 0x112,
    SecondaryButtonPressed = 0x121,
    SecondaryButtonReleased = 0x122,
    AlternateMouseMoved = 0xc00
};

enum DragButton
{
    NoDragButton = 0,
    PrimaryDragButton = 1,
    SecondaryDragButton = 2
};

constexpr unsigned int MouseMessageFamily = 0x100;
constexpr unsigned int MouseMessageFamilyMask = 0xffffff00u;
constexpr unsigned short MouseEventCategory = 9;
constexpr unsigned short WindowMouseSourceKind = 0x10;

int CoordinateDistance(short first, short second)
{
    const int distance = int(first) - int(second);
    return distance < 0 ? -distance : distance;
}

unsigned int PackDragPosition(const Point16& position)
{
    return static_cast<unsigned short>(position.x)
        | (static_cast<unsigned int>(static_cast<unsigned short>(position.y)) << 16);
}
}

void DragDropManager::CreateAndAttachEntry(
    DragSourceEndpoint* owner, Point16* initialPosition, unsigned int buttons)
{
    if (dragObject || !owner)
        return;

    CDDObject* entry = owner->CreateDragObject(initialPosition);
    if (!entry)
        return;

    entry->completionHandler = owner;
    entry->dropTarget = nullptr;
    entry->initialPosition = PackDragPosition(*initialPosition);
    entry->currentPosition = PackDragPosition(*initialPosition);
    pressPosition = *initialPosition;
    BeginDrag(entry, buttons);
}

void DragDropManager::BeginDrag(CDDObject* object, unsigned int buttons)
{
    constexpr unsigned int primaryButton = 1;
    if (!dragObject && object && (buttons & primaryButton))
    {
        dragObject = object;
        pressedButton = primaryButton;
    }
}

void DragDropManager::UpdateDropTarget(CDDObject* object, DragTargetEndpoint* target, const Point16* position)
{
    if (!object)
        return;

    DragTargetEndpoint* previous = dragObject->dropTarget;
    if (previous != target)
    {
        if (previous)
            previous->ClearDragFeedback(dragObject);
        dragObject->dropTarget = target;
        DragTargetEndpoint* current = dragObject->dropTarget;
        if (current)
            current->AcceptDrop(dragObject);
    }

    dragObject->currentPosition = PackDragPosition(*position);
    dragObject->targetCursor = 0;
    dragObject->dropAccepted = target && target->UpdateDragFeedback(dragObject) ? 1 : 0;
}

void DragDropManager::GetDragCursor(int* output)
{
    CDDObject* object = dragObject;
    if (!object)
        return;
    if (object->dropTarget && object->targetCursor)
        *output = object->targetCursor;
    object = dragObject;
    int cursor;
    if (!object->dropTarget)
    {
        cursor = object->noTargetCursor;
        if (!cursor)
            cursor = noTargetCursor;
    }
    else if (!object->dropAccepted)
    {
        cursor = object->rejectedDropCursor;
        if (!cursor)
            cursor = rejectedDropCursor;
    }
    else
    {
        cursor = object->acceptedDropCursor;
        if (!cursor)
            cursor = acceptedDropCursor;
    }
    *output = cursor;
}

void DragDropManager::ProcessMouseEvent(
    DragSourceEndpoint* source, DragTargetEndpoint* target, int message, Point16* position, unsigned int time)
{
    switch (message)
    {
    case PrimaryButtonPressed:
    case SecondaryButtonPressed:
        if (pressedButton == NoDragButton)
        {
            pressedButton = message == PrimaryButtonPressed ? PrimaryDragButton : SecondaryDragButton;
            pressPosition = *position;
            pressTime = time;
        }
        return;

    case MouseMoved:
    {
        const short button = pressedButton;
        if (button == NoDragButton)
            return;

        if (dragObject)
        {
            UpdateDropTarget(dragObject, target, position);
            return;
        }

        bool activated = CoordinateDistance(pressPosition.x, position->x) >= horizontalDragThreshold;
        if (!activated)
            activated = CoordinateDistance(pressPosition.y, position->y) >= verticalDragThreshold;
        if (!activated)
            activated = time - pressTime >= dragDelay;

        if (activated && source)
        {
            CreateAndAttachEntry(source, &pressPosition, button);
            if (!dragObject)
                pressedButton = NoDragButton;
        }
        return;
    }

    case PrimaryButtonReleased:
    case SecondaryButtonReleased:
    {
        if (pressedButton == NoDragButton)
            return;

        if (pressedButton == PrimaryDragButton && message == PrimaryButtonReleased)
            pressedButton = NoDragButton;
        if (pressedButton == SecondaryDragButton && message == SecondaryButtonReleased)
            pressedButton = NoDragButton;
        if (pressedButton != NoDragButton)
            return;

        CDDObject* completedDrag = dragObject;
        if (!completedDrag)
            return;

        dragObject = nullptr;
        if (completedDrag->dropTarget && completedDrag->dropTarget->CanAcceptDrop(completedDrag))
        {
            if (completedDrag->completionHandler)
                completedDrag->completionHandler->CompleteDrag(completedDrag);
        }
        else if (completedDrag->completionHandler)
        {
            completedDrag->completionHandler->CancelDrag(completedDrag);
        }

        delete completedDrag;
        return;
    }
    }
}

int DispatchDragDropMouseEvent(void* event)
{
    DragMouseEvent* mouseEvent = static_cast<DragMouseEvent*>(event);
    DragDropManager* manager = g_dragDropManager;
    if (!manager || mouseEvent->category != MouseEventCategory || mouseEvent->sourceKind != WindowMouseSourceKind)
        return 1;

    CWindow* source = mouseEvent->source;
    OSWindow* owner = mouseEvent->owner;
    if (!source || !owner)
        return 1;

    Point16 position = mouseEvent->position;
    CDesktop* desktop = static_cast<CDesktop*>(source->CastTo(kDesktopRuntimeClassName));
    manager = g_dragDropManager;
    unsigned int message = mouseEvent->message == AlternateMouseMoved ? MouseMoved : mouseEvent->message;
    if ((message & MouseMessageFamilyMask) != MouseMessageFamily)
        return 1;

    if (desktop)
    {
        position.x = static_cast<short>(position.x + desktop->originX);
        position.y = static_cast<short>(position.y + desktop->originY);
    }

    if (message == PrimaryButtonReleased)
    {
        g_dragMouseOwner = nullptr;
        if (!manager->dragObject)
        {
            manager->pressedButton = 0;
            manager = g_dragDropManager;
        }
    }
    else
    {
        if (message == PrimaryButtonPressed)
            g_dragMouseOwner = owner;
        if (g_dragMouseOwner && desktop)
        {
            OSWindow* desktopOwner = desktop->inputDispatcher->focusedNativeWindow;
            if (desktopOwner != g_dragMouseOwner && desktopOwner)
                g_dragMouseOwner = nullptr;
        }
    }

    if (g_dragMouseOwner == owner || manager->dragObject)
    {
        if (desktop && desktop->modalWindow)
            source = desktop->modalWindow;

        DragSourceEndpoint* activationSource = nullptr;
        DragTargetEndpoint* dropTarget = nullptr;
        if (manager->dragObject)
            dropTarget = reinterpret_cast<DragTargetEndpoint*>(source->DispatchToHitChildren(&position));
        else
            activationSource = reinterpret_cast<DragSourceEndpoint*>(
                source->DispatchToMatchingChild(&manager->pressPosition));

        unsigned int time = mouseEvent->time;
        manager = g_dragDropManager;
        manager->ProcessMouseEvent(activationSource, dropTarget, message, &position, time);
    }
    return 1;
}

DragSourceEndpoint::~DragSourceEndpoint()
{
    if (!g_dragDropManager)
    {
        return;
    }
    CDDObject* attachedObject = g_dragDropManager->dragObject;
    if (attachedObject && attachedObject->completionHandler == this)
    {
        delete attachedObject;
        g_dragDropManager->dragObject = nullptr;
        g_dragDropManager->pressedButton = NoDragButton;
    }
}

DragTargetEndpoint::~DragTargetEndpoint()
{
    if (!g_dragDropManager)
    {
        return;
    }
    CDDObject* attachedObject = g_dragDropManager->dragObject;
    if (attachedObject && attachedObject->dropTarget == this)
    {
        attachedObject->dropTarget = nullptr;
    }
}

const char* CDDObject::GetClassName()
{
    return kCDDObjectRuntimeClassName;
}

void* CDDObject::CastTo(const char* className)
{
    if (className == kCDDObjectRuntimeClassName)
        return this;
    return CObject::CastTo(className);
}

CDDObject::CDDObject(unsigned int payload, CCursor* previewCursor, unsigned int storedWord, unsigned int type)
    : dragPayload(payload), storedDragWord(storedWord), dragType(type),
      completionHandler(nullptr), dropTarget(nullptr), dropAccepted(0),
      initialPosition(0), currentPosition(0), noTargetCursor(0), acceptedDropCursor(0),
      rejectedDropCursor(0), targetCursor(0), payloadArgument(previewCursor)
{
}

int InitializeDragDrop(void* receiver)
{
    g_dragDropManager = new DragDropManager;
    static_cast<TaggedRecordQueue*>(receiver)->RegisterCallback(DispatchDragDropMouseEvent, 0);
    return 0;
}

int ShutdownDragDrop()
{
    if (g_dragDropManager)
    {
        delete g_dragDropManager;
        g_dragDropManager = nullptr;
    }
    return 0;
}

unsigned int CDDObject::ReadFirstStoredDragWord()
{
    return storedDragWord;
}

unsigned int CDDObject::GetDragType()
{
    return dragType;
}

unsigned int CDDObject::GetDragPayload()
{
    return dragPayload;
}
