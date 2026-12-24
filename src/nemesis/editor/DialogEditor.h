#pragma once
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CUISList;
class CUITextW;
class CWindow;
struct DialogControlPlacement;
class InterfaceDialog;

#pragma pack(push, 2)
class DialogEditor : public InterfaceDialog
{
public:
    virtual ~DialogEditor();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    DialogEditor(CWindow* parent, const char* directory);
    const char* PopulateDialogFileList(const char* pattern);
    void UpdateTitle();
    const char* SaveScript(const char* filename);
    const char* LoadScript(const char* path);
    void RefreshPreview();
    int ConfirmSaveChanges();
    void NavigateObjectReference();
    const char* InsertControl(const char* templateContents);
    void AddControlTemplateButton(unsigned int index, const char* filename);
    void InsertControlFromTemplate(const char* command);

    CUISList* dialogFileList;
    CUITextW* scriptTextControl;
    CUITextW* titleControl;
    CUITextW* fileNameControl;
    char filePath[256];
    InterfaceDialog* previewDialog;
    int editorMode;
    int modified;
    int suppressNextTextChange;
};

// Names, direction, spacing and identifier group for a relative control.
struct DialogControlPlacement
{

    char name[256];
    char referenceSection[256];
    unsigned int direction;
    short distance;
    unsigned int idGroup;
};
#pragma pack(pop)

const char* InsertDialogControlSection(char* text, const char* name, const char* contents, const char* relativeTo);
const char* InsertRelativeDialogControl(char* text, const char* sourcePath, DialogControlPlacement* placement, CWindow* parent, const char* prefix);

extern const char kClosingSquareBracketText[2];
extern const char kIniSectionOpening[3];
extern const char kCreateCaptionPrefix[8];
extern const char kControlInsertionError[];
