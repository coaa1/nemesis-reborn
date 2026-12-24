#include "editor/GroupProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/AdventureExplorer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DefaultTool.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "editor/SettlementProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "resource/Browseable.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Browser.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
const unsigned char kGroupEditorWindowMask = 4;

// The explorer's tree control: the browser interface comes first, the tree window follows it.
class ExplorerTreeBrowser : public CBrowser, public CCommonTreeBox
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

const char* SelectGroupInExplorer(CVXGroupQuery* group)
{
    CUIAdvExplorerDlg* explorer = OpenAdventureExplorer(10, 10);
    char path[128];
    CopyString(path, "CurMap/groups/");
    FormatLong(reinterpret_cast<long>(group), path + StringLength(path));
    CUITreeBrowseable* entry = FindBrowserNodeByPath(explorer->browser, path);
    if (!entry)
    {
        return g_iniKeyNotFoundError;
    }
    UITreeNode* node = entry->GetTreeNode();
    ExplorerTreeBrowser* tree = static_cast<ExplorerTreeBrowser*>(explorer->browser);
    tree->SelectNode(node);
    tree->RefreshParentNode(node, 1);
    explorer->SetExpanded(1);
    return nullptr;
}

const char* LoadAndInitialize(GroupPropertiesDialog* dialog)
{
    const char* error = dialog->LoadFromFile("EditorIni/AdvGrpProps.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    return error ? error : reinterpret_cast<const char*>(dialog->Initialize());
}

enum GroupDisplayLabelInitFlag
{
    NewGroupLabelInitialized = 1,
    UnnamedGroupLabelInitialized = 2
};

enum GroupBrowserInsertKind
{
    InsertGroupCategory = 2,
    InsertGroup = 3
};

GroupPropertiesBrowseable* MakeGroupBrowseable(CVXGroupQuery* group)
{
    return new GroupPropertiesBrowseable(GetGroupDisplayName(group),
        FormatLong(reinterpret_cast<long>(group), g_groupOwnerFormattingBuffer), group);
}

bool GroupNamesMatch(const char* left, const char* right)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(left),
        reinterpret_cast<const unsigned char*>(right)) == 0;
}

enum GroupControlId
{
    GroupNameControl = 1,
    DeleteGroupControl = 2,
    GroupMembersControl = 3,
    SelectMemberControl = 4,
    MemberPropertiesControl = 5,
    RemoveMemberControl = 6,
    AddSelectionControl = 7,
    SelectGroupControl = 8,
    GroupCountControl = 0x301
};

enum GroupNotificationCode
{
    SelectionChangedNotification = 0x0e,
    MemberActivatedNotification = 0x10,
    TextChangedNotification = 0x2babde1,
    ButtonClickedNotification = 0x12345604
};

const unsigned int DisabledWindowFlag = 0x200;
const int BrowserChildInsertion = 3;
const int MapProjectionNumerator = 181;
const int MapProjectionShift = 8;

CUISList* FindGroupMembersList(GroupPropertiesDialog& dialog)
{
    return static_cast<CUISList*>(dialog.FindChildOfClass(GroupMembersControl, g_cUISListClassName));
}

unsigned short SelectedGroupMemberId(const CUISList& list)
{
    return *reinterpret_cast<const unsigned short*>(list.items[list.lastSelectedIndex].dataString);
}

bool HasSelectedGroupMember(GroupPropertiesDialog& dialog)
{
    if (!dialog.group)
    {
        return false;
    }
    CUISList* list = FindGroupMembersList(dialog);
    return list && list->lastSelectedIndex < list->itemCount;
}

void UpdateGroupButtonAvailability(GroupPropertiesDialog& dialog, unsigned int id, bool enabled)
{
    CWindow* button = static_cast<CWindow*>(dialog.FindChildOfClass(id, g_cUIButtonClassName));
    if (button)
    {
        button->ModifyFlags(enabled ? 0 : DisabledWindowFlag, enabled ? DisabledWindowFlag : 0, 1);
    }
}

stl::multimap<stl::string, CVXGroupQuery*>& ActiveGroupNames()
{
    return g_groupQueryNameRegistry->registryMode
        ? g_groupQueryNameRegistry->queries : g_groupQueryNameRegistry->secondaryQueries;
}

