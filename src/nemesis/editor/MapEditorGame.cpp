#include "editor/MapEditorGame.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/AdventureExplorer.h"
#include "editor/AreaProperties.h"
#include "editor/AreaTool.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/DecorationTool.h"
#include "editor/DefaultTool.h"
#include "editor/ExplorerState.h"
#include "editor/GroupProperties.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/ItemHolderProperties.h"
#include "editor/MapSaveDialog.h"
#include "editor/MapToolsDialog.h"
#include "editor/NoteProperties.h"
#include "editor/ObjectPlacementTool.h"
#include "editor/ObjectProperties.h"
#include "editor/SequenceEditor.h"
#include "editor/TerrainPaintTool.h"
#include "editor/TestResultsWindow.h"
#include "editor/ToolWindow.h"
#include "engine/Environment.h"
#include "engine/Sequence.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "graphics/CursorManager.h"
#include "graphics/PaletteShaderCache.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/Browseable.h"
#include "resource/File.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/ShadowFile.h"
#include "resource/TranslatedFileSystem.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/InterfaceWindow.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MiniMapWindow.h"
#include "ui/MinimapTerrainRenderer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/RandomMapSetupDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/StatusVisible.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/MapFileCodec.h"
#include "world/MapMetadata.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainPassability.h"
#include "world/TerrainView.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    ConfirmationYes = 0,
    ConfirmationNo = 1,
    ConfirmationCancel = 2,
    ConfirmationUnneeded = 3,
    ConfirmationYesControl = 0x1000,
    ConfirmationNoControl = 0x1001,
    ConfirmationTextControl = 0x1002,
    ConfirmYesAction = 0x1a,
    ConfirmNoAction = 0x1b,
    ArchiveReadFlags = 1,
    ShadowFileFlags = 15,
    TerrainCellCount = 0x100000
};

enum EditorDefaults
{
    PlayerConfigurationCount = 16,
    UndoMemoryLimit = 0x400000,
    DefaultDecorationProbability = 25
};

void CopyConfiguration(PlayerData& destination, const PlayerData& source)
{
    destination.race = source.race;
    destination.control = source.control;
    destination.enemyFlags = source.enemyFlags;
    destination.ai = source.ai;
    destination.controlFlags = source.controlFlags;
    destination.configurationValue = source.configurationValue;
    destination.configurationLimit = source.configurationLimit;
    destination.configurationMode = source.configurationMode;
    destination.name = source.name;
    destination.color = source.color;
    destination.configurationFlags = source.configurationFlags;
    for (int i = 0; i < PlayerConfigurationCount; ++i)
    {
        destination.relations[i] = source.relations[i];
    }
    destination.playerIndex = source.playerIndex;
}

void TranslateInPlace(stl::string& text, const stl::string& suffix)
{
    text = g_gameLocalization->TranslateNoteText(text, suffix);
}

bool IsEmptyTemplate(const stl::string& archiveName)
{
    return _stricmp(archiveName.c_str(), "packs/emptyadv") == 0 || _stricmp(archiveName.c_str(), "packs/emptyscn") == 0;
}

stl::string JoinMapDirectory(const stl::string& prefix, const char* mapName, unsigned int nameLength)
{
    stl::string joined;
    joined.reserve(prefix.size() + nameLength);
    joined.append(prefix);
    joined.append(mapName, nameLength);
    return stl::string(joined);
}

stl::string AppendMapDirectorySlash(const stl::string& path)
{
    stl::string withSlash;
    withSlash.reserve(path.size() + 1);
    withSlash.append(path);
    withSlash.push_back('/');
    return stl::string(withSlash);
}

stl::string BuildCurrentMapDirectory(const char* mapName)
{
    const stl::string prefix(g_currentGameMapsFolder);
    const unsigned int nameLength = strlen(mapName);
    const stl::string path = JoinMapDirectory(prefix, mapName, nameLength);
    return AppendMapDirectorySlash(path);
}

const int kCommandBarHeight = 80;
const int kInfoBarHeight = 54;

enum SequenceDestination
{
    CurrentGameSequences = 1
};

// Stays out of line: inlined after a use of the stream, the compiler would drop the null check of delete.
__declspec(noinline) void CloseSaveStream(CVXPersistStream* stream)
{
    delete stream;
}

enum HelpTextMessage
{
    kHelpTextCleared = 0x8002,
    kHelpTextSelected = 0x8101
};

const int kPlayerCount = 16;
const int kEditorGameType = 2;

// The persistence interface of the settings objects, which their shared declarations leave out.
class PersistentSettings : public XmlTagHandler, virtual public CVXPersistent
{
};

template <class Target>
static Target* CastObject(CObject* object, const char* className)
{
    return object ? static_cast<Target*>(object->CastTo(className)) : nullptr;
}

const char* GetHoveredControlText(unsigned int argument)
{
    CWindow* hoveredWindow = static_cast<CDesktop*>(g_uiRootWindow)->hoveredWindow;
    CUIControl* control = CastObject<CUIControl>(hoveredWindow, g_uiControlClassName);
    if (!control || !control->HitTest(reinterpret_cast<const void*>(argument)))
        return nullptr;
    return control->GetText(argument);
}

void CopyScenario(ScenarioSettings& destination, const ScenarioSettings& source)
{
    destination.adventure = source.adventure;
    destination.name = source.name;
    destination.author = source.author;
    destination.description = source.description;
    destination.lastEditedMap = source.lastEditedMap;
    destination.startMap = source.startMap;
    destination.victoryCondition = source.victoryCondition;
    destination.victoryThreshold = source.victoryThreshold;
    destination.singleOnly = source.singleOnly;
    destination.userInterface = source.userInterface;
    destination.startPlayer = source.startPlayer;
    destination.season = source.season;
}

