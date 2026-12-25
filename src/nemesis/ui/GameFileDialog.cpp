#include "ui/GameFileDialog.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "editor/SettlementProperties.h"
#include "engine/ScriptCompiler.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/ScriptAI.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/ConfirmDialog.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MapViewportWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "world/PackedByteGrid.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const char* DescribeFileError(const char* error)
{
    if (error == g_errorOutOfMemory)
    {
        return "Not enough memory to complete the operation.";
    }
    if (error == g_errorReadFailed)
    {
        return "Generic read failure.";
    }
    if (error == g_errorWriteFailed)
    {
        return "Generic write failure.";
    }
    if (error == g_errorReadPastEnd)
    {
        return "Operation passed the end of file.";
    }
    if (error == g_badOpenModeError)
    {
        return "Bad open mode.";
    }
    if (error == g_errorSetEndOfFileFailed)
    {
        return "Cannot truncate file.";
    }
    if (error == g_errorTooManyOpenFiles)
    {
        return "Too many open files.";
    }
    if (error == g_errorNotDosDisk)
    {
        return "Bad volume.";
    }
    if (error == g_errorUnsupportedFileProperty)
    {
        return "Unknown PID.";
    }
    if (error == g_errorSharingViolation)
    {
        return "File sharing error.";
    }
    if (error == g_errorFlushFailed)
    {
        return "Cannot flush file.";
    }
    if (error == g_errorNoMoreFiles)
    {
        return "No more files.";
    }
    if (error == g_errorDeviceNotReady)
    {
        return "Not ready.";
    }
    if (error == g_errorSeekFailed)
    {
        return "Seek fail. This may be caused by a corrupt savegame file.";
    }
    if (error == g_fileNotFoundError)
    {
        return "The specified file cannot be found. Check the spelling.";
    }
    if (error == g_invalidGridMagicError)
    {
        return "Bad file format. This may be caused by a corrupt savegame file.";
    }
    if (error == g_fileOpenError)
    {
        return "Cannot open file. This may be caused by a corrupt savegame file.";
    }
    if (error == g_errorPathNotFound)
    {
        return "The specified path cannot be found. Check the spelling.";
    }
    if (error == g_errorAccessDenied)
    {
        return "Access to this file was denied.";
    }
    if (error == g_errorFileExists)
    {
        return "A file with the same name already exists and cannot be overwritten.";
    }
    if (error == g_errorInvalidDrive)
    {
        return "The specified disk volume cannot be found.";
    }
    if (error == g_readOnlyError)
    {
        return "The file is write protected and cannot be overwritten.";
    }
    if (error == g_errorDiskFull)
    {
        return "The specified disk is full. Free more space and try again.";
    }
    if (error == g_errorAlreadyExists)
    {
        return "A file with the specified name already exists.";
    }
    if (error == g_invalidCompressionArgumentError)
    {
        return "The specified file name and/or path is invalid.";
    }
    return nullptr;
}

constexpr int kFileListControlId = 0x1015;

enum GameFileKind
{
    kAdvFiles = 1,
    kScenarioFiles = 2,
    kDemoFiles = 3
};

constexpr unsigned short kItemTextStateFlag = 1;
constexpr int kSelectedTextState = 2;
constexpr int kHoveredTextState = 1;
constexpr int kFlaggedTextState = 4;
constexpr int kTimestampSpacing = 5;
constexpr unsigned int kNoItemBackground = static_cast<unsigned int>(-1);
constexpr int kTransparentTextBackground = -1;

stl::string GameFileExtension(int fileKind)
{
    stl::string extension;
    switch (fileKind)
    {
    case kAdvFiles:
        extension = "adv";
        break;
    case kScenarioFiles:
        extension = "snr";
        break;
    case kDemoFiles:
        extension = "dmo";
        break;
    default:
        extension = "xxx";
        break;
    }
    return stl::string(extension);
}

struct WideTextBuffer
{
    explicit WideTextBuffer(unsigned int byteCount) : text(new unsigned short[byteCount / sizeof(unsigned short)])
    {
    }

