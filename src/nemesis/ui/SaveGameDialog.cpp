#include "ui/SaveGameDialog.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "editor/SettlementProperties.h"
#include "engine/ScriptBuiltins.h"
#include "game/CommandReplay.h"
#include "game/Game.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptUtilities.h"
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "platform/OSWindow.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "ui/BasicGame.h"
#include "ui/ConfirmDialog.h"
#include "ui/Dialog.h"
#include "ui/GameFileDialog.h"
#include "ui/List.h"
#include "ui/MapViewportWindow.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/string.h"

namespace
{
enum
{
    kRgb555BitmapFormat = 3,
    kPreviewBitmapOrientation = 1,
    kBitmapCopyExtent = 32000,
    kAutomaticBitmapSaveMode = -1,
    kViewportPreviewWidth = 200,
    kViewportPreviewHeight = 150,
    kScreenshotPreviewWidth = 400,
    kScreenshotPreviewHeight = 300
};

constexpr unsigned int kPreviewBitmapCopyOptions = ~0u;

struct PreviewResources
{
    PreviewResources() : fullSize(nullptr), preview(nullptr), drawing(nullptr)
    {
    }

    PreviewResources(const PreviewResources&) = delete;
    PreviewResources& operator=(const PreviewResources&) = delete;

    __declspec(noinline) ~PreviewResources()
    {
        delete drawing;
        delete preview;
        delete fullSize;
    }

    CBitmap* fullSize;
    CBitmap* preview;
    CMemoryDC* drawing;
};

enum
{
    kPreviewWidth = 400,
    kPreviewHeight = 300
};

enum
{
    kFilenameEditorId = 0x1004,
    kFileListId = 0x1015,
    kSaveButtonId = 0x1001,
    kPreviewButtonId = 0x1002,
    kFilenameCapacity = 0x800,
    kWindowEnabled = 2,
    kButtonEnabled = 0x200
};

enum
{
    kSaveFileNameControlId = 0x1004,
    kSaveFileListControlId = 0x1015,
    kSaveDialogMenuButtonId = 0x1002,
    kPositionPreservingDialogMode = 1,
    kSaveButtonFlagToClear = 1
};

enum
{
    kDeleteButtonId = 0x1002,
    kAdventureFileKind = 1,
    kScenarioFileKind = 2,
    kReplayFileKind = 3
};

enum SaveDialogNotification
{
    kListActivationNotification = 0x10,
    kFilenameEditedNotification = 0x02babde6,
    kDialogClosedNotification = 0x02dfbdfd,
    kButtonActivationNotification = 0x12345604
};

const unsigned int kDisabledFlag = 0x200;
const unsigned int kHiddenFlag = 2;

__forceinline stl::string GetSaveFileExtension(int fileKind)
{
    stl::string extension;
    if (fileKind == kAdventureFileKind)
        extension = kAdventureExtension;
    else
        extension = fileKind == kScenarioFileKind ? kScenarioExtension
            : fileKind == kReplayFileKind ? kReplayExtension : kUnknownKindExtension;
    return stl::string(extension);
}

__forceinline int SaveTargetExists(SaveGameDialog& dialog)
{
    stl::string extension = GetSaveFileExtension(dialog.fileKind);
    stl::string path = dialog.GetEnteredFilePath();
    return g_fileExists((path + '.' + extension).c_str());
}

enum SaveDialogControl
{
    PreviewCaptureSaveButtonId = 0x1001,
    PreviewCaptureDeleteButtonId = 0x1002,
    PreviewCaptureFilenameEditorId = 0x1004,
    PreviewCaptureFileListId = 0x1015
};

const unsigned int DeleteButtonStateFlag = 0x200;
const unsigned int FilenameCapacity = 0x800;
const short PreviewWidth = 200;
const short PreviewHeight = 150;
const short PreviewBitmapFormat = 3;
const int WholeBitmapExtent = 32000;
const unsigned int NoTransparentColor = 0;
const unsigned int DefaultDrawingOptions = ~0u;

__forceinline stl::string ReadEnteredFilePath(SaveGameDialog& dialog)
{
    char filename[FilenameCapacity];
    CUITextW* editor = static_cast<CUITextW*>(dialog.FindChildOfClass(PreviewCaptureFilenameEditorId, g_cUITextWClassName));
    const char* error = editor ? editor->CopyText(filename, FilenameCapacity) : g_variantSelectionError;
    if (error)
    {
        return kEmptyTextLiteral;
    }
    return dialog.directory + filename;
}

// Kept out of line so that the null check of delete survives the earlier uses of the object.
template <class T>
static __declspec(noinline) void Release(T* object)
{
    delete object;
}

enum SaveDialogControlId
{
    SaveButtonId = 0x1001,
    DeleteButtonId = 0x1002,
    FilenameEditorId = 0x1004,
    FileListId = 0x1015
};

enum
{
    kFilenameBufferCapacity = 0x800,
    kAdventureFile = 1,
    kScenarioFile = 2,
    kReplayFile = 3,
    kDefaultBitmapMode = -1
};

stl::string ReadEnteredFilePath(GameFileDialog& dialog, char* filename, unsigned int capacity)
{
    CUITextW* editor = static_cast<CUITextW*>(
        dialog.FindChildOfClass(kFilenameEditorId, g_cUITextWClassName));
    const char* error = editor
        ? editor->CopyText(filename, capacity)
        : g_variantSelectionError;
    if (error)
    {
        return kEmptyTextLiteral;
    }
    return dialog.directory + filename;
}

stl::string ExtensionForFileKind(int fileKind)
{
    stl::string extension;
    switch (fileKind)
    {
    case kAdventureFile:
        extension = kAdventureExtension;
        break;
    case kScenarioFile:
        extension = kScenarioExtension;
        break;
    case kReplayFile:
        extension = kReplayExtension;
        break;
    default:
        extension = kUnknownKindExtension;
        break;
    }
    return extension;
}
}

