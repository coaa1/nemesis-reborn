#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/TaggedRecordQueue.h"
#include "graphics/Cursor.h"

class CCursor;
class OSWindow;
class Point16;
class TaggedRecordQueue;

#pragma pack(push, 2)
class WindowEventDispatcher : public CObject
{
public:
    virtual ~WindowEventDispatcher();
    virtual unsigned int ProcessEvents();
    virtual void PrepareOrDispatchType8Event(unsigned int notificationCode, unsigned int firstParameter, unsigned int secondParameter, void* outputEvent);
    virtual void RequestQuit();
    virtual void* Clone();
    virtual void RemoveAndDestroyChild(void* child);
    virtual void DispatchWindowAtScreenPoint(const Point16* screenPosition);
    virtual OSWindow* ReadCursorAndDispatchWindow(Point16* cursorPosition);
    virtual int ShowSystemCursor();
    virtual void HideSystemCursor();
    virtual void TransferMouseCapture(OSWindow* targetWindow);
    virtual unsigned int GetCursorResourceId();
    virtual void* SetCursorResource(CCursor* cursor);
    virtual void AttachWindowAndApplySettings(OSWindow* attachedWindow);
    virtual int IsKeyDown(unsigned int virtualKey);
    virtual void DispatchFocusedWindow();
    virtual void SetWindowFocus(OSWindow* window);
    virtual unsigned int GetCurrentDisplayMode();
    virtual int ApplyEnumeratedDisplayMode(unsigned short displayModeIndex);
    virtual unsigned int GetNextDisplayMode(unsigned int modeNumber);
    virtual int GetDisplayModeDimensionsAndPixelFormat(unsigned int modeNumber, unsigned short* width, unsigned short* height, unsigned short* pixelFormat);
    virtual unsigned int GetEventStamp();
    virtual int PlaySystemBeep();
    virtual void ExportEmbeddedBinaryResource(int message, const char* resourceAndDestination);
    virtual void DisplayMessage(int messageType, const char* text);
    WindowEventDispatcher(void* receiver);

    TaggedRecordQueue* eventSink;
    OSWindow* nativeWindows;
    unsigned int eventSourceId;
    unsigned short eventSourceKind;
    OSWindow* focusedNativeWindow;
    int applicationActive;
};
#pragma pack(pop)
