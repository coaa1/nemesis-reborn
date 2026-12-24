#include "app/Application.h"

#include "app/GameSession.h"
#include "app/LaunchOptions.h"
#include "app/UpdateChecker.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/Profiler.h"
#include "base/PtrPool.h"
#include "base/StandardString.h"
#include "base/Strings.h"
#include "base/TaggedRecordQueue.h"
#include "base/TextBuffer.h"
#include "base/ValueList.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/Sequence.h"
#include "game/AI.h"
#include "game/AdventureGame.h"
#include "game/CommandReplay.h"
#include "game/Game.h"
#include "game/GameOptions.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/Hero.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGame.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptUtilities.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/RLCache.h"
#include "graphics/VXImage.h"
#include "network/NetShell.h"
#include "platform/Diagnostics.h"
#include "platform/DirectoryEnumerator.h"
#include "platform/DisplayResolution.h"
#include "platform/NativeWindowPlatform.h"
#include "platform/OSWindow.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/HandleObject.h"
#include "resource/IniConfiguration.h"
#include "resource/NativeFile.h"
#include "resource/PackFileSystem.h"
#include "resource/PersistStream.h"
#include "resource/TranslatedFileSystem.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/DragDrop.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/HelpViewer.h"
#include "ui/IngameChat.h"
#include "ui/MainMenu.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MediaWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/StatusVisible.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/Fog.h"
#include "world/MapFileCodec.h"
#include "world/Pathfinder.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kDebugCopyBufferSize = 1024 * 1024;

DragBitmapPlacement* GetDragBitmapPlacement(CDDObject* object)
{
    return reinterpret_cast<DragBitmapPlacement*>(object->payloadArgument);
}

void InvalidateTranslatedDragBitmapBounds(GameDesktop& desktop, DragBitmapPlacement* placement)
{
    Rect16 bounds;
    placement->bitmap->GetBounds(&bounds);
    const short deltaX = static_cast<short>(desktop.dragCursorPosition.x - placement->cursorPosition.x);
    const short deltaY = static_cast<short>(desktop.dragCursorPosition.y - placement->cursorPosition.y);
    bounds.left = static_cast<short>(bounds.left + deltaX);
    bounds.right = static_cast<short>(bounds.right + deltaX);
    bounds.top = static_cast<short>(bounds.top + deltaY);
    bounds.bottom = static_cast<short>(bounds.bottom + deltaY);
    desktop.InvalidateRect(&bounds, nullptr, 1);
}

const unsigned int kDriveBufferSize = 4096;
const unsigned int kDriveEnumerationLimit = 4000;
const int kDisplayExitEventCategory = 0x600;
const unsigned short kDisplayExitEventTag = 9;
const unsigned short kNoSavedDisplayMode = 0xffff;

bool IsLaterFileTime(const FILETIME& candidate, const FILETIME& reference)
{
    return candidate.dwHighDateTime > reference.dwHighDateTime ||
           (candidate.dwHighDateTime == reference.dwHighDateTime &&
            candidate.dwLowDateTime > reference.dwLowDateTime);
}

void SetPackCreationTime(const char* path, const FILETIME& creationTime)
{
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        return;
    }

    SetFileAttributesA(path, attributes & ~FILE_ATTRIBUTE_READONLY);
    HANDLE file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    SetFileAttributesA(path, attributes);
    if (file == INVALID_HANDLE_VALUE)
    {
        exit(0);
    }

    SetFileTime(file, &creationTime, nullptr, nullptr);
    CloseHandle(file);
}

constexpr unsigned int kPlatformWindowEvent = 9;
constexpr unsigned int kTextInputSource = 0x10;
constexpr unsigned int kCloseApplication = 0x600;
constexpr unsigned int kConfineCursor = 0x704;
constexpr unsigned int kReleaseCursor = 0x703;
constexpr unsigned int kRestoreViewportFocus = 0x2897122;
constexpr unsigned int kDismissChat = 0x2babde7;
constexpr unsigned int kKeyPressed = 0x201;
constexpr unsigned int kControlModifier = 2;
constexpr unsigned int kShiftModifier = 8;
constexpr unsigned int kNativeWindowHandleProperty = 0x20004;
constexpr unsigned int kBinaryResourceExportProperty = 0x2000a;
constexpr unsigned int kWindowStyleProperty = 0x10001;
constexpr unsigned int kApplicationWindowStyle = 0x80080000u;
constexpr unsigned int kArchiveOpenFlags = 0x41;
constexpr unsigned int kClipboardCapacity = 0x2800;
constexpr int kFontRequestLimitProperty = 7;
constexpr int kFontRequestLimit = 0x1000;
constexpr int kCancelSavePrompt = 2;

void SetApplicationWindowStyle(PlatformWindow* window)
{
    window->SetProperty(kWindowStyleProperty, reinterpret_cast<void*>(kApplicationWindowStyle));
}

CUITextW* FindFocusedTextEditor(PlatformWindow* source)
{
    CWindow* sourceWindow = reinterpret_cast<CWindow*>(source->eventSourceId);
    CWindow* focusedWindow = sourceWindow->desktop->focusedWindow;
    return focusedWindow
        ? static_cast<CUITextW*>(focusedWindow->CastTo(g_cUITextWClassName))
        : nullptr;
}

enum class ClipboardAction
{
    Copy,
    Cut,
    Paste,
    SelectAll
};

enum
{
    kIniSectionBuckets = 0x20,
    kIniEntryBuckets = 0x80,
    kFontResourceType = 13,
    kDisplayPixelFormat16Bit = 3,
    kWindowPropertyWithStartupValue = 0x20018,
    kStartupWindowPropertyValue = 100
};

const char kConstantsFilename[] = "data/Const.ini";
const unsigned short kDesktopResolution = 0xffff;
const unsigned short kNoDisplayMode = 0xffff;

struct DisplayModeInfo
{
    unsigned short height;
    unsigned short width;
    unsigned short pixelFormat;
};

Logger* GetApplicationLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

void ExitWithBetaExpiryMessage()
{
    g_showingBetaExpiryMessage = 1;
    ShowUtf8MessageBox("The Druid King", "This beta release has expired. Press OK to exit.", 0);
    g_showingBetaExpiryMessage = 0;
    exit(0);
}

template <class EventHandler>
static void RegisterEventHandler(EventHandler handler)
{
    g_eventDispatcher->RegisterCallback(reinterpret_cast<int (__cdecl*)(void*)>(handler), 0);
}

