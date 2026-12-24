#include "editor/ScriptEditorWindow.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "game/AI.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "platform/DirectoryEnumerator.h"
#include "platform/NativeWindowPlatform.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/ProfileMenu.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapFileCodec.h"

namespace
{
enum
{
    noScriptSelection = ~0u,
    scriptTextCapacity = 0x3f40,
    scriptListId = 0x4001,
    scriptTitleId = 0x1007f,
    scriptSourceId = 0x3001,
    scriptStatusId = 0x5001,
    fileOpenRead = 1,
    fileOpenWrite = 14,
    textChangedNotification = 0x02babde1,
    compileNotification = 0x02babde4,
    selectionNotification = 0x0e,
    commandNotification = 0x12345604,
    compileButtonId = 0x2001,
    saveButtonId = 0x2002,
    runButtonId = 0x2003,
    firstCloseCommandId = 0x10080,
    lastCloseCommandId = 0x100ff,
    signatureSlotDefault = 0x101,
    scriptParameterCapacity = 16,
    suffixLength = 3
};

const char* ScriptNameAt(CUISList* list, unsigned int index)
{
    return index < list->itemCount ? list->items[index].text : nullptr;
}

void SetScriptEditorTitle(CUITextW* titleText, CUISList* list, unsigned int index, int modified)
{
    char title[256];
    if (index == noScriptSelection)
        sprintf(title, "Script Editor (%s)");
    else
        sprintf(title, modified ? "Script Editor (%s) *" : "Script Editor (%s)", ScriptNameAt(list, index));
    titleText->SetText(title, 1);
}

void PopulateScriptFiles(ScriptEditorWindow& editor, const char* suffix)
{
    if (editor.scriptList)
        editor.scriptList->destroyItemCallback = ReleaseAllocatedValue;
    editor.scriptList->RemoveItems(0, editor.scriptList->itemCount, 1);
    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, editor.searchPath); !error; error = g_findNext(&search))
    {
        const int length = StringLength(search.filename);
        if (!CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(suffix),
                                          reinterpret_cast<const unsigned char*>(search.filename + length - suffixLength)))
        {
            editor.scriptList->InsertItem(AllocateStringCopy(search.filename), nullptr, 0, 0, noScriptSelection, 1);
        }
    }
    editor.scriptList->SetItemCount(editor.scriptList->itemCount, 1);
}

constexpr unsigned int kNoScriptSelected = ~0u;
constexpr unsigned int kScriptPathCapacity = 256;
constexpr unsigned int kScriptTextCapacity = 0x3f40;
constexpr int kScriptSaveOpenMode = 14;

struct ScriptSaveBuffers
{
    const char* error;
    char path[kScriptPathCapacity];
    char contents[kScriptTextCapacity];
};

const char* GetListedScriptName(const CUISList* scripts, unsigned int index)
{
    return index < scripts->itemCount ? scripts->items[index].text : nullptr;
}
}

ScriptEditorWindow::ScriptEditorWindow(CWindow* parent, const char* path)
    : InterfaceDialog(parent)
{
    modified = 0;
    selectedScriptIndex = noScriptSelection;
    searchPath = new char[StringLength(path) + 1];
    CopyString(searchPath, path);
    InterfaceDialog::LoadFromFile("data/interface/common/ScriptEdit.ini", nullptr, nullptr,
                                 reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(scriptListId, g_cUISListClassName));
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(scriptTitleId, g_cUITextWClassName));
    CUITextW* source = static_cast<CUITextW*>(FindChildOfClass(scriptSourceId, g_cUITextWClassName));
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(scriptStatusId, g_cUITextWClassName));
    scriptList = list;
    sourceText = source;
    titleText = title;
    statusText = status;
    PopulateScriptFiles(*this, ".vs");
    if (!InterfaceDialog::Initialize())
    {
        Rect16 bounds = {100, 100, 740, 580};
        SetBounds(&bounds, 1, 1);
    }
}

int ScriptEditorWindow::Initialize()
{
    PopulateScriptFiles(*this, g_aiScriptFileSuffix);
    const int initialized = InterfaceDialog::Initialize();
    if (!initialized)
    {
        Rect16 bounds = {100, 100, 740, 580};
        SetBounds(&bounds, 1, 1);
    }
    return initialized;
}

