#include "ui/LoadGameDialog.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/GameFileDialog.h"
#include "ui/List.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kCategoryControlId = 0x100a;
constexpr unsigned int kFileListControlId = 0x1015;
constexpr unsigned int kLoadButtonId = 0x1001;
constexpr unsigned int kDeleteButtonId = 0x1002;
constexpr unsigned int kDisabledWindowFlag = 0x200;

void UpdateLoadControls(GameFileDialog& dialog)
{
    CUISList* list = static_cast<CUISList*>(
        dialog.FindChildOfClass(kFileListControlId, g_cUISListClassName));
    bool disabled = list->itemCount == 0 || list->itemCount <= list->lastSelectedIndex;

    const unsigned int buttonIds[] = {kLoadButtonId, kDeleteButtonId};
    for (unsigned int buttonId : buttonIds)
    {
        CUIButton* button = static_cast<CUIButton*>(
            dialog.FindChildOfClass(buttonId, g_cUIButtonClassName));
        if (button)
        {
            button->ModifyFlags(disabled ? kDisabledWindowFlag : 0,
                disabled ? 0 : kDisabledWindowFlag, 1);
        }
        SetMenuButtonEnabled(buttonId, disabled);
    }
    dialog.LoadSelectedFilePreview();
    dialog.RebuildPreviewControl();
}

enum
{
    kDisabledFlag = 0x200
};

enum LoadCategory
{
    kAdventureCategory = 1,
    kScenarioCategory = 2,
    kReplayCategory = 3
};

struct LoadCategoryLabel
{
    const char* key;
    LoadCategory category;
};

const LoadCategoryLabel kLoadCategoryLabels[] = {
    {"Adventure", kAdventureCategory},
    {"Scenario", kScenarioCategory},
    {"Replay", kReplayCategory}
};

const int kMainMenuMode = 1;

void AddLoadCategories(CUIComboBox& categoryControl)
{
    for (const LoadCategoryLabel& label : kLoadCategoryLabels)
    {
        categoryControl.listControl->InsertItem(
            AllocateStringCopy(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(label.key, kEmptyTextLiteral))),
            nullptr, label.category, 0, -1, 1);
    }
}

void CenterOnScreen(CUIDialog& dialog)
{
    Rect16 windowBounds;
    Rect16 screenBounds;
    dialog.CWindow::GetBounds(&windowBounds);
    g_uiRootWindow->GetBounds(&screenBounds);
    Point16 center;
    center.x = static_cast<short>((screenBounds.left + screenBounds.right) / 2);
    center.y = static_cast<short>((screenBounds.top + screenBounds.bottom) / 2);
    windowBounds.CenterOnPoint16(&center);
    dialog.CUIDialog::SetBounds(&windowBounds, 1, 1);
}

// Category of the most recently written adventure or scenario save; scenario when there is none.
LoadCategory FindNewestSaveCategory(const stl::string& directory)
{
    char adventureExtension[32];
    char scenarioExtension[32];
    char searchPattern[2052];
    CopyString(adventureExtension, "adv");
    CopyString(scenarioExtension, "snr");
    CopyString(searchPattern, directory.c_str());

    stl::vector<SListItem> files;
    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, searchPattern); !error; error = g_findNext(&search))
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }
        const char* extension = strrchr(search.filename, '.');
        if (!extension)
        {
            continue;
        }
        ++extension;
        if (stricmp(extension, adventureExtension) != 0 && stricmp(extension, scenarioExtension) != 0)
        {
            continue;
        }

        stl::string filename = directory + search.filename;
        SYSTEMTIME modificationTime;
        GetNativeFileLocalLastWriteTime(filename.c_str(), &modificationTime);
        SListItem file;
        // The list is only sorted by time, never shown, so the text slot carries the category.
        file.text = reinterpret_cast<const char*>(strcmp(extension, adventureExtension) == 0 ? kAdventureCategory : kScenarioCategory);
        file.modificationTime = new SYSTEMTIME(modificationTime);
        files.insert(files.begin(), file);
    }

    stl::sort(files.begin(), files.end(), CompareFileModificationTimesDescending);
    bool newestIsAdventure = !files.empty() && files.front().text == reinterpret_cast<const char*>(kAdventureCategory);
    for (SListItem& file : files)
    {
        delete file.modificationTime;
    }
    return newestIsAdventure ? kAdventureCategory : kScenarioCategory;
}

void SetLoadButtonDisabled(LoadGameDialog& dialog, unsigned int buttonId, bool disabled)
{
    CUIButton* button = static_cast<CUIButton*>(dialog.FindChildOfClass(buttonId, g_cUIButtonClassName));
    if (button)
    {
        button->ModifyFlags(disabled ? kDisabledFlag : 0, disabled ? 0 : kDisabledFlag, 1);
    }
    SetMenuButtonEnabled(buttonId, disabled);
}

void UpdateLoadControls(LoadGameDialog& dialog)
{
    CUISList* fileList = static_cast<CUISList*>(dialog.FindChildOfClass(kFileListControlId, g_cUISListClassName));
    bool nothingSelected = fileList->itemCount == 0 || fileList->itemCount <= fileList->lastSelectedIndex;
    SetLoadButtonDisabled(dialog, kLoadButtonId, nothingSelected);
    SetLoadButtonDisabled(dialog, kDeleteButtonId, nothingSelected);
    dialog.LoadSelectedFilePreview();
    dialog.RebuildPreviewControl();
}

enum
{
    kFileListId = 0x1015
};

enum LoadFileKind
{
    kAdventureFileKind = 1,
    kScenarioFileKind = 2,
    kReplayFileKind = 3
};

