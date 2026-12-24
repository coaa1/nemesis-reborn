#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "ui/Browser.h"
#include "ui/Dialog.h"

class CBrowser;
class CUIAdvBrowseable;
class CUIAdvExplorerDlg;
class CUIAdvPropertyDlg;
class CUIDialog;
class CUITreeBrowseable;
struct EditorDialogUpdateNode;
class EditorTreeEntry;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class EditorTreeEntry : public CUITreeBrowseable
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    EditorTreeEntry(const char* label, const char* settingsPath, int translate);
    EditorTreeEntry(const char* label) : CUITreeBrowseable(label, 0, 0, 0, 1)
    {
        propertyDialog = nullptr;
        CopyString(dialogIniPath, "");
    }
    EditorTreeEntry(const char* label, const char* settingsPath, bool translateLabel = true)
        : CUITreeBrowseable(label, 0, 0, 0, translateLabel)
    {
        propertyDialog = nullptr;
        CopyString(dialogIniPath, settingsPath);
    }

    char dialogIniPath[128];
    CUIDialog* propertyDialog;
};

class CUIAdvBrowseable : public EditorTreeEntry
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CUIAdvBrowseable();
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    CUIAdvBrowseable(const char* browserText, const char* name, const char* text, int baseInitializationFlag);
    void ReplaceStoredText(const char* text);
    void StoreUnsignedShortText(const unsigned short* number);
    void CenterReferencedObjectAndRevealEntry();
    CUIAdvBrowseable(const char* browserText, const char* name, const char* text)
        : EditorTreeEntry(browserText, name)
    {
        storedText = nullptr;
        delete storedText;
        if (text)
        {
            storedText = new char[StringLength(text) + 1];
            CopyString(storedText, text);
        }
    }

    char* storedText;
};

class UpdatingPropertyDialog : public LayoutEventDialog
{
public:
    virtual ~UpdatingPropertyDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual int IsModified();
    virtual int ApplyAndNotifyPropertyChange(const char* propertyName);
    virtual void HandlePropertyNotification(const char* notification) = 0;
    virtual void Refresh();
    virtual int ApplyChanges();
    UpdatingPropertyDialog(unsigned int context, CUIAdvBrowseable* owner, int notificationArgument);
    void BroadcastChange(const char* notification);
    void FlushPendingChanges();
    void ClearQueuedDialogAndComboEvents();
    UpdatingPropertyDialog(int context, int owner, int notificationArgument)
        : UpdatingPropertyDialog(static_cast<unsigned int>(context),
            reinterpret_cast<CUIAdvBrowseable*>(owner), notificationArgument)
    {
    }

    stl::list<stl::string*> pendingPropertyChanges;
    int deferPropertyChangeNotifications;
    int modified;
};

class CUIAdvPropertyDlg : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CUIAdvPropertyDlg();
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void SetTargetDialog(CUIDialog* target);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIAdvPropertyDlg(int argument1, int argument2, CUIDialog* target, int registrationValue, int browserEnabled);

    CUIDialog* targetDialog;
    int registrationArgument;
    int propertyBrowserEnabled;
    int horizontalLayoutMode;
    int layoutMode;
    int verticalLayoutMode;
};

class CUIAdvExplorerDlg : public CUIAdvPropertyDlg, virtual public CObject
{
public:
    virtual ~CUIAdvExplorerDlg();
    virtual int HandleEvent(void* event);
    virtual void SetTargetDialog(CUIDialog* target);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void SetExpanded(int expanded);
    void UpdateSizeConstraints();
    CUIAdvExplorerDlg(int kind) : CUIAdvPropertyDlg(0, 0, nullptr, kind, 1), expanded(0), browser(nullptr)
    {
    }

    int expanded;
    CBrowser* browser;
};

class CurrentMapPropertiesEntry : public CUIAdvBrowseable
{
public:
    virtual ~CurrentMapPropertiesEntry();
    virtual void CreatePropertyDialog();
    CurrentMapPropertiesEntry();
};

class ConfiguredPropertiesEntry : public CUIAdvBrowseable
{
public:
    virtual void CreatePropertyDialog();
    ConfiguredPropertiesEntry(const char* label, const char* text, void (*callback)(CUIAdvBrowseable*));

    void (*browseableCallback)(CUIAdvBrowseable*);
};

class BrowseableCallbackDialog : public UpdatingPropertyDialog
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandlePropertyNotification(const char* notification);
    BrowseableCallbackDialog(unsigned int context, CUIAdvBrowseable* owner, int notificationArgument, void (*callback)(CUIAdvBrowseable*)) : UpdatingPropertyDialog(context, reinterpret_cast<int>(owner), notificationArgument), browseableCallback(callback)
    {
    }

    void (*browseableCallback)(CUIAdvBrowseable*);
};

// Node in the list of editor dialog change listeners.
struct EditorDialogUpdateNode
{

    EditorDialogUpdateNode* next;
    EditorDialogUpdateNode* previous;
    UpdatingPropertyDialog* listener;
};
#pragma pack(pop)

void InitializeDialogUpdateList();
void DestroyDialogUpdateList();
void ProcessPendingDialogChanges();
void FormatDialogValue(UpdatingPropertyDialog* dialog, const char* format, ...);
void BroadcastDialogChange(const char* change);
void InitializePropertyDialogRegistry();
void DestroyPropertyDialogRegistry();
void SetRegisteredPropertyDialogsHidden();
void ClearRegisteredPropertyDialogsHidden();
void DestroyAllPropertyDialogs();
void RemovePropertyBrowserEntry(const char* path, int selectParent);
void InsertPropertyBrowserEntry(const char* path, void* factory, int insertionMode);
void SetPropertyBrowserEntryText(const char* path, const char* text);
void VisitPropertyBrowserEntries(const char* path, void* visitor);
void RemoveNumberedPropertyBrowserEntry(const char* parentPath, unsigned short number, int selectParent);
void SetNumberedPropertyBrowserEntryText(const char* parentPath, unsigned short number, const char* text);
char* FormatNumberedBrowserPath(const char* parentPath, unsigned short number, char* destination);
void SortNamedBrowseableInPropertyDialogs(const char* name, void* context);

extern const char* const kAdventureBrowseableClassName;
extern const char* g_cuiAdvPropertyDlgClassName;
extern const char* g_cuiAdvExplorerDlgClassName;
extern unsigned char g_dialogUpdateListCleanupFlags;
extern EditorDialogUpdateNode* g_dialogUpdateListSentinel;
extern unsigned char g_propertyDialogRegistryDestructionFlags;
extern stl::list<CUIAdvExplorerDlg*> g_propertyDialogs;