    ~WideTextBuffer()
    {
        if (text)
        {
            delete[] text;
        }
    }

    unsigned short* text;
};

enum
{
    fileListId = 0x1015,
    deleteFileCommand = 0x1002,
    cancelFileCommand = 0x1003,
    fileActivatedNotification = 0x0e,
    confirmationNotification = 0x02dfbdfd,
    dialogCommandNotification = 0x12345604,
    disabledWindowFlag = 2,
    noBackgroundColor = -1,
    timestampTextGap = 5,
    fileDialogPositionArgument = 0x1007f,
    fileDialogTextControlId = 0x75ee,
    fileDialogTextParentId = 0x75ef,
    fileDialogFlagArgument = 0x400,
    dialogFlagClearMask = 1,
    firstControllerRefreshMode = 2,
    lastControllerRefreshMode = 3
};

enum
{
    FileListControlId = 0x1015,
    PreviewAnchorControlId = 0x1007,
    PreviewInset = 2,
    PreviewWidth = 200,
    PreviewHeight = 150,
    PreviewControlFlags = 2
};

const char* FileExtensionForKind(int fileKind)
{
    switch (fileKind)
    {
    case 1: return "adv";
    case 2: return "snr";
    case 3: return "dmo";
    default: return "xxx";
    }
}

enum
{
    kFileListId = 0x1015,
    kAdventureFileKind = 1,
    kScenarioFileKind = 2,
    kReplayFileKind = 3
};

const char kFileNameEndMark = '|';

stl::string BuildFileExtension(int fileKind)
{
    stl::string extension;
    switch (fileKind)
    {
    case kAdventureFileKind: extension = kAdventureExtension; break;
    case kScenarioFileKind: extension = kScenarioExtension; break;
    case kReplayFileKind: extension = kReplayExtension; break;
    default: extension = kUnknownKindExtension; break;
    }
    return stl::string(extension);
}
}

// Compiler gap: not proven equal to the original (different: 102 of 180 trials agree. First difference: memory at 0x1001e600: original leaves 0x10022300, rebuilt leaves 0x10026400). The game runs the original machine code for this function.
void ShowFileError(const char* error)
{
    stl::string message;
    if (!error)
    {
        return;
    }
    const char* description = DescribeFileError(error);
    if (description)
    {
        message = description;
    }
    else
    {
        const stl::string prefix("Error (");
        const stl::string joined = prefix + error;
        message.reserve(joined.size() + 2);
        message.assign(joined);
        message.append(").");
    }
    RunModalTextDialog(g_keyboardInput, "MenuIni/TransErr.ini",
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(message, "")),
        0, nullptr, nullptr, nullptr);
}

void DrawGameFileListItem(CUISList* list, int index, void* renderer, void* bounds)
{
    const ListEntry& entry = list->items[index];
    char* text = entry.text;
    int state = 0;
    if (list->selectedIndex == index)
    {
        state += kSelectedTextState;
    }
    if (list->hoveredIndex == index)
    {
        state += kHoveredTextState;
    }
    if (entry.flags & kItemTextStateFlag)
    {
        state += kFlaggedTextState;
    }

    if (list->textBackgroundColors[state] != kNoItemBackground)
    {
        static_cast<CDC*>(renderer)->FillRect(bounds, list->textBackgroundColors[state]);
    }

    CFont* font = list->font;
    const int length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
    const unsigned int bufferBytes = static_cast<unsigned int>(length) * sizeof(unsigned short)
        + sizeof(unsigned short);
    WideTextBuffer wideText(bufferBytes);
    DecodeUtf8ToUcs2(wideText.text, length, reinterpret_cast<const unsigned char*>(entry.text), length);
    wideText.text[length] = 0;

    const Rect16& rectangle = *static_cast<const Rect16*>(bounds);
    Point16 topLeft = {rectangle.left, rectangle.top};
    Point16 bottomRight = {rectangle.right, rectangle.bottom};
    if (!FindStringCharacter(text, '|'))
    {
        DrawAndMeasureWideText(topLeft, bottomRight, nullptr, font, wideText.text, length, renderer,
            list->textColors[state], kTransparentTextBackground, false, false, false, false);
        return;
    }

    int filenameLength = 0;
    int timestampLength = 0;
    char* cursor = text;
    for (; *cursor && *cursor != '|'; ++filenameLength)
    {
        cursor = AdvanceUtf8Characters(cursor, 1);
    }
    ++cursor;
    for (; *cursor; ++timestampLength)
    {
        cursor = AdvanceUtf8Characters(cursor, 1);
    }

    Point16 extent;
    DrawAndMeasureWideText(topLeft, bottomRight, &extent, font, wideText.text + filenameLength + 1,
        timestampLength, renderer, list->textColors[state], kTransparentTextBackground, false, true, false, false);
    bottomRight.x = static_cast<short>(bottomRight.x - kTimestampSpacing - extent.x);
    DrawAndMeasureWideText(topLeft, bottomRight, &extent, font, wideText.text, filenameLength,
        renderer, list->textColors[state], kTransparentTextBackground, false, false, false, false);
}

