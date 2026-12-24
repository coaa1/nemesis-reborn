#include "ui/PropertyDialog.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "editor/ScenarioProperties.h"
#include "editor/TerrainPaintTool.h"
#include "game/MultiplayerSynchronizer.h"
#include "resource/Browseable.h"
#include "resource/HandleObject.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/DragDrop.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
constexpr unsigned int titleControlId = 0x1007f;
constexpr unsigned int useNativeTitleFlag = 0x800;
constexpr unsigned int kFocusNotification = 0x8202;
constexpr unsigned int kNextControlCommand = 0x90000;
constexpr unsigned int kCaptionChangedNotification = 0x02babde1;
constexpr unsigned int kDialogCommandNotification = 0x12345604;
constexpr unsigned int kCaptionControlId = 0x1007f;
constexpr unsigned int kCaptionUpdateFlag = 0x800;
constexpr unsigned int kFirstCloseCommand = 0x10080;
constexpr unsigned int kLastCloseCommand = 0x100ff;
constexpr unsigned int kRadioCommandGroup = 0x20000;
constexpr unsigned int kTabCommandGroup = 0x30000;
constexpr unsigned int kCommandGroupMask = 0xff0000;
constexpr unsigned int kCommandValueMask = 0xffff;
constexpr unsigned int kCommandKindMask = 0xffff0000;
constexpr unsigned int kRadioGroupMask = 0xffffff00;
constexpr unsigned int kPropertyUpdateNotification = 0x1b0013ff;

enum : unsigned int
{
    kBrowseableCallbackNotification = 0x12345604
};

void ApplyPendingPropertyChanges(UpdatingPropertyDialog& dialog)
{
    dialog.modified = 0;
    dialog.ApplyChanges();
    for (stl::string* property : dialog.pendingPropertyChanges)
    {
        for (EditorDialogUpdateNode* node = g_dialogUpdateListSentinel->next;
             node != g_dialogUpdateListSentinel; node = node->next)
        {
            if (node->listener != &dialog)
                node->listener->HandlePropertyNotification(property->c_str());
        }
        delete property;
    }
    dialog.pendingPropertyChanges.clear();
}

void ReplaceOwnedBrowseableText(char*& storedText, const char* text)
{
    delete[] storedText;
    if (!text)
    {
        storedText = nullptr;
        return;
    }
    storedText = new char[StringLength(text) + 1];
    CopyString(storedText, text);
}

constexpr unsigned int PropertyUpdateNotification = 0x1b0013ff;

void ClearPropertyEvents(void* target)
{
    const int categories[] = {0x02babde1, 0x1a000004, 0x1a000003, 0x0d, 0x0e, 0x0b};
    for (int category : categories)
    {
        g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(target), category);
    }
}

void BroadcastPropertyChange(UpdatingPropertyDialog* sender, const char* propertyName)
{
    for (EditorDialogUpdateNode* node = g_dialogUpdateListSentinel->next;
         node != g_dialogUpdateListSentinel; node = node->next)
    {
        UpdatingPropertyDialog* listener = node->listener;
        if (listener != sender)
        {
            listener->HandlePropertyNotification(propertyName);
        }
    }
}

struct PropertyBrowserEntryFactory
{
    virtual CUITreeBrowseable* CreateBrowseable(CUITreeBrowseable* relative) = 0;
};

enum
{
    RegistryCleanupComplete = 1,
    PropertyDialogFlagArgument = 2,
    PropertyDialogClearBits = 1,
    InsertBeforeNode = 1,
    InsertAsChild = 2,
    InsertAfterNode = 3,
    DialogValueBufferSize = 128
};

constexpr unsigned int kToggleExplorerNotification = 0x12345604;
constexpr unsigned int kToggleExplorerCommand = 0x5000;
constexpr unsigned int kCollapsedReferenceControl = 0x1007f;
constexpr unsigned int kExpandedReferenceControl = 0x1007e;
constexpr short kDefaultMinWidth = 320;
constexpr short kDefaultMinHeight = 200;
constexpr short kDefaultMaxWidth = 1024;
constexpr short kDefaultMaxHeight = 768;

Rect16 WindowBounds(const CWindow& window)
{
    return {window.bounds[0], window.bounds[1], window.bounds[2], window.bounds[3]};
}

int ScaleConstraint(int dimension, int fixedExtent, int totalWeight, int resizeWeight)
{
    return static_cast<int>(static_cast<unsigned int>(dimension - fixedExtent)
        * static_cast<unsigned int>(totalWeight)) / resizeWeight;
}

enum
{
    kInitialResource = 0x1007f,
    kInitialWindowProperty = 3,
    kDeferredUpdateEvent = 0x1b0013ff
};