void ScriptEditorWindow::UpdateTitle()
{
    SetScriptEditorTitle(titleText, scriptList, selectedScriptIndex, modified);
}

const char* ScriptEditorWindow::GetScriptFileName(unsigned int index)
{
    if (index == noScriptSelection)
        index = selectedScriptIndex;
    return ScriptNameAt(scriptList, index);
}

const char* ScriptEditorWindow::SaveCurrentScript()
{
    unsigned int selectedIndex = selectedScriptIndex;
    if (selectedIndex == kNoScriptSelected)
    {
        return nullptr;
    }

    ScriptSaveBuffers buffers;
    CFile* volatile file;
    if (selectedIndex < scriptList->itemCount && scriptList->items[selectedIndex].text)
    {
        const char* scriptName = GetListedScriptName(scriptList, selectedIndex);
        sprintf(buffers.path, "%s/%s", searchPath, scriptName);
        file = g_openFile(buffers.path, kScriptSaveOpenMode, &buffers.error);
    }
    else
    {
        buffers.error = g_invalidCompressionArgumentError;
        file = nullptr;
    }

    if (!buffers.error)
    {
        sourceText->CopyText(buffers.contents, kScriptTextCapacity);
        buffers.error = file->Write(buffers.contents, sourceText->textLength, nullptr);
        delete file;
        if (!buffers.error)
        {
            selectedIndex = selectedScriptIndex;
            modified = 0;
            if (selectedIndex == kNoScriptSelected)
            {
                sprintf(buffers.path, "Script Editor (%s)");
            }
            else
            {
                sprintf(buffers.path, "Script Editor (%s)", GetListedScriptName(scriptList, selectedIndex));
            }
            titleText->SetText(buffers.path, 1);
            return nullptr;
        }
    }

    ShowUtf8MessageBox("Script Editor", "Error saving script", 0);
    return buffers.error;
}

int ScriptEditorWindow::CompileScript(int* errorColumn, int* errorLine, char* errorText, int run)
{
    *errorColumn = 0;
    *errorLine = 0;
    char source[scriptTextCapacity];
    sourceText->CopyText(source, scriptTextCapacity);
    char* body = source;
    while (*body && *body != '/' && *body != '\n' && *body != '\r')
        ++body;
    if (body[0] != '/' || body[1] != '/')
    {
        memcpy(errorText, g_scriptDescriptionRequiredError, strlen(g_scriptDescriptionRequiredError) + 1);
        return false;
    }

    body += 2;
    while (*body == ' ')
        ++body;
    char description[256];
    unsigned int descriptionLength = 0;
    while (*body != '\n' && *body != '\r' && *body && descriptionLength + 2 < sizeof(description))
        description[descriptionLength++] = *body++;
    description[descriptionLength] = 0;
    while (*body != '\n' && *body != '\r' && *body)
        ++body;
    if (*body)
    {
        const int newlineSum = static_cast<signed char>(body[0]) + static_cast<signed char>(body[1]);
        body += 1 + (newlineSum == '\r' + '\n');
    }

    ScriptDescriptionSignature signature;
    signature.flags = signatureSlotDefault;
    signature.returnType = -1;
    for (unsigned int index = 0; index < scriptParameterCapacity; ++index)
        signature.parameters[index].header = signatureSlotDefault;
    if (!g_scriptCompilerDiagnostics->ParseParameterSignature(&signature, description))
    {
        memcpy(errorText, g_scriptDescriptionInvalidError, strlen(g_scriptDescriptionInvalidError) + 1);
        return false;
    }

    TextLexer lexer(body, 0, 1);
    void* script = g_scriptCompilerDiagnostics->Compile(&lexer, &descriptionLength, g_scriptCompilationOutput, &signature);
    if (!script)
    {
        memcpy(errorText, g_scriptCompilerDiagnostics->diagnosticBuffer, strlen(g_scriptCompilerDiagnostics->diagnosticBuffer) + 1);
        lexer.GetTokenLocation(reinterpret_cast<unsigned int*>(errorColumn),
                               reinterpret_cast<unsigned int*>(errorLine));
        --*errorLine;
        return false;
    }

    bool success = true;
    if (run)
    {
        if (signature.returnType != 0)
        {
            *errorLine = 0;
            *errorColumn = 0;
            memcpy(errorText, g_nonVoidScriptRunError, strlen(g_nonVoidScriptRunError) + 1);
            success = false;
        }
        else
        {
            ExecuteScriptCommand(static_cast<ScriptBytecodeHeader*>(script));
        }
    }
    GetMemoryPool()->Free(script);
    return success;
}

