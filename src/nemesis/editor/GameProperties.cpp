#include "editor/GameProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/AdventureExplorer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapSaveDialog.h"
#include "editor/ObjectProperties.h"
#include "editor/TerrainPaintTool.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/GameControlLoader.h"
#include "ui/GameSettingsDialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/MapMetadata.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    showListText = 0x02000000,
    measuredTextPadding = 4,
    maximumTextExtent = 0x6fff
};

stl::vector<unsigned short> DecodeMapItemText(const unsigned char* text, int length)
{
    stl::vector<unsigned short> decoded(length + 1);
    DecodeUtf8ToUcs2(decoded.data(), length, text, length);
    decoded[length] = 0;
    return decoded;
}

bool IsAdventureProperty(const char* notification, const char* expected)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(notification),
        reinterpret_cast<const unsigned char*>(expected)) == 0;
}

enum AdventureControlId
{
    adventureNameControl = 0x1007002,
    scenarioTextControl = 0x1007005,
    scenarioDetailControl = 0x1007008,
    initialMapControl = 0x100700b,
    playerControl = 0x100700d,
    civilizationControl = 0x100700f,
    globalMapAnchorControl = 0x1007011,
    globalMapControl = 0x1007018
};

enum ListDisplayFlags
{
    showListImages = 0x1000000,
    splitListImages = 0x8000000
};

const unsigned int globalMapReadyEvent = 0x2dfbdfb;
const unsigned char selectedItemFlag = 1;
const short maximumBitmapCopyHeight = 32000;
const int civilizationCount = 4;
const int appendToList = -1;

// The browser that shows the property tree is a window as well.
class BrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

CVXUIPlayerComboBox* FindComboBox(CUIDialog& dialog, unsigned int controlId)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog.FindChildOfClass(controlId, g_itemSelectionComboClassName));
}