void CopyPlayer(PlayerData& destination, const PlayerData& source)
{
    CVXPersistent& destinationBase = reinterpret_cast<PersistentSettings&>(destination);
    const CVXPersistent& sourceBase = reinterpret_cast<const PersistentSettings&>(source);
    destinationBase = sourceBase;

    destination.race = source.race;
    destination.control = source.control;
    destination.enemyFlags = source.enemyFlags;
    destination.ai = source.ai;
    destination.controlFlags = source.controlFlags;
    destination.configurationValue = source.configurationValue;
    destination.configurationLimit = source.configurationLimit;
    destination.configurationMode = source.configurationMode;
    destination.name = source.name;
    destination.color = source.color;
    destination.configurationFlags = source.configurationFlags;
    for (int other = 0; other != kPlayerCount; ++other)
        destination.relations[other] = source.relations[other];
    destination.playerIndex = source.playerIndex;
}

const unsigned int kArchiveCopyBufferSize = 65536;
const int kArchiveCreateFlags = 15;

enum EditorMenuCommand
{
    RebuildMiniMap = 0x106,
    RandomMapSetup = 0x1000,
    ToggleCommandBar = 0x1001,
    ToggleMiniMap = 0x1002,
    OpenExplorer = 0x1003,
    ShowSelectionProperties = 0x1004,
    ToggleWindowGroup = 0x1005,
    NewScenario = 0x1010,
    NewAdventure = 0x1011,
    OpenAdventure = 0x1012,
    OpenScenario = 0x1013,
    SaveMap = 0x1014,
    SaveMapAs = 0x1015,
    TestMap = 0x1016,
    SaveAndContinue = 0x1017,
    CycleTerrainSet = 0x1234
};

const unsigned int MenuCommandNotification = 0x12345604;
const int ExplorerCascadeSpacing = 25;
const int ExplorerCascadeSlots = 64;
const unsigned char CommandBarWindowMask = 1;
const unsigned char MiniMapToggleMask = 2;
const unsigned char EditorWindowGroupMask = 7;

void OpenCascadedAdventureExplorer()
{
    bool occupied[ExplorerCascadeSlots] = {};
    CWindow* window = g_uiRootWindow->lastChild;
    if (window)
    {
        do
        {
            if (window && window->CastTo(g_cuiAdvExplorerDlgClassName))
            {
                int slot = window->bounds[1] / ExplorerCascadeSpacing;
                if (slot == window->bounds[0] / ExplorerCascadeSpacing)
                    occupied[slot] = true;
            }
            window = window->previousSibling;
        } while (window != g_uiRootWindow->firstChild);
    }

    int slot = 0;
    while (slot < ExplorerCascadeSlots && occupied[slot])
        ++slot;
    OpenAdventureExplorer(slot * ExplorerCascadeSpacing, slot * ExplorerCascadeSpacing);
}

void ShowEditorSelectionProperties()
{
    CVXDefaultToolWnd* selectionTool = g_currentEditorTool
        ? static_cast<CVXDefaultToolWnd*>(g_currentEditorTool->CastTo(g_defaultToolWndClassName))
        : nullptr;
    if (selectionTool)
    {
        ShowAdventureObjectProperties(&selectionTool->selectedObjects, nullptr, 1);
        return;
    }

    CVXEditAreaToolWnd* areaTool = g_currentEditorTool
        ? static_cast<CVXEditAreaToolWnd*>(g_currentEditorTool->CastTo(g_cvxEditAreaToolWndClassName))
        : nullptr;
    if (areaTool)
        ShowSelectedMapAreaInExplorer(areaTool->selectedArea);
}

enum KeyNotification
{
    KeyPressed = 0x201,
    KeyReleased = 0x202
};

enum EditorShortcut
{
    ShortcutPreviousTool = 5,
    ShortcutNextTool = 6,
    ShortcutParentTool = 7,
    ShortcutChildTool = 8,
    ShortcutFirstNumberedTool = 9,
    ShortcutLastNumberedTool = 18,
    ShortcutRefreshTool = 19,
    ShortcutClearCategory = 20,
    ShortcutToggleWindows = 22,
    ShortcutCycleWindows = 23
};

enum EditorConfirmation
{
    EditorConfirmationYes = 0,
    EditorConfirmationNo = 1,
    EditorConfirmationCancel = 2,
    ConfirmationProceed = 3
};

const int EditorConfirmationYesControl = 0x1000;
const int EditorConfirmationNoControl = 0x1001;
const int EditorConfirmationTextControl = 0x1002;
const unsigned char AllEditorWindows = 7;
const unsigned int WindowToggleHoldTime = 500;

struct ClearableCategory
{
    const char* name;
    void (*clear)(CUIAdvBrowseable* entry);
};

const ClearableCategory ClearableCategories[] =
{
    {"Conversations", DeleteAllConversations},
    {"Sequences", ClearSequences},
    {"notes", ClearNotes},
    {"IHolder", DeleteAllMapItemHolders},
    {"groups", ClearEditorGroups},
};

// The tools tree is a browser first and a tree control second.
struct ToolsTree : public CBrowser, public CUITree
{
    const char* GetClassName() override;
    void* CastTo(const char* className) override;
};