int ScriptEditorWindow::HandleEvent(void* eventData)
{
    WindowEvent* event = static_cast<WindowEvent*>(eventData);
    const unsigned int senderId = event->source ? event->source->GetId() : 0;
    bool compile = false;
    int run = 0;
    if (event->notificationCode == textChangedNotification)
    {
        if (event->source == sourceText && !modified && !loadingText)
        {
            modified = 1;
            SetScriptEditorTitle(titleText, scriptList, selectedScriptIndex, 1);
        }
        else
        {
            loadingText = 0;
        }
    }
    else if (event->notificationCode == selectionNotification)
    {
        if (scriptList && event->source == scriptList && scriptList->lastSelectedIndex < scriptList->itemCount &&
            scriptList->lastSelectedIndex != selectedScriptIndex)
        {
            if (modified && selectedScriptIndex != noScriptSelection)
            {
                const int answer = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
                if (answer == IDYES)
                    SaveCurrentScript();
                else if (answer == IDNO)
                    modified = 0;
                else if (answer == IDCANCEL)
                {
                    scriptList->SetItemSelected(selectedScriptIndex, 1, 0, 1);
                    return 0;
                }
            }

            const unsigned int selection = scriptList->lastSelectedIndex;
            const char* error;
            if (!GetScriptFileName(selection))
            {
                error = g_invalidCompressionArgumentError;
            }
            else
            {
                char path[256];
                sprintf(path, "%s/%s", searchPath, GetScriptFileName(selection));
                CFile* file = g_openFile(path, fileOpenRead, &error);
                if (file)
                {
                    char source[scriptTextCapacity];
                    unsigned int bytesRead = 0;
                    error = file->Read(source, scriptTextCapacity, &bytesRead);
                    source[bytesRead] = 0;
                    sourceText->SetText(source, 1);
                    loadingText = 1;
                    delete file;
                    if (!error || error == g_errorReadPastEnd)
                    {
                        selectedScriptIndex = selection;
                        UpdateTitle();
                        return InterfaceDialog::HandleEvent(eventData);
                    }
                }
            }
            if (error)
            {
                ShowUtf8MessageBox("Script Editor", "Error loading script", 0);
                selectedScriptIndex = noScriptSelection;
                SetScriptEditorTitle(titleText, scriptList, noScriptSelection, 0);
                sourceText->SetText(kEmptyTextLiteral, 1);
            }
        }
    }
    else if (event->notificationCode == compileNotification)
    {
        compile = true;
    }
    else if (event->notificationCode == commandNotification)
    {
        if (senderId == saveButtonId)
            SaveCurrentScript();
        else if (senderId == compileButtonId || senderId == runButtonId)
        {
            compile = true;
            run = senderId == runButtonId;
        }
        else if (senderId >= firstCloseCommandId && senderId <= lastCloseCommandId &&
                 modified && selectedScriptIndex != noScriptSelection)
        {
            const int answer = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
            if (answer == IDYES)
                SaveCurrentScript();
            else if (answer == IDCANCEL)
                return 0;
        }
    }

    if (compile)
    {
        char diagnostics[1024] = "Compilation successful";
        int errorColumn;
        int errorLine;
        const int success = CompileScript(&errorColumn, &errorLine, diagnostics, run);
        statusText->SetText(diagnostics, 1);
        if (!success)
            sourceText->SetCaretRowColumn(errorColumn, errorLine, 1, 0);
    }
    return InterfaceDialog::HandleEvent(eventData);
}
