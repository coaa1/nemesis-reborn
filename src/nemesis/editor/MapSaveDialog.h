#pragma once
#include "ui/Dialog.h"
#include "ui/Window.h"

class CWindow;

#pragma pack(push, 2)
class EditorMapSaveDialog : public InterfaceDialog
{
public:
    virtual ~EditorMapSaveDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    EditorMapSaveDialog(CWindow* parent, const char* directory, const char* extension, unsigned int alternateSave, unsigned int renameMode, unsigned int renameArgument, unsigned int invokeInputCallback);
    void PopulateFileList();
    int AcceptMapName();

    char fileNames[8192];
    unsigned int alternateSave;
    int renameMode;
    unsigned int renameArgument;
    unsigned int invokeInputCallback;
    int selectedFileIndex;
    char directory[256];
    char extension[256];
    int closeRequested;
};
#pragma pack(pop)

void ShowEditorMapSaveDialog(const char* directory, const char* extension, unsigned int renameArgument);
void ShowEditorMapOpenDialog(const char* directory, const char* extension);
void RunModalEditorMapOpenDialog(const char* directory, const char* extension, unsigned int renameArgument);
