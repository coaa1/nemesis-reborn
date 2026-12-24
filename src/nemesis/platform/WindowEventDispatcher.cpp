#include "platform/WindowEventDispatcher.h"

#include "base/TaggedRecordQueue.h"
#include "game/MultiplayerSynchronizer.h"
#include "platform/OSWindow.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned short kDispatcherEventType = 8;
const unsigned int kMaximumEventsPerPass = 100;
}

WindowEventDispatcher::WindowEventDispatcher(void* receiver)
    : eventSink(static_cast<TaggedRecordQueue*>(receiver)),
      nativeWindows(nullptr),
      eventSourceId(0),
      eventSourceKind(1),
      focusedNativeWindow(nullptr),
      applicationActive(1)
{
}

WindowEventDispatcher::~WindowEventDispatcher()
{
    while (nativeWindows)
    {
        OSWindow* window = nativeWindows;
        if (focusedNativeWindow == window)
            focusedNativeWindow = nullptr;
        nativeWindows = window->nextNativeWindow;
        delete window;
    }
    if (eventSink)
        eventSink->ClearMatchingArguments(reinterpret_cast<int>(this));
}

void WindowEventDispatcher::PrepareOrDispatchType8Event(
    unsigned int notificationCode, unsigned int firstParameter, unsigned int secondParameter, void* outputEvent)
{
    WindowEvent localEvent;
    WindowEvent* event = outputEvent ? static_cast<WindowEvent*>(outputEvent) : &localEvent;

    event->type = kDispatcherEventType;
    event->source = reinterpret_cast<CWindow*>(this);
    event->sourceId = eventSourceId;
    event->sourceKind = eventSourceKind;
    event->secondParameter = secondParameter;
    event->notificationCode = notificationCode;
    event->firstParameter = firstParameter;
    event->sequence = g_nextEventSequence++;

    const unsigned int stamp = GetEventStamp();
    event->secondStamp = stamp;
    event->firstStamp = stamp;

    if (!outputEvent && eventSink)
    {
        eventSink->ProcessText(reinterpret_cast<short*>(event));
    }
}

unsigned int WindowEventDispatcher::ProcessEvents()
{
    OSWindow* window = nativeWindows;
    while (window)
    {
        // Updating a window may unlink it, so the successor is read first.
        OSWindow* current = window;
        window = current->nextNativeWindow;
        current->Update();
    }
    if (eventSink)
    {
        eventSink->DispatchThroughKeyLimit(GetEventStamp(), kMaximumEventsPerPass);
    }
    return 1;
}

void WindowEventDispatcher::RemoveAndDestroyChild(void* child)
{
    OSWindow** link = &nativeWindows;
    while (*link)
    {
        PlatformWindow* window = *link;
        if (window == child)
        {
            if (focusedNativeWindow == window)
            {
                focusedNativeWindow = nullptr;
            }
            *link = window->nextNativeWindow;
            delete window;
            return;
        }
        link = &window->nextNativeWindow;
    }
}