stl::string GetLoadFileExtension(int fileKind)
{
    stl::string extension;
    switch (fileKind)
    {
    case kAdventureFileKind:
        extension = kAdventureExtension;
        break;
    case kScenarioFileKind:
        extension = kScenarioExtension;
        break;
    case kReplayFileKind:
        extension = kReplayExtension;
        break;
    default:
        extension = kUnknownKindExtension;
        break;
    }
    return stl::string(extension);
}

constexpr unsigned int kEventFileListId = 0x1015;
constexpr unsigned int kListActivationNotification = 0x10;
constexpr unsigned int kButtonActivationNotification = 0x12345604;
constexpr unsigned int kCategoryChangedNotification = 0x1a000004;
constexpr int kMenuLoadComplete = 1;
}

void StoreMenuDialogArgument(LoadGameDialog* dialog)
{
    if (g_menuButtonLookupOwner)
    {
        g_menuButtonLookupOwner->loadGameDialog = dialog;
    }
}

void Quickload()
{
    RequestLoadGame(BuildQuicksaveFilename());
}

// The resource is cast because the base constructor taking text would copy the directory twice.
// Compiler gap: not proven equal to the original (different: 133 of 139 trials agree. First difference: call #4: original calls 00000000, rebuilt calls 00000015). The game runs the original machine code for this function.
LoadGameDialog::LoadGameDialog(stl::string requestedDirectory, int category, int requestedMode)
    : GameFileDialog(reinterpret_cast<unsigned int>("menuini/LoadGame.ini"), requestedDirectory, 0, requestedMode)
{
    StoreMenuDialogArgument(this);

    CVXUIPlayerComboBox* categoryControl = static_cast<CVXUIPlayerComboBox*>(
        CUIDialog::FindChildOfClass(kCategoryControlId, g_itemSelectionComboClassName));
    categoryControl->listControl->destroyItemCallback = ReleaseAllocatedValue;
    AddLoadCategories(*categoryControl);
    categoryControl->SetSelectedIndex(category - 1, 1);
    CenterOnScreen(*this);

    if (requestedMode != kMainMenuMode || category == kReplayCategory)
    {
        return;
    }

    fileKind = FindNewestSaveCategory(directory);
    categoryControl->SetSelectedIndex(fileKind - 1, 1);
    GameFileDialog::LoadMenu();

    CUISList* fileList = static_cast<CUISList*>(
        CUIDialog::FindChildOfClass(kFileListControlId, g_cUISListClassName));
    fileList->SetItemSelected(0, 1, 0, 1);
    UpdateLoadControls(*this);
}

LoadGameDialog::~LoadGameDialog()
{
    if (g_loadGameDialog == this)
    {
        g_loadGameDialog = nullptr;
    }
    if (mode == kMainMenuMode)
    {
        CObject* menu = g_menuFrame->currentMenu;
        CVXUIMainMenu* mainMenu =
            menu ? static_cast<CVXUIMainMenu*>(menu->CastTo(g_cVXUIMainMenuClassName)) : nullptr;
        mainMenu->loadGameDialog = nullptr;
    }
}

int LoadGameDialog::InvokeDialogActionAndReturnZero()
{
    UpdateLoadControls(*this);
    return 0;
}

const char* LoadGameDialog::LoadSelectedFile()
{
    CUISList* fileList = static_cast<CUISList*>(FindChildOfClass(kFileListId, g_cUISListClassName));
    if (!fileList || fileList->lastSelectedIndex >= fileList->itemCount)
    {
        return g_variantSelectionError;
    }

    char* selectedText = fileList->items[fileList->lastSelectedIndex].text;
    const char* separator = FindStringCharacter(selectedText, '|');
    stl::string filename(selectedText);
    if (separator)
    {
        filename.resize(separator - selectedText);
    }
    filename = directory + filename + kDirectoryAndExtensionDot + GetLoadFileExtension(fileKind);

    switch (fileKind)
    {
    case kAdventureFileKind:
    case kScenarioFileKind:
        RequestLoadGame(filename);
        return nullptr;
    case kReplayFileKind:
        RequestLoadSavedGame(filename);
        return nullptr;
    default:
        return g_variantSelectionError;
    }
}

int LoadGameDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    bool activate = false;
    if (notification.notificationCode == kListActivationNotification)
    {
        activate = notification.source && notification.source->GetId() == kEventFileListId;
    }
    else if (notification.notificationCode == kButtonActivationNotification)
    {
        activate = notification.firstParameter == kLoadButtonId;
    }
    else if (notification.notificationCode == kCategoryChangedNotification)
    {
        const unsigned int selectedCategory = notification.firstParameter + 1u;
        if (static_cast<unsigned int>(fileKind) != selectedCategory)
        {
            fileKind = selectedCategory;
            LoadMenu();
            CUISList* fileList = static_cast<CUISList*>(FindChildOfClass(kEventFileListId, g_cUISListClassName));
            fileList->SetItemSelected(0, 1, 0, 1);
            InvokeDialogActionAndReturnZero();
        }
    }

    if (activate)
    {
        const char* error = LoadSelectedFile();
        ShowFileError(error);
        if (!error)
        {
            if (g_menuFrame)
            {
                g_menuFrame->completionStatus = kMenuLoadComplete;
            }
            mode = 0;
            Close(0);
            return 0;
        }
    }
    return GameFileDialog::HandleEvent(event);
}

const char* ShowLoadGameDialog(int category, unsigned int mode)
{
    if (category == 0)
    {
        return g_invalidCompressionArgumentError;
    }
    g_loadGameDialog = new LoadGameDialog(*g_currentProfile->GetGameFileDirectory(), category, mode);
    return nullptr;
}