// Callback that is shown each matching browser entry; returning zero ends the visit.
struct PropertyBrowserVisitor
{
    virtual int Visit(CUITreeBrowseable* node) = 0;
};

// The explorer's browser: the browser interface comes first in the object, the tree box behind it.
class ExplorerTreeBrowser : public CBrowser, public CCommonTreeBox
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

ExplorerTreeBrowser* AsTreeBrowser(CBrowser* browser)
{
    return static_cast<ExplorerTreeBrowser*>(browser);
}

void RedrawBrowser(CBrowser* browser)
{
    ExplorerTreeBrowser* treeBrowser = AsTreeBrowser(browser);
    treeBrowser->Invalidate(treeBrowser->bounds, 1);
}

// The node to select once the given one is gone: its previous sibling, or its parent if it has none.
CBrowseable* FindReplacementNode(CBrowser* browser, CUITreeBrowseable* node, int selectParent)
{
    if (selectParent)
        return node->GetParentBrowseable();

    CBrowseable* sibling = node->GetParentBrowseable()->GetFirstChildBrowseable();
    if (sibling == browser->GetCurrentNode())
        return node->GetParentBrowseable();

    while (sibling->GetNextSiblingBrowseable() != node)
        sibling = sibling->GetNextSiblingBrowseable();
    return sibling;
}

BrowseableTreeLinks* GetTreeLinks(CBrowseable* browseable)
{
    if (!browseable)
        return nullptr;

    auto* treeNode = static_cast<CUITreeBrowseable*>(browseable->CastTo(kTreeBrowseableClassName));
    return treeNode ? &treeNode->treeLinks : nullptr;
}

void AppendUpdateListener(UpdatingPropertyDialog* listener)
{
    EditorDialogUpdateNode* node = stl::allocator<EditorDialogUpdateNode>().allocate(1);
    node->listener = listener;

    EditorDialogUpdateNode* sentinel = g_dialogUpdateListSentinel;
    EditorDialogUpdateNode* last = sentinel->previous;
    node->next = sentinel;
    node->previous = last;
    last->next = node;
    sentinel->previous = node;
}

void ClearPropertyTargetEvents(CWindow* target)
{
    enum EventCategory
    {
        propertyTargetCategory = 0x02babde1,
        firstDialogCategory = 0x1a000004,
        secondDialogCategory = 0x1a000003,
        firstControlCategory = 0x0d,
        secondControlCategory = 0x0e,
        thirdControlCategory = 0x0b
    };

    const int targetArgument = reinterpret_cast<int>(target);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, propertyTargetCategory);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, firstDialogCategory);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, secondDialogCategory);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, firstControlCategory);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, secondControlCategory);
    g_eventDispatcher->ClearMatchingArgumentsInCategory(targetArgument, thirdControlCategory);
}

class AreaToolTreeBrowser : public CBrowser, public CCommonTreeBox
{
public:
    const char* GetClassName() override;
    void* CastTo(const char* className) override;
};

enum
{
    MoveAreaHandle = 1,
    ResizeAreaHandle = 2,
    kHighlightedAreaColor = 0x7fe0,
    kHandleCircleRadius = 7,
    kHandleBoxHalfSize = 6,
    kHandleBoxSize = 13,
    kAreaPlacementRadius = 300,
    kInitialRectangleMaximum = 399,
    kInitialRectangleCenterOffset = 199,
    kAreaPlacedNotification = 0x1923254d,
    kProjectedYScale = 181,
    kProjectedYFractionBits = 8,
    kPropertyDialogControlId = 0x1007f,
    kPropertyDialogFlags = 3
};
}

int InterfaceDialog::Initialize()
{
    SelectTab(1);
    CUIDialog::Initialize();
    auto* textControl = static_cast<CUITextW*>(FindChildOfClass(titleControlId, g_cUITextWClassName));
    if (textControl && HasFlags(useNativeTitleFlag))
    {
        char text[256];
        if (!textControl->CopyText(text, sizeof(text)))
            desktop->owner->SetText(text);
    }
    return 0;
}