void ReadUnsignedConfiguration(
    IniConfiguration& configuration, const char* section, const char* entry, unsigned int& value)
{
    configuration.ReadInteger(section, entry, reinterpret_cast<int*>(&value));
}

const unsigned int kUpperWordMask = 0xffff0000u;
const unsigned int kConfigurationPathCapacity = 256;
const unsigned int kPublisherCapacity = 128;
const unsigned int kMessageBufferSize = 4096;
const unsigned int kPathBufferSize = 2048;
const unsigned int kSyncHandleCount = 50000;
const unsigned int kHandleLimit = 0xffff;
const unsigned int kHumanPlayerSlots = 8;
const unsigned int kScriptHistoryEntries = 100;

enum
{
    kSynchronizedHandleLimit = 50000,
    kDiagnosticHandleLimit = 65535,
    kMessageCopyCapacity = 4096,
    kFileServiceCapacity = 32,
    kInitialCacheEntries = 100,
    kResourceCacheLimit = 512 * 1024,
    kSocketContext = 64,
    kScopeBufferCapacity = 65536,
    kEditorLaunch = 0,
    kDirectMultiplayerLaunch = 1,
    kMainMenuLaunch = 2,
    kDiscPromptControl = 0x29a,
    kCancelDiscPrompt = 0x1111,
    kHealthyHeap = -2,
    kSelectionControlEnabled = 0x200,
    kSelectionControlVisible = 2,
    kSelectionUpdateEvent = 0x17050001,
    kGaikaExplored = 1u << 1,
    kGaikaRevealed = 1u << 2
};

bool CheckGameDisc()
{
    bool runGame = true;
    g_eventDispatcher->RegisterCallback(RestoreDisplayAndExitOnMatchingEvent, 0);
    while (!CheckCdRomFileExists())
    {
        const stl::string dialogText = g_gameLocalization->TranslateNoteText(
            "Please insert the Celtic Kings - Rage of War CD!", kEmptyTextLiteral);
        const char* text = GetTranslatedStringData(dialogText);
        int choice = RunModalTextDialog(g_keyboardInput, "MenuIni/Multi.ini", text,
                                       kDiscPromptControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        if (choice == kCancelDiscPrompt)
        {
            if (g_originalDisplayMode != kNoDisplayMode)
                g_keyboardInput->ApplyEnumeratedDisplayMode(g_originalDisplayMode);
            runGame = false;
            break;
        }
    }
    g_eventDispatcher->UnregisterCallback(RestoreDisplayAndExitOnMatchingEvent);
    return runGame;
}

void SaveBatchSettings()
{
    stl::string filename = g_batchRunLogPath + "default.ss";
    CVXPersistStreamSave stream;
    stream.Open(filename.c_str());
    g_editableGameSettings->Persist(&stream);
    stream.Close();
}

void RunMenuGameSessions(LaunchOptions& options)
{
    bool finished = false;
    const char* error = nullptr;
    while (!finished)
    {
        if (!g_mainMenuEnabled)
        {
            error = LoadGameSettings("data/settings.xml", &g_editableGameSettings);
            finished = true;
        }
        else
        {
            g_editorMode = 0;
            if (options.launchMode == kMainMenuLaunch)
            {
                if (!RunMainMenu(&g_editableGameSettings))
                    break;
            }
            else if (options.launchMode == kEditorLaunch)
            {
                if (!LoadEditorGameSettings(&g_editableGameSettings))
                    break;
                finished = false;
            }
            else
            {
                if (options.launchMode == kDirectMultiplayerLaunch &&
                    !RunDirectMultiplayerMenu(&g_editableGameSettings, &options))
                {
                    break;
                }
                finished = false;
            }
            options.launchMode = kMainMenuLaunch;
        }

        if (g_runtimeProbeCrashEnabled && _heapchk() != kHealthyHeap)
            *static_cast<volatile unsigned char*>(nullptr) = 0;

        if (stricmp(g_commandLine, "+test") == 0)
            SaveBatchSettings();

        if (!error)
        {
            if (!g_loadGameRequested && !g_loadSavedGameRequested)
                error = CreateGameForSettings();
            if (!error)
                error = RunGameSession();
        }

        if (error)
        {
            if (error == kSessionCancellationResult)
                finished = true;
            delete g_game;
            g_game = nullptr;
            delete g_world;
            g_world = nullptr;
            error = nullptr;
        }

        delete g_editableGameSettings;
        g_editableGameSettings = nullptr;
    }
}

const unsigned int kProfilingClockInitialized = 1;
}

void GameDesktop::DrawContents(void* renderer, Rect16* bounds)
{
    if (g_dragDropManager->dragObject)
    {
        static_cast<CDC*>(renderer)->DrawImageAtAnchor(
            GetDragBitmapPlacement(g_dragDropManager->dragObject), &dragCursorPosition);
    }
}

void GameDesktop::UpdateMouseHover(int force)
{
    CDesktop::UpdateMouseHover(force);
    if (!g_dragDropManager->dragObject)
    {
        return;
    }

    InvalidateTranslatedDragBitmapBounds(*this, GetDragBitmapPlacement(g_dragDropManager->dragObject));
    dragCursorPosition.x = mousePosition[0];
    dragCursorPosition.y = mousePosition[1];
    InvalidateTranslatedDragBitmapBounds(*this, GetDragBitmapPlacement(g_dragDropManager->dragObject));
}

void GameDesktop::SubmitTranslatedDragBitmapBounds(DragBitmapPlacement* placement)
{
    Rect16 bounds;
    placement->bitmap->GetBounds(&bounds);
    const short deltaY = static_cast<short>(dragCursorPosition.y - placement->cursorPosition.y);
    const short deltaX = static_cast<short>(dragCursorPosition.x - placement->cursorPosition.x);
    bounds.top = static_cast<short>(bounds.top + deltaY);
    bounds.bottom = static_cast<short>(bounds.bottom + deltaY);
    bounds.left = static_cast<short>(bounds.left + deltaX);
    bounds.right = static_cast<short>(bounds.right + deltaX);
    InvalidateRect(&bounds, nullptr, 1);
}

bool ReturnFalseForInitializationCheck()
{
    return false;
}