void MeasureGameFileListItem(CUISList* list, int unused, Point16* size)
{
    ListFontMetrics metrics;
    list->font->GetListMetrics(&metrics);
    double height = static_cast<double>(metrics.extraHeight) + metrics.height;
    short width = static_cast<short>(list->bounds[2] - list->bounds[0] + 1);
    list->itemWidth = width;
    size->x = width;
    size->y = static_cast<short>(static_cast<__int64>(height));
}

void AppendEnumeratedFileAndReleaseResource(SListItem item)
{
    if (g_fileListPopulationTarget)
    {
        g_fileListPopulationTarget->InsertItem(item.text, nullptr, 0, 0, -1, 1);
    }
    if (item.modificationTime)
    {
        delete item.modificationTime;
    }
}

GameFileDialog::GameFileDialog(unsigned int resource, stl::string directory, int fileKind, int mode)
    : InterfaceDialog(g_uiRootWindow), directory(directory + kDirectorySlashSuffix), fileKind(fileKind),
      mode(mode), previewImage(nullptr), previewControl(nullptr)
{
    if (g_game && !IsMultiplayerSession())
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
        ++g_gameSuspensionCount;
    }

    InterfaceDialog::LoadFromFile(reinterpret_cast<const char*>(resource), nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    PositionNamedControlsBesideDialogText(this, fileDialogPositionArgument,
        fileDialogTextControlId, fileDialogTextParentId);
    ModifyFlags(fileDialogFlagArgument, 0, dialogFlagClearMask);
    InterfaceDialog::Initialize();

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(fileListId, g_cUISListClassName));
    list->destroyItemCallback = ReleaseAllocatedValue;
    list->drawRowCallback = DrawGameFileListItem;
    list->measureItemCallback = MeasureGameFileListItem;
}

GameFileDialog::~GameFileDialog()
{
    delete previewImage;
    previewImage = nullptr;
    delete previewControl;
    previewControl = nullptr;

    if (g_game && !IsMultiplayerSession())
    {
        if (--g_gameSuspensionCount == 0)
        {
            g_game->OnPlayerLeft(0);
        }
        else
        {
            g_game->Resume();
        }
    }
    if (mode >= firstControllerRefreshMode && mode <= lastControllerRefreshMode && g_userInput)
    {
        SubmitControllerStateEventUnlessSuppressed();
    }
    if (g_mapViewport)
    {
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(g_mapViewport);
    }
}

int GameFileDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    unsigned int senderId = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == fileActivatedNotification)
    {
        if (senderId == fileListId)
        {
            InvokeDialogActionAndReturnZero();
        }
    }
    else if (notification.notificationCode == confirmationNotification)
    {
        if (notification.firstParameter == 0 && notification.secondParameter == deleteFileCommand)
        {
            ShowFileError(static_cast<char*>(DeleteSelectedFile()));
        }
        ModifyFlags(disabledWindowFlag, 0, dialogFlagClearMask);
    }
    else if (notification.notificationCode == dialogCommandNotification)
    {
        if (notification.firstParameter == deleteFileCommand)
        {
            CVXUIConfirm* confirmation = new CVXUIConfirm(deleteFileCommand);
            confirmation->LoadMenu();
            const stl::string translated = g_gameLocalization->TranslateNoteText("Delete this saved game?", "");
            confirmation->ShowConfirmation(GetTranslatedStringData(translated), this);
            ModifyFlags(0, disabledWindowFlag, dialogFlagClearMask);
            confirmation->ModifyFlags(disabledWindowFlag, 0, dialogFlagClearMask);
        }
        else if (notification.firstParameter == cancelFileCommand)
        {
            Close(0);
            return 0;
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

void GameFileDialog::LoadMenu()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(kFileListControlId, g_cUISListClassName));
    if (!list)
    {
        return;
    }

    const int savedUpdateState = g_propertyDialogUpdateInProgress;
    g_propertyDialogUpdateInProgress = 1;

    char extensionText[32];
    char directoryText[2048];
    {
        const stl::string extension = GameFileExtension(fileKind);
        CopyString(extensionText, extension.c_str());
    }
    CopyString(directoryText, directory.c_str());
    list->RemoveItems(0, list->itemCount, 1);

    stl::vector<SListItem> files;
    DialogFileSearch search;
    SYSTEMTIME timestamp;
    for (const char* error = g_findFirst(&search, directoryText); !error; error = g_findNext(&search))
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }

        const char* extensionStart = strrchr(search.filename, '.');
        if (!extensionStart || stricmp(extensionStart + 1, extensionText) != 0)
        {
            continue;
        }

        stl::string displayName(search.filename, extensionStart);
        const stl::string path = directory + search.filename;
        if (!GetNativeFileLocalLastWriteTime(path.c_str(), &timestamp))
        {
            char date[128];
            char time[128];
            char formattedTimestamp[256];
            unsigned short wideTimestamp[256];
            GetDateFormatA(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &timestamp, nullptr, date, 128);
            GetTimeFormatA(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &timestamp, nullptr, time, 128);
            sprintf(formattedTimestamp, "|%s (%s)", date, time);
            MultiByteToWideChar(CP_ACP, 0, formattedTimestamp, -1,
                reinterpret_cast<wchar_t*>(wideTimestamp), 256);
            EncodeUcs2ToUtf8(reinterpret_cast<unsigned char*>(formattedTimestamp), 256, wideTimestamp, -1);
            displayName += formattedTimestamp;
        }

        SListItem file;
        file.text = AllocateStringCopy(displayName.c_str());
        file.modificationTime = new SYSTEMTIME(timestamp);
        files.insert(files.begin(), file);
    }

    stl::sort(files.begin(), files.end(), CompareFileModificationTimesDescending);
    g_fileListPopulationTarget = list;
    for (const SListItem& file : files)
    {
        AppendEnumeratedFileAndReleaseResource(file);
    }

    g_propertyDialogUpdateInProgress = savedUpdateState;
    g_fileListPopulationTarget = nullptr;
}

const char* GameFileDialog::LoadSelectedFilePreview()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(FileListControlId, g_cUISListClassName));
    if (list->lastSelectedIndex >= list->itemCount)
    {
        delete previewImage;
        previewImage = nullptr;
        return nullptr;
    }

    char* text = list->items[list->lastSelectedIndex].text;
    char* separator = FindStringCharacter(text, '|');
    stl::string name = text;
    if (separator)
    {
        name.resize(separator - text);
    }
    name = directory + name + kDirectoryAndExtensionDot + FileExtensionForKind(fileKind) + ".bmp";

    const char* error;
    CBitmap* bitmap = LoadBitmapFromFile(name.c_str(), &error, 0);
    if (error)
    {
        delete bitmap;
        delete previewImage;
        previewImage = nullptr;
        return error;
    }
    if (!previewImage)
    {
        previewImage = new CBitmapImage();
    }
    previewImage->SetBitmap(bitmap, 1, 1, 1);
    return nullptr;
}