void* CastObjectUntyped(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

bool IsTextInputFocused()
{
    CWindow* focused = static_cast<CDesktop*>(g_uiRootWindow)->GetFocus();
    return CastObjectUntyped(focused, kCUITextRuntimeName) || CastObjectUntyped(focused, g_cUITextWClassName) ||
           CastObjectUntyped(focused, g_cUISListClassName);
}

CUITree* GetToolsTreeView()
{
    return static_cast<ToolsTree*>(g_editorToolsTree);
}

BrowseableTreeLinks* GetTreeNode(CBrowseable* entry)
{
    CUITreeBrowseable* treeEntry = static_cast<CUITreeBrowseable*>(CastObjectUntyped(entry, kTreeBrowseableClassName));
    return treeEntry ? &treeEntry->treeLinks : nullptr;
}

void SelectTool(CBrowseable* tool)
{
    GetToolsTreeView()->SelectNode(GetTreeNode(tool));
}

// Selects the sibling before the current tool, wrapping around to the last one.
bool SelectPreviousTool(CBrowseable* current)
{
    if (!current->GetParentBrowseable())
        return false;
    CBrowseable* tool = current->GetParentBrowseable()->GetFirstChildBrowseable();
    if (!tool)
        return false;
    while (tool->GetNextSiblingBrowseable() && tool->GetNextSiblingBrowseable() != current)
        tool = tool->GetNextSiblingBrowseable();
    SelectTool(tool);
    return true;
}

// Selects the sibling after the current tool, wrapping around to the first one.
bool SelectNextTool(CBrowseable* current)
{
    if (!current->GetParentBrowseable())
        return false;
    CBrowseable* tool = current->GetParentBrowseable()->GetFirstChildBrowseable();
    if (!tool)
        return false;
    if (current->GetNextSiblingBrowseable())
        tool = current->GetNextSiblingBrowseable();
    SelectTool(tool);
    return true;
}

bool SelectParentTool(CBrowseable* current)
{
    if (!current->GetParentBrowseable())
        return false;
    SelectTool(current->GetParentBrowseable());
    GetToolsTreeView()->CollapseNode(GetTreeNode(current->GetParentBrowseable()), 0, 1);
    return true;
}

bool SelectChildTool(CBrowseable* current)
{
    if (!current->HasStoredChildBrowseables())
        return false;
    GetToolsTreeView()->ExpandNode(GetTreeNode(current), 0, 1);
    SelectTool(current->GetFirstChildBrowseable());
    return true;
}

bool SelectNumberedTool(CBrowseable* current, unsigned int index)
{
    if (!current->GetParentBrowseable())
        return false;
    CBrowseable* tool = current->GetParentBrowseable()->GetFirstChildBrowseable();
    for (; index > 0; --index)
    {
        tool = tool->GetNextSiblingBrowseable();
        if (!tool)
            return false;
    }
    SelectTool(tool);
    return true;
}

bool NavigateToolsTree(unsigned int action)
{
    CBrowseable* current = g_editorToolsTree->GetCurrentNode();
    if (!current)
        return false;
    switch (action)
    {
    case ShortcutPreviousTool:
        return SelectPreviousTool(current);
    case ShortcutNextTool:
        return SelectNextTool(current);
    case ShortcutParentTool:
        return SelectParentTool(current);
    case ShortcutChildTool:
        return SelectChildTool(current);
    default:
        return SelectNumberedTool(current, action - ShortcutFirstNumberedTool);
    }
}

// A tap leaves the windows toggled; holding the key toggles them back on release.
void HandleWindowToggleKey(unsigned int notification)
{
    if (notification == KeyReleased)
    {
        if (!g_editorWindowToggleReleaseSeen &&
            g_keyboardInput->GetEventStamp() - g_lastEditorWindowTogglePressTick > WindowToggleHoldTime)
            ToggleEditorWindows(AllEditorWindows, 1);
        g_editorWindowToggleReleaseSeen = 1;
        return;
    }
    if (g_editorWindowToggleReleaseSeen)
    {
        ToggleEditorWindows(AllEditorWindows, 1);
        g_lastEditorWindowTogglePressTick = g_keyboardInput->GetEventStamp();
    }
    g_editorWindowToggleReleaseSeen = 0;
}

CBrowser* GetHoveredBrowser()
{
    CWindow* hovered = static_cast<CDesktop*>(g_uiRootWindow)->hoveredWindow;
    return static_cast<CBrowser*>(CastObjectUntyped(hovered, kTreeBrowserClassName));
}

bool IsSameText(const char* left, const char* right)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(left),
                          reinterpret_cast<const unsigned char*>(right)) == 0;
}

bool ClearSelectedCategory(CBrowser* browser)
{
    CBrowseable* selected = browser->GetCurrentNode();
    CUIAdvBrowseable* entry =
        static_cast<CUIAdvBrowseable*>(CastObjectUntyped(selected, kAdventureBrowseableClassName));
    if (!entry)
        return false;
    for (const ClearableCategory& category : ClearableCategories)
    {
        if (IsSameText(entry->storedText, category.name))
        {
            category.clear(entry);
            return true;
        }
    }
    return false;
}

int AskToSaveChanges()
{
    stl::string question(kSaveChangesQuestion);
    return RunEditorYesNoCancelDialog(g_gameLocalization->TranslateNoteText(question, kEmptyTextLiteral).c_str());
}

enum EditorWindowMask
{
    ExplorerWindowMask = 1,
    MiniMapWindowMask = 2,
    PropertyWindowsMask = 4,
    AllEditorWindowsMask = ExplorerWindowMask | MiniMapWindowMask | PropertyWindowsMask
};

const unsigned int WindowVisibleFlag = 2;
const int ProjectionScaleNumerator = 181;
const int ProjectionScaleShift = 8;
const int ViewportHorizontalAlignment = 4;

void ProcessEditorSaveCommand(unsigned int command)
{
    enum SavePromptAnswer
    {
        SaveChanges = 0,
        ContinueWithoutSaving = 1,
        CancelContinuation = 2
    };

    if (command == SaveAndContinue)
    {
        int answer = ContinueWithoutSaving;
        if (IsEditorModified())
        {
            stl::string message = "You have made changes which are not saved. Do you want to save the map?";
            const stl::string translated = g_gameLocalization->TranslateNoteText(message, stl::string("editor"));
            answer = RunEditorYesNoCancelDialog(translated.c_str());
        }
        if (answer != SaveChanges)
        {
            if (answer != CancelContinuation)
                g_game->InvokeKeyboardInputCallback();
            return;
        }
    }

    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    bool emptyArchive = command != SaveMapAs
        && (game->archiveName == "packs/emptyadv" || game->archiveName == "packs/emptyscn");

    if (command == TestMap)
    {
        if (emptyArchive)
            game->SaveGameArchive("packs/temp000");
        if (!RunTestsAndShowResults())
            RequestGameSwitch();
        return;
    }

    if (command != SaveMapAs && !emptyArchive && !game->archiveFallback)
    {
        RequestSaveGame(game->archiveName);
        if (command == SaveAndContinue)
            g_game->InvokeKeyboardInputCallback();
        return;
    }

    ShowEditorMapSaveDialog(game->savedGameActionsEnabled ? "adventures/" : "scenarios/", "bfhp",
        command == SaveAndContinue ? 1 : 0);
}

const char* const ArchiveMountName = "Temp2398";

int FindHighestMapNumber(DialogFileSearch* search)
{
    int highestNumber = 0;
    do
    {
        if (search->attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            const int number = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(search->filename));
            if (highestNumber < number)
            {
                highestNumber = number;
            }
        }
    } while (!g_findNext(search));
    return highestNumber;
}