void UpdateEmptyPackCreationTimes()
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);

    WIN32_FIND_DATAA settingsData;
    HANDLE search = FindFirstFileA("Settings.ini", &settingsData);
    if (search != INVALID_HANDLE_VALUE)
    {
        FindClose(search);
    }
    else
    {
        SetPackCreationTime("packs\\emptyscn.bfhp", now);
    }

    HANDLE adventureFile = CreateFileA("packs\\emptyadv.bfhp", GENERIC_READ, FILE_SHARE_READ,
                                       nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME adventureCreation;
    if (adventureFile == INVALID_HANDLE_VALUE ||
        !GetFileTime(adventureFile, &adventureCreation, nullptr, nullptr))
    {
        exit(0);
    }
    CloseHandle(adventureFile);

    if (IsLaterFileTime(now, adventureCreation))
    {
        SetPackCreationTime("packs\\emptyadv.bfhp", now);
    }

    WIN32_FIND_DATAA swapData;
    search = FindFirstFileA("C:\\pagefile.sys", &swapData);
    if (search == INVALID_HANDLE_VALUE)
    {
        search = FindFirstFileA("C:\\Windows\\win386.swp", &swapData);
    }
    if (search == INVALID_HANDLE_VALUE)
    {
        return;
    }

    FILETIME swapTime = swapData.ftLastWriteTime;
    FindClose(search);
    if (IsLaterFileTime(swapTime, adventureCreation))
    {
        SetPackCreationTime("packs\\emptyadv.bfhp", swapTime);
    }
}

int CheckCdRomFileExists()
{
    if (g_cdRomRelativeFilePath[0] == '\0')
    {
        return 1;
    }

    char drives[kDriveBufferSize];
    DWORD length = GetLogicalDriveStringsA(kDriveEnumerationLimit, drives);
    if (length == 0 || length >= kDriveEnumerationLimit)
    {
        return 0;
    }

    bool found = false;
    for (const char* root = drives; *root; root += strlen(root) + 1)
    {
        if (GetDriveTypeA(root) != DRIVE_CDROM)
        {
            continue;
        }

        UINT previousErrorMode = SetErrorMode(SEM_FAILCRITICALERRORS);
        DWORD fileSystemFlags;
        if (GetVolumeInformationA(root, nullptr, 0, nullptr, nullptr, &fileSystemFlags, nullptr, 0))
        {
            char path[kDriveBufferSize];
            CopyString(path, root);
            AppendString(path, g_cdRomRelativeFilePath);
            HANDLE file = CreateFileA(path, GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_READONLY, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                found = true;
                CloseHandle(file);
            }
        }
        SetErrorMode(previousErrorMode);
    }
    return found;
}

int RestoreDisplayAndExitOnMatchingEvent(const TaggedRecord* event)
{
    if (event->category != kDisplayExitEventCategory || event->secondTag != kDisplayExitEventTag)
    {
        return 1;
    }

    if (g_originalDisplayMode != kNoSavedDisplayMode)
    {
        g_keyboardInput->ApplyEnumeratedDisplayMode(g_originalDisplayMode);
    }
    exit(0);
    return 1;
}

void InitializeGlobalEmptyString()
{
    new (&g_emptyString) stl::string();
    atexit(DestroyGlobalEmptyString);
}

void DestroyGlobalEmptyString()
{
    g_emptyString.~string();
}

void InitializeTestSvgFilename()
{
    new (&g_testSvgFilename) stl::string(g_scriptLoadFilename);
    atexit(DestroyTestSvgFilename);
}

void DestroyTestSvgFilename()
{
    g_testSvgFilename.~string();
}

void InitializeNonameString()
{
    new (&g_nonameString) stl::string("noname");
    atexit(DestroyNonameString);
}

void RegisterEarlyEmptyExitCallback()
{
    atexit(ReturnFromEarlyExitCallback);
}

void ReturnFromEarlyExitCallback()
{
}

void RegisterMiddleEmptyExitCallback()
{
    atexit(ReturnFromMiddleExitCallback);
}

void ReturnFromMiddleExitCallback()
{
}

void RegisterLateEmptyExitCallback()
{
    atexit(ReturnFromLateExitCallback);
}

void ReturnFromLateExitCallback()
{
}

int HandleApplicationEvent(void* eventData, int* result)
{
    WindowEvent* event = static_cast<WindowEvent*>(eventData);
    if (event->notificationCode == kConfineCursor)
    {
        HWND window;
        g_applicationWindowInterface->GetProperty(kNativeWindowHandleProperty, &window);
        RECT bounds;
        GetWindowRect(window, &bounds);
        ClipCursor(&bounds);
    }

    if (event->notificationCode == kReleaseCursor)
        ClipCursor(nullptr);

    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    if (event->notificationCode == kCloseApplication &&
        event->type == kPlatformWindowEvent && !desktop->modalWindow)
    {
        if (PromptToSaveEditorChanges() == kCancelSavePrompt)
            return 1;

        if (g_game)
        {
            if (!g_editorMode)
            {
                if (g_showScriptCompilationErrorsInConsole)
                {
                    g_gameSwitchRequested = 1;
                    return 1;
                }

                if (g_multiplayerSynchronizer && g_multiplayerSynchronizer->networkSession &&
                    g_multiplayerSynchronizer->networkSession->enabledPeerMask)
                {
                    ShowMultiplayerEndWindow();
                    return 1;
                }
            }

            g_game->InvokeKeyboardInputCallback();
        }
        else
        {
            *result = 1;
            g_keyboardInput->RequestQuit();
        }
        return 1;
    }

    if (g_betaExpired && !g_showingBetaExpiryMessage)
        exit(0);

    if (event->notificationCode == kRestoreViewportFocus && event->source == desktop &&
        !desktop->focusedWindow && !desktop->modalWindow)
    {
        desktop->SetFocus(g_mapViewport);
        return 0;
    }

    if (event->type != kPlatformWindowEvent || event->notificationCode != kKeyPressed)
        return 1;

    const unsigned int key = event->firstParameter >> 16;
    ClipboardAction action;
    if (event->secondParameter == kControlModifier)
    {
        switch (key)
        {
        case VK_INSERT:
        case 'C':
            action = ClipboardAction::Copy;
            break;
        case 'A':
            action = ClipboardAction::SelectAll;
            break;
        case 'V':
            action = ClipboardAction::Paste;
            break;
        case 'X':
            action = ClipboardAction::Cut;
            break;
        default:
            return 1;
        }
    }
    else if (event->secondParameter == kShiftModifier)
    {
        if (key == VK_INSERT)
            action = ClipboardAction::Paste;
        else if (key == VK_DELETE)
            action = ClipboardAction::Cut;
        else
            return 1;
    }
    else
    {
        if (key != VK_ESCAPE || !g_ingameChatWindow)
            return 1;

        desktop->SubmitTimedEvent(g_ingameChatWindow, kDismissChat, 0, 0, 0);
        return 0;
    }

    PlatformWindow* source = reinterpret_cast<PlatformWindow*>(event->source);
    if (!source || source->eventSourceKind != kTextInputSource)
        return 1;

    CUITextW* editor = FindFocusedTextEditor(source);
    if (!editor)
        return 1;

    wchar_t text[kClipboardCapacity];
    unsigned short* selectionText = reinterpret_cast<unsigned short*>(text);
    if (action == ClipboardAction::SelectAll)
    {
        editor->SelectAll();
    }
    else if (action == ClipboardAction::Paste)
    {
        GetClipboardText(text, kClipboardCapacity);
        editor->InsertText(selectionText);
    }
    else
    {
        if (action == ClipboardAction::Copy)
            editor->CopySelection(selectionText, kClipboardCapacity);
        else
            editor->CutSelection(selectionText, kClipboardCapacity);

        SetClipboardText(text);
    }
    return 1;
}

