#pragma once
#include "game/CommandRegistry.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CUISList;
class CUITextW;
class CWindow;
struct CommandSignatureSlot;

#pragma pack(push, 2)
class ScriptEditorWindow : public InterfaceDialog
{
public:
    virtual ~ScriptEditorWindow();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    ScriptEditorWindow(CWindow* parent, const char* searchPath);
    void UpdateTitle();
    const char* GetScriptFileName(unsigned int index);
    const char* SaveCurrentScript();
    int CompileScript(int* errorColumn, int* errorLine, char* errorText, int run);

    CUISList* scriptList;
    CUITextW* sourceText;
    CUITextW* titleText;
    CUITextW* statusText;
    char* searchPath;
    unsigned int selectedScriptIndex;
    int modified;
    int loadingText;
};

// Script return type and sixteen parameter description slots.
struct ScriptDescriptionSignature
{

    unsigned short flags;
    short returnType;
    int returnIsOut;
    CommandSignatureSlot parameters[16];
};
#pragma pack(pop)

extern const char g_scriptDescriptionRequiredError[];
extern const char g_nonVoidScriptRunError[];
extern const char g_scriptDescriptionInvalidError[];