int InterfaceDialog::HandleEvent(void* event)
{
    auto* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == kFocusNotification)
    {
        if ((notification->firstParameter & kCommandKindMask) == kNextControlCommand)
        {
            FocusNextControl();
        }
    }
    else if (notification->notificationCode == kCaptionChangedNotification)
    {
        char text[256];
        if (notification->source && notification->source->GetId() == kCaptionControlId &&
            HasFlags(kCaptionUpdateFlag) && !static_cast<CUITextW*>(notification->source)->CopyText(text, sizeof(text)))
        {
            desktop->owner->SetText(text);
            return CUIDialog::HandleEvent(event);
        }
    }
    else if (notification->notificationCode == kDialogCommandNotification)
    {
        unsigned int command = notification->firstParameter;
        if (command >= kFirstCloseCommand && command <= kLastCloseCommand)
        {
            Close(command - kFirstCloseCommand);
            return 0;
        }
        if ((command & kCommandGroupMask) == kRadioCommandGroup)
        {
            for (CWindow* child = lastChild; child; child = child->previousSibling)
            {
                CObject* object = child;
                if (!object)
                {
                    continue;
                }
                auto* button = static_cast<CUIButton*>(object->CastTo(g_cUIButtonClassName));
                if (button && ((child->GetId() ^ command) & kRadioGroupMask) == 0)
                {
                    unsigned int id = child->GetId();
                    button->SetValue(id == command, 1);
                }
            }
            return 0;
        }
        if ((command & kCommandGroupMask) == kTabCommandGroup)
        {
            SelectTab(command & kCommandValueMask);
            return 0;
        }
    }
    return CUIDialog::HandleEvent(event);
}

CurrentMapPropertiesEntry::CurrentMapPropertiesEntry()
    : CUIAdvBrowseable("Current map", "EditorIni/AdvCurMap.ini", "CurMap", 0)
{
}