void InitializeApplicationPlatform()
{
    g_eventDispatcher = new PlatformEventQueue(0x400, 10);
    g_keyboardInput = CreateNativeWindowPlatform(reinterpret_cast<unsigned int>(g_eventDispatcher));
    g_keyboardInput->ExportEmbeddedBinaryResource(kBinaryResourceExportProperty, reinterpret_cast<const char*>(1));

    stl::string command = GetCommandLineA();
    const bool quoted = command[0] == '"';
    const char delimiter = quoted ? '"' : ' ';
    stl::string executable;
    for (unsigned int position = quoted ? 1 : 0;
         position < command.size() && command[position] != delimiter; ++position)
    {
        executable += command[position];
    }

    const char* basename = strrchr(executable.c_str(), '\\');
    basename = basename ? basename + 1 : executable.c_str();
    char name[264];
    strcpy(name, basename);
    if (char* extension = strrchr(name, '.'))
        *extension = '\0';

    g_applicationWindowInterface = static_cast<PlatformWindow*>(g_keyboardInput->Clone());
    g_applicationWindowInterface->SetText(name);
    SetApplicationWindowStyle(g_applicationWindowInterface);
    g_applicationWindowInterface->fullscreen = 1;
}

int DescribeFontPropertyWithFixedRequestLimit(int request, const CObject* context, int* value, short* flags)
{
    if (request == kFontRequestLimitProperty)
    {
        *value = kFontRequestLimit;
        *flags = 0;
        return 1;
    }
    return DescribeFontResourceProperty(request, context, value, flags);
}

void CleanLogDirectory()
{
    DialogFileSearch entry;
    for (const char* error = g_findFirst(&entry, "logs"); !error; error = g_findNext(&entry))
    {
        if (entry.attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY))
            continue;

        const unsigned int nameLength = strlen(entry.filename);
        const unsigned int suffixLength = strlen(".log.xml");
        if (nameLength >= suffixLength && _stricmp(entry.filename + nameLength - suffixLength, ".log.xml") == 0)
            continue;

        char path[1024];
        strcpy(path, "logs");
        strcat(path, kDirectorySlashSuffix);
        strcat(path, entry.filename);
        g_deleteFile(path);
    }
}

void LoadDirectoryPackArchives(const char* directory, ValueList* destination, const char* prefix)
{
    DialogFileSearch search;
    if (g_findFirst(&search, directory))
        return;

    stl::vector<stl::string> paths;
    char path[520];
    char foldedPrefix[520];
    if (prefix)
    {
        strcpy(foldedPrefix, prefix);
        _strlwr(foldedPrefix);
    }

    do
    {
        const unsigned int nameLength = strlen(search.filename);
        const unsigned int suffixLength = strlen(".pak");
        if (nameLength <= suffixLength ||
            _stricmp(search.filename + nameLength - suffixLength, ".pak") != 0)
            continue;

        if (prefix)
        {
            strcpy(path, search.filename);
            _strlwr(path);
            if (strncmp(path, foldedPrefix, strlen(prefix)) != 0)
                continue;
        }

        strcpy(path, directory);
        strcat(path, search.filename);
        paths.push_back(stl::string(path));
    }
    while (!g_findNext(&search));

    stl::sort(paths.begin(), paths.end());
    stl::reverse(paths.begin(), paths.end());
    for (const stl::string& archivePath : paths)
    {
        CPackFS* archive = new CPackFS();
        strcpy(path, archivePath.c_str());
        CFile* file = g_openFile(path, kArchiveOpenFlags, nullptr);
        if (!file)
            continue;

        archive->LoadArchive(file);
        destination->Append(reinterpret_cast<unsigned int>(archive));
    }

    const unsigned int pathCount = paths.size();
    paths.clear();
    for (unsigned int index = 0; index < pathCount; ++index)
        g_game->CVXBasicGame::VisitDirtyRegionMask();
}

void InitializeGameFileSystem()
{
    if (ReturnFalseForInitializationCheck())
    {
        g_showingBetaExpiryMessage = 1;
        ShowUtf8MessageBox("The Druid King", "This beta release has expired. Press OK to exit.", 0);
        g_showingBetaExpiryMessage = 0;
        exit(0);
    }

    stl::vector<stl::string> packs;
    char path[1024];
    char command[1024];
    for (const char* option = g_commandLine; *option; ++option)
    {
        if (*option != '-' || strlen(option) <= strlen("-packs="))
            continue;

        const unsigned int length = strlen(option) + 1;
        strncpy(command, option, length < sizeof(command) ? length : sizeof(command));
        _strlwr(command);
        if (strncmp("-packs=", command, strlen("-packs=")) != 0)
            continue;

        const char* start = command + strlen("-packs=");
        for (const char* cursor = start; *cursor; ++cursor)
        {
            if (*cursor != ';')
                continue;

            const unsigned int count = cursor - start;
            strncpy(path, start, count);
            path[count] = '\0';
            if (*path)
                packs.push_back(stl::string(path));
            start = cursor + 1;
        }
    }

    {
        IniFile settings(0x10, 0x80, g_memoryPointerPool, 0);
        settings.LoadFromFile("settings.ini");
        const char* language = reinterpret_cast<IniConfiguration*>(&settings)->GetString("Language", "Default");
        if (!language)
            language = "English";
        g_localizationMountState.SetLanguagePathAndReloadTranslations(language);
    }

    ValueList* providers = new ValueList(0);
    providers->Append(reinterpret_cast<unsigned int>(new NativeFileService()));
    for (const stl::string& pack : packs)
        LoadDirectoryPackArchives(pack.c_str(), providers, nullptr);

    LoadDirectoryPackArchives("Patches/", providers, nullptr);
    LoadDirectoryPackArchives("Local/", providers, g_localizationMountState.GetSelectedLanguage()->c_str());
    LoadDirectoryPackArchives("Packs/", providers, nullptr);

    delete UnregisterFileService(kEmptyTextLiteral);
    CompositeFileService* fileSystem = new CompositeFileService(providers, 1);
    RegisterFileService(kEmptyTextLiteral, fileSystem, 0);
    g_localizationMountState.SetLanguagePathAndReloadTranslations(
        g_localizationMountState.GetSelectedLanguage()->c_str());

    const unsigned int packCount = packs.size();
    packs.clear();
    for (unsigned int index = 0; index < packCount; ++index)
        g_game->CVXBasicGame::VisitDirtyRegionMask();
}

