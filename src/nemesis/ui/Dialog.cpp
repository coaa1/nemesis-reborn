#include "ui/Dialog.h"

#include "app/Application.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "editor/TestResultsWindow.h"
#include "game/MapNotes.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptNotes.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "platform/OSWindow.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/Browseable.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotesWindow.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/MapFileCodec.h"
#include "world/MapResourceData.h"

#include "stl/string.h"

namespace
{
enum DialogFlag
{
    DialogVisible = 0x2,
    DialogModal = 0x400,
    DialogNativeOwned = 0x800,
    DialogLayoutReady = 0x1000
};

const unsigned int ModalTextControlId = 0x1007f;
const unsigned int ModalLeftControlId = 0x75ee;
const unsigned int ModalRightControlId = 0x75ef;
const int TextControlMargin = 20;

enum DialogNotification
{
    DialogInitializeChildren = 0x02dfbdfb,
    DialogCaptureChildLayout = 0x02dfbdfc,
    DialogClosed = 0x02dfbdfd,
    DialogNativeBoundsChanged = 0x02897123,
    DialogActivateDefault = 0x02babde4,
    ButtonActivated = 0x12345604
};

void SaveControlLayoutReference(CWindow* parent, CUIControl* control)
{
    control->layoutReferenceBounds.left = static_cast<short>(control->bounds[0] - parent->bounds[0]);
    control->layoutReferenceBounds.top = static_cast<short>(control->bounds[1] - parent->bounds[1]);
    control->layoutReferenceBounds.right = static_cast<short>(control->bounds[2] - parent->bounds[0]);
    control->layoutReferenceBounds.bottom = static_cast<short>(control->bounds[3] - parent->bounds[1]);
}

enum DialogConstants
{
    MouseMove = 0x101,
    MousePress = 0x111,
    MouseRelease = 0x112,
    AlternateMousePress = 0x8111,
    CaptureLost = 3,
    KeyPress = 0x202,
    AlternateKeyPress = 0x8202,
    MoveDialog = 0x15,
    ResizeLeft = 1,
    ResizeRight = 2,
    ResizeTop = 4,
    ResizeBottom = 8,
    ChildLayoutNotification = 0x02dfbdfa,
    DesktopBoundsNotification = 0x02897123,
    DefaultButtonNotification = 0x02babde4,
    ButtonCommand = 0x12345604,
    OwnsDesktop = 0x800,
    FocusableControl = 0x400,
    VisibleChild = 2,
    HiddenTabChild = 0x8000,
    TabButtonKind = 0x30000
};

const unsigned int TabGroupMask = 0xff000000u;
const unsigned int ControlKindMask = 0x00ff0000u;
const unsigned int ControlNumberMask = 0x0000ffffu;
const unsigned int RadioGroupMask = 0xffffff00u;
const unsigned int RadioButtonMask = 0x000000ffu;
const unsigned int NoSelectedRadioButton = 0xffffffffu;

short ConstrainDialogExtent(short extent, short minimum, short maximum)
{
    if (extent > maximum)
        return maximum;
    if (extent < minimum)
        return minimum;
    return extent;
}

constexpr unsigned int keyDownMessage = 0x202;
constexpr unsigned int repeatedKeyDownMessage = 0x8202;
constexpr unsigned short escapeKey = 0x1b;
constexpr unsigned short enterKey = 0x0d;
constexpr unsigned int desktopResizedNotification = 0x02897123;
constexpr unsigned int defaultActionNotification = 0x02babde4;
constexpr unsigned int buttonPressedNotification = 0x12345604;
constexpr unsigned int dialogDesktopFlag = 0x800;

void PressDialogButton(CUIDialog& dialog, unsigned long buttonId)
{
    CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(buttonId, g_cUIButtonClassName));
    if (button)
        button->NotifyControl(button->targetId, buttonPressedNotification, buttonId, 0, 0);
}

enum
{
    queryLayoutDialog = 0x02867354,
    resizeLayout = 0x02dfbdfa,
    captureLayout = 0x02dfbdfb,
    recaptureLayout = 0x02dfbdfc,
    controlNotification = 0x12345604,
    keyReleaseMessage = 0x202,
    pendingCallbackResult = -1,
    nativeWindowProperty = 0x20004,
    hiddenWindowFlag = 2,
    activeWindowFlag = 1,
    initializationFlagArgument = 0x400
};

void CopyLayoutState(LayoutEventDialog& dialog, const CUIControl& control)
{
    dialog.savedBounds = control.layoutReferenceBounds;
    dialog.horizontalPositionWeight = control.leftResizeWeight;
    dialog.horizontalSizeWeight = control.widthResizeWeight;
    dialog.horizontalRemainderWeight = control.rightResizeWeight;
    dialog.verticalPositionWeight = control.topResizeWeight;
    dialog.verticalSizeWeight = control.heightResizeWeight;
    dialog.verticalRemainderWeight = control.bottomResizeWeight;
}

enum NoteDialogControlId
{
    noteListId = 0x1002,
    noteTextId = 0x1003,
    emptyNoteListStatusId = 0x1010
};

enum
{
    visibleWindowFlag = 2,
    controlActivatedNotification = 0x12345604,
    callbackPending = -1
};

constexpr unsigned int noteTitleId = 0x1003;
constexpr unsigned int emptyNoteStatusId = 0x1010;
constexpr unsigned int visibleFlag = 2;
constexpr unsigned int firstChildCommand = 0x10001;
constexpr unsigned int lastChildCommand = 0x10015;
constexpr unsigned int childCommandBase = 0x10000;