void BuildGroupBrowserPath(char* path, CVXGroupQuery* group)
{
    CopyString(path, "CurMap/groups/");
    FormatLong(reinterpret_cast<long>(group), path + StringLength(path));
}
}

const char* EditGroupProperties(CVXGroupQuery* group, unsigned int parent, CUIAdvBrowseable* context)
{
    if (!parent)
    {
        return SelectGroupInExplorer(group);
    }

    // Volatile so that the null check of delete survives the calls made through the pointer before it.
    GroupPropertiesDialog* volatile dialog = new GroupPropertiesDialog(parent, context, group);
    const char* error = LoadAndInitialize(dialog);
    if (error)
    {
        delete dialog;
        return error;
    }
    ShowEditorWindows(kGroupEditorWindowMask, 0);
    return nullptr;
}

const char* GetGroupDisplayName(CVXGroupQuery* group)
{
    if (!(g_groupDisplayLabelInitFlags & NewGroupLabelInitialized))
    {
        g_groupDisplayLabelInitFlags |= NewGroupLabelInitialized;
        new (&g_newGroupLabel) stl::string(g_gameLocalization->TranslateNoteText("(New group)", kEmptyTextLiteral));
        atexit(DestroyNewGroupLabel);
    }
    if (!(g_groupDisplayLabelInitFlags & UnnamedGroupLabelInitialized))
    {
        g_groupDisplayLabelInitFlags |= UnnamedGroupLabelInitialized;
        new (&g_unnamedGroupLabel) stl::string(g_gameLocalization->TranslateNoteText("(Unnamed)", kEmptyTextLiteral));
        atexit(DestroyUnnamedGroupLabel);
    }
    if (!group)
    {
        return g_newGroupLabel.c_str();
    }
    const auto& queries = g_groupQueryNameRegistry->registryMode
        ? g_groupQueryNameRegistry->queries : g_groupQueryNameRegistry->secondaryQueries;
    for (const auto& entry : queries)
    {
        if (entry.second == group)
        {
            const char* name = entry.first.c_str();
            return *name ? name : g_unnamedGroupLabel.c_str();
        }
    }
    const char* fallbackName = g_fallbackNameStringBegin.c_str();
    return *fallbackName ? fallbackName : g_unnamedGroupLabel.c_str();
}

void DestroyUnnamedGroupLabel()
{
    g_unnamedGroupLabel.~string();
}

void DestroyNewGroupLabel()
{
    g_newGroupLabel.~string();
}

void PopulateAdventureGroups(CBrowser* browser, CUITreeBrowseable* parent)
{
    ConfiguredPropertiesEntry* category = new ConfiguredPropertiesEntry("Groups", "groups", ClearEditorGroups);
    RegisterEditorObject(category);
    browser->InsertNode(category, parent, InsertGroupCategory);
    for (const auto& entry : g_groupQueryNameRegistry->queries)
    {
        GroupPropertiesBrowseable* item = MakeGroupBrowseable(entry.second);
        RegisterEditorObject(item);
        browser->InsertNode(item, category, InsertGroup);
    }
    GroupPropertiesBrowseable* item = MakeGroupBrowseable(nullptr);
    RegisterEditorObject(item);
    browser->InsertNode(item, category, InsertGroup);
    SortBrowseableChildren(category, reinterpret_cast<void*>(1));
}

void GroupPropertiesBrowseable::CreatePropertyDialog()
{
    propertyDialog = new GroupPropertiesDialog(
        reinterpret_cast<unsigned int>(static_cast<ExplorerTreeBrowser*>(GetBrowseToken())->GetParentWindow()),
        this, group);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void GroupPropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (CompareStrings(reinterpret_cast<const unsigned char*>(notification),
        reinterpret_cast<const unsigned char*>("Groups")) == 0)
    {
        Refresh();
    }
}