const char* SaveViewportPreviewBitmap(stl::string filename)
{
    PreviewResources resources;
    resources.fullSize = new CBitmap;
    resources.preview = new CBitmap;
    CBitmap* screen = static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap;
    resources.fullSize->Create(screen->width, screen->height, kRgb555BitmapFormat, nullptr,
        kPreviewBitmapOrientation, 0);
    resources.drawing = new CMemoryDC(resources.fullSize);
    resources.drawing->DrawBitmapRegion(static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap,
        0, 0, kBitmapCopyExtent, kBitmapCopyExtent, 0, 0, kPreviewBitmapCopyOptions, 0);
    if (g_mapViewport)
    {
        g_mapViewport->Draw(resources.drawing, reinterpret_cast<Rect16*>(g_mapViewport->bounds));
    }
    resources.preview->Create(kViewportPreviewWidth, kViewportPreviewHeight, kRgb555BitmapFormat, nullptr,
        kPreviewBitmapOrientation, 0);
    screen = static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap;
    Rect16 sourceBounds = {0, 0, static_cast<short>(screen->width - 1), static_cast<short>(screen->height - 1)};
    ResampleRgb555Bitmap(resources.preview, Point16{0, 0},
        Point16{kViewportPreviewWidth - 1, kViewportPreviewHeight - 1}, resources.fullSize,
        &sourceBounds, &sourceBounds);
    return SaveBitmapToFile(filename.c_str(), resources.preview, kAutomaticBitmapSaveMode);
}