const char* CopyMapDirectory(const char* sourceName, int mapNumber)
{
    char source[1024];
    char destination[1024];
    char number[64];
    sprintf(source, "Temp2398/Maps/%s", sourceName);
    sprintf(destination, "%s%s", g_currentGameMapsFolder, FormatLong(mapNumber, number));
    return CopyDirectory(source, destination, 1);
}

const char* CopyMountedMaps()
{
    DialogFileSearch search;
    const char* error = g_findFirst(&search, g_currentGameMapsFolder);
    if (error)
    {
        return error;
    }
    int nextMapNumber = FindHighestMapNumber(&search) + 1;

    error = g_findFirst(&search, "Temp2398/Maps");
    if (error)
    {
        return error;
    }
    do
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            error = CopyMapDirectory(search.filename, nextMapNumber);
            if (error)
            {
                return error;
            }
            ++nextMapNumber;
        }
    } while (!g_findNext(&search));
    return nullptr;
}
}

int MapEditorGame::UnmountCurrentMap()
{
    UnregisterFileService("CurrentMap/");
    return 0;
}

int InitializeEditorObjectRegistry()
{
    new (&g_editorObjects) stl::vector<CBrowseable*>();
    return atexit(DestroyEditorObjectRegistryStorage);
}

void DestroyEditorObjectRegistryStorage()
{
    g_editorObjects.~vector();
}

CBrowseable* RegisterEditorObject(CBrowseable* object)
{
    if (object)
        g_editorObjects.push_back(object);
    return object;
}

void DeleteRegisteredEditorObjects()
{
    for (unsigned int index = 0; index < g_editorObjects.size(); ++index)
    {
        if (g_editorObjects[index])
        {
            delete g_editorObjects[index];
            g_editorObjects[index] = nullptr;
        }
    }
    g_editorObjects.clear();
}

MapEditorGame::MapEditorGame()
    : editorSelection(nullptr), editorState(nullptr), archiveFallback(0)
{
    fogEnabled = 0;
    terrainEditResourceLease = new TerrainEditResourceLease;
}

const char* MapEditorGame::InitializeGameResources()
{
    const char* error = CVXBasicGame::InitializeGameResources();
    g_eventDispatcher->RegisterCallback(HandleEditorShortcutEvent, 0);
    g_editorModified = 0;
    return error;
}

// Compiler gap: not proven equal to the original (different: 268 of 271 trials agree. First difference: memory at 0x3c: original leaves 0x73807400, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
const char* MapEditorGame::DestroyGameResources()
{
    delete settlementLibrary;
    const char* error = CVXBasicGame::DestroyGameResources();
    g_actionShortcuts.Clear();
    g_eventDispatcher->UnregisterCallback(HandleEditorShortcutEvent);
    return error;
}

const char* MapEditorGame::MountGameArchive(char* name)
{
    const char* error;
    CFile* shadowFile = g_openFile("tempadv.sdw", ShadowFileFlags, &error);
    if (error)
    {
        return error;
    }
    error = MountCurrentGameArchive(name, &gameArchive, &archiveDirectory, &archiveStream,
        &archiveFallback, shadowFile);
    if (error)
    {
        return error;
    }
    archiveName = name;
    mapNames.clear();
    return EnumerateMapNames("CurrentGame/Maps/", &mapNames);
}

int MapEditorGame::UnmountGameArchive()
{
    return UnmountCurrentGameArchive(&gameArchive, &archiveDirectory, &archiveStream);
}

int MapEditorGame::SelectMap(char* mapName)
{
    name.assign(mapName, mapName + strlen(mapName));
    const stl::string mapFolder = BuildCurrentMapDirectory(mapName);
    return RegisterFileServiceAlias("CurrentMap/", mapFolder.c_str());
}

