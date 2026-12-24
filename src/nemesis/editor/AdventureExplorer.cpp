#include "editor/AdventureExplorer.h"

#include "base/Geometry.h"
#include "editor/AreaProperties.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/ExplorerState.h"
#include "editor/GameProperties.h"
#include "editor/GroupProperties.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/ItemHolderProperties.h"
#include "editor/ItemsLocatorDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/NoteProperties.h"
#include "editor/ObjectProperties.h"
#include "editor/PlayerDiplomacy.h"
#include "editor/PlayerProperties.h"
#include "editor/ScenarioProperties.h"
#include "editor/SequenceEditor.h"
#include "editor/SettlementProperties.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"

#include "stl/string.h"

namespace
{
enum
{
    kAutomaticExplorerPosition = -1,
    kMapEntryPlacement = 2
};

// The explorer's browser is a tree control whose browsing interface comes first.
class ExplorerTree : public CBrowser, public CUITree
{
public:
    const char* GetClassName() override = 0;
    void* CastTo(const char* className) override = 0;
};

ExplorerTree* GetExplorerTree(CBrowser* browser)
{
    return static_cast<ExplorerTree*>(browser);
}

UITreeNode* GetTreeNode(CUITreeBrowseable* entry)
{
    return entry ? reinterpret_cast<UITreeNode*>(&entry->treeLinks) : nullptr;
}

enum
{
    kExplorerDefaultPosition = 20,
    kExplorerPositionStep = 10,
    kExplorerPositionThreshold = 70,
    kExplorerWidthDelta = 738,
    kExplorerHeightDelta = 652,
    kExplorerTitleControlId = 0x100bb,
    kEditorWindowMask = 7,
    kInsertAfter = 2
};

const unsigned char kExplorerPositionInitialized = 1;
const int kInitialExplorerPosition = 20;

void PlaceAdventureExplorerDialog(CUIAdvExplorerDlg* dialog, int x, int y)
{
    Rect16 bounds = {dialog->bounds[0], dialog->bounds[1], dialog->bounds[2], dialog->bounds[3]};
    const short* screen = g_uiRootWindow->bounds;
    const int width = static_cast<short>(bounds.right - bounds.left + 1);
    const int height = static_cast<short>(bounds.bottom - bounds.top + 1);
    const int screenWidth = static_cast<short>(screen[2] - screen[0] + 1);
    const int screenHeight = static_cast<short>(screen[3] - screen[1] + 1);
    const short left = static_cast<short>(
        static_cast<unsigned int>(x) + (screenWidth - width) / 2);
    const short top = static_cast<short>(
        static_cast<unsigned int>(y) + (screenHeight - height) / 2);
    bounds.right = static_cast<short>(bounds.right + left - bounds.left);
    bounds.bottom = static_cast<short>(bounds.bottom + top - bounds.top);
    bounds.left = left;
    bounds.top = top;
    dialog->SetBounds(&bounds, 1, 1);
    dialog->Invalidate(nullptr, 1);
}

enum ExplorerCaptionPass
{
    kExplorerTypeLabelPass,
    kExplorerWindowTitlePass,
    kExplorerCaptionPassCount
};

void ApplyExplorerCaptionTranslation(stl::string& caption, CUITextW* title,
    const stl::string& translation, bool isWindowTitle)
{
    if (isWindowTitle)
    {
        title->SetText(GetTranslatedStringData(translation), 1);
        return;
    }
    caption += " - " + translation;
}

void SetAdventureExplorerCaption(CUITextW* title, bool isAdventure)
{
    stl::string caption = g_game->archiveName;
    caption.erase(0, caption.rfind('/') + 1);
    for (int pass = kExplorerTypeLabelPass; pass < kExplorerCaptionPassCount; ++pass)
    {
        const bool isWindowTitle = pass == kExplorerWindowTitlePass;
        const char* key = isWindowTitle ? GetTranslatedStringData(caption) :
            (isAdventure ? "Adventure" : "Scenario");
        ApplyExplorerCaptionTranslation(caption, title,
            g_gameLocalization->TranslateNoteText(key, isWindowTitle ? "editor" : ""), isWindowTitle);
    }
}
}

void PopulateAdventureExplorer(CBrowser* browser, int useCurrentMap)
{
    CUITreeBrowseable* root = static_cast<CUITreeBrowseable*>(browser->GetFirstNode());
    PopulateItemTypesTree(browser, root);

    CUIAdvBrowseable* mapEntry;
    if (useCurrentMap == 0)
    {
        mapEntry = new CurrentMapPropertiesEntry();
    }
    else
    {
        mapEntry = new CUIAdvBrowseable("Map", kEmptyTextLiteral, "CurMap", 0);
    }

    RegisterEditorObject(mapEntry);
    browser->InsertNode(mapEntry, root, kMapEntryPlacement);
    PopulateNotesBrowser(browser, mapEntry, 1);
    PopulateConversationBrowser(1, browser, mapEntry);
    PopulateSequenceBrowser(browser, mapEntry, 0);
    PopulateAdventureGroups(browser, mapEntry);
    PopulateNamedUnitsBrowser(browser, mapEntry);
    AddSettlementResourcesEditorMenu(browser, mapEntry);
    AddItemsLocator(browser, mapEntry);
    PopulateItemHolderBrowser(browser, mapEntry);
    PopulateAreaPropertyBrowser(browser, mapEntry);
    PopulatePlayerDiplomacyBrowser(browser);
    AddPlayersEditorMenu(browser);

    if (useCurrentMap == 0)
    {
        PopulateNotesBrowser(browser, root, 0);
        PopulateConversationBrowser(0, browser, root);
        PopulateSequenceBrowser(browser, root, 1);
    }

    ExplorerTree* tree = GetExplorerTree(browser);
    tree->RefreshParentNode(GetTreeNode(mapEntry), 1);
    tree->ExpandNode(GetTreeNode(mapEntry), 0, 1);
}

