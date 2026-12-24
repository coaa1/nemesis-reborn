#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Window.h"

class CBitmap;
class CBrowseable;
class CUIDialog;
class CUITextW;
class CVXRLEImage;
class CWindow;
class InterfaceDialog;
struct LayoutNotification;
class Rect16;
class TemplatePropertyReader;
class WindowEventDispatcher;

#pragma pack(push, 2)
class CUIDialog : public CWindow, virtual public CObject
{
public:
    virtual ~CUIDialog();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual CWindow* FindWindowAtPoint(const void* point, int* cursorId);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual int CaptureLayoutReferenceAndNotifyChildren();
    virtual int Close(unsigned int result);
    virtual const char* CreateDesktop(void* owner);
    virtual unsigned int ResolveChildCommandCode(unsigned int key, unsigned int modifiers);
    virtual void ModifyChildFlags(unsigned int childId, unsigned int setBits, unsigned int clearBits, unsigned int redraw);
    virtual void* FindChildOfClass(unsigned int childId, const char* className);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIDialog(CWindow* parentWindow, unsigned int initialBounds, unsigned int initialFlags);
    void RefreshNotes();
    void SelectNoteAndShowLocation(stl::string name);
    CUIDialog(const CUIDialog& source) : CWindow(const_cast<CUIDialog*>(&source), nullptr, 2),
        layoutReferenceBounds(source.layoutReferenceBounds), dragMode(source.dragMode),
        backReference(source.backReference), initialFocusControlId(source.initialFocusControlId),
        cancelButtonId(source.cancelButtonId), defaultButtonId(source.defaultButtonId),
        minWidth(source.minWidth), minHeight(source.minHeight), maxWidth(source.maxWidth), maxHeight(source.maxHeight),
        layoutState(source.layoutState)
    {
        lastDragPoint[0] = source.lastDragPoint[0];
        lastDragPoint[1] = source.lastDragPoint[1];
    }
    CUIDialog(CUIDialog& source) : CWindow(&source, nullptr, 2),
        layoutReferenceBounds(source.layoutReferenceBounds), dragMode(source.dragMode),
        backReference(source.backReference), initialFocusControlId(source.initialFocusControlId),
        cancelButtonId(source.cancelButtonId), defaultButtonId(source.defaultButtonId),
        minWidth(source.minWidth), minHeight(source.minHeight), maxWidth(source.maxWidth), maxHeight(source.maxHeight),
        layoutState(source.layoutState)
    {
        lastDragPoint[0] = source.lastDragPoint[0];
        lastDragPoint[1] = source.lastDragPoint[1];
    }

    Rect16 layoutReferenceBounds;
    unsigned short dragMode;
    CUIDialog** backReference;
    unsigned long initialFocusControlId;
    unsigned long cancelButtonId;
    unsigned long defaultButtonId;
    short minWidth;
    short minHeight;
    short maxWidth;
    short maxHeight;
    unsigned short layoutState;
    short lastDragPoint[2];
};

class InterfaceDialog : public CUIDialog
{
public:
    virtual ~InterfaceDialog()
    {
    }
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    virtual unsigned int ResolveChildCommandCode(unsigned int key, unsigned int modifiers);
    virtual const char* LoadFromProperties(TemplatePropertyReader* properties, unsigned int flags);
    virtual const char* LoadFromFile(const char* path, const char* name, const char* paramsName, unsigned int flags);
    InterfaceDialog(CWindow* parent);
    void FocusNextControl();
    void SelectTab(unsigned int tabId);
    unsigned int GetSelectedRadioButtonId(unsigned int groupId);
    void SelectRadioButton(unsigned int groupId, int buttonId);
    CVXRLEImage* ImportShadowImage(const char* name, int statusControlId, int* variations, int* frames, CBitmap** sequenceOut);
    CVXRLEImage* ImportLayerImage(const char* layerName, int statusControlId, int* variations, int* frames, CBitmap* colorMask);
    void ResetImportControls();
    InterfaceDialog(const InterfaceDialog& source) : CUIDialog(source), interfaceState(source.interfaceState)
    {
    }
    InterfaceDialog(InterfaceDialog& source) : CUIDialog(source), interfaceState(source.interfaceState)
    {
    }
    const char* LoadFromFile(const char* path, const char* name, const char* paramsName,
        const unsigned char* arguments)
    {
        return LoadFromFile(path, name, paramsName, reinterpret_cast<unsigned int>(arguments));
    }
    void HandleTabNavigation(unsigned int message, unsigned int key, unsigned int keyData)
    {
        enum { dialogKeyRelease = 0x8202, keyRelease = 0x202, tabKey = 9, controlKey = 17 };
        if ((message == dialogKeyRelease || message == keyRelease) &&
            static_cast<unsigned short>(key) == tabKey && desktop->focusedWindow)
        {
            if (!desktop->inputDispatcher->IsKeyDown(controlKey))
                FocusNextControl();
        }
        CUIDialog::HandleKeyEvent(message, key, keyData);
    }
    void DrawContents(void* renderer, Rect16* bounds)
    {
    }

    unsigned int interfaceState;
};

// A window notification carrying layout rectangles and its current recipient.
struct LayoutNotification
{

    unsigned short sourceKind;
    CWindow* recipient;
    unsigned short type;
    CWindow* source;
    unsigned int code;
    Rect16* newBounds;
    Rect16* oldBounds;
    unsigned int firstStamp;
    unsigned int secondStamp;
    unsigned int sequence;
};

class LayoutEventDialog : public InterfaceDialog
{
public:
    virtual ~LayoutEventDialog();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    LayoutEventDialog(unsigned int argument, unsigned int initialProperty, unsigned int initialResource, unsigned int initialWindowProperty);
    const char* ApplyStoredLayout(int key);

    unsigned int selectedVariantId;
    short horizontalPositionWeight;
    short horizontalSizeWeight;
    short horizontalRemainderWeight;
    short verticalPositionWeight;
    short verticalSizeWeight;
    short verticalRemainderWeight;
    Rect16 savedBounds;
    CBrowseable* browseable;
    unsigned int (__cdecl *layoutCallback)(LayoutNotification*);
};

class ModalTextDialog : public InterfaceDialog
{
public:
    virtual ~ModalTextDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    ModalTextDialog(CWindow* parent, int (*shortcutCallback)(int, int)) : InterfaceDialog(parent), callback(shortcutCallback), callbackResult(-1)
    {
    }

    int (__cdecl *callback)(int, int);
    int callbackResult;
};

class ModalLayoutDialog : public InterfaceDialog
{
public:
    virtual ~ModalLayoutDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    ModalLayoutDialog(CWindow* parent, unsigned char* completion) : InterfaceDialog(parent), completionFlag(completion)
    {
    }

    unsigned char* completionFlag;
};
#pragma pack(pop)

int ForwardDialogHitTest(void* context, int x, int y);
int RunModalTextDialog(WindowEventDispatcher* eventLoop, const char* resourcePath, const char* text, int textControlId, void (*idleCallback)(), const unsigned char* argumentBlock, int (*shortcutCallback)(int key, int keyData));
void ShowModalDialog(const char* filename);
bool PositionControlsBesideText(CWindow* parent, CUITextW* text, CWindow* leftControl, CWindow* rightControl);
bool PositionNamedControlsBesideDialogText(CWindow* control, unsigned int unused, unsigned int controlId, unsigned int parentId);

extern const char* kUpdatingPropertyDialogClassName;