CUITextW* FindTextControl(CUIDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void ShowText(CUIDialog& dialog, unsigned int controlId, const stl::string& text)
{
    if (CUITextW* control = FindTextControl(dialog, controlId))
        control->SetText(text.c_str(), 1);
}

void ListAdventureMaps(CVXUIPlayerComboBox& maps)
{
    maps.listControl->RemoveItems(0, maps.listControl->itemCount, 1);
    int index = 0;
    for (auto& map : g_game->mapNames)
    {
        maps.listControl->InsertItem(AllocateStringCopy(map.second.c_str()), nullptr,
            reinterpret_cast<unsigned int>(&map.second), reinterpret_cast<unsigned int>(&map.first), appendToList, 1);
        if (map.first == g_game->sharedBaseTrailingWord)
            maps.SetSelectedIndex(index, 1);
        ++index;
    }
}

CBitmap* CreateGlobalMapPreview(CBitmap* globalMap)
{
    const short previewWidth = 256;
    const short previewHeight = 192;
    const short rgb555Format = 3;

    CBitmap* preview = new CBitmap;
    preview->Create(previewWidth, previewHeight, rgb555Format, nullptr, 1, 0);
    const Rect16 source = {0, 0, static_cast<short>(globalMap->width - 1), static_cast<short>(globalMap->height - 1)};
    ResampleRgb555Bitmap(preview, Point16{0, 0}, Point16{previewWidth - 1, previewHeight - 1}, globalMap, &source,
        &source);
    return preview;
}

Rect16 GetGlobalMapBounds(CUIDialog& dialog)
{
    const short anchorSpacing = 30;
    const short maximumWidth = 640;
    const short maximumHeight = 480;

    Rect16 bounds;
    FindTextControl(dialog, globalMapAnchorControl)->GetBounds(&bounds);
    bounds.top = static_cast<short>(bounds.top + anchorSpacing);
    bounds.right = static_cast<short>(bounds.left + maximumWidth - 1);
    bounds.bottom = static_cast<short>(bounds.top + maximumHeight - 1);
    return bounds;
}

void ShowGlobalMap(AdventureSettingsDialog& dialog, CBitmap* globalMap)
{
    CBitmap* preview = CreateGlobalMapPreview(globalMap);
    delete dialog.globalMapImage;
    dialog.globalMapImage = new CBitmapImage;
    dialog.globalMapImage->SetBitmap(preview, 1, 1, 1);

    delete dialog.globalMapButton;
    dialog.globalMapButton = nullptr;
    const Rect16 bounds = GetGlobalMapBounds(dialog);
    dialog.globalMapButton = new CUIImgButton(&dialog, &bounds, 2, 0, 0);
    dialog.globalMapButton->ConfigureImageStateCodes(dialog.globalMapImage, "AAAAA");
    dialog.SubmitTimedEvent(dialog.globalMapButton, globalMapReadyEvent, 0, 0, 0);
    dialog.globalMapButton->ModifyFlags(2, 0, 1);
    dialog.globalMapButton->controlId = globalMapControl;
    dialog.globalMapButton->transparentColor = preview->GetPixel(0, 0);
    dialog.CaptureLayoutReferenceAndNotifyChildren();
}

enum AdventureControls : unsigned int
{
    playerChoicesControl = 0x100700d,
    civilizationChoicesControl = 0x100700f
};

constexpr unsigned int adventurePlayerCount = 8;
constexpr unsigned int appendToComboBox = 0xffffffff;
constexpr unsigned int defaultCivilization = 1;
const char* const civilizationNames[] = {"Gaul", "Rome", "Carthage", "Iberia"};

enum
{
    nameControl = 0x1007002,
    authorControl = 0x1007005,
    descriptionControl = 0x1007008,
    startMapControl = 0x100700b,
    startPlayerControl = 0x100700d,
    userInterfaceControl = 0x100700f
};

const unsigned int maxSettingTextLength = 0x4267;
typedef char SettingText[maxSettingTextLength + 1];
const int mapListNotificationArgument = 500;
const unsigned int bitmapResourceType = 9;
const unsigned int unspecifiedResourceSize = 0xffffffff;
const unsigned int mapListControl = 1;
const unsigned int controlIdPrefixShift = 24;

// The explorer's browser with the browser interface as its first base; CUITreeBrowser declares the bases reversed.
struct ExplorerTreeBrowser : public CBrowser, public CUITree
{
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

// Entries of the map lists carry the map's name as their attached object.
const stl::string* GetAttachedMapName(const ListEntry& entry)
{
    return reinterpret_cast<const stl::string*>(entry.containingObject);
}

stl::string GetMapName(const ListEntry& entry)
{
    const stl::string* mapName = GetAttachedMapName(entry);
    if (!mapName)
    {
        const stl::string unnamed(kEmptyTextLiteral);
        return stl::string(unnamed);
    }
    return *mapName;
}

void CopyControlText(CUIDialog& dialog, unsigned int controlId, SettingText& text, stl::string& setting)
{
    CUITextW* textControl = static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
    if (!textControl)
        return;

    textControl->CopyText(text, maxSettingTextLength);
    setting = text;
}

void RestoreMapSelection(CUIAdvExplorerDlg& explorer, unsigned int tabId, unsigned int listId,
    unsigned int index)
{
    CBrowseable* node = explorer.browser->FindNodeByPath(&g_savedPropertyBrowserPath, 1);
    if (!node)
        return;

    static_cast<ExplorerTreeBrowser*>(explorer.browser)->RefreshParentNode(
        reinterpret_cast<UITreeNode*>(&node->treeLinks), 1);
    static_cast<ExplorerTreeBrowser*>(explorer.browser)->SelectNode(&node->treeLinks);

    EditorTreeEntry* treeNode = static_cast<EditorTreeEntry*>(node->CastTo(kTreeBrowseableClassName));
    if (!treeNode || !treeNode->propertyDialog)
        return;

    static_cast<InterfaceDialog*>(treeNode->propertyDialog)->SelectTab(tabId);
    CUISList* mapList = static_cast<CUISList*>(
        treeNode->propertyDialog->FindChildOfClass(listId, g_cUISListClassName));
    if (mapList)
        mapList->SetItemSelected(index, 1, 1, 1);
}

constexpr unsigned int kActivateControl = 0x12345604;
constexpr unsigned int kTextChanged = 0x02babde1;
constexpr unsigned int kComboChanged = 0x1a000004;
constexpr unsigned int kAdventureControlPrefix = 0x01000000;
constexpr unsigned int kControlPrefixMask = 0xff000000;
constexpr unsigned int kGlobalMapFilenameControl = 0x01007011;
constexpr unsigned int kImportGlobalMapControl = 0x01007013;
constexpr unsigned int kBitmapResource = 9;
constexpr unsigned short kBitmapFormatNeedingConversion = 4;
constexpr short kRgb555BitmapFormat = 3;
constexpr int kGlobalMapWidth = 640;
constexpr short kGlobalMapHeight = 480;
constexpr unsigned int SelectMapNotification = 0x10;
constexpr unsigned int CommandNotification = 0x12345604;
constexpr unsigned int MapListControl = 1;
constexpr unsigned int CreateMapCommand = 0x7001;
constexpr unsigned int SelectMapCommand = 0x7003;
constexpr unsigned int DeleteMapCommand = 0x7004;
constexpr unsigned int ImportAdventureCommand = 0x7005;
constexpr unsigned int ImportScenarioCommand = 0x7006;
constexpr unsigned int MapNumberLimit = 10000;
constexpr unsigned int DisabledControlFlag = 0x200;
constexpr unsigned int NoSelectedItem = static_cast<unsigned int>(-1);
constexpr unsigned int PropertyTextCapacity = 4096;
constexpr unsigned int AdventureNameControl = 0x1007002;
constexpr unsigned int ScenarioTextControl = 0x1007005;
constexpr unsigned int ScenarioDetailControl = 0x1007008;
constexpr unsigned int VictoryScriptControl = 0x100700b;
constexpr unsigned int ScenarioVariantControl = 0x100700d;
constexpr unsigned int ScenarioOptionControl = 0x100700f;
constexpr unsigned int NoFogControl = 0x1007011;
constexpr unsigned int NoExploreControl = 0x1007013;
constexpr unsigned int ExploredArtControl = 0x1007016;

const char* GetComboItemText(CUIComboBox& combo, unsigned int index)
{
    return reinterpret_cast<const char*>(combo.listControl->items[index].dataString);
}

void ReadGamePropertyText(GamePropertiesDialog& dialog, unsigned int id,
    stl::string CVXBasicGame::* destination, char* text)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
    if (control)
    {
        control->CopyText(text, PropertyTextCapacity - 1);
        g_game->*destination = text;
    }
}

CVXUIPlayerComboBox* FindComboBox(AdventureSettingsDialog& dialog, unsigned int id)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog.FindChildOfClass(id, g_itemSelectionComboClassName));
}