void GroupPropertiesDialog::Refresh()
{
    char text[1024];
    g_propertyDialogUpdateInProgress = 1;
    if (group)
    {
        CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(GroupNameControl, g_cUITextWClassName));
        CVXGroupQuery* displayedGroup = group;
        stl::multimap<stl::string, CVXGroupQuery*>& names = ActiveGroupNames();
        const char* name = g_fallbackNameStringBegin;
        for (auto entry = names.begin(); entry != names.end(); ++entry)
        {
            if (entry->second == displayedGroup)
            {
                name = entry->first.c_str();
                break;
            }
        }
        CopyString(text, name);
        if (label)
        {
            label->SetText(text, 1);
        }
    }

    int count = 0;
    CUISList* list = FindGroupMembersList(*this);
    if (list)
    {
        list->destroyItemCallback = ReleaseAllocatedValue;
        list->RemoveItems(0, list->itemCount, 1);
        if (group)
        {
            auto member = group->GetResults()->objectIds.begin();
            auto end = group->GetResults()->objectIds.end();
            while (member != end)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
                if (object)
                {
                    ++count;
                    int x = object->position.x;
                    int y = object->position.y;
                    {
                        stl::string name = object->GetDisplayName();
                        TranslateFormat(g_gameLocalization, text, "%s1 at (%d2, %d3)", name.c_str(), x, y);
                    }
                    char* itemText = AllocateStringCopy(text);
                    list->InsertItem(itemText, nullptr, reinterpret_cast<unsigned int>(&*member), 0, -1, 1);
                }
                ++member;
                end = group->GetResults()->objectIds.end();
            }
        }
    }

    UpdateGroupButtonAvailability(*this, DeleteGroupControl, group != nullptr);
    bool hasSelection = HasSelectedGroupMember(*this);
    UpdateGroupButtonAvailability(*this, SelectMemberControl, hasSelection);

    bool nonempty = false;
    if (group)
    {
        ScriptObjectList* members = group->GetResults();
        nonempty = !members->objectIds.empty();
    }
    SetButtonEnabled(SelectGroupControl, nonempty);
    SetButtonEnabled(MemberPropertiesControl, hasSelection);
    SetButtonEnabled(RemoveMemberControl, hasSelection);

    CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(GroupCountControl, g_cUITextWClassName));
    if (label)
    {
        TranslateFormat(g_gameLocalization, text, "Objects in group: %d1", count);
        label->SetText(text, 1);
    }
    modified = 0;
    ClearQueuedDialogAndComboEvents();
    g_propertyDialogUpdateInProgress = 0;
}

CVXGroupQuery* CreateNamedEditorGroup(const char* name)
{
    CVXGroupQuery* group = new CVXGroupQuery();
    group->Initialize();
    g_groupQueryNameRegistry->RegisterName(group, stl::string(name));
    GroupBrowserEntryFactory factory(group);
    InsertPropertyBrowserEntry("CurMap/groups", &factory, InsertGroup);
    SortNamedBrowseableInPropertyDialogs("CurMap/groups", reinterpret_cast<void*>(1));
    return group;
}

void GroupBrowserEntryFactory::CreateBrowseable(int unused)
{
    RegisterEditorObject(MakeGroupBrowseable(group));
}

int GroupPropertiesDialog::ApplyChanges()
{
    if (!group && browseable)
    {
        CVXGroupQuery* createdGroup = new CVXGroupQuery();
        createdGroup->Initialize();
        g_groupQueryNameRegistry->RegisterName(createdGroup, stl::string(kEmptyTextLiteral));
        GroupBrowserEntryFactory factory(createdGroup);
        InsertPropertyBrowserEntry("CurMap/groups", &factory, BrowserChildInsertion);
        SortNamedBrowseableInPropertyDialogs("CurMap/groups", reinterpret_cast<void*>(1));
        group = createdGroup;

        char path[128];
        BuildGroupBrowserPath(path, group);
        EditorTreeEntry* previousEntry = static_cast<EditorTreeEntry*>(browseable);
        EditorTreeEntry* newEntry = static_cast<EditorTreeEntry*>(FindBrowserNodeByPath(previousEntry->GetBrowseToken(), path));
        if (!newEntry)
        {
            modified = 0;
            return 0;
        }
        newEntry->propertyDialog = this;
        previousEntry = static_cast<EditorTreeEntry*>(browseable);
        browseable = newEntry;
        previousEntry->propertyDialog = nullptr;
        CUITreeBrowseable* currentEntry = static_cast<CUITreeBrowseable*>(browseable);
        currentEntry->GetBrowseToken()->SelectNodeSilently(&currentEntry->treeLinks);
    }
    modified = 0;
    return 0;
}