CUIAdvExplorerDlg* CreateAdventureExplorerDialog(int x, int y, const char* configuration, int kind)
{
    CUIAdvBrowseable* root;
    if (kind == 0)
    {
        root = new AdventurePropertiesEntry();
    }
    else if (kind == 1)
    {
        root = new ScenarioBrowseable();
    }
    else
    {
        root = reinterpret_cast<CUIAdvBrowseable*>(kind);
    }
    RegisterEditorObject(root);

    CUIAdvExplorerDlg* dialog = new CUIAdvExplorerDlg(kind);
    Rect16 bounds = {
        static_cast<short>(x), static_cast<short>(y),
        static_cast<short>(static_cast<unsigned int>(x) + kExplorerWidthDelta),
        static_cast<short>(static_cast<unsigned int>(y) + kExplorerHeightDelta)
    };
    CBrowser* browser;
    CreateConfiguredExplorerTreeBrowser(dialog, bounds, &browser, configuration, root);
    dialog->browser = browser;
    PopulateAdventureExplorer(browser, kind);
    g_lastAdventureExplorerTreeIdentifier = browser;
    return dialog;
}

CUIAdvExplorerDlg* OpenAdventureExplorer(int x, int y)
{
    if (!(g_adventureExplorerPositionInitializationFlags & kExplorerPositionInitialized))
    {
        g_adventureExplorerPositionInitializationFlags |= kExplorerPositionInitialized;
        g_nextAdventureExplorerX = kInitialExplorerPosition;
        g_nextAdventureExplorerY = kInitialExplorerPosition;
        atexit(AdventureExplorerPositionExitCallback);
    }

    ShowEditorWindows(kEditorWindowMask, 1);
    if (x == kAutomaticExplorerPosition && y == kAutomaticExplorerPosition)
    {
        x = g_nextAdventureExplorerX;
        y = g_nextAdventureExplorerY;
        g_nextAdventureExplorerX = static_cast<int>(static_cast<unsigned int>(x) + kExplorerPositionStep);
        g_nextAdventureExplorerY = static_cast<int>(static_cast<unsigned int>(y) + kExplorerPositionStep);
        if (g_nextAdventureExplorerX < kExplorerPositionThreshold)
        {
            g_nextAdventureExplorerX = kInitialExplorerPosition;
        }
        if (g_nextAdventureExplorerY < kExplorerPositionThreshold)
        {
            g_nextAdventureExplorerY = kInitialExplorerPosition;
        }
    }

    const bool isAdventure = g_game->savedGameActionsEnabled != 0;
    CUIAdvExplorerDlg* dialog = CreateAdventureExplorerDialog(
        x, y, "EditorIni/AdvExplorerDlg.ini", isAdventure ? 0 : 1);
    CUITextW* title = static_cast<CUITextW*>(
        dialog->FindChildOfClass(kExplorerTitleControlId, g_cUITextWClassName));
    if (title)
    {
        SetAdventureExplorerCaption(title, isAdventure);
    }

    PlaceAdventureExplorerDialog(dialog, x, y);
    return dialog;
}

void AdventureExplorerPositionExitCallback()
{
}

void ShowAdventureExplorerEntry(const char* path)
{
    for (CUIAdvExplorerDlg* dialog : g_propertyDialogs)
    {
        if (!dialog->propertyBrowserEnabled)
        {
            continue;
        }

        CUITreeBrowseable* entry = FindBrowserNodeByPath(dialog->browser, path);
        if (dialog->browser->GetCurrentNode() == entry)
        {
            g_uiRootWindow->BringChildToFront(dialog, 1);
            return;
        }
    }

    CUIAdvExplorerDlg* dialog = OpenAdventureExplorer(kAutomaticExplorerPosition, kAutomaticExplorerPosition);
    CUITreeBrowseable* entry = FindBrowserNodeByPath(dialog->browser, path);
    GetExplorerTree(dialog->browser)->SelectNode(GetTreeNode(entry));
    GetExplorerTree(dialog->browser)->RefreshParentNode(GetTreeNode(entry), 1);
}

void DestroyExplorerWindow()
{
    if (g_explorerWindow)
    {
        delete g_explorerWindow;
        g_explorerWindow = nullptr;
    }
}