void CurrentMapPropertiesEntry::CreatePropertyDialog()
{
    CUITreeBrowser& browser = *static_cast<CUITreeBrowser*>(GetBrowseToken());
    // The browser is a tree browser; the original reads its window part's parent through a getter it shares with CDDObject.
    unsigned int contextValue = reinterpret_cast<CDDObject&>(static_cast<CCommonTreeBox&>(browser)).CDDObject::ReadFirstStoredDragWord();
    propertyDialog = new ScenarioPropertiesDialog(contextValue, this);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void InitializeDialogUpdateList()
{
    g_dialogUpdateListSentinel = nullptr;
    EditorDialogUpdateNode* sentinel = stl::allocator<EditorDialogUpdateNode>().allocate(1);
    sentinel->next = sentinel;
    sentinel->previous = sentinel;
    g_dialogUpdateListSentinel = sentinel;
    atexit(DestroyDialogUpdateList);
}

void DestroyDialogUpdateList()
{
    if (g_dialogUpdateListCleanupFlags & RegistryCleanupComplete)
    {
        return;
    }

    g_dialogUpdateListCleanupFlags |= RegistryCleanupComplete;
    EditorDialogUpdateNode* node = g_dialogUpdateListSentinel->next;
    while (node != g_dialogUpdateListSentinel)
    {
        EditorDialogUpdateNode* next = node->next;
        stl::allocator<EditorDialogUpdateNode>().deallocate(node, 1);
        node = next;
    }
    g_dialogUpdateListSentinel->next = g_dialogUpdateListSentinel;
    g_dialogUpdateListSentinel->previous = g_dialogUpdateListSentinel;
    stl::allocator<EditorDialogUpdateNode>().deallocate(g_dialogUpdateListSentinel, 1);
}

__declspec(noinline) CUIAdvBrowseable::CUIAdvBrowseable(const char* browserText, const char* name, const char* text,
                                 int baseInitializationFlag)
    : EditorTreeEntry(browserText, name, baseInitializationFlag == 0), storedText(nullptr)
{
    ReplaceOwnedBrowseableText(storedText, text);
}

void ProcessPendingDialogChanges()
{
    for (EditorDialogUpdateNode* link = g_dialogUpdateListSentinel->next;
         link != g_dialogUpdateListSentinel; link = link->next)
    {
        UpdatingPropertyDialog* dialog = link->listener;
        if (!dialog->modified)
        {
            continue;
        }

        dialog->modified = 0;
        dialog->ApplyChanges();
        for (stl::string* change : dialog->pendingPropertyChanges)
        {
            for (EditorDialogUpdateNode* recipient = g_dialogUpdateListSentinel->next;
                 recipient != g_dialogUpdateListSentinel; recipient = recipient->next)
            {
                if (recipient->listener != dialog)
                {
                    recipient->listener->HandlePropertyNotification(change->c_str());
                }
            }
            delete change;
        }
        dialog->pendingPropertyChanges.clear();
    }
}

void CUIAdvBrowseable::ReplaceStoredText(const char* text)
{
    ReplaceOwnedBrowseableText(storedText, text);
}

CUIAdvBrowseable::~CUIAdvBrowseable()
{
    if (storedText)
        delete[] storedText;
}

void CUIAdvBrowseable::CreatePropertyDialog()
{
    if (!dialogIniPath[0])
        return;
    auto* dialog = static_cast<InterfaceDialog*>(propertyDialog);
    dialog->LoadFromFile(dialogIniPath, nullptr, nullptr,
                         reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    propertyDialog->Initialize();
}

void CUIAdvBrowseable::ClosePropertyDialog()
{
    CObject* object = propertyDialog;
    if (object)
    {
        auto* dialog = static_cast<UpdatingPropertyDialog*>(object->CastTo(kUpdatingPropertyDialogClassName));
        if (dialog && dialog->modified)
            ApplyPendingPropertyChanges(*dialog);
    }
    static_cast<EditorTreeEntry*>(static_cast<CUITreeBrowseable*>(this))->EditorTreeEntry::ClosePropertyDialog();
}

void CUIAdvBrowseable::StoreUnsignedShortText(const unsigned short* number)
{
    char buffer[20];
    sprintf(buffer, "%u", static_cast<unsigned int>(*number));
    ReplaceOwnedBrowseableText(storedText, buffer);
}

const char* CUIAdvBrowseable::GetClassName()
{
    return kAdventureBrowseableClassName;
}

void* CUIAdvBrowseable::CastTo(const char* className)
{
    if (className == kAdventureBrowseableClassName)
        return this;
    return CUITreeBrowseable::CastTo(className);
}

void CUIAdvBrowseable::CenterReferencedObjectAndRevealEntry()
{
    unsigned short handle = static_cast<unsigned short>(
        ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(storedText)));
    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
    CObject* base = object;
    CenterMapViewOnObject(base ? static_cast<CVXMapObj*>(base->CastTo(kMapObjectClassToken)) : nullptr);
    if (dialogIniPath[0])
    {
        static_cast<InterfaceDialog*>(propertyDialog)->LoadFromFile(dialogIniPath, nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
        propertyDialog->Initialize();
    }
}

UpdatingPropertyDialog::UpdatingPropertyDialog(
    unsigned int context, CUIAdvBrowseable* owner, int notificationArgument)
    : LayoutEventDialog(context, reinterpret_cast<unsigned int>(owner), kInitialResource, kInitialWindowProperty),
      deferPropertyChangeNotifications(notificationArgument), modified(0)
{
    if (notificationArgument)
        PostNotification(this, kDeferredUpdateEvent, 0, 0, notificationArgument);
    AppendUpdateListener(this);
}

void UpdatingPropertyDialog::Refresh()
{
    modified = 0;
    ClearPropertyEvents(this);
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        CObject* childObject = child;
        if (!childObject)
        {
            continue;
        }
        CUIComboBox* comboBox = static_cast<CUIComboBox*>(childObject->CastTo("CUIComboBox"));
        if (comboBox)
        {
            ClearPropertyEvents(comboBox->popupDialog);
        }
    }
}

UpdatingPropertyDialog::~UpdatingPropertyDialog()
{
    EditorDialogUpdateNode* sentinel = g_dialogUpdateListSentinel;
    for (EditorDialogUpdateNode* node = sentinel->next; node != sentinel; )
    {
        EditorDialogUpdateNode* next = node->next;
        if (node->listener == this)
        {
            node->previous->next = node->next;
            node->next->previous = node->previous;
            stl::allocator<EditorDialogUpdateNode>().deallocate(node, 1);
        }
        node = next;
    }
    if (parent)
    {
        auto* propertyDialog = static_cast<CUIAdvPropertyDlg*>(parent->CastTo(g_cuiAdvPropertyDlgClassName));
        if (propertyDialog)
        {
            propertyDialog->SetTargetDialog(nullptr);
        }
    }
}

int UpdatingPropertyDialog::ApplyAndNotifyPropertyChange(const char* propertyName)
{
    int applicationResult = IsModified();
    MarkEditorModified();
    if (applicationResult)
    {
        return applicationResult;
    }
    if (!deferPropertyChangeNotifications)
    {
        ApplyChanges();
        BroadcastPropertyChange(this, propertyName);
        return 0;
    }
    for (stl::string* pendingName : pendingPropertyChanges)
    {
        if (*pendingName == propertyName)
        {
            return 0;
        }
    }
    pendingPropertyChanges.push_front(new stl::string(propertyName));
    modified = 1;
    return 0;
}

void FormatDialogValue(UpdatingPropertyDialog* dialog, const char* format, ...)
{
    char buffer[DialogValueBufferSize];
    va_list arguments;
    va_start(arguments, format);
    vsprintf(buffer, format, arguments);
    va_end(arguments);
    dialog->ApplyAndNotifyPropertyChange(buffer);
}

void UpdatingPropertyDialog::BroadcastChange(const char* notification)
{
    MarkEditorModified();
    EditorDialogUpdateNode* sentinel = g_dialogUpdateListSentinel;
    for (EditorDialogUpdateNode* node = sentinel->next; node != sentinel; node = node->next)
    {
        if (node->listener != this)
        {
            node->listener->HandlePropertyNotification(notification);
            sentinel = g_dialogUpdateListSentinel;
        }
    }
}

void BroadcastDialogChange(const char* change)
{
    for (EditorDialogUpdateNode* link = g_dialogUpdateListSentinel->next;
         link != g_dialogUpdateListSentinel; link = link->next)
    {
        link->listener->HandlePropertyNotification(change);
    }
}

void UpdatingPropertyDialog::FlushPendingChanges()
{
    if (!modified)
        return;

    modified = 0;
    ApplyChanges();

    EditorDialogUpdateNode* sentinel = g_dialogUpdateListSentinel;
    for (auto change = pendingPropertyChanges.begin(); change != pendingPropertyChanges.end(); ++change)
    {
        const char* notification = (*change)->data();
        for (EditorDialogUpdateNode* recipient = sentinel->next; recipient != sentinel; recipient = recipient->next)
        {
            if (recipient->listener != this)
            {
                recipient->listener->HandlePropertyNotification(notification);
                sentinel = g_dialogUpdateListSentinel;
            }
        }

        if (*change)
        {
            delete *change;
            sentinel = g_dialogUpdateListSentinel;
        }
    }

    pendingPropertyChanges.clear();
}

int UpdatingPropertyDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode != PropertyUpdateNotification)
    {
        return LayoutEventDialog::HandleEvent(event);
    }
    if (!IsModified() && modified)
    {
        modified = 0;
        ApplyChanges();
        for (stl::string* propertyName : pendingPropertyChanges)
        {
            BroadcastPropertyChange(this, propertyName->c_str());
            delete propertyName;
        }
        pendingPropertyChanges.clear();
    }
    PostNotification(reinterpret_cast<unsigned int>(this), PropertyUpdateNotification, 0, 0,
                     deferPropertyChangeNotifications);
    return 0;
}