enum ImportControl
{
    ImportPathControlId = 0x200,
    ImportStatusControlId = 0x400,
    ShadowStatusControlId = 0x405
};

const int ImportPathCapacity = 2048;
const int SequencePrefixCapacity = 128;
const int CreateFileMode = 0xe;
const unsigned int ShadowReplacementColor = 0x00ff00;
const unsigned int TransparentMarkerColor = 0xff00ff;

void BuildImportPath(char* path, const char* directory, const char* relativeName)
{
    CopyString(path, directory);
    AppendString(path, relativeName);
}

CBitmap* LoadSequence(const char* directory, int* variations, int* frames)
{
    char sequencePrefix[SequencePrefixCapacity];
    CopyString(sequencePrefix, kEmptyTextLiteral);
    return LoadTiledBitmap(variations, frames, directory, sequencePrefix);
}

CBitmap* LoadColorVariant(const char* directory, const char* colorDirectory, int* variations, int* frames)
{
    char path[ImportPathCapacity];
    BuildImportPath(path, directory, colorDirectory);
    return LoadSequence(path, variations, frames);
}

void SaveColorVariants(CBitmap* red, CBitmap* green, CBitmap* blue)
{
    SaveBitmapToFile("import_temp//red.bmp", red, -1);
    SaveBitmapToFile("import_temp//green.bmp", green, -1);
    SaveBitmapToFile("import_temp//blue.bmp", blue, -1);
}

// Returns the message to show when the image could not be written to the temporary folder.
const char* SaveImportedImage(CVXRLEImage* image, const char* name)
{
    char path[ImportPathCapacity];
    BuildImportPath(path, "import_temp/", name);
    AppendString(path, ".rle");

    const char* error;
    CFile* output = g_openFile(path, CreateFileMode, &error);
    if (error)
    {
        return "Cannot create animation file ";
    }
    error = image->SaveToStream(output, 0);
    delete output;
    return error ? "Cannot write to the temp folder (import_temp/)" : nullptr;
}

void ShowImportSummary(CUITextW* status, int variations, int frames)
{
    char summary[128];
    sprintf(summary, "Ok, %d variations, %d frames", variations, frames);
    status->SetText(summary, 1);
}

// The layer loaders report their own failures in the status control and return false.
bool LoadSingleLayer(const char* path, CUITextW* status, int* variations, int* frames, CVXRLEImage** image)
{
    *image = new CVXRLEImage;
    if ((*image)->LoadFromFile(path, 1, 1, 1))
    {
        status->SetText("Cannot create the image", 1);
        delete *image;
        return false;
    }
    *frames = 1;
    *variations = 1;
    status->SetText("OK, single image found", 1);
    return true;
}

bool LoadLayerSequence(const char* directory, CUITextW* status, int* variations, int* frames,
    CBitmap* colorMask, CVXRLEImage** image)
{
    CBitmap* sequence = LoadSequence(directory, variations, frames);
    if (!sequence)
    {
        status->SetText("Cannot load state sequence", 1);
        return false;
    }
    ApplyColorMask24(sequence, colorMask, ShadowReplacementColor, TransparentMarkerColor);
    SaveBitmapToFile("import_temp//single.bmp", sequence, -1);

    *image = new CVXRLEImage;
    const char* error = (*image)->QuantizeAndEncodeBitmapCells(sequence, *variations, *frames);
    delete sequence;
    if (error)
    {
        status->SetText("Cannot create RLE image", 1);
        delete *image;
        return false;
    }
    return true;
}

bool LoadLayerColorVariants(const char* directory, CUITextW* status, int* variations, int* frames,
    CBitmap* colorMask, CVXRLEImage** image)
{
    CBitmap* red = LoadColorVariant(directory, "red/", variations, frames);
    CBitmap* green = LoadColorVariant(directory, "green/", variations, frames);
    CBitmap* blue = LoadColorVariant(directory, "blue/", variations, frames);
    SaveColorVariants(red, green, blue);
    ApplyColorMask24(red, colorMask, ShadowReplacementColor, TransparentMarkerColor);
    ApplyColorMask24(green, colorMask, ShadowReplacementColor, TransparentMarkerColor);
    ApplyColorMask24(blue, colorMask, ShadowReplacementColor, TransparentMarkerColor);
    SaveColorVariants(red, green, blue);

    *image = new CVXRLEImage;
    const char* error = (*image)->EncodeColorVariantBitmapCells(red, green, blue, *variations, *frames);
    if (error)
    {
        status->SetText("Cannot create RLE image", 1);
        delete *image;
    }
    delete blue;
    delete green;
    delete red;
    return !error;
}

// Leaves *image untouched when the directory holds none of the supported layouts.
bool LoadLayer(const char* directory, CUITextW* status, int* variations, int* frames,
    CBitmap* colorMask, CVXRLEImage** image)
{
    char path[ImportPathCapacity];
    BuildImportPath(path, directory, "state.bmp");
    if (g_fileExists(path))
    {
        return LoadSingleLayer(path, status, variations, frames, image);
    }

    BuildImportPath(path, directory, "state1x0000.bmp");
    if (g_fileExists(path))
    {
        return LoadLayerSequence(directory, status, variations, frames, colorMask, image);
    }

    BuildImportPath(path, directory, "red/state1x0001.bmp");
    if (g_fileExists(path))
    {
        return LoadLayerColorVariants(directory, status, variations, frames, colorMask, image);
    }
    return true;
}
}

const char* CUIDialog::GetClassName()
{
    return kUpdatingPropertyDialogClassName;
}