void InitializeGameRuntime()
{
    if (ReturnFalseForInitializationCheck())
        ExitWithBetaExpiryMessage();

    IniFile* configuration = new IniFile(kIniSectionBuckets, kIniEntryBuckets, g_memoryPointerPool, 0);
    g_gameplayConfiguration = configuration->GetConfiguration();
    if (configuration->LoadFromFile(kConstantsFilename) && GetApplicationLogger()->reportInvalidThread)
    {
        LogFormatted(GetApplicationLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetApplicationLogger(), "Can't open game Config file: %s",
            kConstantsFilename);
    }

    SaveCurrentDisplayMode();
    struct
    {
        unsigned short currentWidth;
        unsigned short desiredHeight;
        unsigned short currentHeight;
        unsigned short currentPixelFormat;
        HWND nativeWindow;
        RECT windowBounds;
    } display;
    g_keyboardInput->GetDisplayModeDimensionsAndPixelFormat(g_keyboardInput->GetCurrentDisplayMode(),
        &display.currentWidth, &display.currentHeight, &display.currentPixelFormat);
    g_originalDisplayMode = g_keyboardInput->GetCurrentDisplayMode();

    unsigned short desiredWidth;
    GetSelectedResolution(&desiredWidth, &display.desiredHeight);
    if (desiredWidth != kDesktopResolution
        && (display.currentWidth != desiredWidth || display.currentHeight != display.desiredHeight
            || display.currentPixelFormat != kDisplayPixelFormat16Bit))
    {
        ConfigureDisplayViewport(!g_splashEnabled, static_cast<short>(desiredWidth),
            static_cast<short>(display.desiredHeight));
    }

    GameDesktop* desktop = new GameDesktop(static_cast<OSWindow*>(g_applicationWindowInterface));
    g_uiRootWindow = desktop;
    desktop->InvalidateRect(desktop->bounds, desktop, 0);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    g_applicationWindowInterface->Show();

    g_applicationWindowInterface->GetProperty(kNativeWindowHandleProperty, &display.nativeWindow);
    GetWindowRect(display.nativeWindow, &display.windowBounds);
    ClipCursor(&display.windowBounds);
    g_applicationWindowInterface->SetProperty(kWindowPropertyWithStartupValue,
        reinterpret_cast<void*>(kStartupWindowPropertyValue));
    g_keyboardInput->ProcessEvents();

    g_cursorManager = new CursorManager;
    g_cursorManager->LoadCursors("data/cursors.xml");
    g_soundManager = new GameSoundManager;
    RegisterEventHandler(HandleApplicationEvent);
    RegisterEventHandler(PlayUiClickSound);
    ApplySoundOptions(&g_options);
    InitializeRLEImageSystem();

    if (ReturnFalseForInitializationCheck())
        ExitWithBetaExpiryMessage();

    InitializeBlendTableCache();
    g_resourceManager->AcquireResource(kFontResourceType, "fonts/Tahoma16b.apf", &g_statusFont, -1);
    InitializeGameSubsystems();
}

// Compiler gap: not proven equal to the original (different: 191 of 269 trials agree. First difference: call #5 to 006f3810: stack argument 3 is 0x4 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void ShutdownApplicationSubsystems(const char* configFilename)
{
    ShutdownGameSubsystems();
    if (g_gameplayConfiguration)
    {
        delete g_gameplayConfiguration->GetFile();
    }
    g_resourceManager->ReleaseResource(kFontResourceType, &g_statusFont);
    delete g_soundManager;
    delete g_cursorManager;
    PurgeUnusedSharedBitmaps();
    delete g_uiRootWindow;
    delete g_gameLocalization;
    delete g_localAdventureLocalization;
    ReleaseRLEImageCaches();
    DestroyBlendTableCache();
    if (g_originalDisplayMode != kNoDisplayMode)
    {
        g_keyboardInput->ApplyEnumeratedDisplayMode(g_originalDisplayMode);
    }
    ClipCursor(nullptr);

    IniFile configuration(kIniSectionBuckets, kIniEntryBuckets, g_memoryPointerPool, 0);
    configuration.LoadFromFile(configFilename);
    UnregisterFileServicesFromIniSection(configuration.GetConfiguration(), "mount");
    delete UnregisterFileService(kEmptyTextLiteral);
    RegisterFileService(kEmptyTextLiteral, new NativeFileService, 0);
}