void UpdatingPropertyDialog::ClearQueuedDialogAndComboEvents()
{
    ClearPropertyTargetEvents(this);
    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        CObject* childObject = child;
        if (!childObject)
            continue;

        CUIComboBox* combo = static_cast<CUIComboBox*>(childObject->CastTo(g_itemSelectionComboClassName));
        if (combo)
            ClearPropertyTargetEvents(combo->popupDialog);
    }
}

ConfiguredPropertiesEntry::ConfiguredPropertiesEntry(
    const char* label, const char* text, void (*callback)(CUIAdvBrowseable*))
    : CUIAdvBrowseable(label, "EditorIni/AdvDeleteAll.ini", text), browseableCallback(callback)
{
}

void ConfiguredPropertiesEntry::CreatePropertyDialog()
{
    // The browse token is a tree browser; the original reads the parent of its window part through a getter it shares with CDDObject.
    BrowseableCallbackDialog* dialog = new BrowseableCallbackDialog(
        reinterpret_cast<CDDObject&>(static_cast<CCommonTreeBox&>(*static_cast<CUITreeBrowser*>(GetBrowseToken())))
            .CDDObject::ReadFirstStoredDragWord(),
        this, 500, browseableCallback);
    propertyDialog = dialog;
    if (dialogIniPath[0])
    {
        static_cast<InterfaceDialog*>(propertyDialog)->LoadFromFile(dialogIniPath, nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
        propertyDialog->Initialize();
    }
}

int BrowseableCallbackDialog::HandleEvent(void* event)
{
    const auto& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == kBrowseableCallbackNotification)
    {
        auto* entry = browseable
            ? static_cast<CUIAdvBrowseable*>(browseable->CastTo(kAdventureBrowseableClassName))
            : nullptr;
        browseableCallback(entry);
        return 0;
    }
    if (notification.notificationCode != kPropertyUpdateNotification)
        return LayoutEventDialog::HandleEvent(event);
    if (!IsModified() && modified)
        ApplyPendingPropertyChanges(*this);
    PostNotification(reinterpret_cast<unsigned int>(this), kPropertyUpdateNotification, 0, 0,
                     deferPropertyChangeNotifications);
    return 0;
}

const char* CUIAdvPropertyDlg::GetClassName()
{
    return g_cuiAdvPropertyDlgClassName;
}

void* CUIAdvPropertyDlg::CastTo(const char* className)
{
    if (className == g_cuiAdvPropertyDlgClassName)
        return this;
    return CUIDialog::CastTo(className);
}

const char* CUIAdvExplorerDlg::GetClassName()
{
    return g_cuiAdvExplorerDlgClassName;
}

void* CUIAdvExplorerDlg::CastTo(const char* className)
{
    if (className == g_cuiAdvExplorerDlgClassName || className == g_cuiAdvPropertyDlgClassName)
        return this;
    return CUIDialog::CastTo(className);
}

void InitializePropertyDialogRegistry()
{
    new (&g_propertyDialogs) stl::list<CUIAdvExplorerDlg*>();
    atexit(DestroyPropertyDialogRegistry);
}