void GameFileDialog::RebuildPreviewControl()
{
    CWindow* previous = previewControl;
    const short* previousBounds = previous ? previous->bounds : bounds;
    Rect16 invalidBounds;
    invalidBounds.left = previousBounds[0];
    invalidBounds.top = previousBounds[1];
    invalidBounds.right = previousBounds[2];
    invalidBounds.bottom = previousBounds[3];

    if (previous)
    {
        delete previous;
        previewControl = nullptr;
    }
    if (previewImage)
    {
        CWindow* anchor = FindChildById(PreviewAnchorControlId);
        invalidBounds.left = static_cast<short>(anchor->bounds[0] + PreviewInset);
        invalidBounds.top = static_cast<short>(anchor->bounds[1] + PreviewInset);
        invalidBounds.right = static_cast<short>(invalidBounds.left + PreviewWidth - 1);
        invalidBounds.bottom = static_cast<short>(invalidBounds.top + PreviewHeight - 1);
        previewControl = new CUIImgButton(this, &invalidBounds, PreviewControlFlags, 0, 0);
        previewControl->ConfigureImageStateCodes(previewImage, "AAAAA");
        Initialize();
    }
    Invalidate(&invalidBounds, 1);
}

void* GameFileDialog::DeleteSelectedFile()
{
    CUISList* fileList = static_cast<CUISList*>(FindChildOfClass(kFileListId, g_cUISListClassName));
    if (!fileList || fileList->lastSelectedIndex >= fileList->itemCount)
    {
        return nullptr;
    }
    char* itemText = fileList->items[fileList->lastSelectedIndex].text;
    const char* nameEnd = FindStringCharacter(itemText, kFileNameEndMark);
    stl::string name(itemText);
    if (nameEnd)
    {
        name.resize(nameEnd - itemText);
    }
    stl::string path = directory + name + kDirectoryAndExtensionDot + BuildFileExtension(fileKind) + ".bmp";
    const char* error = g_deleteFile(path.c_str());
    if (error && error != g_iniKeyNotFoundError && error != g_fileNotFoundError)
    {
        return const_cast<char*>(error);
    }
    path = directory + name + kDirectoryAndExtensionDot + GetFileExtension();
    error = g_deleteFile(path.c_str());
    const unsigned int previousSelection = fileList->lastSelectedIndex;
    LoadMenu();
    if (fileList->itemCount)
    {
        fileList->SetItemSelected(stl::min(previousSelection, fileList->itemCount - 1), 1, 1, 1);
    }
    InvokeDialogActionAndReturnZero();
    return const_cast<char*>(error);
}

stl::string GameFileDialog::GetFileExtension()
{
    return BuildFileExtension(fileKind);
}

int GameFileDialog::InvokeDialogActionAndReturnZero()
{
    RebuildPreviewControl();
    return 0;
}

bool __stdcall CompareFileModificationTimesDescending(SListItem first, SListItem second)
{
    const SYSTEMTIME* left = first.modificationTime;
    const SYSTEMTIME* right = second.modificationTime;
    if (!left || !right)
    {
        return !left && right;
    }
    if (left->wYear != right->wYear) return left->wYear > right->wYear;
    if (left->wMonth != right->wMonth) return left->wMonth > right->wMonth;
    if (left->wDay != right->wDay) return left->wDay > right->wDay;
    if (left->wHour != right->wHour) return left->wHour > right->wHour;
    if (left->wMinute != right->wMinute) return left->wMinute > right->wMinute;
    return left->wSecond > right->wSecond;
}

SpecialDisplayMapEntry::SpecialDisplayMapEntry(const SpecialDisplayMapEntry& source)
    : key(source.key),
      imageResource(source.imageResource),
      textKey(source.textKey),
      helpTopic(source.helpTopic),
      firstConfiguredValue(source.firstConfiguredValue),
      secondConfiguredValue(source.secondConfiguredValue)
{
}