const char* MapEditorGame::CreateGameInterface()
{
    const char* error = CVXBasicGame::CreateGameInterface();
    if (error)
    {
        return error;
    }

    placementStatusText = new ConsoleTextLine(
        10, static_cast<short>(g_mapViewport->bounds[3] - g_mapViewport->bounds[1] + 1) - 30,
        g_statusFont, 0);
    brushStatusText = new ConsoleTextLine(
        static_cast<short>(g_mapViewport->bounds[2] - g_mapViewport->bounds[0] + 1) - 100,
        static_cast<short>(g_mapViewport->bounds[3] - g_mapViewport->bounds[1] + 1) - 40,
        g_statusFont, 0);

    Rect16 commandBounds = {
        g_uiRootWindow->bounds[0], g_uiRootWindow->bounds[1],
        g_uiRootWindow->bounds[2], g_uiRootWindow->bounds[3]
    };
    Rect16 infoBounds = commandBounds;
    commandBounds.bottom = static_cast<short>(commandBounds.top + kCommandBarHeight - 1);
    infoBounds.top = static_cast<short>(infoBounds.bottom - kInfoBarHeight + 1);

    infoBar = new MapEditorInterfaceDialog(g_uiRootWindow);
    infoBar->LoadFromFile("editorini/infobareditor.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    infoBar->Initialize();
    infoBar->SetBounds(&infoBounds, 1, 1);

    commandBar = new MapEditorInterfaceDialog(g_uiRootWindow);
    commandBar->LoadFromFile("editorini/cmdbareditor.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    commandBar->Initialize();
    commandBar->SetBounds(&commandBounds, 1, 1);
    return nullptr;
}

void MapEditorGame::DestroyGameInterface()
{
    DestroyRandomMapSetupDialog();
    delete g_miniMapWindow;
    g_miniMapWindow = nullptr;
    delete commandBar;
    delete infoBar;
    delete placementStatusText;
    placementStatusText = nullptr;
    delete brushStatusText;
    brushStatusText = nullptr;
    CVXBasicGame::DestroyGameInterface();
    g_currentEditorTool = nullptr;
}

const char* MapEditorGame::InitializeGameFromSettings(TVXBasicGameSettings* settings)
{
    if (const char* error = CVXBasicGame::InitializeGameFromSettings(settings))
    {
        return error;
    }

    LoadPlayerColors();
    for (int i = 0; i < PlayerConfigurationCount; ++i)
    {
        CopyConfiguration(editorPlayers[i], settings->players[i]);
    }

    LoadSequences(&redoRecords, 1);
    g_gameNoteDefinitions->LoadXml("CurrentGame/Notes.xml", 1, 0);
    g_customItemDefinitions->MarkDefinitionsAbsentFrom(g_defaultItemDefinitions);

    g_undoSystem = new TerrainEditHistory(UndoMemoryLimit);
    g_decorationDialogSettings = new int[2]{0, DefaultDecorationProbability};
    g_savedTerrainPaintSelectionIndex = new int(0);
    InitializeEditorTools();
    new MiniMapWindow(reinterpret_cast<unsigned int>(g_uiRootWindow));

    fog->DisableVisibilityFog();
    fog->DisableExplorationFog();

    settlementLibrary = new RandomMapSettlementLibrary;
    settlementLibrary->Load();

    const stl::string templateSuffix(g_mapTemplateSuffix);
    if (!IsEmptyTemplate(archiveName))
    {
        return nullptr;
    }

    for (PlayerData& player : editorPlayers)
    {
        TranslateInPlace(player.name, templateSuffix);
    }
    TranslateInPlace(scenarioText, templateSuffix);
    TranslateInPlace(scenarioDetailText, templateSuffix);
    TranslateInPlace(adventureName, templateSuffix);
    TranslateInPlace(mapLoadParameters.name, templateSuffix);

    const stl::map<stl::string, stl::string> previousMapNames(mapNames);
    mapNames.clear();
    if (EnumerateMapNames(g_currentGameMapsFolder, &mapNames))
    {
        mapNames = previousMapNames;
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 207 of 266 trials agree. First difference: call #13 to 0070aa80: stack argument 1 is 0xaed80073 in the original, 0x73 in the rebuilt). The game runs the original machine code for this function.
const char* MapEditorGame::EndGame()
{
    if (settlementLibrary)
    {
        delete settlementLibrary;
        settlementLibrary = nullptr;
    }
    if (g_decorationDialogSettings)
    {
        delete g_decorationDialogSettings;
        g_decorationDialogSettings = nullptr;
    }
    if (g_savedTerrainPaintSelectionIndex)
    {
        delete g_savedTerrainPaintSelectionIndex;
        g_savedTerrainPaintSelectionIndex = nullptr;
    }
    if (g_undoSystem)
    {
        delete g_undoSystem;
        g_undoSystem = nullptr;
    }
    if (g_currentEditorTool)
    {
        delete g_currentEditorTool;
        g_currentEditorTool = nullptr;
    }
    const char* error = CVXBasicGame::EndGame();
    DestroyExplorerWindow();
    DestroyAllPropertyDialogs();
    DestroyRegisteredInterfaceWindows();
    DeleteRegisteredEditorObjects();
    undoRecords.clear();
    redoRecords.clear();
    return error;
}

const char* MapEditorGame::Update()
{
    const unsigned int unstartedUpdateTime = ~0u;
    if (updateStartTime == unstartedUpdateTime)
        updateStartTime = g_keyboardInput->GetEventStamp();

    unsigned int currentTime = g_keyboardInput->GetEventStamp();
    if (!g_logger)
        g_logger = new Logger;

    g_logger->messageLength = currentTime - updateStartTime;
    threadManagers[2]->DispatchThreadsThrough(currentTime - updateStartTime);
    threadManagers[1]->DispatchThreadsThrough(currentTime - updateStartTime);
    threadManagers[0]->DispatchThreadsThrough(currentTime - updateStartTime);
    g_mapViewport->UpdateMapViewportRedraw();
    return nullptr;
}

void MapEditorGame::SaveCurrentGameFiles()
{
    SaveCurrentMap();
    GetScenario().SaveXml("CurrentGame/game.xml");
    g_gameNoteDefinitions->SaveXml("CurrentGame/Notes.xml", 1);
    g_customItemDefinitions->SaveXml("CurrentGame/itemsCustom.xml");
    SaveSequences(&redoRecords, CurrentGameSequences);
    MarkPlayersWithMutableSettlements(playerConfigurations);
    SaveCurrentGamePlayerSettings(playerConfigurations);

    CVXPersistStream* environmentStream = new CVXPersistStreamSave();
    environmentStream->Open("CurrentGame/env.42");
    g_environment->Persist(environmentStream);
    CloseSaveStream(environmentStream);
}

const char* MapEditorGame::ChangeMap(const stl::string* mapName)
{
    const stl::string& selectedMap = *mapName;
    SaveCurrentMap();
    ReleaseGameState();
    InitializeMap(const_cast<char*>(selectedMap.c_str()), 1, 1, 0, nullptr);
    noteMapKey = selectedMap;
    CVXToolWnd::RefreshSelectedToolInterface();
    return nullptr;
}

const char* MapEditorGame::ImportGameSettingsFromArchive(const char* filename)
{
    if (!g_editableGameSettings)
        return g_variantSelectionError;

    if (activeMapState)
    {
        const char* endError = EndGame();
        if (endError)
            return endError;
    }

    TVXBasicGameSettings* loadedSettings = nullptr;
    const char* loadError = CreateGameSettingsFromArchive(filename, &loadedSettings, kEditorGameType, nullptr);
    if (loadError)
        return loadError;

    TVXEditSettings* imported = CastObject<TVXEditSettings>(
        reinterpret_cast<PersistentSettings*>(loadedSettings), kCompactConfigurationTypeToken);
    if (!imported)
        return g_variantSelectionError;

    CopyScenario(g_editableGameSettings->scenario, imported->scenario);
    for (int player = 0; player != kPlayerCount; ++player)
        CopyPlayer(g_editableGameSettings->players[player], imported->players[player]);
    g_editableGameSettings->text = imported->text;
    delete reinterpret_cast<PersistentSettings*>(imported);

    return InitializeGameFromSettings(g_editableGameSettings);
}

const char* MapEditorGame::SaveGameArchive(const char* filename)
{
    RebuildTerrainBlockingInRect(g_world->bounds.left, g_world->bounds.top,
        g_world->bounds.right, g_world->bounds.bottom);
    SaveCurrentGameFiles();
    gameArchive->Flush();
    if (_stricmp(archiveName.c_str(), filename) == 0)
    {
        const char* error = static_cast<CShadowFile*>(archiveStream)->CommitChanges();
        if (!error)
        {
            g_editorModified = 0;
        }
        return error;
    }

    stl::string outputFilename(filename);
    outputFilename += g_gameArchiveExtension;
    const char* error;
    CFile* output = g_openFile(outputFilename.c_str(), kArchiveCreateFlags, &error);
    if (!output)
    {
        return error;
    }

    CFile* input = archiveStream;
    input->Seek(0, FILE_BEGIN);
    unsigned int remaining = input->GetSize();
    char buffer[kArchiveCopyBufferSize];
    error = nullptr;
    while (remaining)
    {
        unsigned int bytesRead;
        input->Read(buffer, sizeof(buffer), &bytesRead);
        if (!bytesRead)
        {
            break;
        }
        unsigned int bytesWritten;
        output->Write(buffer, bytesRead, &bytesWritten);
        if (bytesWritten != bytesRead)
        {
            error = g_errorWriteFailed;
            break;
        }
        if (remaining <= bytesRead)
        {
            break;
        }
        remaining -= bytesRead;
    }

    if (!error)
    {
        static_cast<CShadowFile*>(archiveStream)->DiscardChanges();
        error = static_cast<CShadowFile*>(archiveStream)->SetBaseFile(output, 1);
        if (!error)
        {
            archiveName = filename;
            g_editorModified = 0;
            return nullptr;
        }
    }

    delete output;
    return error;
}

unsigned int MapEditorGame::ReadEditorWindowStoredWord()
{
    return reinterpret_cast<unsigned int>(noteMapKey.c_str());
}

const char* MapEditorGame::InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects,
    int unusedInterfaceOption, RandomMapSettings* randomMapSettings)
{
    const char* error = CVXBasicGame::InitializeMap(selectedMapName, unusedLoadOption, initializeObjects,
        unusedInterfaceOption, randomMapSettings);
    LoadSequences(&undoRecords, 0);
    g_mapNoteDefinitions->LoadXml("CurrentMap/Notes.xml", 1, 0);
    if (g_game->fog)
    {
        g_game->fog->DisableVisibilityFog();
        g_game->fog->DisableExplorationFog();
    }
    return error;
}

PlayerData* MapEditorGame::GetPlayerSettings(int index)
{
    if (index < 0 || index >= kPlayerCount)
        return nullptr;
    return &playerConfigurations[index];
}

unsigned int MapEditorGame::ExportGameSettings(TVXBasicGameSettings* destination)
{
    if (!destination)
    {
        return 0;
    }

    destination->text = archiveName;
    destination->animateDecors = animations;
    destination->scenario.startPlayer = currentPlayer - players;
    destination->scenario.lastEditedMap = GetScenario().lastEditedMap;
    stl::copy(playerConfigurations, playerConfigurations + 16, destination->players);
    return 0;
}

void MapEditorGame::SetEditorBooleanState()
{
    SetPaused(1);
}

void MapEditorGame::ClearEditorBooleanState()
{
    SetPaused(0);
}

void MapEditorGame::InvertEditorBooleanState()
{
    SetPaused(!IsPaused());
}

int MapEditorGame::SaveCurrentMap()
{
    ProcessPendingDialogChanges();
    g_mapNoteDefinitions->SaveXml("CurrentMap/Notes.xml", 1);
    SaveSequences(&undoRecords, 0);
    mapLoadParameters.WriteXmlFile("CurrentMap/map.xml");

    // Previews are not part of the map and must not be written with it.
    CVXObjPlaceTool* placementTool = CastObject<CVXObjPlaceTool>(g_currentEditorTool, g_cvxObjPlaceToolClassName);
    if (placementTool)
        placementTool->SaveAndRemovePlacementPreviews();
    int saved = CVXBasicGame::SaveCurrentMap();
    if (placementTool)
        placementTool->RestorePlacementPreviews();
    return saved;
}

int HandleEditorShortcutEvent(void* eventData)
{
    const WindowEvent* event = static_cast<const WindowEvent*>(eventData);
    if (event->notificationCode != KeyReleased && event->notificationCode != KeyPressed)
        return 1;
    if (g_modalDialogActive)
        return 1;

    bool textFocused = IsTextInputFocused();
    // Shortcuts are bound to the key release; presses are looked up under the same binding.
    unsigned int action = g_actionShortcuts.FindActionForKeyEvent(
        KeyReleased, HIWORD(event->firstParameter), LOWORD(event->firstParameter));

    if (!textFocused)
    {
        if (event->notificationCode == KeyReleased && g_editorToolsTree)
        {
            if (action >= ShortcutPreviousTool && action <= ShortcutLastNumberedTool)
            {
                if (NavigateToolsTree(action))
                    RefreshEditorToolInterface();
                return 0;
            }
            if (action == ShortcutRefreshTool)
            {
                CVXToolWnd::RefreshSelectedToolInterface();
                return 0;
            }
        }
        if (action == ShortcutToggleWindows)
        {
            HandleWindowToggleKey(event->notificationCode);
            return 0;
        }
    }

    if (action == ShortcutCycleWindows && event->notificationCode == KeyPressed)
    {
        CycleEditorWindowFocus();
        return 0;
    }

    CBrowser* browser = GetHoveredBrowser();
    if (!textFocused && action == ShortcutClearCategory && browser && ClearSelectedCategory(browser))
        return 0;
    return 1;
}

void ToggleEditorWindows(unsigned char mask, int toggleGroup)
{
    if (!toggleGroup)
    {
        if (mask & ExplorerWindowMask)
        {
            if (g_explorerWindow->HasFlags(WindowVisibleFlag))
                g_explorerWindow->ModifyFlags(0, WindowVisibleFlag, 1);
            else
                g_explorerWindow->ModifyFlags(WindowVisibleFlag, 0, 1);
            g_hiddenEditorWindowMask &= ~ExplorerWindowMask;
        }
        if (mask & MiniMapWindowMask)
        {
            if (g_miniMapWindow && g_miniMapWindow->HasFlags(WindowVisibleFlag))
                g_miniMapWindow->ModifyFlags(0, WindowVisibleFlag, 1);
            else if (g_miniMapWindow)
                g_miniMapWindow->ModifyFlags(WindowVisibleFlag, 0, 1);
            else
                g_miniMapWindow = new MiniMapWindow(reinterpret_cast<unsigned int>(g_uiRootWindow));
            g_hiddenEditorWindowMask &= ~MiniMapWindowMask;
        }
        return;
    }

    if (g_hiddenEditorWindowMask)
    {
        if ((mask & ExplorerWindowMask) && (g_hiddenEditorWindowMask & ExplorerWindowMask))
        {
            g_explorerWindow->ModifyFlags(WindowVisibleFlag, 0, 1);
            g_hiddenEditorWindowMask &= ~ExplorerWindowMask;
        }
        if ((mask & MiniMapWindowMask) && (g_hiddenEditorWindowMask & MiniMapWindowMask))
        {
            if (!g_miniMapWindow)
                g_miniMapWindow = new MiniMapWindow(reinterpret_cast<unsigned int>(g_uiRootWindow));
            g_miniMapWindow->ModifyFlags(WindowVisibleFlag, 0, 1);
            g_hiddenEditorWindowMask &= ~MiniMapWindowMask;
        }
        if ((mask & PropertyWindowsMask) && (g_hiddenEditorWindowMask & PropertyWindowsMask))
        {
            SetRegisteredPropertyDialogsHidden();
            ClearRegisteredWindowFlag();
            g_hiddenEditorWindowMask &= ~PropertyWindowsMask;
        }
        return;
    }

    if ((mask & ExplorerWindowMask) && g_explorerWindow && g_explorerWindow->HasFlags(WindowVisibleFlag))
    {
        g_hiddenEditorWindowMask |= ExplorerWindowMask;
        g_explorerWindow->ModifyFlags(0, WindowVisibleFlag, 1);
    }
    if ((mask & MiniMapWindowMask) && g_miniMapWindow && g_miniMapWindow->HasFlags(WindowVisibleFlag))
    {
        g_hiddenEditorWindowMask |= MiniMapWindowMask;
        g_miniMapWindow->ModifyFlags(0, WindowVisibleFlag, 1);
    }
    if (mask & PropertyWindowsMask)
    {
        g_hiddenEditorWindowMask |= PropertyWindowsMask;
        ClearRegisteredPropertyDialogsHidden();
        SetRegisteredWindowFlag();
    }
}

void ShowEditorWindows(unsigned char mask, int hiddenOnly)
{
    if ((mask & ExplorerWindowMask) && (!hiddenOnly || (static_cast<unsigned char>(g_hiddenEditorWindowMask) & ExplorerWindowMask)))
    {
        g_explorerWindow->ModifyFlags(WindowVisibleFlag, 0, 1);
        g_hiddenEditorWindowMask &= ~ExplorerWindowMask;
    }
    _ReadWriteBarrier();
    if ((mask & MiniMapWindowMask) && (!hiddenOnly || (static_cast<unsigned char>(g_hiddenEditorWindowMask) & MiniMapWindowMask)))
    {
        MiniMapWindow* miniMap = g_miniMapWindow;
        if (!miniMap)
        {
            miniMap = new MiniMapWindow(reinterpret_cast<unsigned int>(g_uiRootWindow));
            g_miniMapWindow = miniMap;
        }
        miniMap->ModifyFlags(WindowVisibleFlag, 0, 1);
        g_hiddenEditorWindowMask &= ~MiniMapWindowMask;
    }
    _ReadWriteBarrier();
    if ((mask & PropertyWindowsMask) && (!hiddenOnly || (static_cast<unsigned char>(g_hiddenEditorWindowMask) & PropertyWindowsMask)))
    {
        SetRegisteredPropertyDialogsHidden();
        ClearRegisteredWindowFlag();
        g_hiddenEditorWindowMask &= ~PropertyWindowsMask;
    }
}

void CycleEditorWindowFocus()
{
    SetRegisteredPropertyDialogsHidden();
    ClearRegisteredWindowFlag();
    g_hiddenEditorWindowMask &= ~PropertyWindowsMask;
    if (g_registeredInterfaceWindows.size() + g_propertyDialogs.size() == 0)
        return;

    CWindow* current = g_uiRootWindow->lastChild;
    if (!current)
        return;

    for (auto dialog = g_propertyDialogs.begin(); dialog != g_propertyDialogs.end();)
    {
        bool found = *dialog == current;
        ++dialog;
        if (!found)
            continue;
        if (dialog != g_propertyDialogs.end())
            g_uiRootWindow->BringChildToFront(*dialog, 1);
        else if (!g_registeredInterfaceWindows.empty())
            g_uiRootWindow->BringChildToFront(g_registeredInterfaceWindows.front(), 1);
        else
            g_uiRootWindow->BringChildToFront(g_propertyDialogs.front(), 1);
        return;
    }

    for (auto window = g_registeredInterfaceWindows.begin(); window != g_registeredInterfaceWindows.end();)
    {
        bool found = *window == current;
        ++window;
        if (!found)
            continue;
        if (window != g_registeredInterfaceWindows.end())
            g_uiRootWindow->BringChildToFront(*window, 1);
        else if (!g_propertyDialogs.empty())
            g_uiRootWindow->BringChildToFront(g_propertyDialogs.front(), 1);
        else
            g_uiRootWindow->BringChildToFront(g_registeredInterfaceWindows.front(), 1);
        return;
    }

    if (!g_propertyDialogs.empty())
        g_uiRootWindow->BringChildToFront(g_propertyDialogs.front(), 1);
    else
        g_uiRootWindow->BringChildToFront(g_registeredInterfaceWindows.front(), 1);
}

void MarkEditorModified()
{
    g_editorModified = 1;
}

int IsEditorModified()
{
    return g_editorModified;
}

void CenterMapViewOnObject(const CVXMapObj* object)
{
    if (!object)
        return;

    Point32 position = object->position;
    Rect32 viewport = g_mapView->viewport;
    int terrainHeight = static_cast<int>(g_world->SampleHeight(&position));
    int centerX = (viewport.right + viewport.left) / 2;
    int centerY = (viewport.top + viewport.bottom) / 2;
    int offsetX = position.x - centerX;
    int offsetY = ((position.y * ProjectionScaleNumerator) >> ProjectionScaleShift) - terrainHeight - centerY;
    viewport.left += offsetX;
    viewport.right += offsetX;
    viewport.top += offsetY;
    viewport.bottom += offsetY;
    int alignment = (-viewport.left) % ViewportHorizontalAlignment;
    viewport.left += alignment;
    viewport.right += alignment;
    g_mapView->SetViewport(viewport, 0);
}

void MapEditorInterfaceDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    char translatedText[512];
    if (message == kHelpTextCleared || message == kHelpTextSelected)
    {
        const char* helpText = kEmptyTextLiteral;
        const char* controlText = message == kHelpTextSelected ? GetHoveredControlText(argument) : nullptr;
        if (controlText)
        {
            strcpy(translatedText, controlText);
            g_gameLocalization->TranslateInPlace(translatedText, sizeof(translatedText), kEmptyTextLiteral);
            helpText = translatedText;
        }
        if (CompareSignedByteStrings(g_game->helpText->text, helpText))
            g_game->helpText->SetText(helpText);
    }
    CUIDialog::HandleInputMessage(message, argument);
}

int MapEditorInterfaceDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode != MenuCommandNotification)
        return InterfaceDialog::HandleEvent(event);

    unsigned int command = notification->source->GetId();
    switch (command)
    {
    case RandomMapSetup:
        ShowRandomMapSetupDialog();
        break;

    case RebuildMiniMap:
        CVXToolWnd::RefreshSelectedToolInterface();
        g_deleteFile(g_game->mapLoadParameters.exploredArt.c_str());
        g_game->mapLoadParameters.exploredArt = "CurrentMap/zoommap.bmp";
        BuildMiniMapFromTerrainAndObjects(g_game->mapLoadParameters.exploredArt, nullptr);
        MarkEditorModified();
        break;

    case ToggleCommandBar:
        ToggleEditorWindows(CommandBarWindowMask, 0);
        break;

    case ToggleMiniMap:
        if (!g_miniMapWindow)
            new MiniMapWindow(g_uiRootWindow);
        else
            ToggleEditorWindows(MiniMapToggleMask, 0);
        break;

    case OpenExplorer:
        OpenCascadedAdventureExplorer();
        break;

    case ShowSelectionProperties:
        ShowEditorSelectionProperties();
        break;

    case ToggleWindowGroup:
        ToggleEditorWindows(EditorWindowGroupMask, 1);
        break;

    case NewScenario:
    case NewAdventure:
        g_environment->entries.clear();
        RequestLoadGame(stl::string(command == NewScenario ? "packs/emptyscn" : "packs/emptyadv"));
        break;

    case OpenAdventure:
        ShowEditorMapOpenDialog("adventures/", "bfhp");
        break;

    case OpenScenario:
        ShowEditorMapOpenDialog("scenarios/", "bfhp");
        break;

    case SaveMap:
    case SaveMapAs:
    case TestMap:
    case SaveAndContinue:
        ProcessEditorSaveCommand(command);
        break;

    case CycleTerrainSet:
    {
        SelectCursor("wait");
        CVXBasicGame* editor = g_game
            ? static_cast<CVXBasicGame*>(g_game->CastTo(g_cvxBasicGameClassName))
            : nullptr;
        int terrainId = g_game->season;
        editor->ChangeTerrainSet(terrainId == 1 ? 2 : terrainId == 2 ? 3 : 1);
        SelectCursor("default");
        break;
    }
    }

    return InterfaceDialog::HandleEvent(event);
}