void DestroyPropertyDialogRegistry()
{
    if (g_propertyDialogRegistryDestructionFlags & RegistryCleanupComplete)
    {
        return;
    }

    g_propertyDialogRegistryDestructionFlags |= RegistryCleanupComplete;
    g_propertyDialogs.~list();
}

CUIAdvPropertyDlg::CUIAdvPropertyDlg(
    int, int, CUIDialog* target, int registrationValue, int browserEnabled)
    : InterfaceDialog(g_uiRootWindow)
{
    targetDialog = target;
    registrationArgument = registrationValue;
    propertyBrowserEnabled = browserEnabled;
    g_propertyDialogs.push_back(static_cast<CUIAdvExplorerDlg*>(this));
    horizontalLayoutMode = 1;
    verticalLayoutMode = 1;
    layoutMode = 2;
}

void CUIAdvPropertyDlg::SetTargetDialog(CUIDialog* target)
{
    targetDialog = target;
}

void SetRegisteredPropertyDialogsHidden()
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        dialog->ModifyFlags(PropertyDialogFlagArgument, 0, PropertyDialogClearBits);
    }
}

void ClearRegisteredPropertyDialogsHidden()
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        dialog->ModifyFlags(0, PropertyDialogFlagArgument, PropertyDialogClearBits);
    }
}

int CUIAdvExplorerDlg::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == kToggleExplorerNotification
        && notification.firstParameter == kToggleExplorerCommand)
    {
        SetExpanded(expanded == 0);
        return 0;
    }
    return InterfaceDialog::HandleEvent(event);
}

void CUIAdvExplorerDlg::SetTargetDialog(CUIDialog* target)
{
    if (!target && expanded)
        SetExpanded(0);
    targetDialog = target;
    UpdateSizeConstraints();
}

void CUIAdvExplorerDlg::SetExpanded(int requestedState)
{
    if ((requestedState == 0) == (expanded == 0) || !targetDialog)
        return;

    CUIControl* collapsedReference = static_cast<CUIControl*>(
        FindChildOfClass(kCollapsedReferenceControl, "CUIControl"));
    CUIControl* expandedReference = static_cast<CUIControl*>(
        FindChildOfClass(kExpandedReferenceControl, "CUIControl"));
    if (!collapsedReference || !expandedReference)
        return;

    Rect16 newBounds = WindowBounds(*this);
    unsigned int selectedLayout;
    unsigned int firstFlagArgument;
    unsigned int secondFlagArgument;
    if (expanded)
    {
        newBounds.left = static_cast<short>(
            newBounds.left + expandedReference->bounds[0] - collapsedReference->bounds[0]);
        selectedLayout = kCollapsedReferenceControl;
        firstFlagArgument = 2;
        secondFlagArgument = 0x200;
    }
    else
    {
        short rightMargin = static_cast<short>(bounds[2] - expandedReference->bounds[2]);
        short leftMargin = static_cast<short>(expandedReference->bounds[0] - bounds[0]);
        newBounds.left = static_cast<short>(newBounds.right - rightMargin - leftMargin - targetDialog->minWidth + 1);
        short bottomMargin = static_cast<short>(bounds[3] - expandedReference->bounds[3]);
        short topMargin = static_cast<short>(expandedReference->bounds[1] - bounds[1]);
        newBounds.bottom = static_cast<short>(
            targetDialog->minHeight + topMargin + newBounds.top + bottomMargin - 1);
        selectedLayout = kExpandedReferenceControl;
        firstFlagArgument = 0x200;
        secondFlagArgument = 2;
    }

    const unsigned int controlIds[] = {0x4002u, 0x4003u, 0x4004u, 0x100fau, 0x5001u};
    for (unsigned int controlId : controlIds)
    {
        CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(controlId, "CUIControl"));
        if (control)
            control->ModifyFlags(firstFlagArgument, secondFlagArgument, 1);
    }
    CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(0x5002, "CUIControl"));
    if (control)
        control->ModifyFlags(secondFlagArgument, firstFlagArgument, 1);

    SetBounds(&newBounds, 1, 1);
    static_cast<LayoutEventDialog*>(targetDialog)->ApplyStoredLayout(selectedLayout);
    expanded = expanded == 0;
    UpdateSizeConstraints();
}