enum GamePropertyControlId : unsigned int
{
    AdventureNameControlId = 0x01007002,
    ScenarioTextControlId = 0x01007005,
    ScenarioDetailControlId = 0x01007008,
    VictoryScriptControlId = 0x0100700b,
    ScenarioVariantControlId = 0x0100700d,
    GameToggleControl = 0x0100700f,
    NoFogControlId = 0x01007011,
    NoExploreControlId = 0x01007013,
    ExploredArtControlId = 0x01007016
};

const unsigned int NoSelection = static_cast<unsigned int>(-1);
const unsigned int MapListMarkerFlag = 0x01000000;
const unsigned int PropertyControlGroupMask = 0xffff0000;
const unsigned int GamePropertyControlGroup = 0x01000000;
const unsigned int PropertyNotificationCode = 0x02babde1;
const unsigned int PropertyCommitCode = 0x12345604;
const unsigned int SelectionChangedCode = 0x1a000004;

unsigned int ListItemData(const void* data)
{
    return reinterpret_cast<unsigned int>(data);
}

void CopyPropertyOption(char* destination, const char* text)
{
    do
    {
        *destination++ = *text;
    } while (*text++);
}

constexpr unsigned int kMapScriptControl = 0x0100700b;

void ReadGamePropertyText(GamePropertiesDialog& dialog, unsigned int id,
    stl::string& destination, char* text)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
    if (control)
    {
        control->CopyText(text, PropertyTextCapacity - 1);
        destination = text;
    }
}
}

GameMapsPropertyDialog::~GameMapsPropertyDialog()
{
    g_resourceManager->ReleaseResource(kBitmapResource, &mapMarkerImage);
}

AdventurePropertiesEntry::AdventurePropertiesEntry()
    : CUIAdvBrowseable("Adventure", "EditorIni/AdvAdventure.ini", "Adventure", 0)
{
}

void AdventurePropertiesEntry::CreatePropertyDialog()
{
    CWindow* parentWindow = static_cast<BrowserWindow*>(GetBrowseToken())->GetParentWindow();
    propertyDialog = new AdventureSettingsDialog(reinterpret_cast<unsigned int>(parentWindow), this);
    CUIAdvBrowseable::CreatePropertyDialog();
}