void* CUIDialog::CastTo(const char* className)
{
    if (className == kUpdatingPropertyDialogClassName)
        return this;
    return CWindow::CastTo(className);
}

CUIDialog::CUIDialog(CWindow* parentWindow, unsigned int initialBounds, unsigned int initialFlags)
    : CWindow(parentWindow, reinterpret_cast<const void*>(initialBounds), initialFlags),
      dragMode(0), backReference(nullptr), initialFocusControlId(0), cancelButtonId(0),
      defaultButtonId(0), layoutState(0)
{
    for (unsigned int coordinate = 0; coordinate < 4; ++coordinate)
        layoutReferenceBounds[coordinate] = bounds[coordinate];
    lastDragPoint[0] = 0;
    lastDragPoint[1] = 0;
    ModifyFlags(0, DialogLayoutReady, 1);
}

CUIDialog::~CUIDialog()
{
    if (backReference)
        *backReference = nullptr;
    if (desktop && desktop->owner)
        desktop->owner->dialogHitTestContext = nullptr;
}

int CUIDialog::Initialize()
{
    for (unsigned int coordinate = 0; coordinate < 4; ++coordinate)
        layoutReferenceBounds[coordinate] = bounds[coordinate];
    for (CWindow* child = lastChild; child; child = child->previousSibling)
        SubmitTimedEvent(child, DialogInitializeChildren, 0, 0, 0);
    Invalidate(nullptr, 0);

    if (HasFlags(DialogModal))
    {
        desktop->SetModalWindow(this);
        if (!initialFocusControlId)
            desktop->SetFocus(this);
    }
    if (initialFocusControlId)
    {
        CWindow* focusControl = FindChildById(initialFocusControlId);
        desktop->SetFocus(focusControl);
    }
    ModifyFlags(DialogLayoutReady, 0, 1);
    return 0;
}

int CUIDialog::CaptureLayoutReferenceAndNotifyChildren()
{
    for (unsigned int coordinate = 0; coordinate < 4; ++coordinate)
        layoutReferenceBounds[coordinate] = bounds[coordinate];
    for (CWindow* child = lastChild; child; child = child->previousSibling)
        SubmitTimedEvent(child, DialogCaptureChildLayout, 0, 0, 0);
    return 0;
}

int CUIDialog::Close(unsigned int result)
{
    if (flags & DialogNativeOwned)
    {
        desktop->owner->dialogHitTestContext = nullptr;
        desktop->inputDispatcher->RemoveAndDestroyChild(desktop->owner);
        return 0;
    }
    int notificationResult = SubmitTimedEvent(parent, DialogClosed, result, 0, 0);
    if (notificationResult)
        return notificationResult;
    Invalidate(nullptr, 0);
    CWindow* parentWindow = parent;
    delete this;
    for (CWindow* child = parentWindow->lastChild; child; child = child->previousSibling)
    {
        if (child->HasFlags(DialogModal))
        {
            parentWindow->desktop->SetModalWindow(child);
            break;
        }
    }
    return 0;
}

void CUIDialog::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    const Rect16& requested = *static_cast<const Rect16*>(newBounds);
    if (bounds[0] == requested.left && bounds[2] == requested.right &&
        bounds[1] == requested.top && bounds[3] == requested.bottom)
        return;

    if (!moveChildren)
    {
        CWindow::SetBounds(newBounds, redraw, 0);
        return;
    }

    short deltaX = static_cast<short>(requested.left - bounds[0]);
    short deltaY = static_cast<short>(requested.top - bounds[1]);
    for (CWindow* child = firstChild; child; child = child->nextSibling)
    {
        if (!SubmitTimedEvent(child, ChildLayoutNotification,
            reinterpret_cast<unsigned int>(newBounds),
            reinterpret_cast<unsigned int>(&layoutReferenceBounds), 0))
        {
            Rect16 translated;
            translated.right = static_cast<short>(child->bounds[2] + deltaX);
            translated.bottom = static_cast<short>(child->bounds[3] + deltaY);
            translated.left = static_cast<short>(child->bounds[0] + deltaX);
            translated.top = static_cast<short>(child->bounds[1] + deltaY);
            child->SetBounds(&translated, 0, 1);
        }
    }
    CWindow::SetBounds(newBounds, 1, 0);
}

void CUIDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* point = reinterpret_cast<const Point16*>(argument);
    switch (message)
    {
    case MouseMove:
    {
        Point16 next = *point;
        unsigned short mode = dragMode;
        if (mode)
        {
            Rect16 rectangle = {bounds[0], bounds[1], bounds[2], bounds[3]};
            lastDragPoint[0] = static_cast<short>(lastDragPoint[0] - point->x);
            lastDragPoint[1] = static_cast<short>(lastDragPoint[1] - point->y);
            short deltaY = lastDragPoint[1];
            if (mode == MoveDialog)
            {
                rectangle.left = static_cast<short>(rectangle.left - lastDragPoint[0]);
                rectangle.right = static_cast<short>(rectangle.right - lastDragPoint[0]);
                rectangle.top = static_cast<short>(rectangle.top - deltaY);
                rectangle.bottom = static_cast<short>(rectangle.bottom - deltaY);
            }
            else
            {
                if (mode & ResizeTop)
                {
                    rectangle.top = static_cast<short>(rectangle.top - deltaY);
                    short height = static_cast<short>(rectangle.bottom - rectangle.top + 1);
                    short limited = ConstrainDialogExtent(height, minHeight, maxHeight);
                    if (height != limited)
                    {
                        rectangle.top = static_cast<short>(rectangle.bottom - limited + 1);
                        next.y = rectangle.top;
                    }
                }
                if (mode & ResizeBottom)
                {
                    rectangle.bottom = static_cast<short>(rectangle.bottom - deltaY);
                    short height = static_cast<short>(rectangle.bottom - rectangle.top + 1);
                    short limited = ConstrainDialogExtent(height, minHeight, maxHeight);
                    if (height != limited)
                    {
                        rectangle.bottom = static_cast<short>(limited + rectangle.top - 1);
                        next.y = rectangle.bottom;
                    }
                }
                if (mode & ResizeLeft)
                {
                    rectangle.left = static_cast<short>(rectangle.left - lastDragPoint[0]);
                    short width = static_cast<short>(rectangle.right - rectangle.left + 1);
                    short limited = ConstrainDialogExtent(width, minWidth, maxWidth);
                    if (width != limited)
                    {
                        rectangle.left = static_cast<short>(rectangle.right - limited + 1);
                        next.x = rectangle.left;
                    }
                }
                if (mode & ResizeRight)
                {
                    rectangle.right = static_cast<short>(rectangle.right - lastDragPoint[0]);
                    short width = static_cast<short>(rectangle.right - rectangle.left + 1);
                    short limited = ConstrainDialogExtent(width, minWidth, maxWidth);
                    if (width != limited)
                    {
                        rectangle.right = static_cast<short>(limited + rectangle.left - 1);
                        next.x = rectangle.right;
                    }
                }
            }
            SetBounds(&rectangle, 1, 1);
        }
        lastDragPoint[0] = next.x;
        lastDragPoint[1] = next.y;
        return;
    }
    case MousePress:
    {
        lastDragPoint[0] = point->x;
        lastDragPoint[1] = point->y;
        desktop->SetFocus(this);
        short mode = static_cast<short>(ResolveChildCommandCode(argument, 0));
        dragMode = static_cast<unsigned short>(mode);
        if (mode)
            desktop->SetMouseCapture(this);
        if (parent->lastChild != this)
            static_cast<CUIDialog*>(parent)->BringChildToFront(this, 1);
        return;
    }
    case AlternateMousePress:
        if (parent->lastChild != this)
            static_cast<CUIDialog*>(parent)->BringChildToFront(this, 1);
        return;
    case MouseRelease:
        desktop->SetMouseCapture(nullptr);
    case CaptureLost:
        dragMode = 0;
        return;
    default:
        return;
    }
}

void CUIDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != keyDownMessage && message != repeatedKeyDownMessage)
        return;

    const unsigned short virtualKey = static_cast<unsigned short>(key);
    if (virtualKey == escapeKey)
        PressDialogButton(*this, cancelButtonId);
    else if (virtualKey == enterKey)
        PressDialogButton(*this, defaultButtonId);
}

int CUIDialog::HandleEvent(void* event)
{
    const unsigned int notificationCode = static_cast<const WindowEvent*>(event)->notificationCode;
    if (notificationCode == desktopResizedNotification && HasFlags(dialogDesktopFlag))
    {
        SetBounds(desktop->bounds, 0, 1);
        return 0;
    }

    if (notificationCode == defaultActionNotification)
        PressDialogButton(*this, defaultButtonId);

    return 0;
}

CWindow* CUIDialog::FindWindowAtPoint(const void* point, int* cursorId)
{
    if (static_cast<short>(ResolveChildCommandCode(
        reinterpret_cast<unsigned int>(point), reinterpret_cast<unsigned int>(cursorId))))
        return this;
    return CWindow::FindWindowAtPoint(point, cursorId);
}

int ForwardDialogHitTest(void* context, int x, int y)
{
    CUIDialog* dialog = static_cast<PlatformWindow*>(context)->dialogHitTestContext;
    return dialog ? static_cast<short>(dialog->ResolveChildCommandCode(x, y)) : 0;
}

const char* CUIDialog::CreateDesktop(void* owner)
{
    if (!owner)
        return g_invalidCompressionArgumentError;

    parent->RemoveChild(this, 1);
    CDesktop* newDesktop = new CDesktop(static_cast<OSWindow*>(owner));
    if (!newDesktop)
        return g_errorOutOfMemory;

    newDesktop->InsertChildAtFront(this, 1);
    SetBounds(desktop->bounds, 1, 0);

    desktop->owner->dialogHitTestContext = this;
    desktop->owner->dialogHitTest = ForwardDialogHitTest;
    desktop->owner->minimumDialogSize = {minWidth, minHeight};
    desktop->owner->maximumDialogSize = {maxWidth, maxHeight};
    flags |= dialogDesktopFlag;

    Invalidate(nullptr, 0);
    desktop->UpdateWindowRegion(0);
    desktop->RedrawInvalidRegions(0);
    desktop->owner->Show();
    return nullptr;
}

unsigned int CUIDialog::ResolveChildCommandCode(unsigned int key, unsigned int modifiers)
{
    return 0;
}

void CUIDialog::ModifyChildFlags(unsigned int childId, unsigned int unused,
    unsigned int setBits, unsigned int clearBits)
{
    CWindow* child = FindChildById(childId);
    if (child)
        child->ModifyFlags(unused, setBits, clearBits);
}

void* CUIDialog::FindChildOfClass(unsigned int childId, const char* className)
{
    CWindow* child = FindChildById(childId);
    return child ? static_cast<CObject*>(child)->CastTo(className) : nullptr;
}

void CUIDialog::Draw(void* renderer, Rect16* bounds)
{
}

int ModalTextDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == controlNotification)
        callbackResult = notification->firstParameter;
    return InterfaceDialog::HandleEvent(event);
}

void ModalTextDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == keyReleaseMessage && callback && callbackResult == callbackPending)
    {
        callbackResult = callback(key, keyData);
        if (callbackResult != callbackPending)
            return;
    }
    HandleTabNavigation(message, key, keyData);
}

int ModalTextDialog::Initialize()
{
    ModifyFlags(initializationFlagArgument, 0, activeWindowFlag);
    return InterfaceDialog::Initialize();
}

int RunModalTextDialog(WindowEventDispatcher* eventLoop, const char* resourcePath, const char* text,
    int textControlId, void (*idleCallback)(), const unsigned char* argumentBlock,
    int (*shortcutCallback)(int key, int keyData))
{
    ModalTextDialog* volatile dialog = new ModalTextDialog(g_uiRootWindow, shortcutCallback);
    dialog->LoadFromFile(resourcePath, nullptr, nullptr, argumentBlock);
    PositionNamedControlsBesideDialogText(dialog, ModalTextControlId, ModalLeftControlId, ModalRightControlId);
    dialog->Initialize();

    Rect16 bounds;
    bounds.left = dialog->bounds[0];
    bounds.top = dialog->bounds[1];
    bounds.right = dialog->bounds[2];
    bounds.bottom = dialog->bounds[3];
    short parentCenterX = static_cast<short>((int(g_uiRootWindow->bounds[0]) + g_uiRootWindow->bounds[2]) / 2);
    short parentCenterY = static_cast<short>((int(g_uiRootWindow->bounds[1]) + g_uiRootWindow->bounds[3]) / 2);
    short centerX = static_cast<short>((int(bounds.left) + bounds.right) / 2);
    short centerY = static_cast<short>((int(bounds.top) + bounds.bottom) / 2);
    short shiftX = static_cast<short>(parentCenterX - centerX);
    short shiftY = static_cast<short>(parentCenterY - centerY);
    bounds.left = static_cast<short>(bounds.left + shiftX);
    bounds.right = static_cast<short>(bounds.right + shiftX);
    bounds.top = static_cast<short>(bounds.top + shiftY);
    bounds.bottom = static_cast<short>(bounds.bottom + shiftY);
    dialog->SetBounds(&bounds, 1, 1);

    CUITextW* textControl = static_cast<CUITextW*>(dialog->FindChildOfClass(textControlId, g_cUITextWClassName));
    textControl->SetText(text, 1);
    int previousModalState = g_modalDialogActive;
    g_modalDialogActive = 1;
    dialog->ModifyFlags(DialogModal | DialogVisible, 0, 1);
    g_uiRootWindow->BringChildToFront(dialog, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(dialog);
    g_uiRootWindow->ModifyFlags(0, DialogModal, 1);

    if (eventLoop->ProcessEvents())
    {
        while (dialog->callbackResult == -1)
        {
            if (idleCallback)
                idleCallback();
            if (!eventLoop->ProcessEvents())
                break;
        }
    }

    int result = dialog->callbackResult;
    dialog->ModifyFlags(0, DialogVisible, 1);
    dialog->Invalidate(nullptr, 1);
    delete dialog;
    g_modalDialogActive = previousModalState;
    return result;
}

__declspec(noinline) InterfaceDialog::InterfaceDialog(CWindow* parent)
    : CUIDialog(parent, 0, visibleFlag), interfaceState(0)
{
}

unsigned int InterfaceDialog::ResolveChildCommandCode(unsigned int key, unsigned int modifiers)
{
    CWindow* child = FindMatchingChild(key);
    unsigned int code = 0;
    if (child)
    {
        code = child->GetId();
        if (code >= firstChildCommand)
        {
            code = child->GetId();
            if (code <= lastChildCommand)
                return child->GetId() - childCommandBase;
        }
    }
    return code & 0xffff0000u;
}

void InterfaceDialog::FocusNextControl()
{
    CWindow* focusParent = desktop->focusedWindow->parent;
    CObject* focusOwner = focusParent ? static_cast<CObject*>(focusParent) : nullptr;
    ComboBoxPopupDialog* popup = focusOwner
        ? static_cast<ComboBoxPopupDialog*>(focusOwner->CastTo(g_comboBoxPopupClassName)) : nullptr;
    CWindow* sentinel;
    CWindow* candidate;
    if (popup)
    {
        candidate = popup->comboBox->nextSibling;
        sentinel = popup;
    }
    else
    {
        sentinel = desktop->focusedWindow;
        candidate = sentinel->nextSibling;
        if (sentinel->parent != this)
            return;
    }
    while (candidate != sentinel)
    {
        if (!candidate)
            candidate = firstChild;
        if (candidate->HasFlags(FocusableControl))
        {
            unsigned int id = candidate->GetId();
            if (!(id & TabGroupMask) || (candidate->GetId() >> 24) == interfaceState)
            {
                desktop->SetFocus(candidate);
                return;
            }
        }
        candidate = candidate->nextSibling;
    }
}

void InterfaceDialog::SelectTab(unsigned int tabId)
{
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        unsigned int group = child->GetId() >> 24;
        if (!group)
            continue;
        if (group == tabId)
        {
            if (child->flags & HiddenTabChild)
                child->ModifyFlags(VisibleChild, HiddenTabChild, 0);
        }
        else if (child->flags & VisibleChild)
            child->ModifyFlags(HiddenTabChild, VisibleChild, 0);
    }
    CUIButton* selectedButton = nullptr;
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        CObject* object = static_cast<CObject*>(child);
        CUIButton* button = object ? static_cast<CUIButton*>(object->CastTo(g_cUIButtonClassName)) : nullptr;
        if (button && (child->GetId() & ControlKindMask) == TabButtonKind)
        {
            unsigned int id = child->GetId() & ControlNumberMask;
            if (id == tabId)
            {
                button->SetValue(0, 1);
                selectedButton = button;
            }
            else
                button->SetValue(1, 1);
        }
    }
    BringChildToFront(selectedButton, 0);
    Invalidate(nullptr, 0);
    interfaceState = tabId;
}