void CUIAdvExplorerDlg::UpdateSizeConstraints()
{
    if (!targetDialog)
    {
        minWidth = kDefaultMinWidth;
        minHeight = kDefaultMinHeight;
        maxWidth = kDefaultMaxWidth;
        maxHeight = kDefaultMaxHeight;
    }
    else
    {
        CUIControl* scale = static_cast<CUIControl*>(FindChildOfClass(kCollapsedReferenceControl, "CUIControl"));
        CUIControl* reference = static_cast<CUIControl*>(FindChildOfClass(kExpandedReferenceControl, "CUIControl"));
        if (!scale || !reference)
            return;

        if (expanded)
        {
            short widthDifference = static_cast<short>(
                reference->bounds[0] - reference->bounds[2] - bounds[0] + bounds[2]);
            short heightDifference = static_cast<short>(
                reference->bounds[1] - reference->bounds[3] - bounds[1] + bounds[3]);
            minHeight = static_cast<short>(targetDialog->minHeight + heightDifference);
            minWidth = static_cast<short>(targetDialog->minWidth + widthDifference);
            maxWidth = static_cast<short>(targetDialog->maxWidth + widthDifference);
            maxHeight = static_cast<short>(targetDialog->maxHeight + heightDifference);
        }
        else
        {
            short totalWeight = static_cast<short>(
                scale->rightResizeWeight + scale->leftResizeWeight + scale->widthResizeWeight);
            short fixedWidth = static_cast<short>(
                scale->layoutReferenceBounds.right - scale->layoutReferenceBounds.left + 1);
            int value = ScaleConstraint(targetDialog->minWidth, fixedWidth, totalWeight, scale->widthResizeWeight);
            minWidth = static_cast<short>(value + layoutReferenceBounds.right - layoutReferenceBounds.left + 1);

            short fixedHeight = static_cast<short>(
                scale->layoutReferenceBounds.bottom - scale->layoutReferenceBounds.top + 1);
            value = ScaleConstraint(targetDialog->minHeight, fixedHeight, totalWeight, scale->heightResizeWeight);
            minHeight = static_cast<short>(value - layoutReferenceBounds.top + layoutReferenceBounds.bottom + 1);

            fixedWidth = static_cast<short>(
                scale->layoutReferenceBounds.right - scale->layoutReferenceBounds.left + 1);
            value = ScaleConstraint(targetDialog->maxWidth, fixedWidth, totalWeight, scale->widthResizeWeight);
            maxWidth = static_cast<short>(value + layoutReferenceBounds.right - layoutReferenceBounds.left + 1);

            fixedHeight = static_cast<short>(
                scale->layoutReferenceBounds.bottom - scale->layoutReferenceBounds.top + 1);
            value = ScaleConstraint(targetDialog->maxHeight, fixedHeight, totalWeight, scale->heightResizeWeight);
            maxHeight = static_cast<short>(value - layoutReferenceBounds.top + layoutReferenceBounds.bottom + 1);
        }
    }

    Rect16 newBounds = WindowBounds(*this);
    if (static_cast<short>(newBounds.right - newBounds.left + 1) < minWidth)
        newBounds.right = static_cast<short>(minWidth + newBounds.left - 1);
    if (static_cast<short>(newBounds.right - newBounds.left + 1) > maxWidth)
        newBounds.right = static_cast<short>(maxWidth + newBounds.left - 1);
    if (static_cast<short>(newBounds.bottom - newBounds.top + 1) < minHeight)
        newBounds.bottom = static_cast<short>(minHeight + newBounds.top - 1);
    if (static_cast<short>(newBounds.bottom - newBounds.top + 1) > maxHeight)
        newBounds.bottom = static_cast<short>(maxHeight + newBounds.top - 1);

    if (newBounds.left != bounds[0] || newBounds.right != bounds[2]
        || newBounds.top != bounds[1] || newBounds.bottom != bounds[3])
        SetBounds(&newBounds, 1, 1);
}

void DestroyAllPropertyDialogs()
{
    while (!g_propertyDialogs.empty())
    {
        delete g_propertyDialogs.front();
    }
    g_propertyDialogs.clear();
}

void RemovePropertyBrowserEntry(const char* path, int selectParent)
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        if (!dialog->propertyBrowserEnabled)
            continue;

        CBrowser* browser = dialog->browser;
        CUITreeBrowseable* node = FindBrowserNodeByPath(browser, path);
        if (!node)
            continue;

        if (browser->GetCurrentNode() == node)
        {
            CBrowseable* replacement = FindReplacementNode(browser, node, selectParent);
            AsTreeBrowser(browser)->SelectNode(GetTreeLinks(replacement));
        }
        browser->RemoveNode(node);
        MarkEditorModified();
    }
}