// Compiler gap: not proven equal to the original (different: 184 of 269 trials agree. First difference: original: return ; rebuilt: fault access to 0xffffffff (after 12 calls)). The game runs the original machine code for this function.
const char* SaveScreenshotPreview(const char* filename)
{
    CBitmap* fullSize = new CBitmap;
    CBitmap* preview = new CBitmap;
    CBitmap* screen = static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap;
    fullSize->Create(screen->width, screen->height, kRgb555BitmapFormat, nullptr, 1, 0);
    CMemoryDC* drawing = new CMemoryDC(fullSize);
    drawing->DrawBitmapRegion(static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap,
        0, 0, kBitmapCopyExtent, kBitmapCopyExtent, 0, 0, -1, 0);
    if (g_mapViewport)
    {
        g_mapViewport->Draw(drawing, reinterpret_cast<Rect16*>(g_mapViewport->bounds));
    }
    preview->Create(kPreviewWidth, kPreviewHeight, kRgb555BitmapFormat, nullptr, 1, 0);
    screen = static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap;
    Rect16 sourceBounds = {0, 0, static_cast<short>(screen->width - 1), static_cast<short>(screen->height - 1)};
    ResampleRgb555Bitmap(preview, Point16(0, 0), Point16(kPreviewWidth - 1, kPreviewHeight - 1),
        fullSize, &sourceBounds, &sourceBounds);
    const char* error = SaveBitmapToFile(filename, preview, kAutomaticBitmapSaveMode);
    delete drawing;
    delete preview;
    delete fullSize;
    return error;
}

stl::string BuildQuicksaveFilename()
{
    stl::string directory(g_currentProfile->directory.begin(), g_currentProfile->directory.end());
    stl::string filename = directory + kDirectorySlashSuffix +
        g_gameLocalization->TranslateNoteText("quicksave", kEmptyTextLiteral).c_str();
    if (*g_localizationMountState.GetSelectedLanguage() == "japanese" ||
        *g_localizationMountState.GetSelectedLanguage() == "traditional chinese" ||
        *g_localizationMountState.GetSelectedLanguage() == "korean" ||
        *g_localizationMountState.GetSelectedLanguage() == "simplified chinese")
    {
        filename += g_game->scenario.adventure ? ".adv.adv" : ".snr";
        return filename;
    }
    if (!g_game->scenario.adventure)
    {
        filename += ".snr";
        return filename;
    }
    if (g_localAdventureLocalization)
    {
        filename += kMinusOperatorText +
            g_localAdventureLocalization->TranslateNoteText(g_game->scenario.name, kEmptyTextLiteral) +
            kAdventureFileSuffix;
    }
    else
    {
        filename += kMinusOperatorText + g_game->scenario.name + kAdventureFileSuffix;
    }
    return filename;
}

void Quicksave()
{
    RequestSaveGame(BuildQuicksaveFilename());
}

SaveGameDialog::SaveGameDialog(stl::string directory, int fileKind, int dialogMode)
    : GameFileDialog(reinterpret_cast<unsigned int>("menuini/SaveGame.ini"), directory, fileKind, dialogMode),
      cachedGamePreview(nullptr), showingCurrentGamePreview(0)
{
    GameFileDialog::LoadMenu();
    SaveGameDialog::CaptureCurrentGamePreview();
    GameFileDialog::RebuildPreviewControl();
    CUITextW* filenameControl = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(
        kSaveFileNameControlId, g_cUITextWClassName));
    CUISList* fileList = static_cast<CUISList*>(CUIDialog::FindChildOfClass(
        kSaveFileListControlId, g_cUISListClassName));
    filenameControl->characterFilter = const_cast<unsigned short*>(kForbiddenFilenameCharacters);
    if (fileList->itemCount)
    {
        char* entry = fileList->items[0].text;
        char* separator = FindStringCharacter(entry, '|');
        stl::string title = entry;
        if (separator)
        {
            title.resize(separator - entry);
        }
        filenameControl->SetText(title.c_str(), 1);
        fileList->SetItemSelected(0, 1, 1, 1);
    }
    desktop->SetFocus(filenameControl);
    if (mode != kPositionPreservingDialogMode)
    {
        Rect16 dialogBounds;
        CWindow::GetBounds(&dialogBounds);
        Rect16 screenBounds;
        g_uiRootWindow->GetBounds(&screenBounds);
        Point16 center = {
            static_cast<short>((static_cast<int>(screenBounds.left) + screenBounds.right) / 2),
            static_cast<short>((static_cast<int>(screenBounds.top) + screenBounds.bottom) / 2)
        };
        dialogBounds.CenterOnPoint16(&center);
        CUIDialog::SetBounds(&dialogBounds, 1, 1);
    }
    CWindow* saveButton = static_cast<CWindow*>(FindChildOfClass(kSaveDialogMenuButtonId, g_cUIButtonClassName));
    if (saveButton)
    {
        saveButton->ModifyFlags(0x200, 0, kSaveButtonFlagToClear);
    }
    SetMenuButtonEnabled(kSaveDialogMenuButtonId, 1);
}