unsigned int InterfaceDialog::GetSelectedRadioButtonId(unsigned int groupId)
{
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        if (((child->GetId() ^ groupId) & RadioGroupMask) != 0)
            continue;
        CObject* object = static_cast<CObject*>(child);
        if (!object || !object->CastTo(g_cUIButtonClassName))
            continue;
        object = static_cast<CObject*>(child);
        CUIButton* button = object ? static_cast<CUIButton*>(object->CastTo(g_cUIButtonClassName)) : nullptr;
        if (button->value)
            return child->GetId() & RadioButtonMask;
    }
    return NoSelectedRadioButton;
}

void InterfaceDialog::SelectRadioButton(unsigned int groupId, int buttonId)
{
    if (buttonId)
        groupId = (groupId & RadioGroupMask) + static_cast<unsigned int>(buttonId);
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        CObject* object = static_cast<CObject*>(child);
        CUIButton* button = object ? static_cast<CUIButton*>(object->CastTo(g_cUIButtonClassName)) : nullptr;
        if (button && ((child->GetId() ^ groupId) & RadioGroupMask) == 0)
            button->SetValue(child->GetId() == groupId, 1);
    }
}

LayoutEventDialog::LayoutEventDialog(unsigned int argument, unsigned int initialProperty,
    unsigned int initialResource, unsigned int initialWindowProperty)
    : InterfaceDialog(reinterpret_cast<CWindow*>(argument)), selectedVariantId(initialResource),
      browseable(reinterpret_cast<CBrowseable*>(initialProperty)), layoutCallback(0)
{
    flags = initialWindowProperty;
}

int LayoutEventDialog::Initialize()
{
    int error = InterfaceDialog::Initialize();
    if (error)
        return error;

    CUIControl* control = static_cast<CUIControl*>(parent->FindChildById(selectedVariantId));
    if (!control)
        return reinterpret_cast<int>(g_variantSelectionError);

    SetBounds(control->bounds, 1, 1);
    CopyLayoutState(*this, *control);
    return 0;
}

const char* LayoutEventDialog::ApplyStoredLayout(int key)
{
    CUIControl* control = static_cast<CUIControl*>(parent->FindChildById(key));
    if (!control)
        return g_variantSelectionError;

    SetBounds(control->bounds, 1, 1);
    CopyLayoutState(*this, *control);
    return nullptr;
}

LayoutEventDialog::~LayoutEventDialog()
{
    CWindow::Invalidate(nullptr, 1);
}

int LayoutEventDialog::HandleEvent(void* event)
{
    LayoutNotification* notification = static_cast<LayoutNotification*>(event);
    if (layoutCallback)
    {
        unsigned int callbackResult = layoutCallback(notification);
        if (!notification->recipient)
            return callbackResult;
    }

    switch (notification->code)
    {
    case queryLayoutDialog:
        return reinterpret_cast<int>(this);

    case resizeLayout:
    {
        const Rect16& oldBounds = *notification->oldBounds;
        const Rect16& newBounds = *notification->newBounds;
        int horizontalTotal = static_cast<short>(
            horizontalRemainderWeight + horizontalPositionWeight + horizontalSizeWeight);
        int verticalTotal = static_cast<short>(
            verticalRemainderWeight + verticalPositionWeight + verticalSizeWeight);
        int widthChange = static_cast<short>(
            newBounds.right - oldBounds.right - newBounds.left + oldBounds.left);
        int heightChange = static_cast<short>(
            newBounds.bottom - oldBounds.bottom - newBounds.top + oldBounds.top);
        short dy = static_cast<short>(
            verticalPositionWeight * heightChange / verticalTotal - oldBounds.top + newBounds.top);
        short dx = static_cast<short>(
            horizontalPositionWeight * widthChange / horizontalTotal - oldBounds.left + newBounds.left);
        Rect16 adjusted = savedBounds;
        adjusted.top += dy;
        adjusted.bottom += dy;
        adjusted.left += dx;
        adjusted.right += dx;
        adjusted.right += horizontalSizeWeight * widthChange / horizontalTotal;
        adjusted.bottom += verticalSizeWeight * heightChange / verticalTotal;
        SetBounds(&adjusted, 0, 1);
        return 1;
    }

    case captureLayout:
    case recaptureLayout:
    {
        LayoutNotification copy = *notification;
        for (CWindow* child = lastChild; child; child = child->previousSibling)
        {
            notification->recipient = child;
            child->HandleEvent(&copy);
        }
        savedBounds = {bounds[0], bounds[1], bounds[2], bounds[3]};
        return 0;
    }

    default:
        return InterfaceDialog::HandleEvent(event);
    }
}