int GroupPropertiesDialog::HandleEvent(void* event)
{
    LayoutNotification* notification = static_cast<LayoutNotification*>(event);
    unsigned int controlId = notification->source ? notification->source->GetId() : 0;
    if (notification->code == SelectionChangedNotification)
    {
        UpdateGroupButtonAvailability(*this, DeleteGroupControl, group != nullptr);
        bool hasSelection = HasSelectedGroupMember(*this);
        SetButtonEnabled(SelectMemberControl, hasSelection);
        bool nonempty = false;
        if (group)
        {
            nonempty = !group->GetResults()->objectIds.empty();
        }
        SetButtonEnabled(SelectGroupControl, nonempty);
        SetButtonEnabled(MemberPropertiesControl, hasSelection);
        SetButtonEnabled(RemoveMemberControl, hasSelection);
        return 0;
    }

    if (notification->code == MemberActivatedNotification && controlId == GroupMembersControl)
    {
        notification->code = ButtonClickedNotification;
        controlId = MemberPropertiesControl;
    }

    if (notification->code == TextChangedNotification && controlId == GroupNameControl)
    {
        if (!group)
        {
            ApplyChanges();
        }
        CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(GroupNameControl, g_cUITextWClassName));
        char name[128];
        nameControl->CopyText(name, 127);
        g_groupQueryNameRegistry->RenameGroupQuery(group, stl::string(name));

        char path[128];
        BuildGroupBrowserPath(path, group);
        if (name[0])
        {
            SetPropertyBrowserEntryText(path, name);
        }
        else
        {
            stl::string displayName = g_gameLocalization->TranslateNoteText("(Unnamed)", kEmptyTextLiteral);
            SetPropertyBrowserEntryText(path, displayName.c_str());
        }
        SortNamedBrowseableInPropertyDialogs("CurMap/groups", reinterpret_cast<void*>(1));
        ApplyAndNotifyPropertyChange("Groups");
        return 0;
    }

    if (notification->code != ButtonClickedNotification)
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    switch (controlId)
    {
    case DeleteGroupControl:
        if (group)
        {
            char path[128];
            BuildGroupBrowserPath(path, group);
            CVXGroupQuery* deletedGroup = group;
            auto& names = ActiveGroupNames();
            for (auto entry = names.begin(); entry != names.end();)
            {
                auto current = entry++;
                if (current->second == deletedGroup)
                {
                    names.erase(current);
                }
            }
            if (group)
            {
                delete group;
                group = nullptr;
            }
            BroadcastChange("Groups");
            RemovePropertyBrowserEntry(path, 0);
        }
        return 0;

    case SelectMemberControl:
    {
        CUISList* list = FindGroupMembersList(*this);
        if (list->lastSelectedIndex >= list->itemCount)
        {
            return 0;
        }
        unsigned short objectId = SelectedGroupMemberId(*list);
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        if (!object)
        {
            return 0;
        }
        CVXToolWnd::RefreshSelectedToolInterface();
        CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
        tool->SelectObject(object);
        tool->MergeSelectionCandidates();
        Point32 position = object->position;
        int height = g_world->SampleHeight(&position);
        int projectedY = (position.y * MapProjectionNumerator >> MapProjectionShift) - height;
        MapView* view = g_mapView;
        if (position.x < view->viewport.left || position.x > view->viewport.right ||
            projectedY < view->viewport.top || projectedY > view->viewport.bottom)
        {
            view->CenterOn(position.x, projectedY, 0);
        }
        return 0;
    }

    case MemberPropertiesControl:
    {
        CUISList* list = FindGroupMembersList(*this);
        if (list->lastSelectedIndex >= list->itemCount)
        {
            return 0;
        }
        unsigned short objectId = SelectedGroupMemberId(*list);
        ScriptObjectList selection;
        selection.objectIds.push_back(objectId);
        ShowAdventureObjectProperties(&selection, nullptr, 1);
        return 0;
    }

    case RemoveMemberControl:
    {
        CUISList* list = FindGroupMembersList(*this);
        if (list->lastSelectedIndex >= list->itemCount)
        {
            return 0;
        }
        unsigned short objectId = SelectedGroupMemberId(*list);
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        if (group && object)
        {
            group->RemoveObject(object);
        }
        Refresh();
        ApplyAndNotifyPropertyChange("Groups");
        return 0;
    }

    case AddSelectionControl:
    {
        if (!group)
        {
            ApplyChanges();
        }
        CVXDefaultToolWnd* tool = g_currentEditorTool
            ? static_cast<CVXDefaultToolWnd*>(g_currentEditorTool->CastTo(g_defaultToolWndClassName)) : nullptr;
        if (!tool)
        {
            return 0;
        }
        for (auto member = tool->selectedObjects.objectIds.begin();
            member != tool->selectedObjects.objectIds.end(); ++member)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*member));
            if (object)
            {
                group->AddObject(object);
            }
        }
        Refresh();
        ApplyAndNotifyPropertyChange("Groups");
        return 0;
    }

    case SelectGroupControl:
        if (group)
        {
            CVXToolWnd::RefreshSelectedToolInterface();
            CVXDefaultToolWnd* tool = static_cast<CVXDefaultToolWnd*>(g_currentEditorTool);
            ClearObjectListSelection(&tool->selectionCandidates);
            ClearObjectListSelection(&tool->selectedObjects);
            ScriptObjectList* members = group->GetResults();
            tool->selectedObjects.objectIds = members->objectIds;
            HighlightObjectListSelection(&tool->selectedObjects);
            tool->CenterViewOnSelection();
        }
        return 0;

    default:
        return UpdatingPropertyDialog::HandleEvent(event);
    }
}

