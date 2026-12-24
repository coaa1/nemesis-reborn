#pragma once
#include "stl/string.h"
#include "graphics/Image.h"
#include "ui/Button.h"
#include "ui/Dialog.h"
#include "ui/List.h"

class CBitmapImage;
class CUIImgButton;
class CUISList;
class Point16;
struct SListItem;

#pragma pack(push, 2)
class GameFileDialog : public InterfaceDialog
{
public:
    virtual ~GameFileDialog();
    virtual int HandleEvent(void* event);
    virtual void LoadMenu();
    virtual const char* LoadSelectedFilePreview();
    virtual void RebuildPreviewControl();
    virtual void* DeleteSelectedFile();
    virtual int InvokeDialogActionAndReturnZero();
    GameFileDialog(unsigned int resource, stl::string directory, int fileKind, int mode);
    stl::string GetFileExtension();
    GameFileDialog(const char* resource, stl::string directory, int fileKind, int mode)
        : GameFileDialog(reinterpret_cast<unsigned int>(resource), directory, fileKind, mode)
    {
    }

    stl::string directory;
    int fileKind;
    int mode;
    CBitmapImage* previewImage;
    CUIImgButton* previewControl;
};

// Integer-keyed record containing two strings and three unidentified scalar members.
class TwoStringRecord40
{
public:
    TwoStringRecord40(const TwoStringRecord40& source);

    int key;
    unsigned int leadingValue;
    stl::string firstString;
    stl::string secondString;
    unsigned int firstTrailingValue;
    unsigned int secondTrailingValue;
};
#pragma pack(pop)

void ShowFileError(const char* error);
void DrawGameFileListItem(CUISList* list, int index, void* renderer, void* bounds);
void MeasureGameFileListItem(CUISList* list, int unused, Point16* size);
void AppendEnumeratedFileAndReleaseResource(SListItem item);
bool __stdcall CompareFileModificationTimesDescending(SListItem first, SListItem second);

extern const char* g_badOpenModeError;
extern unsigned int g_gameSuspensionCount;
extern CUISList* g_fileListPopulationTarget;
