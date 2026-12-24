#include "editor/ExplorerState.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/AdventureExplorer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/TerrainPaintTool.h"
#include "game/ScriptAI.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/MiniMapWindow.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"

#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    kAllEditorWindows = 7,
    kVisibleWindowFlag = 2,
    kNoFocusedControl = -1,
    kNoCaretPosition = -1,
    kMaxBrowserPathLength = 1024
};

// The explorer's browser is also the tree control that shows it; the browser interface comes first in the object.
class ExplorerTree : public CBrowser, public CCommonTreeBox
{
public:
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

Rect32 ToRect32(const Rect16& source)
{
    return Rect32(source.left, source.top, source.right, source.bottom);
}

Rect16 ToRect16(const Rect32& source)
{
    Rect16 bounds;
    bounds.left = static_cast<short>(source.left);
    bounds.top = static_cast<short>(source.top);
    bounds.right = static_cast<short>(source.right);
    bounds.bottom = static_cast<short>(source.bottom);
    return bounds;
}

// The path leads from below the tree's root down to the entry; an entry without a parent gets a leading slash.
void BuildBrowserPath(const CUIAdvBrowseable* entry, stl::string& path)
{
    if (entry->storedText)
    {
        path = entry->storedText;
    }
    else
    {
        path.erase();
    }

    const BrowseableTreeLinks* ancestorLinks = entry->treeLinks.parent;
    if (!ancestorLinks)
    {
        path.insert(0, kDirectorySlashSuffix);
        return;
    }

    for (; ancestorLinks->parent; ancestorLinks = ancestorLinks->parent)
    {
        const CUIAdvBrowseable* ancestor = CONTAINING_RECORD(ancestorLinks, CUIAdvBrowseable, treeLinks);
        path.insert(0, kDirectorySlashSuffix);
        path.insert(0, ancestor->storedText);
    }
}
}

int InitializeSavedExplorerWindowStates()
{
    new (&g_savedExplorerWindowStates) stl::vector<ExplorerWindowState>();
    return atexit(DestroySavedExplorerWindowStates);
}

void DestroySavedExplorerWindowStates()
{
    g_savedExplorerWindowStates.~vector();
}

void CaptureToolWindowState()
{
    ShowEditorWindows(kAllEditorWindows, true);

    g_savedMiniMapWindowExists = g_miniMapWindow != nullptr;
    if (g_miniMapWindow)
    {
        g_miniMapWindow->GetBounds(&g_savedMiniMapWindowBounds);
        g_savedMiniMapEnlarged = g_miniMapWindow->enlarged != 0;
    }

    if (g_explorerWindow)
    {
        Rect16 bounds;
        g_explorerWindow->GetBounds(&bounds);
        g_savedMapToolsBounds = ToRect32(bounds);

        const MapToolsDialog* mapTools = static_cast<MapToolsDialog*>(g_explorerWindow);
        g_savedMapToolsExpanded = mapTools->expanded;
        g_savedMapToolsCollapsedHeight = mapTools->collapsedHeight;
        g_savedMapToolsVisible = g_explorerWindow->HasFlags(kVisibleWindowFlag) != 0;
    }

    g_savedExplorerWindowStates.clear();
    for (stl::list<CUIAdvExplorerDlg*>::iterator dialog = g_propertyDialogs.begin();
         dialog != g_propertyDialogs.end(); ++dialog)
    {
        ExplorerWindowState state;
        CUIAdvExplorerDlg* explorer =
            static_cast<CUIAdvExplorerDlg*>(CastObject(*dialog, g_cuiAdvExplorerDlgClassName));

        Rect16 bounds;
        explorer->GetBounds(&bounds);
        state.bounds = ToRect32(bounds);

        CBrowseable* currentNode = explorer->browser->GetCurrentNode();
        if (currentNode)
        {
            const CUIAdvBrowseable* entry =
                static_cast<CUIAdvBrowseable*>(currentNode->CastTo(kAdventureBrowseableClassName));
            if (entry)
            {
                BuildBrowserPath(entry, state.path);
            }
        }

        state.focusedControlId = kNoFocusedControl;
        state.caretPosition = kNoCaretPosition;
        CWindow* focusedWindow = static_cast<CDesktop*>(g_uiRootWindow)->GetFocus();
        if (focusedWindow && explorer->HasChild(focusedWindow))
        {
            state.focusedControlId = focusedWindow->GetId();
            const CUITextW* textControl =
                static_cast<CUITextW*>(CastObject(focusedWindow, g_cUITextWClassName));
            if (textControl)
            {
                state.caretPosition = textControl->caretPosition;
            }
        }

        g_savedExplorerWindowStates.push_back(state);
    }
}

void RestoreToolWindowState()
{
    if (g_miniMapWindow)
    {
        if (g_savedMiniMapWindowExists)
        {
            g_miniMapWindow->enlarged = g_savedMiniMapEnlarged;
            g_miniMapWindow->SetBounds(
                g_miniMapWindow->AdjustWindowBounds(&g_savedMiniMapWindowBounds), true, true);
        }
        else
        {
            delete g_miniMapWindow;
            g_miniMapWindow = nullptr;
        }
    }

    if (g_explorerWindow)
    {
        if (g_savedMapToolsExpanded)
        {
            MapToolsDialog* mapTools = static_cast<MapToolsDialog*>(g_explorerWindow);
            mapTools->InitializeCompactLayout();
            mapTools->collapsedHeight = g_savedMapToolsCollapsedHeight;
        }

        const Rect16 bounds = ToRect16(g_savedMapToolsBounds);
        g_explorerWindow->SetBounds(&bounds, true, true);
        if (!g_savedMapToolsVisible)
        {
            g_explorerWindow->ModifyFlags(0, kVisibleWindowFlag, true);
        }
    }

    for (unsigned int index = 0; index < g_savedExplorerWindowStates.size(); ++index)
    {
        const ExplorerWindowState& state = g_savedExplorerWindowStates[index];
        CUIAdvExplorerDlg* explorer = OpenAdventureExplorer(state.bounds.left, state.bounds.top);
        const Rect16 bounds = ToRect16(state.bounds);
        explorer->SetBounds(&bounds, true, true);

        char path[kMaxBrowserPathLength];
        CopyString(path, state.path.c_str());
        CUITreeBrowseable* foundNode = FindBrowserNodeByPath(explorer->browser, path);
        CUITreeBrowseable* treeNode =
            foundNode ? static_cast<CUITreeBrowseable*>(foundNode->CastTo(kTreeBrowseableClassName)) : nullptr;
        if (treeNode)
        {
            ExplorerTree* tree = static_cast<ExplorerTree*>(explorer->browser);
            tree->RefreshParentNode(reinterpret_cast<UITreeNode*>(&treeNode->treeLinks), true);
            tree->SelectNode(&treeNode->treeLinks);
        }

        if (state.focusedControlId == kNoFocusedControl)
        {
            continue;
        }

        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(explorer->FindChildById(state.focusedControlId));
        CUITextW* textControl =
            static_cast<CUITextW*>(explorer->FindChildOfClass(state.focusedControlId, g_cUITextWClassName));
        if (textControl && state.caretPosition != kNoCaretPosition)
        {
            textControl->SetCaretPosition(state.caretPosition, true, false);
        }
    }
}

ExplorerWindowState::~ExplorerWindowState() = default;

ExplorerWindowState::ExplorerWindowState(const ExplorerWindowState& source)
    : bounds(source.bounds),
      path(source.path),
      focusedControlId(source.focusedControlId),
      caretPosition(source.caretPosition)
{
}