void RegisterEditorExitNoOp()
{
    atexit(ReturnFromEditorExitCallback);
}

void ReturnFromEditorExitCallback()
{
}

void RegisterEditorShutdownNoOp()
{
    atexit(ReturnFromEditorShutdownCallback);
}

void ReturnFromEditorShutdownCallback()
{
}

const char* ImportMapsFromArchive(stl::string name, int adventure)
{
    if (name == "")
    {
        return g_invalidCompressionArgumentError;
    }
    name = (adventure ? "adventures/" : "scenarios/") + name + ".bfhp";

    const char* error = nullptr;
    CFile* file = g_openFile(name.c_str(), ArchiveReadFlags, &error);
    if (error)
    {
        return error;
    }
    CBFHP* archive = new CBFHP(nullptr, 1);
    error = archive->Open(file);
    if (error)
    {
        delete archive;
        return error;
    }

    CHPFS* mount = new CHPFS(archive);
    RegisterFileService(ArchiveMountName, mount, 0);
    error = CopyMountedMaps();
    UnregisterFileService(ArchiveMountName);
    delete mount;
    return error;
}

int RunEditorYesNoCancelDialog(const char* text)
{
    const stl::string translated = g_gameLocalization->TranslateNoteText(text, kEmptyTextLiteral);
    const char* question = GetTranslatedStringData(translated);
    int control = RunModalTextDialog(g_keyboardInput, "EditorIni/yesnocancelmsgbox.ini", question,
                                     EditorConfirmationTextControl, nullptr, kSharedDialogArgumentBlock,
                                     MapEditorConfirmationShortcut);
    if (control == EditorConfirmationYesControl)
        return EditorConfirmationYes;
    return control == EditorConfirmationNoControl ? EditorConfirmationNo : EditorConfirmationCancel;
}

int MapEditorConfirmationShortcut(int key, int keyData)
{
    unsigned int action = g_actionShortcuts.FindActionForKeyEvent(WM_LBUTTONUP, key, keyData);
    if (action == ConfirmYesAction)
    {
        return ConfirmationYesControl;
    }
    if (action == ConfirmNoAction)
    {
        return ConfirmationNoControl;
    }
    return -1;
}

int PromptToSaveEditorChanges()
{
    if (!g_editorMode || !IsEditorModified())
        return ConfirmationProceed;

    int choice = AskToSaveChanges();
    if (choice == EditorConfirmationCancel)
        return EditorConfirmationCancel;
    if (choice == EditorConfirmationYes)
        g_game->SaveGameArchive(g_game->archiveName.c_str());
    return ConfirmationProceed;
}