// Compiler gap: not proven equal to the original (different: 186 of 199 trials agree. First difference: original: return ; rebuilt: fault access to 0x6e00 (after 4 calls)). The game runs the original machine code for this function.
int AdventureSettingsDialog::Initialize()
{
    CVXUIPlayerComboBox* players = FindComboBox(*this, playerChoicesControl);
    players->numberPlayers = adventurePlayerCount;
    players->RefreshPlayerList(1);

    if (CVXUIPlayerComboBox* civilizations = FindComboBox(*this, civilizationChoicesControl))
    {
        for (const char* name : civilizationNames)
        {
            const char* error = civilizations->listControl->InsertItem(
                AllocateStringCopy(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(name, kEmptyTextLiteral))),
                nullptr, 0, 0, appendToComboBox, 1);
            if (error)
                return reinterpret_cast<int>(error);
        }
        civilizations->listControl->destroyItemCallback = ReleaseAllocatedValue;
        civilizations->SetSelectedIndex(defaultCivilization, 1);
    }

    return UpdatingPropertyDialog::Initialize();
}

void AdventureSettingsDialog::HandlePropertyNotification(const char* notification)
{
    if (IsAdventureProperty(notification, "MapsList") ||
        IsAdventureProperty(notification, "GameProps") ||
        IsAdventureProperty(notification, "Players") ||
        IsAdventureProperty(notification, "global map image"))
    {
        Refresh();
    }
}

void AdventureSettingsDialog::Refresh()
{
    GameMapsPropertyDialog::Refresh();
    ShowText(*this, adventureNameControl, g_game->adventureName);
    ShowText(*this, scenarioTextControl, g_game->scenarioText);
    ShowText(*this, scenarioDetailControl, g_game->scenarioDetailText);

    if (CVXUIPlayerComboBox* maps = FindComboBox(*this, initialMapControl))
        ListAdventureMaps(*maps);

    CVXUIPlayerComboBox* civilizations = FindComboBox(*this, civilizationControl);
    const int civilization = g_game->GetInitialCivilization();
    civilizations->SetSelectedIndex(stl::max(0, stl::min(civilization, civilizationCount - 1)), 1);

    if (CVXUIPlayerComboBox* players = FindComboBox(*this, playerControl))
        players->SetSelectedIndex(g_game->initialPlayerIndex, 1);

    if (!globalMapImage)
    {
        if (CBitmap* globalMap = LoadBitmapFromFile("CurrentGame//global_map.bmp", nullptr, 0))
        {
            ShowGlobalMap(*this, globalMap);
            delete globalMap;
        }
    }
    ClearQueuedDialogAndComboEvents();
}

int AdventureSettingsDialog::ApplyChanges()
{
    SettingText text;

    modified = 0;
    CopyControlText(*this, nameControl, text, g_game->adventureName);
    CopyControlText(*this, authorControl, text, g_game->scenarioText);
    CopyControlText(*this, descriptionControl, text, g_game->scenarioDetailText);

    CUIComboBox* startMapCombo = static_cast<CUIComboBox*>(
        FindChildOfClass(startMapControl, g_itemSelectionComboClassName));
    if (startMapCombo)
    {
        const unsigned int index = startMapCombo->GetSelectedIndex();
        const CUISList* mapList = startMapCombo->listControl;
        if (index < mapList->itemCount)
            g_game->SetStartMap(*GetAttachedMapName(mapList->items[index]));
    }

    CUIComboBox* userInterfaceCombo = static_cast<CUIComboBox*>(
        FindChildOfClass(userInterfaceControl, g_itemSelectionComboClassName));
    g_game->SetUserInterface(userInterfaceCombo->GetSelectedIndex());

    CUIComboBox* startPlayerCombo = static_cast<CUIComboBox*>(
        FindChildOfClass(startPlayerControl, g_itemSelectionComboClassName));
    if (startPlayerCombo)
        g_game->initialPlayerIndex = startPlayerCombo->GetSelectedIndex();

    return 0;
}

int AdventureSettingsDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    unsigned int senderId = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == kTextChanged || notification.notificationCode == kComboChanged)
    {
        if ((senderId & kControlPrefixMask) == kAdventureControlPrefix)
        {
            ApplyAndNotifyPropertyChange("GameProps");
        }
        return 0;
    }

    if (notification.notificationCode == kActivateControl && senderId == kImportGlobalMapControl)
    {
        CUITextW* filenameControl = static_cast<CUITextW*>(
            FindChildOfClass(kGlobalMapFilenameControl, g_cUITextWClassName));
        char filename[4096];
        if (filenameControl->CopyText(filename, sizeof(filename)) == nullptr)
        {
            CBitmap* original = LoadBitmapFromFile(filename, nullptr, 0);
            if (original)
            {
                if (globalMapImage)
                {
                    delete globalMapImage;
                    globalMapImage = nullptr;
                }

                CBitmap* converted = nullptr;
                if (original->pixelFormat == kBitmapFormatNeedingConversion)
                {
                    ConvertBitmapToRgb555(original, &converted, 1);
                }

                CBitmap* output = new CBitmap;
                output->Create(kGlobalMapWidth, kGlobalMapHeight, kRgb555BitmapFormat, nullptr, 1, 0);
                Rect16 source = {0, 0, static_cast<short>(original->width - 1),
                    static_cast<short>(original->height - 1)};
                Point16 first = {0, 0};
                Point16 last = {kGlobalMapWidth - 1, kGlobalMapHeight - 1};
                ResampleRgb555Bitmap(output, first, last, converted ? converted : original, &source, &source);
                SaveBitmapToFile("CurrentGame//global_map.bmp", output, -1);
                delete output;
                delete converted;
                delete original;
                ApplyAndNotifyPropertyChange("global map image");
                Refresh();
            }
        }
    }
    return GameMapsPropertyDialog::HandleEvent(event);
}

void AdventureSettingsDialog::ReloadMaps()
{
    g_game->mapNames.clear();
    EnumerateMapNames("CurrentGame/Maps/", &g_game->mapNames);
    Refresh();
    ApplyAndNotifyPropertyChange("MapsList");
}

GameMapsPropertyDialog::GameMapsPropertyDialog(unsigned int idPrefix, unsigned int context, CUIAdvBrowseable* owner)
    : UpdatingPropertyDialog(context, owner, mapListNotificationArgument),
      controlIdPrefix(idPrefix << controlIdPrefixShift), mapNames(stl::less<stl::string>()), mapMarkerImage(nullptr)
{
    g_resourceManager->AcquireResource(
        bitmapResourceType, "EditorRes/curmap.bmp", &mapMarkerImage, unspecifiedResourceSize);
}

void GameMapsPropertyDialog::Destroy()
{
    GameMapsPropertyDialog::~GameMapsPropertyDialog();
}

void GameMapsPropertyDialog::HandlePropertyNotification(const char* notification)
{
    if (CompareStrings(reinterpret_cast<const unsigned char*>(notification),
        reinterpret_cast<const unsigned char*>("MapsList")) == 0)
    {
        Refresh();
    }
}

void GameMapsPropertyDialog::Refresh()
{
    modified = 0;
    ClearQueuedDialogAndComboEvents();
    RefreshMapList();
}

int GameMapsPropertyDialog::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == SelectMapNotification)
    {
        SelectMap(notification.firstParameter);
        return 0;
    }
    if (notification.notificationCode != CommandNotification)
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(controlIdPrefix | MapListControl, g_cUISListClassName));
    if (!list)
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    const unsigned int action = notification.firstParameter;
    char path[1024];
    if (action == (controlIdPrefix | CreateMapCommand))
    {
        char number[16];
        unsigned int candidate = 1;
        for (;;)
        {
            sprintf(number, "%d", candidate);
            bool exists = false;
            for (const auto& map : g_game->mapNames)
            {
                if (map.first == number)
                {
                    exists = true;
                    break;
                }
            }
            if (!exists || ++candidate >= MapNumberLimit)
            {
                break;
            }
        }

        CopyString(path, "CurrentGame/Maps/");
        AppendString(path, number);
        if (CopyDirectory("Packs/newmap/Maps/1", path, 1))
        {
            DeleteDirectoryContents(path, 1, 1);
        }

        {
            MapMetadata metadata;
            char xmlPath[1024] = "CurrentGame/Maps/";
            AppendString(xmlPath, number);
            AppendString(xmlPath, kDirectorySlashSuffix);
            AppendString(xmlPath, "map.xml");
            if (!MapLoadParameters::ParseXmlFile(xmlPath))
            {
                const stl::string translated = g_gameLocalization->TranslateNoteText(metadata.name, "map template");
                metadata.name = translated;
                metadata.WriteXmlFile(xmlPath);
            }
        }

        ReloadMaps();
        return 0;
    }
    if (action == (controlIdPrefix | ImportAdventureCommand))
    {
        RunModalEditorMapOpenDialog("adventures/", "bfhp", 1);
        ReloadMaps();
        return 0;
    }
    if (action == (controlIdPrefix | ImportScenarioCommand))
    {
        RunModalEditorMapOpenDialog("scenarios/", "bfhp", 0);
        ReloadMaps();
        return 0;
    }
    if (action == (controlIdPrefix | SelectMapCommand))
    {
        SelectMap(list->lastSelectedIndex);
        return 0;
    }
    if (action != (controlIdPrefix | DeleteMapCommand))
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    const unsigned int index = list->lastSelectedIndex;
    const unsigned int count = list->itemCount;
    if (index >= count)
    {
        return 0;
    }
    stl::string* selectedMap = reinterpret_cast<stl::string*>(list->items[index].containingObject);
    if (!selectedMap || *selectedMap == g_game->noteMapKey)
    {
        return 0;
    }
    if (*selectedMap == g_game->sharedBaseTrailingWord)
    {
        const unsigned int adjacent = index + 1 < count ? index + 1 : index - 1;
        g_game->sharedBaseTrailingWord = *reinterpret_cast<stl::string*>(list->items[adjacent].containingObject);
    }

    CopyString(path, "CurrentGame/Maps/");
    AppendString(path, selectedMap->c_str());
    for (int innIndex = 0; innIndex < QueryInnsEnvironmentEntry(); ++innIndex)
    {
        const stl::string innKey = GetInnKeyById(innIndex);
        if (!innKey.empty())
        {
            bool usesSelectedMap;
            {
                stl::string mapFolder;
                GetInnMapFolder(&mapFolder, innKey);
                usesSelectedMap = mapFolder == *selectedMap;
            }
            if (usesSelectedMap)
            {
                RemoveInn(innKey, nullptr);
            }
        }
    }
    DeleteDirectoryContents(path, 1, 1);
    ReloadMaps();
    return 0;
}

