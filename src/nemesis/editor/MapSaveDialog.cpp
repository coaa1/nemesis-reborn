#include "editor/MapSaveDialog.h"

#include "app/GameSession.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/MapEditorGame.h"
#include "game/Game.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "platform/CRuntime.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/IniConfiguration.h"
#include "resource/TranslationTable.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

namespace
{
enum
{
    FileListId = 0x1004,
    FileNameId = 0x1006,
    AcceptButtonId = 0x1001,
    MessageTextId = 0x1002,
    YesButtonId = 0x1000,
    DialogActionNotification = 0x12345604,
    ListActivationNotification = 0x10,
    ListSelectionNotification = 0xe,
    KeyPressMessage = 0x201,
    RepeatedKeyPressMessage = 0x8201,
    HiddenWindowFlag = 2,
    InitializationFlag = 0x400,
    CancelSave = 2,
    FileExtensionStorageAdjustment = 4
};

enum
{
    MapNameEditId = 0x1006,
    SavePromptCancelled = 2,
    ConfirmButtonId = 0x1000
};

bool ConfirmReplaceMap(const char* name)
{
    char message[512];
    TranslateFormat(g_gameLocalization, message, "Do you want to replace the existing file '%s1'?", name);
    return RunModalTextDialog(g_keyboardInput, "EditorIni/yesnomsgbox.ini", message, MessageTextId,
        LogPlayError, kSharedDialogArgumentBlock, nullptr) == ConfirmButtonId;
}

void RememberLastMap(IniFile& settings, const char* path)
{
    settings.GetConfiguration()->SetString("Editor", "LastMap", path);
}

constexpr unsigned int kVisibleWindowFlag = 2;
}

EditorMapSaveDialog::EditorMapSaveDialog(
    CWindow* parentWindow, const char* mapDirectory, const char* mapExtension, unsigned int loadMap,
    unsigned int modalRenameMode, unsigned int archiveArgument, unsigned int notifyGame)
    : InterfaceDialog(parentWindow)
{
    strcpy(directory, mapDirectory);
    unsigned int length = strlen(directory);
    if (directory[length - 1] != '/')
    {
        directory[length] = '/';
        directory[length + 1] = '\0';
    }
    strcpy(extension, mapExtension);
    renameMode = modalRenameMode;
    invokeInputCallback = notifyGame;
    renameArgument = archiveArgument;
    alternateSave = loadMap;
    selectedFileIndex = -1;
    closeRequested = 0;
}

int EditorMapSaveDialog::Initialize()
{
    ModifyFlags(InitializationFlag, 0, 1);
    CWindow* nameControl = static_cast<CUITextW*>(FindChildOfClass(FileNameId, g_cUITextWClassName));
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(nameControl);
    return InterfaceDialog::Initialize();
}

void EditorMapSaveDialog::PopulateFileList()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(FileListId, g_cUISListClassName));
    DialogFileSearch entry;
    char* destination = fileNames;
    for (const char* status = g_findFirst(&entry, directory); !status; status = g_findNext(&entry))
    {
        if (entry.attributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        const char* dot = strrchr(entry.filename, '.');
        if (!dot || _stricmp(dot + 1, extension))
            continue;
        strcpy(destination, entry.filename);
        list->InsertItem(destination, nullptr, 0, 0, -1, 0);
        destination += strlen(entry.filename) - FileExtensionStorageAdjustment;
        destination[-1] = '\0';
    }
    list->SetFirstVisibleItem(0, 0, 1, 1);
}

int EditorMapSaveDialog::AcceptMapName()
{
    char name[512];
    CUITextW* nameEdit = static_cast<CUITextW*>(FindChildOfClass(MapNameEditId, g_cUITextWClassName));
    nameEdit->CopyText(name, sizeof(name));
    if (!name[0])
        return 0;

    if (renameMode)
    {
        ImportMapsFromArchive(name, renameArgument);
        return 1;
    }

    char path[512];
    sprintf(path, "%s%s", directory, name);
    if (alternateSave)
    {
        if (PromptToSaveEditorChanges() == SavePromptCancelled)
            return 0;
        RequestLoadGame(path);
    }
    else
    {
        sprintf(path, "%s.%s", path, extension);
        if (g_fileExists(path) && !ConfirmReplaceMap(name))
            return 0;

        *strrchr(path, '.') = '\0';
        RequestSaveGame(path);
    }

    if (g_menuFrame && g_menuFrame->settings)
    {
        RememberLastMap(*g_menuFrame->settings, path);
        return 1;
    }

    IniFile* settings = new IniFile(32, 128, g_memoryPointerPool, 0);
    settings->LoadFromFile("settings.ini");
    RememberLastMap(*settings, path);
    settings->GetConfiguration()->SaveToFile("settings.ini");
    delete settings;
    return 1;
}

void EditorMapSaveDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != KeyPressMessage && message != RepeatedKeyPressMessage)
        return;
    unsigned int keyCode = key & 0xffff;
    if (keyCode == VK_RETURN)
    {
        if (!AcceptMapName())
            return;
        if (invokeInputCallback)
            g_game->InvokeKeyboardInputCallback();
    }
    else if (keyCode != VK_ESCAPE)
    {
        return;
    }
    if (renameMode)
    {
        closeRequested = 1;
        return;
    }
    ModifyFlags(0, HiddenWindowFlag, 1);
    Invalidate(nullptr, 1);
    delete this;
}

int EditorMapSaveDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    bool closeWindow = false;
    if (notification->notificationCode == DialogActionNotification)
    {
        if (notification->firstParameter == AcceptButtonId)
        {
            if (!AcceptMapName())
                return InterfaceDialog::HandleEvent(event);
            if (invokeInputCallback)
                g_game->InvokeKeyboardInputCallback();
        }
        if (renameMode)
        {
            closeRequested = 1;
            return InterfaceDialog::HandleEvent(event);
        }
        closeWindow = true;
    }
    else if (notification->notificationCode == ListActivationNotification)
    {
        FindChildOfClass(FileListId, g_cUISListClassName);
        if (AcceptMapName() && !renameMode)
            closeWindow = true;
    }
    else if (notification->notificationCode == ListSelectionNotification)
    {
        CUISList* list = static_cast<CUISList*>(FindChildOfClass(FileListId, g_cUISListClassName));
        CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(FileNameId, g_cUITextWClassName));
        unsigned int selected = -1;
        for (unsigned int index = 0; index < list->itemCount; ++index)
        {
            if (list->IsItemSelected(index))
            {
                selected = index;
                break;
            }
        }
        nameControl->SetText(reinterpret_cast<const unsigned char*>(list->items[selected].text), 1);
    }
    if (!closeWindow)
        return InterfaceDialog::HandleEvent(event);
    ModifyFlags(0, HiddenWindowFlag, 1);
    Invalidate(nullptr, 1);
    delete this;
    return 0;
}

void ShowEditorMapSaveDialog(const char* directory, const char* extension, unsigned int renameArgument)
{
    EditorMapSaveDialog* dialog = new EditorMapSaveDialog(
        g_uiRootWindow, directory, extension, 0, 0, renameArgument, 0);
    dialog->LoadFromFile("EditorIni/savedlg.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    dialog->Initialize();
    dialog->PopulateFileList();
    dialog->ModifyFlags(HiddenWindowFlag, 0, 1);
    static_cast<CUIDialog*>(g_uiRootWindow)->BringChildToFront(dialog, 1);
}

void ShowEditorMapOpenDialog(const char* directory, const char* extension)
{
    EditorMapSaveDialog* dialog = new EditorMapSaveDialog(g_uiRootWindow, directory, extension, 1, 0, 0, 0);
    dialog->LoadFromFile("EditorIni/opendlg.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    dialog->Initialize();
    dialog->PopulateFileList();
    dialog->ModifyFlags(HiddenWindowFlag, 0, 1);
    static_cast<CUIDialog*>(g_uiRootWindow)->BringChildToFront(dialog, 1);
}

void RunModalEditorMapOpenDialog(const char* directory, const char* extension, unsigned int renameArgument)
{
    EditorMapSaveDialog* volatile dialog =
        new EditorMapSaveDialog(g_uiRootWindow, directory, extension, 1, 1, renameArgument, 0);
    dialog->LoadFromFile("EditorIni/opendlg.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    dialog->Initialize();
    dialog->PopulateFileList();
    dialog->ModifyFlags(kVisibleWindowFlag, 0, 1);
    g_uiRootWindow->BringChildToFront(dialog, 1);

    while (g_keyboardInput->ProcessEvents() && !dialog->closeRequested)
    {
    }

    dialog->ModifyFlags(0, kVisibleWindowFlag, 1);
    dialog->Invalidate(nullptr, 1);
    delete dialog;
}