CUIAdvBrowseable* FindCurrentMapGroupsBrowseable(CBrowser* owner)
{
    CBrowseable* root = owner->GetFirstNode();
    CBrowseable* node = root->GetFirstChildBrowseable();
    do
    {
        if (node)
        {
            CUIAdvBrowseable* map = static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
            if (map && GroupNamesMatch(map->storedText, "CurMap"))
            {
                node = node->GetFirstChildBrowseable();
                do
                {
                    if (node)
                    {
                        CUIAdvBrowseable* groups =
                            static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
                        if (groups && GroupNamesMatch(groups->storedText, "groups"))
                        {
                            return groups;
                        }
                    }
                    node = node->GetNextSiblingBrowseable();
                } while (node);
            }
        }
        node = node->GetNextSiblingBrowseable();
    } while (node);
    return nullptr;
}

void ClearEditorGroups(CUIAdvBrowseable*)
{
    for (auto entry = g_groupQueryNameRegistry->queries.begin();
        entry != g_groupQueryNameRegistry->queries.end(); ++entry)
    {
        delete entry->second;
    }
    g_groupQueryNameRegistry->queries.clear();
    for (auto entry = g_propertyDialogs.begin(); entry != g_propertyDialogs.end(); ++entry)
    {
        CUIDialog* window = *entry;
        CWindow* windowInterface = window;
        CObject* object = windowInterface;
        if (!object)
        {
            continue;
        }
        CUIAdvExplorerDlg* dialog =
            static_cast<CUIAdvExplorerDlg*>(object->CastTo(g_cuiAdvExplorerDlgClassName));
        if (!dialog)
        {
            continue;
        }
        CUIAdvBrowseable* groups = FindCurrentMapGroupsBrowseable(dialog->browser);
        CBrowseable* volatile item = groups->GetFirstChildBrowseable();
        while (item->GetNextSiblingBrowseable())
        {
            if (item == dialog->browser->GetCurrentNode())
            {
                groups->CreatePropertyDialog();
            }
            CUITreeBrowseable* browseable =
                item ? static_cast<CUITreeBrowseable*>(item->CastTo(g_treeBrowseableClassName)) : nullptr;
            dialog->browser->RemoveNode(browseable);
            item = item->GetNextSiblingBrowseable();
        }
    }
    MarkEditorModified();
}