// Compiler gap: not proven equal to the original (different: 101 of 109 trials agree. First difference: call #0 to 00000000: stack argument 3 is 0x26000000 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void DrawMapListItem(CUISList* list, int index, void* renderer, void* bounds)
{
    const Rect16& itemBounds = *static_cast<const Rect16*>(bounds);
    ListEntry& item = list->items[index];
    CFont* font = item.image ? list->alternateFont : list->font;
    const short rowHeight = static_cast<short>(itemBounds.bottom - itemBounds.top + 1);

    if (item.image && list->HasFlags(showListImages))
    {
        short width = item.image->width;
        int sourceX = 0;
        if (list->HasFlags(splitListImages))
        {
            width = static_cast<short>(width / 2);
            if (item.flags & selectedItemFlag)
                sourceX = width;
        }

        const short x = static_cast<short>(list->imageSpacing + itemBounds.left);
        const short y = static_cast<short>(itemBounds.top + (rowHeight - item.image->height) / 2);
        static_cast<CDC*>(renderer)->DrawBitmapRegion(item.image, x, y, width, maximumBitmapCopyHeight,
            sourceX, 0, -1, 0);
    }

    if (!list->HasFlags(showListText) || !item.text || !*item.text || !font)
        return;

    int state = list->hoveredIndex == index ? 1 : 0;
    if (list->selectedIndex == index)
        state += 2;
    if (item.flags & selectedItemFlag)
        state += 4;

    ListFontMetrics metrics;
    metrics = *font->GetListMetrics(&metrics);
    const unsigned char* text = reinterpret_cast<const unsigned char*>(item.text);
    const int length = CountUtf8Characters(text);
    stl::vector<unsigned short> wideText(length + 1);
    DecodeUtf8ToUcs2(wideText.data(), length, text, length);
    wideText[length] = 0;

    Rect16 textBounds = itemBounds;
    textBounds.left = static_cast<short>(textBounds.left + list->textSpacing + 2);
    textBounds.top = static_cast<short>(textBounds.top + (rowHeight - static_cast<int>(metrics.height)) / 2);
    DrawAndMeasureWideText(Point16{textBounds.left, textBounds.top}, Point16{textBounds.right, textBounds.bottom},
        nullptr, font, wideText.data(), length, renderer, list->textColors[state],
        list->textBackgroundColors[state], 0, 0, 1, 1);
}

