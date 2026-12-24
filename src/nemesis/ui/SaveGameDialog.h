#pragma once
#include "stl/string.h"
#include "editor/BuildingImportDialog.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Image.h"
#include "resource/HPFileSystem.h"
#include "ui/GameFileDialog.h"
#include "ui/TextControl.h"

class CBitmapImage;
class CUITextW;
class SaveGameDialog;

#pragma pack(push, 2)
class SaveGameDialog : public GameFileDialog
{
public:
    virtual ~SaveGameDialog();
    virtual int HandleEvent(void* event);
    virtual const char* LoadSelectedFilePreview();
    virtual int InvokeDialogActionAndReturnZero();
    virtual void CaptureCurrentGamePreview();
    virtual const char* SaveSelectedFile();
    SaveGameDialog(stl::string directory, int fileKind, int dialogMode);
    __declspec(noinline) stl::string GetEnteredFilePath()
    {
        enum
        {
            filenameEditorId = 0x1004,
            filenameCapacity = 0x800
        };
        char filename[filenameCapacity];
        CUITextW* editor = static_cast<CUITextW*>(FindChildOfClass(filenameEditorId, g_cUITextWClassName));
        const char* error = editor ? editor->CopyText(filename, sizeof(filename)) : g_variantSelectionError;
        if (error)
        {
            return kEmptyTextLiteral;
        }
        return directory + filename;
    }

    CBitmapImage* cachedGamePreview;
    int showingCurrentGamePreview;
};
#pragma pack(pop)

const char* SaveViewportPreviewBitmap(stl::string filename);
const char* SaveScreenshotPreview(const char* filename);
stl::string BuildQuicksaveFilename();
void Quicksave();
const char* ShowSaveGameDialog(int category, int mode);

extern const unsigned short kForbiddenFilenameCharacters[];
extern const char kAdventureExtension[4];
extern const char kScenarioExtension[4];
extern const char kReplayExtension[4];
extern const char kUnknownKindExtension[4];
extern unsigned char g_previewResampleArgumentByte;
extern SaveGameDialog* g_saveGameDialog;