SaveGameDialog::~SaveGameDialog()
{
    if (g_saveGameDialog == this)
    {
        g_saveGameDialog = nullptr;
    }
    if (cachedGamePreview == previewImage)
    {
        cachedGamePreview = nullptr;
    }
    if (cachedGamePreview)
    {
        delete cachedGamePreview;
        cachedGamePreview = nullptr;
    }
}

int SaveGameDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    unsigned int sourceId = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == kFilenameEditedNotification && sourceId == kFilenameEditorId)
    {
        CUISList* fileList = static_cast<CUISList*>(FindChildOfClass(kFileListId, g_cUISListClassName));
        fileList->SetItemSelected(fileList->lastSelectedIndex, 0, 1, 1);
        if (!showingCurrentGamePreview)
        {
            CaptureCurrentGamePreview();
            RebuildPreviewControl();
        }
        CWindow* deleteButton = static_cast<CWindow*>(FindChildOfClass(kDeleteButtonId, g_cUIButtonClassName));
        if (deleteButton)
            deleteButton->ModifyFlags(kDisabledFlag, 0, 1);
        SetMenuButtonEnabled(kDeleteButtonId, 1);
        return GameFileDialog::HandleEvent(event);
    }

    bool save = false;
    if (notification.notificationCode == kDialogClosedNotification)
    {
        if (notification.firstParameter)
        {
            ModifyFlags(kHiddenFlag, 0, 1);
            return GameFileDialog::HandleEvent(event);
        }
        save = notification.secondParameter == kSaveButtonId;
    }
    else if ((notification.notificationCode == kListActivationNotification && sourceId == kFileListId)
        || (notification.notificationCode == kButtonActivationNotification && sourceId == kSaveButtonId))
    {
        if (SaveTargetExists(*this))
        {
            CVXUIConfirm* confirmation = new CVXUIConfirm(kSaveButtonId);
            confirmation->LoadMenu();
            confirmation->ShowConfirmation(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(
                "Overwrite this file?", kEmptyTextLiteral)), this);
            ModifyFlags(0, kHiddenFlag, 1);
            confirmation->ModifyFlags(kHiddenFlag, 0, 1);
        }
        else
        {
            save = true;
        }
    }

    if (save)
    {
        const char* error = SaveSelectedFile();
        ShowFileError(error);
        if (!error)
        {
            mode = 0;
            Close(0);
            return 0;
        }
    }
    return GameFileDialog::HandleEvent(event);
}

void SaveGameDialog::CaptureCurrentGamePreview()
{
    showingCurrentGamePreview = 1;
    if (previewImage && previewImage != cachedGamePreview)
    {
        delete previewImage;
        previewImage = nullptr;
    }
    if (cachedGamePreview)
    {
        previewImage = cachedGamePreview;
        return;
    }

    CBitmap* screenshot = new CBitmap;
    CBitmap* preview = new CBitmap;
    CBitmap* screen = desktop->owner->backingBitmap;
    screenshot->Create(screen->width, screen->height, PreviewBitmapFormat, nullptr, 1, 0);

    CMemoryDC* context = new CMemoryDC(screenshot);
    context->DrawBitmapRegion(desktop->owner->backingBitmap, 0, 0, WholeBitmapExtent, WholeBitmapExtent, 0, 0,
        DefaultDrawingOptions, NoTransparentColor);
    if (g_mapViewport)
    {
        g_mapViewport->Draw(context, reinterpret_cast<Rect16*>(g_mapViewport->bounds));
    }

    preview->Create(PreviewWidth, PreviewHeight, PreviewBitmapFormat, nullptr, 1, 0);
    screen = desktop->owner->backingBitmap;
    Rect16 screenBounds = {0, 0, static_cast<short>(screen->width - 1), static_cast<short>(screen->height - 1)};
    Point16 first = {0, 0};
    Point16 last = {PreviewWidth - 1, PreviewHeight - 1};
    ResampleRgb555Bitmap(preview, first, last, screenshot, &screenBounds, &screenBounds);

    previewImage = new CBitmapImage;
    previewImage->SetBitmap(preview, 1, 1, 1);
    cachedGamePreview = previewImage;
    Release(context);
    Release(screenshot);
}