void MeasureMapListItem(CUISList* list, int index, Point16* size)
{
    const ListEntry& item = list->items[index];
    size->x = 0;
    size->y = 0;
    CFont* font = item.image ? list->alternateFont : list->font;
    const unsigned char* text = reinterpret_cast<const unsigned char*>(item.text);
    if (!list->HasFlags(showListText) || !text || !*text || !font)
        return;

    int length = CountUtf8Characters(text);
    stl::vector<unsigned short> decoded = DecodeMapItemText(text, length);
    DrawAndMeasureWideText({0, 0}, {maximumTextExtent, maximumTextExtent}, size, font, decoded.data(),
        length, nullptr, -1, -1, 0, 0, 1, 1);
    size->x = static_cast<short>(size->x + list->textSpacing + measuredTextPadding);
    ListFontMetrics metrics;
    metrics = *font->GetListMetrics(&metrics);
    short height = static_cast<short>(static_cast<int>(metrics.height));
    if (height > size->y)
        size->y = height;
}

const char* GameMapsPropertyDialog::RefreshMapList()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(controlIdPrefix | 1, g_cUISListClassName));
    if (!list)
    {
        return g_iniInvalidIntegerError;
    }

    char previousKey[1024];
    if (list->lastSelectedIndex < list->itemCount)
    {
        CopyString(previousKey,
            GetAttachedMapName(list->items[list->lastSelectedIndex])->c_str());
    }
    else
    {
        previousKey[0] = 0;
    }

    list->RemoveItems(0, list->itemCount, 1);
    mapNames = g_game->mapNames;
    if (mapMarkerImage)
    {
        list->drawRowCallback = DrawMapListItem;
        list->measureItemCallback = MeasureMapListItem;
        list->imageSpacing = 0;
        list->textSpacing = static_cast<short>(mapMarkerImage->width + 2);
        list->ModifyFlags(MapListMarkerFlag, 0, 1);
    }

    int selectedIndex = -1;
    unsigned int index = 0;
    for (auto& map : mapNames)
    {
        CBitmap* marker = map.first == g_game->noteMapKey ? mapMarkerImage : nullptr;
        char* displayName = AllocateStringCopy(map.second.c_str());
        list->InsertItem(displayName, marker, ListItemData(&map.second),
            ListItemData(&map.first), NoSelection, 1);
        if (previousKey[0] && map.first == previousKey)
        {
            selectedIndex = static_cast<int>(index);
        }
        ++index;
    }
    if (selectedIndex != -1)
    {
        list->SetItemSelected(selectedIndex, 1, 0, 1);
    }
    return nullptr;
}

void GameMapsPropertyDialog::ReloadMaps()
{
    g_game->mapNames.clear();
    EnumerateMapNames("CurrentGame/Maps/", &g_game->mapNames);
    RefreshMapList();
    ApplyAndNotifyPropertyChange("MapsList");
}

void GameMapsPropertyDialog::SelectMap(unsigned int index)
{
    const unsigned int listId = controlIdPrefix | mapListControl;
    CUISList* mapList = static_cast<CUISList*>(FindChildOfClass(listId, g_cUISListClassName));
    if (!mapList || index >= mapList->itemCount)
        return;

    stl::string mapName = GetMapName(mapList->items[index]);

    // Switching maps rebuilds every browser, so the current node is remembered by its path.
    CBrowser* currentBrowser = browseable->GetBrowseToken();
    CUIAdvExplorerDlg* currentExplorer = nullptr;
    const unsigned int tabId = controlIdPrefix >> controlIdPrefixShift;
    for (CUIAdvExplorerDlg* explorer : g_propertyDialogs)
    {
        if (!explorer->propertyBrowserEnabled)
            continue;

        CBrowser* browser = explorer->browser;
        if (browser == currentBrowser)
        {
            currentExplorer = explorer;
            unsigned int* path = &g_savedPropertyBrowserPath;
            browser->GetNodePath(&path, browseable);
        }
        DrainRootBranchesIntoOwner(browser);
    }

    g_game->ChangeMap(&mapName);

    for (CUIAdvExplorerDlg* explorer : g_propertyDialogs)
    {
        if (!explorer->propertyBrowserEnabled)
            continue;

        PopulateAdventureExplorer(explorer->browser, 0);
        if (explorer->parent)
            explorer->parent->BringChildToFront(explorer, 1);
    }

    if (currentExplorer)
        RestoreMapSelection(*currentExplorer, tabId, listId, index);
}

int GamePropertiesDialog::Initialize()
{
    auto* scriptControl = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(kMapScriptControl, g_itemSelectionComboClassName));
    PopulateGameScriptList(scriptControl);
    labelEditor->RefreshSelectionControls();
    return UpdatingPropertyDialog::Initialize();
}

void GamePropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (IsAdventureProperty(notification, "GameProps"))
    {
        Refresh();
    }
    labelEditor->OnPropertyChanged(notification);
}

int GamePropertiesDialog::ApplyChanges()
{
    modified = 0;
    labelEditor->SaveProperties();
    char text[PropertyTextCapacity];
    ReadGamePropertyText(*this, AdventureNameControl, g_game->scenario.name, text);
    ReadGamePropertyText(*this, ScenarioTextControl, g_game->scenario.author, text);
    ReadGamePropertyText(*this, ScenarioDetailControl, g_game->scenario.description, text);
    CUITextW* exploredArt = static_cast<CUITextW*>(FindChildOfClass(ExploredArtControl, g_cUITextWClassName));
    if (exploredArt)
    {
        exploredArt->CopyText(text, PropertyTextCapacity - 1);
        g_game->mapLoadParameters.exploredArt = text;
    }

    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(VictoryScriptControl, g_itemSelectionComboClassName));
    if (combo->GetSelectedIndex() == NoSelectedItem || (combo->GetFlags() & DisabledControlFlag))
    {
        g_game->scenario.victoryCondition = g_defaultMapName;
    }
    else
    {
        const unsigned int selected = combo->GetSelectedIndex();
        g_game->scenario.victoryCondition = GetComboItemText(*combo, selected);
    }

    combo = static_cast<CUIComboBox*>(FindChildOfClass(ScenarioVariantControl, g_itemSelectionComboClassName));
    if (combo->GetSelectedIndex() == NoSelectedItem)
    {
        g_game->scenario.victoryThreshold[0] = '\0';
    }
    else
    {
        const unsigned int selected = combo->GetSelectedIndex();
        g_game->scenario.victoryThreshold = GetComboItemText(*combo, selected);
    }

    CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(ScenarioOptionControl, g_cUIButtonClassName));
    if (button)
    {
        g_game->scenario.singleOnly = static_cast<unsigned int>(button->value);
    }
    button = static_cast<CUIButton*>(FindChildOfClass(NoFogControl, g_cUIButtonClassName));
    if (button)
    {
        g_game->mapLoadParameters.noFog = button->value;
    }
    button = static_cast<CUIButton*>(FindChildOfClass(NoExploreControl, g_cUIButtonClassName));
    if (button)
    {
        g_game->mapLoadParameters.noExplore = button->value;
    }
    return 0;
}

int GamePropertiesDialog::HandleEvent(void* event)
{
    LayoutNotification* notification = static_cast<LayoutNotification*>(event);
    unsigned int sourceId = notification->source ? notification->source->GetId() : 0;
    unsigned int code = notification->code;
    if ((sourceId & PropertyControlGroupMask) != GamePropertyControlGroup ||
        (code != PropertyNotificationCode && code != PropertyCommitCode && code != SelectionChangedCode))
    {
        labelEditor->HandleEvent(event);
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    if (code == SelectionChangedCode)
    {
        if (sourceId == VictoryScriptControlId)
        {
            CVXUIPlayerComboBox* scriptControl = static_cast<CVXUIPlayerComboBox*>(
                FindChildOfClass(VictoryScriptControlId, g_itemSelectionComboClassName));
            CVXUIPlayerComboBox* variantControl = static_cast<CVXUIPlayerComboBox*>(
                FindChildOfClass(ScenarioVariantControlId, g_itemSelectionComboClassName));
            if (scriptControl->GetSelectedIndex() != NoSelection)
            {
                char previousValue[512] = {kEmptyTextLiteral[0]};
                if (variantControl->GetSelectedIndex() != NoSelection)
                {
                    CopyPropertyOption(previousValue, reinterpret_cast<const char*>(variantControl->listControl->items[
                        variantControl->GetSelectedIndex()].dataString));
                }
                unsigned int selectedIndex = scriptControl->GetSelectedIndex();
                PopulateGameSettingOptions(stl::string(reinterpret_cast<const char*>(
                    scriptControl->listControl->items[selectedIndex].dataString)), variantControl);
                int restoredIndex = SelectListItemByDataString(variantControl->listControl, previousValue, 1, 1);
                variantControl->SetSelectedIndex(restoredIndex == -1 ? 0 : restoredIndex, 1);
            }
        }
        else
        {
            ApplyChanges();
            Refresh();
        }
    }
    ApplyAndNotifyPropertyChange("GameProps");
    return 0;
}