CVXRLEImage* InterfaceDialog::ImportShadowImage(
    const char* name, int statusControlId, int* variations, int* frames, CBitmap** sequenceOut)
{
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(statusControlId, g_cUITextWClassName));
    *frames = 0;
    *variations = 0;
    status->SetText("Processing...", 1);
    g_keyboardInput->ProcessEvents();

    CUITextW* directory = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    char path[ImportPathCapacity];
    directory->CopyText(path, ImportPathCapacity);
    AppendString(path, "shadow/state1x0000.bmp");
    if (!g_fileExists(path))
    {
        status->SetText("Cannot create the image", 1);
        return nullptr;
    }

    CVXRLEImage* image = new CVXRLEImage;
    directory->CopyText(path, ImportPathCapacity);
    AppendString(path, "shadow/");
    CBitmap* shadow = LoadSequence(path, variations, frames);
    if (!shadow)
    {
        status->SetText("Cannot load state sequence", 1);
        delete image;
        return nullptr;
    }
    ReplaceColorsExcept24(shadow, ShadowReplacementColor, TransparentMarkerColor);
    SaveBitmapToFile("import_temp//shadow.bmp", shadow, -1);
    if (image->EncodeBitmapCells(shadow, *variations, *frames))
    {
        status->SetText("Cannot create the image", 1);
        delete shadow;
        delete image;
        return nullptr;
    }

    *frames = 1;
    *variations = 1;
    status->SetText("OK, shadow images found", 1);
    delete shadow;
    *sequenceOut = LoadSequence(path, variations, frames);

    if (const char* message = SaveImportedImage(image, name))
    {
        delete image;
        status->SetText(message, 1);
        return nullptr;
    }
    ShowImportSummary(status, *variations, *frames);
    return image;
}

CVXRLEImage* InterfaceDialog::ImportLayerImage(
    const char* layerName, int statusControlId, int* variations, int* frames, CBitmap* colorMask)
{
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(statusControlId, g_cUITextWClassName));
    *frames = 0;
    *variations = 0;
    status->SetText("Processing...", 1);
    g_keyboardInput->ProcessEvents();

    CUITextW* directoryControl = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    char directory[ImportPathCapacity];
    directoryControl->CopyText(directory, ImportPathCapacity);
    AppendString(directory, "/");
    AppendString(directory, layerName);
    AppendString(directory, "/");

    CVXRLEImage* image = nullptr;
    if (!LoadLayer(directory, status, variations, frames, colorMask, &image))
    {
        return nullptr;
    }
    if (!image)
    {
        status->SetText("Cannot load images for this layer", 1);
        return nullptr;
    }
    if (const char* message = SaveImportedImage(image, layerName))
    {
        delete image;
        status->SetText(message, 1);
        return nullptr;
    }
    ShowImportSummary(status, *variations, *frames);
    return image;
}

void InterfaceDialog::ResetImportControls()
{
    enum
    {
        kFirstImportCommand = 0x101,
        kLastImportCommand = 0x103,
        kFirstLayerStatusText = 0x400,
        kLastLayerStatusText = 0x405,
        kLayerOptionsControlDelta = 0x20,
        kDisabledControl = 0x200,
        kLayerControlFlag = 2
    };

    for (unsigned int id = kFirstImportCommand; id <= kLastImportCommand; ++id)
    {
        CUIControl* command = static_cast<CUIControl*>(FindChildOfClass(id, g_uiControlClassName));
        if (command)
            command->ModifyFlags(kDisabledControl, 0, 1);
    }
    for (unsigned int id = kFirstLayerStatusText; id <= kLastLayerStatusText; ++id)
    {
        CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(id, g_cUITextWClassName));
        status->SetText(kEmptyTextLiteral, 1);
        CUIControl* options = static_cast<CUIControl*>(
            FindChildOfClass(id + kLayerOptionsControlDelta, g_uiControlClassName));
        options->ModifyFlags(kLayerControlFlag, 0, 1);
    }
    for (unsigned int id = kFirstLayerStatusText; id <= kLastLayerStatusText; ++id)
        FindChildOfClass(id, g_cUITextWClassName);
    for (unsigned int id = kFirstLayerStatusText; id <= kLastLayerStatusText; ++id)
        FindChildOfClass(id + kLayerOptionsControlDelta, g_uiControlClassName);
    g_keyboardInput->ProcessEvents();
}

int ModalLayoutDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode != controlNotification)
        return InterfaceDialog::HandleEvent(event);

    if (notification->source)
    {
        CObject* source = notification->source;
        CUIControl* control = static_cast<CUIControl*>(source->CastTo(g_uiControlClassName));
        if (control)
        {
            unsigned int textState;
            const char* url = control->GetText(reinterpret_cast<int>(&textState));
            if (url && StringLength(url) > 8 && stl::string(url, 7) == "http://")
            {
                HWND window = reinterpret_cast<HWND>(event);
                g_applicationWindowInterface->GetProperty(nativeWindowProperty, &window);
                ShellExecuteA(window, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
                return InterfaceDialog::HandleEvent(event);
            }
        }
    }

    ModifyFlags(0, visibleWindowFlag, 1);
    Invalidate(nullptr, 1);
    *completionFlag = 1;
    delete this;
    return 0;
}

void ModalLayoutDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != keyReleaseMessage)
    {
        HandleTabNavigation(message, key, keyData);
        return;
    }

    ModifyFlags(0, visibleWindowFlag, true);
    Invalidate(nullptr, true);
    *completionFlag = true;
    delete this;
}

void ShowModalDialog(const char* filename)
{
    unsigned char complete = 0;
    ModalLayoutDialog* dialog = new ModalLayoutDialog(g_uiRootWindow, &complete);
    dialog->LoadFromFile(filename, nullptr, nullptr, kSharedDialogArgumentBlock);
    dialog->Initialize();
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(dialog);
    while (g_keyboardInput->ProcessEvents() && !complete)
    {
    }
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(nullptr);
}