unsigned int ConfigureDisplayViewport(int switchMode, int width, int height)
{
    unsigned int previousMode = g_keyboardInput->GetCurrentDisplayMode();
    if (switchMode && SetDisplayResolution(width, height))
    {
        char message[1024];
        char title[1024];
        if (g_gameLocalization)
        {
            TranslateFormat(g_gameLocalization, message,
                "Cannot switch to %d1 x %d2 video mode with 65536 colors. Try setting your Windows desktop "
                "resolution to this mode and launch the application again.",
                width, height);
            TranslateFormat(g_gameLocalization, title, "Video Mode Unavailable");
        }
        else
        {
            sprintf(message,
                "Cannot switch to %d x %d video mode with 65536 colors. Try setting your Windows desktop "
                "resolution to this mode and launch the application again.",
                width, height);
            sprintf(title, "Video Mode Unavailable");
        }
        return ShowUtf8MessageBox(title, message, 0) | kNoDisplayMode;
    }

    g_mapInputLeft = 0;
    g_mapInputTop = 0;
    g_mapInputRight = width - 1;
    g_mapInputBottom = height - 1;

    DisplayModeInfo screen;
    g_keyboardInput->GetDisplayModeDimensionsAndPixelFormat(
        g_keyboardInput->GetCurrentDisplayMode(), &screen.width, &screen.height, &screen.pixelFormat);
    g_displayWidth = static_cast<short>(screen.width);
    g_displayHeight = static_cast<short>(screen.height);
    if (g_mapInputRight - g_mapInputLeft + 1 > g_displayWidth)
        g_mapInputRight = g_displayWidth - 1;
    if (g_mapInputBottom - g_mapInputTop + 1 > g_displayHeight)
        g_mapInputBottom = g_displayHeight - 1;

    g_viewportOffsetX = (g_displayWidth - g_mapInputRight + g_mapInputLeft - 1) / 2;
    g_viewportOffsetY = (g_mapInputTop - g_mapInputBottom + g_displayHeight - 1) / 2;

    Rect16 clip;
    clip.left = -1;
    clip.top = -1;
    clip.right = static_cast<short>(g_mapInputRight - g_mapInputLeft - 1);
    clip.bottom = static_cast<short>(g_mapInputBottom - g_mapInputTop - 1);
    g_applicationWindowInterface->SetBounds(&clip, 1);
    if (!g_applicationWindowInterface->backingBitmap)
        g_applicationWindowInterface->ConfigureBackingBitmap(kDisplayPixelFormat16Bit);

    return switchMode ? previousMode : kNoDisplayMode;
}

int LoadApplicationConfiguration(const char* configFilename)
{
    IniFile configuration(kIniSectionBuckets, kIniEntryBuckets, g_memoryPointerPool, 0);
    const char* error = configuration.LoadFromFile(configFilename);
    if (error)
    {
        ShowUtf8MessageBox("Fatal Error", "Error reading Config.ini file", 0);
        return reinterpret_cast<int>(error);
    }

    IniConfiguration& options = *configuration.GetConfiguration();
    InitializeGameFileSystem();
    RegisterFileServicesFromIniSection(&options, "mount");
    options.ReadInteger("system-enlight", "NoSplash", &g_splashEnabled);
    g_splashEnabled = !g_splashEnabled;
    options.ReadInteger("system-enlight", "DisableExceptionHandler", &g_exceptionHandlerDisabled);
    options.ReadInteger("system-enlight", "FormationLog", &g_heroLoggingEnabled);
    options.ReadInteger("system-enlight", "VisibleDestLocks", &g_visibleDestinationLocks);
    options.ReadInteger("system-enlight", "NewPF", &g_pathfinderMode);
    options.ReadString("system-enlight", "ScriptCompileStats", g_scriptCompileStatsFilename, kConfigurationPathCapacity);
    options.ReadString("profile", "File", g_profileOutputFilename, kConfigurationPathCapacity);
    options.ReadString("profile", "ProfileScript", g_profileScript, kConfigurationPathCapacity);
    options.ReadString("system-enlight", "RequiredFile", g_cdRomRelativeFilePath, kConfigurationPathCapacity);
    options.ReadInteger("system-enlight", "MainMenu", &g_mainMenuEnabled);
    options.ReadInteger("system-enlight", "DebugKeys", &g_debugKeysEnabled);
    options.ReadInteger("system-enlight", "Console", &g_consoleEnabled);
    options.ReadString("system-enlight", "MultiplayerMap", g_multiplayerMap, -1);
    options.ReadString("system-enlight", "SinglepalyerMap", g_singleplayerMap, -1);
    options.ReadInteger("system-enlight", "InvalidTerrains", &g_invalidTerrainsOption);
    options.ReadInteger("system-enlight", "RestartOnEndGame", &g_restartOnEndGame);
    options.ReadInteger("system-enlight", "GameSpyButton", &g_gameSpyButtonEnabled);
    options.ReadInteger("system-enlight", "GameSpyInGame", &g_gameSpyInGameEnabled);
    options.ReadString("system-enlight", "Publisher", g_publisher, kPublisherCapacity);
    options.ReadInteger("system-enlight", "DisableHelp", &g_helpDisabled);

    if (options.FindSection("profile"))
    {
        if (_stricmp(options.GetString("profile", "Start"), "smart") == 0)
        {
            g_automaticProfilingActive = 0;
            g_automaticProfilingEnabled = 1;
            ReadUnsignedConfiguration(options, "profile", "FrameTimeTriggerOn", g_profilingTriggerFrameTime);
            ReadUnsignedConfiguration(options, "profile", "FrameTimeTriggerOff", g_profilingFrameTimeLimit);
            ReadUnsignedConfiguration(options, "profile", "FrameTimeTriggerOffStreak", g_profilingCompletionFrameCount);
            if (!g_profilingCompletionFrameCount || !g_profilingFrameTimeLimit || !g_profilingTriggerFrameTime)
            {
                options.ReadInteger("profile", "Start", &g_automaticProfilingActive);
                g_automaticProfilingEnabled = 0;
            }
        }
        else
        {
            options.ReadInteger("profile", "Start", &g_automaticProfilingActive);
        }
    }
    else
    {
        g_automaticProfilingEnabled = 0;
        g_automaticProfilingActive = 0;
    }

    g_aiEnabled = 0;
    ReadUnsignedConfiguration(options, "system-enlight", "AIEnabled", g_aiEnabled);
    const unsigned int configurationArgument = reinterpret_cast<unsigned int>(configFilename);
    unsigned short displayWidth;
    unsigned short displayHeight = static_cast<unsigned short>(configurationArgument);
    unsigned short pixelFormat;
    g_keyboardInput->GetDisplayModeDimensionsAndPixelFormat(
        g_keyboardInput->GetCurrentDisplayMode(), &displayWidth, &displayHeight, &pixelFormat);
    g_originalDisplayMode = static_cast<unsigned short>(
        ConfigureDisplayViewport(0, static_cast<short>(displayWidth), static_cast<short>(displayHeight)));

    const char* logFilename = options.GetString("system-enlight", "LogFile");
    if (logFilename)
    {
        if (!g_logger)
        {
            g_logger = new Logger;
        }
        g_logger->OpenFile(logFilename);
    }

    const char* playerName = options.GetString("system-enlight", "DefaultPlayerName");
    if (playerName)
    {
        g_nonameString = playerName;
    }
    if (options.GetString("system-enlight", "GlobalLogPath"))
    {
        g_globalLogPath = options.GetString("system-enlight", "GlobalLogPath");
    }
    if (options.GetString("Network", "GameSpySvc"))
    {
        g_gameSpyServiceName = options.GetString("Network", "GameSpySvc");
    }
    if (options.GetString("system-enlight", "BatchRunLogPath"))
    {
        g_batchRunLogPath = options.GetString("system-enlight", "BatchRunLogPath");
    }

    // Retain the argument bits that partial display and option reads leave untouched.
    int clickSelectDebug = static_cast<int>((configurationArgument & kUpperWordMask) | displayHeight);
    if (!options.ReadInteger("system-enlight", "ClickSelectDebug", &clickSelectDebug))
    {
        g_clickSelectDebugEnabled = clickSelectDebug != 0;
    }
    else
    {
        g_clickSelectDebugEnabled = 0;
    }
    if (g_automaticProfilingActive)
    {
        g_profiler->Start();
    }
    return 0;
}