const char* SaveGameDialog::LoadSelectedFilePreview()
{
    CUISList* files = static_cast<CUISList*>(FindChildOfClass(FileListId, g_cUISListClassName));
    if (previewImage == cachedGamePreview)
    {
        previewImage = nullptr;
    }
    if (files->lastSelectedIndex < files->itemCount)
    {
        showingCurrentGamePreview = 0;
    }
    return GameFileDialog::LoadSelectedFilePreview();
}

int SaveGameDialog::InvokeDialogActionAndReturnZero()
{
    CUISList* files = static_cast<CUISList*>(FindChildOfClass(FileListId, g_cUISListClassName));
    CUITextW* editor = static_cast<CUITextW*>(FindChildOfClass(FilenameEditorId, g_cUITextWClassName));
    if (files->lastSelectedIndex >= files->itemCount)
    {
        CWindow* button = static_cast<CWindow*>(FindChildOfClass(DeleteButtonId, g_cUIButtonClassName));
        if (button)
        {
            button->ModifyFlags(DeleteButtonStateFlag, 0, 1);
        }
        SetMenuButtonEnabled(DeleteButtonId, 1);
        if (!showingCurrentGamePreview)
        {
            CaptureCurrentGamePreview();
        }
        RebuildPreviewControl();
        return 0;
    }

    g_propertyDialogUpdateInProgress = 1;
    char* text = files->items[files->lastSelectedIndex].text;
    char* separator = FindStringCharacter(text, '|');
    stl::string filename(text);
    if (separator)
    {
        filename.resize(separator - text);
    }
    const char* error = editor->SetText(filename.c_str(), 1);
    g_propertyDialogUpdateInProgress = 0;
    if (error)
    {
        return reinterpret_cast<int>(error);
    }

    LoadSelectedFilePreview();
    CWindow* button = static_cast<CWindow*>(FindChildOfClass(DeleteButtonId, g_cUIButtonClassName));
    if (button)
    {
        button->ModifyFlags(0, DeleteButtonStateFlag, 1);
    }
    SetMenuButtonEnabled(DeleteButtonId, 0);
    RebuildPreviewControl();
    return 0;
}

const char* SaveGameDialog::SaveSelectedFile()
{
    char filename[kFilenameBufferCapacity];
    stl::string path = ReadEnteredFilePath(*this, filename, sizeof(filename));
    if (path.empty())
    {
        return g_invalidCompressionArgumentError;
    }

    {
        const stl::string extension = ExtensionForFileKind(fileKind);
        stl::string previewPath = ReadEnteredFilePath(*this, filename, sizeof(filename));
        previewPath += kDirectoryAndExtensionDot;
        previewPath += extension;
        previewPath += ".bmp";
        path = previewPath;
    }

    CaptureCurrentGamePreview();
    if (previewImage)
    {
        SaveBitmapToFile(path.c_str(), previewImage->imageKind, kDefaultBitmapMode);
    }

    {
        const stl::string extension = GetFileExtension();
        stl::string savePath = GetEnteredFilePath();
        savePath += kDirectoryAndExtensionDot;
        savePath += extension;
        path = savePath;
    }

    if (fileKind == kReplayFile)
    {
        return SaveCommandReplay(stl::string(GetTranslatedStringData(path)));
    }
    return SaveGame(path.c_str());
}

const char* ShowSaveGameDialog(int category, int mode)
{
    if (!category)
    {
        return g_invalidCompressionArgumentError;
    }
    g_saveGameDialog = new SaveGameDialog(*g_currentProfile->GetGameFileDirectory(), category, mode);
    return nullptr;
}