void CUIDialog::RefreshNotes()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(noteListId, g_cUISListClassName));
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(noteTitleId, g_cUITextWClassName));
    title->SetText(kEmptyTextLiteral, 1);
    list->RemoveItems(0, list->itemCount, 1);

    for (const auto& entry : g_activeNotes->notes)
    {
        stl::string text = TranslateNoteName(stl::string(GetTranslatedStringData(entry.first)));
        bool differentMap = g_game->mapLoadParameters.name != entry.second.mapName && !entry.second.mapName.empty();
        unsigned int itemIndex = list->itemCount - 1;
        char* name = AllocateStringCopy(entry.first.c_str());
        char* label = AllocateStringCopy(text.c_str());
        list->InsertItem(label, nullptr, differentMap, reinterpret_cast<unsigned int>(name), itemIndex, 0);
    }

    list->SetItemCount(list->itemCount, 0);
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(emptyNoteStatusId, g_cUITextWClassName));
    if (list->itemCount)
    {
        list->SetItemSelected(0, 1, 1, 0);
        list->EnsureItemVisible(0, 0, 0);
        status->ModifyFlags(0, visibleWindowFlag, 1);
    }
    else
    {
        status->ModifyFlags(visibleWindowFlag, 0, 1);
    }
}

void CUIDialog::SelectNoteAndShowLocation(stl::string name)
{
    auto* list = static_cast<CUISList*>(FindChildOfClass(noteListId, g_cUISListClassName));
    unsigned int count = list->itemCount;
    for (unsigned int index = 0; index < count; ++index)
    {
        if (name != list->items[index].containingObject)
            continue;
        list->SelectOnlyItem(index, 1, 1);
        MapNoteData& selected = g_activeNotes->notes[name];
        if (selected.location.x < g_world->bounds.left || selected.location.x > g_world->bounds.right ||
            selected.location.y < g_world->bounds.top || selected.location.y > g_world->bounds.bottom)
            break;
        MapNoteData& record = g_activeNotes->notes[name];
        if (g_game->mapName != record.mapName)
            break;
        Point32 position = selected.location;
        int height = g_world->SampleHeight(&position);
        position.y = static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8;
        position.y -= height;
        g_mapView->CenterOn(position.x, position.y, 0);
        bool active = g_zoomMap->IsVisible();
        if (!active)
            g_zoomMap->ActivateFromNote();
        else
            g_zoomMap->CaptureMapViewCenter();
        break;
    }
}

__declspec(noinline) bool PositionControlsBesideText(CWindow* parent, CUITextW* text, CWindow* leftControl, CWindow* rightControl)
{
    if (!parent || !text || !leftControl)
        return false;

    int halfWidth = static_cast<short>(text->bounds[2] - text->bounds[0] + 1) / 2;
    short center = static_cast<short>(halfWidth + text->bounds[0]);
    int firstPosition = 0;
    int lastPosition = 0;
    text->GetTextPositionMetrics(0, &firstPosition, nullptr, nullptr, nullptr, nullptr);
    text->GetTextPositionMetrics(-1, &lastPosition, nullptr, nullptr, nullptr, nullptr);
    int halfSpan = static_cast<short>(lastPosition - firstPosition) / 2;
    int gap = (static_cast<short>(halfWidth) < static_cast<short>(halfSpan) ? halfWidth : halfSpan) + TextControlMargin;

    Rect16 rectangle;
    leftControl->GetBounds(&rectangle);
    short heightDifference = static_cast<short>(rectangle.bottom - rectangle.top);
    short top = static_cast<short>((static_cast<short>(text->lineHeight) -
        static_cast<short>(heightDifference + 1)) / 2 + text->bounds[1]);
    short left = static_cast<short>(rectangle.left - rectangle.right - gap + center - 1);
    rectangle.right = static_cast<short>(rectangle.right + static_cast<short>(left - rectangle.left));
    rectangle.left = left;
    rectangle.top = top;
    rectangle.bottom = static_cast<short>(heightDifference + top);
    leftControl->SetBounds(&rectangle, 1, 0);
    SaveControlLayoutReference(parent, static_cast<CUIControl*>(leftControl));

    if (rightControl)
    {
        rightControl->GetBounds(&rectangle);
        heightDifference = static_cast<short>(rectangle.bottom - rectangle.top);
        top = static_cast<short>((static_cast<short>(text->lineHeight) -
            static_cast<short>(heightDifference + 1)) / 2 + text->bounds[1]);
        left = static_cast<short>(gap + center);
        rectangle.right = static_cast<short>(rectangle.right + static_cast<short>(left - rectangle.left));
        rectangle.left = left;
        rectangle.top = top;
        rectangle.bottom = static_cast<short>(heightDifference + top);
        rightControl->SetBounds(&rectangle, 1, 0);
        SaveControlLayoutReference(parent, static_cast<CUIControl*>(rightControl));
    }
    return true;
}

__declspec(noinline) bool PositionNamedControlsBesideDialogText(CWindow* control, unsigned int textId,
    unsigned int controlId, unsigned int parentId)
{
    if (!control)
        return false;

    CUIDialog* dialog = static_cast<CUIDialog*>(control);
    return PositionControlsBesideText(control,
        static_cast<CUITextW*>(dialog->FindChildOfClass(textId, g_cUITextWClassName)),
        static_cast<CWindow*>(dialog->FindChildOfClass(controlId, g_uiControlClassName)),
        static_cast<CWindow*>(dialog->FindChildOfClass(parentId, g_uiControlClassName)));
}