int HandleApplicationException(void* exceptionContext, const char* message)
{
    char screenshotPath[kPathBufferSize];
    char messageCopy[kMessageBufferSize];
    char profilePath[kPathBufferSize];
    char reportDirectory[kPathBufferSize];
    char logPath[kPathBufferSize];

    if (g_instanceMutex)
    {
        CloseHandle(g_instanceMutex);
        g_instanceMutex = nullptr;
    }
    __try
    {
        g_createDirectory(kDiagnosticDirectory, g_sessionOutputStem.c_str());
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    strncpy(messageCopy, message, kMessageBufferSize);
    messageCopy[kMessageBufferSize - 1] = '\0';
    strcpy(reportDirectory, kDiagnosticDirectory);
    strcat(reportDirectory, g_sessionOutputStem.c_str());
    strcat(reportDirectory, kDirectorySlashSuffix);
    strcpy(logPath, reportDirectory);
    strcat(logPath, "vx.log");
    strcpy(screenshotPath, reportDirectory);
    strcat(screenshotPath, "screen.bmp");
    strcpy(profilePath, g_profileOutputFilename);

    __try
    {
        unsigned int major = g_buildNumber >> 16;
        unsigned int minor = (g_buildNumber >> 8) & 0xff;
        unsigned int revision = g_buildNumber & 0xff;
        if (revision)
            AppendDiagnosticText("Build number %d.%02d.%02d\r\n", major, minor, revision);
        else
            AppendDiagnosticText("Build number %d.%02d\r\n", major, minor);

        if (g_game)
        {
            int gameTime = g_game->gameTime.gameTime;
            if (!g_editorMode)
            {
                AppendDiagnosticText("Game time: %d\r\n", gameTime);
                int remotePlayers = 0;
                if (g_multiplayerSynchronizer && g_multiplayerSynchronizer->networkSession)
                {
                    unsigned char peerMask = g_multiplayerSynchronizer->networkSession->enabledPeerMask;
                    for (unsigned int slot = 0; slot < kHumanPlayerSlots; ++slot)
                    {
                        if (peerMask & (1 << slot))
                            ++remotePlayers;
                    }
                }
                AppendDiagnosticText("Number of human players: %d\r\n", remotePlayers + 1);

                int syncHandles = 0;
                int asyncHandles = 0;
                for (unsigned int handle = 0; handle < kSyncHandleCount; ++handle)
                {
                    if (g_handlePointers[handle])
                        ++syncHandles;
                }
                for (unsigned int handle = kSyncHandleCount; handle < kHandleLimit; ++handle)
                {
                    if (g_handlePointers[handle])
                        ++asyncHandles;
                }
                AppendDiagnosticText("Sync handles %d, async handles %d\r\n", syncHandles, asyncHandles);
            }
            else
            {
                AppendDiagnosticText("Editor\r\n", gameTime);
            }
            AppendDiagnosticText("Adventure/scenario: %s\r\n", g_editableGameSettings->text);
            if (g_game->savedGameActionsEnabled)
                AppendDiagnosticText("Current map: %s\r\n", g_game->mapLoadParameters.name.c_str());
        }
        if (!g_loadGameFilename.empty())
        {
            AppendDiagnosticText("Last savegame loaded: %s\r\n", g_loadGameFilename.c_str());
            AppendDiagnosticText("Last savegame loaded version: %d\r\n", g_persistenceVersion);
            AppendDiagnosticText("Savegame version of this build: %d\r\n", g_currentPersistenceVersion);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    __try { LogSystemInformation(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { LogExceptionInformation(exceptionContext, messageCopy); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { DumpScriptExecutionHistory(kScriptHistoryEntries); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try
    {
        if (g_environment)
            DumpScriptEnvironment();
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try
    {
        if (g_world && g_world->sequenceManager)
            DumpSequenceStatus();
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { SaveReportText(logPath); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { SaveScreenshotPreview(screenshotPath); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { CopyFileToDebugDirectory(logPath); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { ResetDiagnosticText(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try
    {
        g_profiler->Stop();
        ShutdownProfiler(profilePath);
        CopyFileToDebugDirectory(profilePath);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}

    if (g_originalDisplayMode != kNoDisplayMode)
        g_keyboardInput->ApplyEnumeratedDisplayMode(g_originalDisplayMode);
    if (g_exceptionHandlerDisabled)
        return 0;
    exit(-1);
}

void RegisterGameInstallation()
{
    stl::string command = GetCommandLineA();
    stl::string::size_type pathBegin = 0;
    char delimiter = ' ';
    if (command[0] == '"')
    {
        pathBegin = 1;
        delimiter = '"';
    }

    stl::string::size_type pathEnd = command.find(delimiter, pathBegin);
    stl::string executablePath = command.substr(pathBegin, pathEnd - pathBegin);

    int demo;
    g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &demo);
    const char* subkey = demo
        ? "SOFTWARE\\Haemimont Games\\The Punic Wars demo"
        : "SOFTWARE\\Haemimont Games\\The Punic Wars";

    HKEY key;
    RegCreateKeyA(HKEY_LOCAL_MACHINE, subkey, &key);
    RegSetValueExA(key, "InstallPath", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(executablePath.c_str()), static_cast<DWORD>(executablePath.size()));
    RegSetValueExA(key, "Version", 0, REG_DWORD,
        reinterpret_cast<const BYTE*>(&g_buildNumber), sizeof(g_buildNumber));
    RegCloseKey(key);
}

void LocalizeNonameString()
{
    if (g_nonameString != "noname" && g_nonameString != "Noname")
        return;

    g_nonameString = g_gameLocalization->TranslateNoteText("noname", kEmptyTextLiteral);
}

unsigned int RunApplication()
{
    g_instanceMutexName = "The Punic Wars";
    if (CheckForExistingInstance())
    {
        RestoreTerminalWindow();
        exit(0);
    }

    InitializeApplicationPlatform();
    InitializeFileServiceRegistry(kFileServiceCapacity);
    RegisterNativeFileService();
    InstallCompressedFileOpenHook();
    g_resourceManager = new CRLCache(new TaggedPointerPool(g_resourceManager),
                                    kInitialCacheEntries, kResourceCacheLimit, DescribeFontResourceProperty);
    g_resourceManager->describeResource = DescribeFontPropertyWithFixedRequestLimit;
    InitializeDragDrop(g_eventDispatcher);
    InitializeSockets(kSocketContext);
    CleanLogDirectory();
    GetLogger();
    g_scopeStack = new PrefixedTextBuffer(kScopeBufferCapacity);
    InitializeProfiler();

    char timestamp[40];
    _strtime(timestamp);
    for (char* character = timestamp; *character; ++character)
    {
        if (*character == ':')
            *character = '-';
    }
    AppendDebugOutputPathComponent(stl::string(timestamp));
    g_mapFilePath = ".\\rtc1.map";

    if (_strnicmp(g_commandLine, "-memorymap", 10) == 0)
    {
        BuildRLEMemoryMap();
    }
    else
    {
        LaunchOptions* options = ParseLaunchOptions(g_commandLine);
        if (options->launchMode == kEditorLaunch)
            g_editorMode = 1;
        g_options.Load();
        int configurationError = LoadApplicationConfiguration("Config.ini");
        if (configurationError)
            return 0;
        InitializeGameRuntime();
        StartUpdateCheckThread();
        LocalizeNonameString();
        RegisterGameInstallation();

        if (options->launchMode == kDirectMultiplayerLaunch && !options->playerName.empty())
            LoadOrCreateProfile(&g_currentProfile, options->playerName.c_str());
        else
            LoadOrCreateDefaultProfile(&g_currentProfile, g_nonameString.c_str());

        if (g_splashEnabled && !g_editorMode && options->launchMode != kDirectMultiplayerLaunch)
        {
            ConfigureDisplayViewport(1, 640, 480);
            ShowSplash("CurrentLang/splash.ini", "start");
            unsigned short width;
            unsigned short height;
            GetSelectedResolution(&width, &height);
            if (width == kNoDisplayMode ||
                static_cast<unsigned short>(ConfigureDisplayViewport(1, width, height)) == kNoDisplayMode)
            {
                ConfigureDisplayViewport(1, 1024, 768);
            }
        }

        bool runGame = CheckGameDisc();
        if (runGame)
        {
            if (stricmp(g_commandLine, "-test") == 0)
                RunDefaultGame();
            else
                RunMenuGameSessions(*options);

            delete options;
            delete g_currentProfile;
            g_currentProfile = nullptr;

            int demo;
            g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &demo);
            if (demo)
            {
                ShowModalDialog("CurrentLang/endsplash1.ini");
                ShowModalDialog("CurrentLang/endsplash2.ini");
            }
            if (g_splashEnabled)
                ShowSplash("CurrentLang/splash.ini", "end");
        }
        StopUpdateCheckThread();
        ShutdownApplicationSubsystems("Config.ini");
    }

    g_profiler->Stop();
    ShutdownProfiler(g_profileOutputFilename);
    CopyFileToDebugDirectory(g_profileOutputFilename);
    delete g_scopeStack;
    delete g_logger;
    g_logger = nullptr;
    PollGlobalSocketShellEvents();
    PollGlobalSocketShellEvents();
    ShutdownSockets();
    ShutdownDragDrop();

    CRL* provider = g_resourceManager->resourceProvider;
    delete g_resourceManager;
    g_resourceManager = nullptr;
    delete provider;

    RestoreFileOpenHook();
    UnregisterNativeFileService();
    ShutdownFileServiceRegistry();
    g_keyboardInput->ShowSystemCursor();
    delete g_keyboardInput;
    delete g_eventDispatcher;
    UpdateEmptyPackCreationTimes();
    return 0;
}

void UpdateAutomaticProfiling()
{
    if (!(g_automaticProfilingInitializationBits & kProfilingClockInitialized))
    {
        g_automaticProfilingInitializationBits |= kProfilingClockInitialized;
        g_previousProfilingUpdateTime = g_keyboardInput->GetEventStamp();
    }
    if (g_exitAtSaveStateTransfer)
        exit(0);

    unsigned int now = g_keyboardInput->GetEventStamp();
    unsigned int elapsed = now - g_previousProfilingUpdateTime;
    if (g_automaticProfilingEnabled)
    {
        if (g_automaticProfilingActive)
        {
            if (elapsed >= g_profilingFrameTimeLimit)
            {
                g_previousProfilingUpdateTime = now;
                g_profilingConsecutiveFrameCount = 0;
                return;
            }
            if (++g_profilingConsecutiveFrameCount == g_profilingCompletionFrameCount)
            {
                g_profilingConsecutiveFrameCount = 0;
                g_profiler->Stop();
                g_previousProfilingUpdateTime = now;
                g_automaticProfilingActive = 0;
                return;
            }
        }
        else if (elapsed > g_profilingTriggerFrameTime)
        {
            g_profiler->Start();
            g_automaticProfilingActive = 1;
        }
    }
    g_previousProfilingUpdateTime = now;
}

__declspec(noinline) void AppendDebugOutputPathComponent(stl::string component)
{
    if (!g_sessionOutputStem.empty())
        g_sessionOutputStem += "-";
    g_sessionOutputStem += component;
}

// Compiler gap: not proven equal to the original (different: 86 of 87 trials agree. First difference: original: exit ; rebuilt: fault Unhandled CPU exception (UC_ERR_EXCEPTION) (after 2 calls)). The game runs the original machine code for this function.
void CopyFileToDebugDirectory(const char* filename)
{
    if (g_globalLogPath.empty())
    {
        return;
    }

    const stl::string sourcePath(filename);
    const unsigned int basenameOffset = sourcePath.rfind('/') + 1;
    if (basenameOffset > sourcePath.size())
    {
        abort();
    }
    stl::string debugSuffix("DEBUG");
    debugSuffix = "";
    const stl::string destinationPath =
        g_globalLogPath + g_sessionOutputStem + debugSuffix + sourcePath.substr(basenameOffset);

    FileCopy copy(destinationPath.c_str(), sourcePath.c_str(), kDebugCopyBufferSize, nullptr, 1);
    while (copy.CopyNextChunk())
    {
    }
}