void InsertPropertyBrowserEntry(
    const char* path, void* factory, int insertionMode)
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        if (!dialog->propertyBrowserEnabled)
        {
            continue;
        }

        CBrowser* browser = dialog->browser;
        CUITreeBrowseable* target = FindBrowserNodeByPath(browser, path);
        if (!target)
        {
            continue;
        }

        CUITreeBrowseable* created = static_cast<PropertyBrowserEntryFactory*>(factory)->CreateBrowseable(target);
        if (!created)
        {
            continue;
        }

        if (insertionMode == InsertBeforeNode)
        {
            browser->InsertNode(created, target, InsertAfterNode);
        }
        else if (insertionMode == InsertAsChild)
        {
            browser->InsertNode(created, target, InsertAsChild);
        }
        else if (insertionMode == InsertAfterNode)
        {
            CBrowseable* position = target->GetFirstChildBrowseable();
            if (!position || !position->GetNextSiblingBrowseable())
            {
                browser->InsertNode(created, target, InsertAsChild);
            }
            else
            {
                CBrowseable* next = position->GetNextSiblingBrowseable();
                while (next->GetNextSiblingBrowseable())
                {
                    position = position->GetNextSiblingBrowseable();
                    next = position->GetNextSiblingBrowseable();
                }
                browser->InsertNode(created, static_cast<CUITreeBrowseable*>(position), InsertBeforeNode);
            }
        }
        MarkEditorModified();
    }
}

void SetPropertyBrowserEntryText(const char* path, const char* text)
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        if (!dialog->propertyBrowserEnabled)
            continue;

        CBrowser* browser = dialog->browser;
        CUITreeBrowseable* node = FindBrowserNodeByPath(browser, path);
        if (!node)
            continue;

        delete[] node->text;
        node->text = new char[StringLength(text) + 1];
        CopyString(node->text, text);
        RedrawBrowser(browser);
        MarkEditorModified();
    }
}

void VisitPropertyBrowserEntries(const char* path, void* visitor)
{
    auto* entryVisitor = static_cast<PropertyBrowserVisitor*>(visitor);
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        if (!dialog->propertyBrowserEnabled)
            continue;

        CBrowser* browser = dialog->browser;
        CUITreeBrowseable* node = FindBrowserNodeByPath(browser, path);
        if (!node)
            continue;

        int keepGoing = entryVisitor->Visit(node);
        RedrawBrowser(browser);
        if (!keepGoing)
            return;
    }
}

void RemoveNumberedPropertyBrowserEntry(const char* parentPath, unsigned short number, int selectParent)
{
    char path[1024];
    sprintf(path, "%s/%d", parentPath, static_cast<int>(number));
    RemovePropertyBrowserEntry(path, selectParent);
}

void SetNumberedPropertyBrowserEntryText(const char* parentPath, unsigned short number, const char* text)
{
    char path[1024];
    sprintf(path, "%s/%d", parentPath, static_cast<int>(number));
    SetPropertyBrowserEntryText(path, text);
}

char* FormatNumberedBrowserPath(const char* parentPath, unsigned short number, char* destination)
{
    sprintf(destination, "%s/%d", parentPath, static_cast<int>(number));
    return destination;
}

void SortNamedBrowseableInPropertyDialogs(const char* name, void* context)
{
    for (CUIAdvExplorerDlg* window : g_propertyDialogs)
    {
        if (!window->propertyBrowserEnabled)
            continue;
        CObject* object = window;
        if (!object)
            continue;
        auto* explorer = static_cast<CUIAdvExplorerDlg*>(object->CastTo(g_cuiAdvExplorerDlgClassName));
        if (!explorer)
            continue;
        auto* item = static_cast<CObject*>(FindBrowserNodeByPath(explorer->browser, name));
        if (!item)
            continue;
        void* browseable = item->CastTo(kTreeBrowseableClassName);
        if (browseable)
            SortBrowseableChildren(browseable, context);
    }
}

EditorTreeEntry::EditorTreeEntry(const char* label, const char* settingsPath, int translate)
    : CUITreeBrowseable(label, 0, 0, 0, translate)
{
    propertyDialog = nullptr;
    CopyString(dialogIniPath, settingsPath);
}

void EditorTreeEntry::CreatePropertyDialog()
{
    CWindow* parentWindow = static_cast<AreaToolTreeBrowser*>(GetBrowseToken())->GetParentWindow();
    LayoutEventDialog* dialog = new LayoutEventDialog(
        reinterpret_cast<unsigned int>(parentWindow), reinterpret_cast<unsigned int>(this),
        kPropertyDialogControlId, kPropertyDialogFlags);
    dialog->LoadFromFile(dialogIniPath, nullptr, nullptr, kSharedDialogArgumentBlock);
    dialog->Initialize();
    propertyDialog = dialog;
}

void EditorTreeEntry::ClosePropertyDialog()
{
    if (!propertyDialog)
        return;
    delete propertyDialog;
    propertyDialog = nullptr;
}

void CUIAdvPropertyDlg::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if ((message == 0x111 || message == 0x121 || message == 0x8111 || message == 0x8121) && nextSibling)
        static_cast<CUIDialog*>(g_uiRootWindow)->BringChildToFront(this, 1);
    CUIDialog::HandleInputMessage(message, argument);
}
