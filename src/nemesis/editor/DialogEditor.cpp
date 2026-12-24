#include "editor/DialogEditor.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptCompiler.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "graphics/TextImage.h"
#include "platform/DirectoryEnumerator.h"
#include "platform/NativeWindowPlatform.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Button.h"
#include "ui/ChooseDialog.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/GameControlLoader.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    dialogFileListId = 0x1000001,
    dialogTitleId = 0x1007f,
    dialogScriptId = 0x2000001,
    dialogFilenameId = 0x3001,
    dialogEditingMode = 2,
    initialEditorMode = 1,
    scriptBufferCapacity = 0xfff0,
    fileReadMode = 1,
    fileWriteMode = 14
};

enum RelativeControlDirection
{
    controlAbove,
    controlBelow,
    controlLeft,
    controlRight,
    controlInset
};

bool HasDialogFileExtension(const char* filename, const char* extension)
{
    return CompareStringsIgnoreAsciiCase(
        reinterpret_cast<const unsigned char*>(extension),
        reinterpret_cast<const unsigned char*>(filename + StringLength(filename) - 4)) == 0;
}

int InitializeDialogEditor(DialogEditor& editor)
{
    if (editor.dialogFileList)
        editor.dialogFileList->destroyItemCallback = ReleaseAllocatedValue;

    const int status = editor.InterfaceDialog::Initialize();
    if (status)
        return status;

    Rect16 bounds = {500, 80, 1000, 690};
    editor.SetBounds(&bounds, 1, 1);
    editor.fileNameControl->SetText(editor.filePath, 1);

    DialogFileSearch search;
    if (!g_findFirst(&search, editor.filePath))
    {
        editor.dialogFileList->RemoveItems(0, editor.dialogFileList->itemCount, 1);
        do
        {
            if (HasDialogFileExtension(search.filename, ".ini"))
            {
                char* filename = AllocateStringCopy(search.filename);
                editor.dialogFileList->InsertItem(filename, nullptr, 0, 0, -1, 1);
            }
        } while (!g_findNext(&search));
    }

    if (!g_findFirst(&search, "interface/"))
    {
        unsigned int index = 0;
        do
        {
            if (HasDialogFileExtension(search.filename, ".tml"))
                editor.AddControlTemplateButton(index++, search.filename);
        } while (!g_findNext(&search));
    }
    return 0;
}

void UpdateDialogEditorTitle(DialogEditor& editor)
{
    char filename[256];
    char title[256];
    if (editor.editorMode == dialogEditingMode)
    {
        const bool modified = editor.modified != 0;
        editor.fileNameControl->CopyText(filename, sizeof(filename));
        sprintf(title, modified ? "Dialog Editor (%s) *" : "Dialog Editor (%s)", filename);
    }
    else
    {
        sprintf(title, "Dialog Editor");
    }
    editor.titleControl->SetText(title, 1);
}

constexpr int DirectoryMode = 1;
constexpr int ScriptMode = 2;
constexpr unsigned int ScriptCapacity = 0xfff0;
constexpr unsigned int TextChanged = 0x02babde1;
constexpr unsigned int TextCommitted = 0x02babde4;
constexpr unsigned int RefreshPreviewCommand = 0x18000013;
constexpr unsigned int ButtonClicked = 0x12345604;
constexpr unsigned int FilePathControlId = 0x3001;
constexpr unsigned int ParentDirectoryControlId = 0x3002;
constexpr unsigned int FirstTemplateButtonId = 0x7000;
constexpr unsigned int LastTemplateButtonId = 0x7fff;
constexpr unsigned int FirstNavigationCommand = 0x10080;
constexpr unsigned int LastNavigationCommand = 0x100ff;
constexpr unsigned int SaveCommand = 0x02000006;
constexpr unsigned int NavigateReferenceCommand = 0x02000007;
constexpr unsigned int RelativeControlId = 0x5002;
constexpr unsigned int DistanceControlId = 0x5003;
constexpr unsigned int IdGroupControlId = 0x5004;
constexpr unsigned int NameControlId = 0x5005;
constexpr unsigned int DirectionRadioGroup = 0x20100;
constexpr unsigned int FontResourceType = 13;
constexpr unsigned int White = 0xffffff;

enum
{
    NumberTextCapacity = 256,
    TemplateCapacity = 1024
};

enum TemplateButtonLayout
{
    FirstColumnLeft = 121,
    SecondColumnLeft = 213,
    ButtonWidth = 85,
    ButtonHeight = 18,
    FirstRowTop = 237,
    RowSpacing = 21,
    TemplateButtonIdBase = 0x7000
};

enum
{
    VisibleWindowFlag = 2,
    DisabledWindowFlag = 1,
    ReadOnlyFileMode = 1
};

enum ButtonColor
{
    Black = 0x000000,
    ButtonFill = 0xc0c0c0,
    PressedButtonFill = 0xa8a8a8
};

int ReadNumber(CUITextW* control)
{
    char numberText[NumberTextCapacity];
    control->CopyText(numberText, sizeof(numberText));
    return atoi(numberText);
}

bool HasControlSection(const char* script, const char* controlName)
{
    char sectionHeader[sizeof(DialogControlPlacement().name) + 3];
    CopyString(sectionHeader, kIniSectionOpening);
    AppendString(sectionHeader, controlName);
    AppendString(sectionHeader, kClosingSquareBracketText);
    return strstr(script, sectionHeader) != nullptr;
}

constexpr unsigned int editorKeyDownMessage = 0x8201;
constexpr unsigned int virtualKeyMask = 0xffff;
}

DialogEditor::DialogEditor(CWindow* parent, const char* directory)
    : InterfaceDialog(parent)
{
    modified = 0;
    editorMode = initialEditorMode;
    previewDialog = nullptr;
    CopyString(filePath, directory);
    InterfaceDialog::LoadFromFile("Commonini/DialogEdit.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));

    CUISList* list = static_cast<CUISList*>(CUIDialog::FindChildOfClass(dialogFileListId, g_cUISListClassName));
    CUITextW* title = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(dialogTitleId, g_cUITextWClassName));
    CUITextW* script = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(dialogScriptId, g_cUITextWClassName));
    CUITextW* filename = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(dialogFilenameId, g_cUITextWClassName));
    dialogFileList = list;
    scriptTextControl = script;
    titleControl = title;
    fileNameControl = filename;
    InitializeDialogEditor(*this);
}

int DialogEditor::Initialize()
{
    return InitializeDialogEditor(*this);
}

const char* DialogEditor::PopulateDialogFileList(const char* pattern)
{
    DialogFileSearch search;
    const char* error = g_findFirst(&search, pattern);
    if (error)
        return error;

    dialogFileList->RemoveItems(0, dialogFileList->itemCount, 1);
    do
    {
        if (HasDialogFileExtension(search.filename, ".ini"))
        {
            char* filename = AllocateStringCopy(search.filename);
            dialogFileList->InsertItem(filename, nullptr, 0, 0, -1, 1);
        }
    } while (!g_findNext(&search));
    return nullptr;
}

void DialogEditor::UpdateTitle()
{
    UpdateDialogEditorTitle(*this);
}

const char* DialogEditor::SaveScript(const char* filename)
{
    const char* error;
    char title[256];
    char dialogName[256];
    char script[scriptBufferCapacity];
    CFile* volatile file = g_openFile(filename ? filename : filePath, fileWriteMode, &error);
    if (!error)
    {
        scriptTextControl->CopyText(script, sizeof(script));
        ConvertLfToCrLf(script, sizeof(script));
        error = file->Write(script, StringLength(script), nullptr);
        delete file;
    }
    if (error)
    {
        ShowUtf8MessageBox("Script Editor", "Error saving script", 0);
        return error;
    }
    if (!filename)
    {
        modified = 0;
        if (editorMode == dialogEditingMode)
        {
            fileNameControl->CopyText(dialogName, sizeof(dialogName));
            sprintf(title, "Dialog Editor (%s)", dialogName);
        }
        else
        {
            sprintf(title, "Dialog Editor");
        }
        titleControl->SetText(title, 1);
    }
    return nullptr;
}

const char* DialogEditor::LoadScript(const char* path)
{
    const char* error;
    CFile* file = g_openFile(path, fileReadMode, &error);
    if (!file)
    {
        ShowUtf8MessageBox("Dialog Editor", "Error loading INI file", 0);
        fileNameControl->SetText(filePath, 1);
        return error;
    }

    char contents[scriptBufferCapacity];
    unsigned int bytesRead = 0;
    error = file->Read(contents, sizeof(contents), &bytesRead);
    contents[bytesRead] = '\0';
    delete file;
    RemoveCarriageReturns(contents, sizeof(contents));
    if (error && error != g_errorReadPastEnd)
    {
        ShowUtf8MessageBox("Dialog Editor", "Error loading INI file", 0);
        fileNameControl->SetText(filePath, 1);
        return error;
    }

    CopyString(filePath, path);
    fileNameControl->SetText(filePath, 1);
    scriptTextControl->SetText(contents, 1);
    suppressNextTextChange = 1;
    UpdateDialogEditorTitle(*this);
    return nullptr;
}

void DialogEditor::RefreshPreview()
{
    if (!g_uiRootWindow->HasChild(previewDialog))
        previewDialog = nullptr;

    Rect16 savedBounds;
    savedBounds.left = 0;
    savedBounds.top = 0;
    savedBounds.right = -1;
    savedBounds.bottom = -1;
    unsigned int selectedTab = 1;
    if (previewDialog)
    {
        previewDialog->GetBounds(&savedBounds);
        selectedTab = previewDialog->interfaceState;
        g_mapView->InvalidateRectangle(&g_mapView->viewport);
        delete previewDialog;
        previewDialog = nullptr;
    }
    if (editorMode != ScriptMode)
        return;

    char name[256];
    char parametersName[256];
    const char* basename = filePath;
    if (const char* slash = strrchr(basename, '/'))
        basename = slash + 1;
    strcpy(name, basename);
    if (char* extension = strchr(name, '.'))
        *extension = '\0';
    strcpy(parametersName, name);
    strcat(parametersName, " Params");
    SaveScript("TempDlg.ini");
    previewDialog = new InterfaceDialog(g_uiRootWindow);
    previewDialog->LoadFromFile("TempDlg.ini", name, parametersName,
                               reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    previewDialog->Initialize();
    if (savedBounds.left > savedBounds.right || savedBounds.top > savedBounds.bottom)
    {
        previewDialog->GetBounds(&savedBounds);
        Rect16 shiftedBounds;
        shiftedBounds.left = static_cast<short>(savedBounds.left + 50);
        shiftedBounds.top = static_cast<short>(savedBounds.top + 100);
        shiftedBounds.right = static_cast<short>(savedBounds.right + 50);
        shiftedBounds.bottom = static_cast<short>(savedBounds.bottom + 100);
        previewDialog->SetBounds(&shiftedBounds, 1, 1);
    }
    else
    {
        previewDialog->SetBounds(&savedBounds, 1, 1);
    }
    previewDialog->SelectTab(selectedTab);
    g_uiRootWindow->BringChildToFront(this, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(scriptTextControl);
}

int DialogEditor::ConfirmSaveChanges()
{
    if (!modified)
        return 1;
    int response = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
    if (response == IDYES)
    {
        SaveScript(nullptr);
        return 1;
    }
    if (response == IDNO)
    {
        modified = 0;
        return 1;
    }
    return 0;
}

int DialogEditor::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    char scratch[256];
    char candidate[256];
    char captionPath[256];
    unsigned int senderId = notification.source ? notification.source->GetId() : 0;
    switch (notification.notificationCode)
    {
    case TextChanged:
        if (notification.source == scriptTextControl)
        {
            if (!suppressNextTextChange)
                PostNotification(this, RefreshPreviewCommand, 0, 0, 200);
            if (!modified && !suppressNextTextChange)
            {
                modified = 1;
                if (editorMode == ScriptMode)
                {
                    fileNameControl->CopyText(captionPath, sizeof(captionPath));
                    sprintf(scratch, "Dialog Editor (%s) *", captionPath);
                }
                else
                {
                    sprintf(scratch, "Dialog Editor");
                }
                titleControl->SetText(scratch, 1);
            }
            else
            {
                suppressNextTextChange = 0;
            }
        }
        break;
    case 0x0e:
        if (!dialogFileList || notification.source != dialogFileList ||
            dialogFileList->lastSelectedIndex >= dialogFileList->itemCount)
            break;
        if (editorMode != DirectoryMode)
            return 0;
        CopyString(candidate, filePath);
        AppendString(candidate, dialogFileList->items[dialogFileList->lastSelectedIndex].text);
        goto openFile;
    case TextCommitted:
        if (senderId != FilePathControlId)
            break;
        fileNameControl->CopyText(candidate, sizeof(candidate));
        if (candidate[StringLength(candidate) - 1] != '/')
            goto openFile;
        if (editorMode == ScriptMode && modified)
        {
            int response = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
            if (response == IDYES)
                SaveScript(nullptr);
            else if (response == IDNO)
                modified = 0;
            else
                break;
        }
        if (PopulateDialogFileList(candidate))
        {
            fileNameControl->SetText(filePath, 1);
            break;
        }
        CopyString(filePath, candidate);
        goto directoryOpened;
    case RefreshPreviewCommand:
        RefreshPreview();
        break;
    case ButtonClicked:
        if (senderId >= FirstNavigationCommand && senderId <= LastNavigationCommand &&
            modified && editorMode == ScriptMode)
        {
            int response = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
            if (response == IDYES)
                SaveScript(nullptr);
            else if (response == IDNO)
                modified = 0;
            else
                return 0;
        }
        if (senderId >= FirstTemplateButtonId && senderId <= LastTemplateButtonId && editorMode == ScriptMode)
        {
            if (notification.source)
            {
                CUIImgButton* button = static_cast<CUIImgButton*>(
                    notification.source->CastTo(g_classNameCUIImgButton));
                if (button)
                    InsertControlFromTemplate(button->contentImage->text);
            }
            return 0;
        }
        switch (senderId)
        {
        case SaveCommand:
            if (editorMode == ScriptMode)
                SaveScript(nullptr);
            break;
        case NavigateReferenceCommand:
            if (editorMode == ScriptMode)
                NavigateObjectReference();
            break;
        case ParentDirectoryControlId:
        {
            CopyString(scratch, filePath);
            char* slash = FindLastStringCharacter(scratch, '/');
            if (!slash)
                break;
            if (slash == scratch + StringLength(scratch) - 1 &&
                slash != FindStringCharacter(scratch, '/'))
            {
                *slash = '\0';
                slash = FindLastStringCharacter(scratch, '/');
            }
            if (!slash)
                break;
            slash[1] = '\0';
            if (editorMode == ScriptMode && !ConfirmSaveChanges())
                break;
            if (PopulateDialogFileList(scratch))
            {
                fileNameControl->SetText(filePath, 1);
                break;
            }
            CopyString(filePath, scratch);
            goto directoryOpened;
        }
        }
        break;
    }
    return InterfaceDialog::HandleEvent(event);
openFile:
    if (editorMode == ScriptMode && modified)
    {
        int response = ShowUtf8MessageBox("Script Editor", "Save changes?", MB_YESNOCANCEL);
        if (response == IDYES)
            SaveScript(nullptr);
        else if (response == IDNO)
            modified = 0;
        else
            return InterfaceDialog::HandleEvent(event);
    }
    if (LoadScript(candidate))
        return InterfaceDialog::HandleEvent(event);
    editorMode = ScriptMode;
    SelectTab(ScriptMode);
    RefreshPreview();
    UpdateTitle();
    return InterfaceDialog::HandleEvent(event);
directoryOpened:
    fileNameControl->SetText(filePath, 1);
    editorMode = DirectoryMode;
    SelectTab(DirectoryMode);
    RefreshPreview();
    UpdateTitle();
    return InterfaceDialog::HandleEvent(event);
}

void DialogEditor::NavigateObjectReference()
{
    char section[256];
    char heading[256];
    char line[256];
    char text[ScriptCapacity];
    scriptTextControl->CopyText(text, ScriptCapacity);
    int caret = scriptTextControl->caretPosition;
    int offset = 0;
    CopyString(section, kEmptyTextLiteral);
    for (;;)
    {
        char* start = text + offset;
        char* next = strstr(start, "\n[");
        if (!next)
            next = start + StringLength(start);
        offset = static_cast<int>(next - text) + 1;
        if (offset > caret)
            break;
        char* close = FindStringCharacter(next, ']');
        if (!close)
            return;
        *close = '\0';
        CopyString(section, next + 2);
        *close = ']';
    }
    if (static_cast<unsigned int>(StringLength(section)) >= 8 &&
        CompareStringsIgnoreAsciiCase(
            reinterpret_cast<const unsigned char*>(section + StringLength(section) - 8),
            reinterpret_cast<const unsigned char*>(" objects")) == 0)
    {
        int lineOffset = scriptTextControl->caretPosition;
        while (lineOffset >= 0 && text[lineOffset] != '\n' && text[lineOffset] != '\r')
            --lineOffset;
        char* lineStart = text + lineOffset + 1;
        char* lineEnd = FindStringCharacter(lineStart, '\n');
        if (lineEnd)
        {
            if (lineEnd != lineStart && lineEnd[-1] < ' ')
                --lineEnd;
            *lineEnd = '\0';
        }
        CopyString(line, lineStart);
        if (lineEnd)
            *lineEnd = '\n';
        CopyString(heading, "\n[");
        AppendString(heading, line);
        AppendString(heading, kClosingSquareBracketText);
        char* first = strstr(text, heading);
        if (!first)
            return;
        first += StringLength(heading);
        while (*first <= ' ')
            ++first;
        char* end = FindStringCharacter(first, '[');
        if (!end)
            end = first + StringLength(first);
        while (end[-1] <= ' ')
            --end;
        while (end[-1] > ' ')
            --end;
        scriptTextControl->SetCaretPosition(static_cast<unsigned int>(first - text), false, false);
        scriptTextControl->EnsureTextPositionVisible(static_cast<unsigned int>(end - text) + 1, true);
        return;
    }
    char* objects = strstr(text, "bjects]");
    char* search = strstr(text, "bjects]");
    if (!search)
        return;
    char* found = strstr(search, section);
    if (!found)
        return;
    while (found[StringLength(section)] > ' ')
    {
        found = strstr(found + StringLength(section), section);
        if (!found)
            return;
    }
    unsigned int selection = static_cast<unsigned int>(found - text);
    scriptTextControl->SetCaretPosition(selection, false, false);
    scriptTextControl->EnsureTextPositionVisible(static_cast<unsigned int>(objects - text), true);
    scriptTextControl->EnsureTextPositionVisible(selection, true);
}

const char* InsertDialogControlSection(char* text, const char* name, const char* contents, const char* relativeTo)
{
    char sectionName[256];
    char* entry = strstr(text, "bjects]");
    if (entry)
    {
        entry = strstr(entry, relativeTo);
        while (entry)
        {
            int length = StringLength(relativeTo);
            if (static_cast<signed char>(entry[length]) <= ' ')
                break;
            length = StringLength(relativeTo);
            entry = strstr(entry + length, relativeTo);
        }
    }
    if (!entry)
        return g_invalidCompressionArgumentError;

    while (*entry != '\n')
        ++entry;
    ++entry;
    int tailSize = StringLength(entry) + 1;
    int nameLength = StringLength(name);
    MoveMemory(entry + nameLength + 1, entry, tailSize);
    nameLength = StringLength(name);
    CopyMemory(entry, name, nameLength);
    nameLength = StringLength(name);
    CopyMemory(entry + nameLength, kDumpLineBreak, 1);

    CopyString(sectionName, "\n[");
    AppendString(sectionName, relativeTo);
    AppendString(sectionName, kClosingSquareBracketText);
    char* section = strstr(text, sectionName);
    if (!section)
        return g_iniInvalidIntegerError;
    section += StringLength(sectionName);
    while (static_cast<signed char>(*section) <= ' ')
        ++section;

    char* nextSection = FindStringCharacter(section, '[');
    if (!nextSection)
        nextSection = section + StringLength(section);
    tailSize = StringLength(nextSection) + 1;
    nameLength = StringLength(name);
    int contentsLength = StringLength(contents);
    MoveMemory(nextSection + nameLength + contentsLength + 3, nextSection, tailSize);
    *nextSection = '[';
    nameLength = StringLength(name);
    CopyMemory(nextSection + 1, name, nameLength);
    nameLength = StringLength(name);
    CopyMemory(nextSection + nameLength + 1, "]\n", 2);
    contentsLength = StringLength(contents);
    nameLength = StringLength(name);
    CopyMemory(nextSection + nameLength + 3, contents, contentsLength);
    return nullptr;
}

const char* InsertRelativeDialogControl(char* text, const char* sourcePath, DialogControlPlacement* placement,
    CWindow* parent, const char* prefix)
{
    const char* error;
    CFile* volatile file = g_openFile("TempDlg.ini", fileWriteMode, &error);
    if (error)
        return error;
    error = file->Write(text, StringLength(text), nullptr);
    delete file;
    if (error)
        return error;

    IniFile ini(100, 1000, g_memoryPointerPool, 0);
    error = ini.LoadFromFile("TempDlg.ini");
    if (error)
        return error;

    const char* basename = strrchr(sourcePath, '/');
    basename = basename ? basename + 1 : sourcePath;
    char templateName[256];
    char parameterSection[256];
    stl::copy(basename, basename + strlen(basename) + 1, templateName);
    if (char* extension = strchr(templateName, '.'))
        *extension = '\0';
    const unsigned int templateNameLength = strlen(templateName);
    stl::copy(templateName, templateName + templateNameLength, parameterSection);
    const char suffix[] = " Params";
    stl::copy(suffix, suffix + sizeof(suffix), parameterSection + templateNameLength);

    TemplatePropertyReader properties(&ini, parameterSection, templateName);
    InterfaceDialog* temporaryDialog = new InterfaceDialog(g_uiRootWindow);
    CWindow* control = nullptr;
    properties.SelectSection(placement->referenceSection);
    error = DispatchPropertyTypeHandler(&control, temporaryDialog, &properties,
        reinterpret_cast<const ControlDefinitionHandler*>(kSharedDialogArgumentBlock));
    if (error)
    {
        properties.ReleaseResources();
        return g_invalidCompressionArgumentError;
    }

    Rect16 rect;
    control->GetBounds(&rect);
    short shift;
    switch (placement->direction)
    {
    case controlAbove:
    case controlBelow:
        shift = static_cast<short>(placement->distance - rect.top + rect.bottom + 1);
        if (placement->direction == controlAbove)
            shift = static_cast<short>(-shift);
        rect.top = static_cast<short>(rect.top + shift);
        rect.bottom = static_cast<short>(rect.bottom + shift);
        break;
    case controlLeft:
    case controlRight:
        shift = static_cast<short>(placement->distance - rect.left + rect.right + 1);
        if (placement->direction == controlLeft)
            shift = static_cast<short>(-shift);
        rect.left = static_cast<short>(rect.left + shift);
        rect.right = static_cast<short>(rect.right + shift);
        break;
    case controlInset:
        rect.left = static_cast<short>(rect.left + placement->distance);
        rect.top = static_cast<short>(rect.top + placement->distance);
        rect.right = static_cast<short>(rect.right - placement->distance);
        rect.bottom = static_cast<short>(rect.bottom - placement->distance);
        break;
    default:
        delete temporaryDialog;
        properties.ReleaseResources();
        return g_invalidCompressionArgumentError;
    }

    CUIControl* layoutControl = static_cast<CUIControl*>(control);
    short leftWeight = layoutControl->leftResizeWeight;
    short widthWeight = layoutControl->widthResizeWeight;
    short rightWeight = layoutControl->rightResizeWeight;
    short topWeight = layoutControl->topResizeWeight;
    short heightWeight = layoutControl->heightResizeWeight;
    short bottomWeight = layoutControl->bottomResizeWeight;
    switch (placement->direction)
    {
    case controlAbove:
        if (heightWeight > topWeight && heightWeight > bottomWeight)
            stl::swap(bottomWeight, heightWeight);
        break;
    case controlBelow:
        if (heightWeight > topWeight && heightWeight > bottomWeight)
            stl::swap(topWeight, heightWeight);
        break;
    case controlLeft:
        if (widthWeight > leftWeight && widthWeight > rightWeight)
            stl::swap(rightWeight, widthWeight);
        break;
    case controlRight:
        if (widthWeight > leftWeight && widthWeight > rightWeight)
            stl::swap(leftWeight, widthWeight);
        break;
    }

    const unsigned int idGroupMask = 0xff000000u;
    const unsigned int defaultHighestId = 0x2001;
    unsigned int highestId = 0;
    for (CWindow* child = parent->lastChild; child; child = child->previousSibling)
    {
        if ((child->GetId() & idGroupMask) == (placement->idGroup << 24))
        {
            if (child->GetId() > highestId)
                highestId = child->GetId();
        }
    }
    if (!highestId)
        highestId = defaultHighestId;

    char sectionContents[1024];
    sprintf(sectionContents,
        "%sRectWH = %d, %d, %d, %d\nHAlign = %d, %d, %d\nVAlign = %d, %d, %d\nId = 0x%X\n\n",
        prefix, static_cast<int>(rect.left), static_cast<int>(rect.top),
        static_cast<int>(static_cast<short>(rect.right - rect.left + 1)),
        static_cast<int>(static_cast<short>(rect.bottom - rect.top + 1)),
        static_cast<int>(leftWeight), static_cast<int>(widthWeight), static_cast<int>(rightWeight),
        static_cast<int>(topWeight), static_cast<int>(heightWeight), static_cast<int>(bottomWeight), highestId + 1);
    InsertDialogControlSection(text, placement->name, sectionContents, placement->referenceSection);
    delete temporaryDialog;
    properties.ReleaseResources();
    return nullptr;
}

const char* DialogEditor::InsertControl(const char* templateContents)
{
    CUITextW* relativeControl = static_cast<CUITextW*>(FindChildOfClass(RelativeControlId, g_cUITextWClassName));
    CUITextW* distanceControl = static_cast<CUITextW*>(FindChildOfClass(DistanceControlId, g_cUITextWClassName));
    CUITextW* idGroupControl = static_cast<CUITextW*>(FindChildOfClass(IdGroupControlId, g_cUITextWClassName));
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(NameControlId, g_cUITextWClassName));

    DialogControlPlacement placement;
    nameControl->CopyText(placement.name, sizeof(placement.name));
    relativeControl->CopyText(placement.referenceSection, sizeof(placement.referenceSection));
    placement.direction = GetSelectedRadioButtonId(DirectionRadioGroup) - 1;
    placement.distance = static_cast<short>(ReadNumber(distanceControl));
    placement.idGroup = ReadNumber(idGroupControl);
    if (!StringLength(placement.name) || !StringLength(placement.referenceSection))
    {
        ShowUtf8MessageBox("Dialog Editor", "The 'Relative to' and 'Name' fields can't be empty!", MB_OK);
        return nullptr;
    }

    char script[ScriptCapacity];
    scriptTextControl->CopyText(script, sizeof(script));
    if (HasControlSection(script, placement.name))
    {
        ShowUtf8MessageBox("Dialog Editor", "A control with that name already exists!", MB_OK);
        return nullptr;
    }

    const char* error = InsertRelativeDialogControl(script, filePath, &placement, previewDialog, templateContents);
    scriptTextControl->SetText(script, sizeof(script));
    RefreshPreview();
    return error;
}

void DialogEditor::AddControlTemplateButton(unsigned int index, const char* filename)
{
    char caption[256];
    CopyString(caption, kCreateCaptionPrefix);
    AppendString(caption, filename);
    *FindStringCharacter(caption, '.') = '\0';

    const short left = (index & 1) ? SecondColumnLeft : FirstColumnLeft;
    const short right = left + ButtonWidth - 1;
    const short top = static_cast<short>(index) / 2 * RowSpacing + FirstRowTop;
    const short bottom = top + ButtonHeight - 1;

    CUIImgButton* button = new CUIImgButton(this, nullptr, VisibleWindowFlag, 0, 0);
    button->cleanupCallback = ReleaseImageButtonDrawable;
    button->SetImage(nullptr, -1, -1, "AAAB", 1);
    button->bounds[0] = left;
    button->bounds[1] = top;
    button->bounds[2] = right;
    button->bounds[3] = bottom;
    button->leftResizeWeight = 1;
    button->widthResizeWeight = 0;
    button->rightResizeWeight = 0;
    button->topResizeWeight = 0;
    button->heightResizeWeight = 0;
    button->bottomResizeWeight = 1;
    button->flags = VisibleWindowFlag;
    button->controlId = TemplateButtonIdBase + index;

    CButtonImage* background = new CButtonImage;
    background->ConfigureImageDimensionsAndRows(right - left + 1, bottom - top + 1, 2, 1);
    background->lightColors[0] = White;
    background->lightColors[1] = Black;
    background->darkColors[0] = Black;
    background->darkColors[1] = White;
    background->fillColors[0] = ButtonFill;
    background->fillColors[1] = PressedButtonFill;
    background->colorTableRow = 2;
    background->colorTableRowCompanion = 1;

    CFont* font;
    g_resourceManager->AcquireResource(FontResourceType, "fonts/Tahoma14b.apf", &font, -1);
    CTextImage* label = new CTextImage;
    label->Initialize(caption, font, reinterpret_cast<CImage*>(background));
    label->ownsFont = 0;
    label->textOffsets[0][0] = 3;
    label->textOffsets[0][1] = 2;
    button->valueCount = label->GetCellHeight();
    button->frameWidth = label->GetWidth();
    button->frameHeight = label->GetRows();
    button->contentImage = label;

    if (label->HasTransparency())
        button->ModifyFlags(DisabledWindowFlag, 0, 0);
    else
        button->ModifyFlags(0, DisabledWindowFlag, 0);
}

void DialogEditor::InsertControlFromTemplate(const char* command)
{
    char filename[256];
    CopyString(filename, "interface/");
    AppendString(filename, command + StringLength(kCreateCaptionPrefix));
    AppendString(filename, ".tml");

    const char* error;
    // volatile keeps the null check of delete, which the earlier Read call would let the compiler drop.
    CFile* volatile file = g_openFile(filename, ReadOnlyFileMode, &error);
    if (error)
    {
        ShowUtf8MessageBox("Dialog Editor", "Could not open template file!", MB_OK);
        return;
    }

    char contents[TemplateCapacity];
    unsigned int bytesRead = 0;
    file->Read(contents, sizeof(contents), &bytesRead);
    contents[bytesRead] = '\0';
    delete file;
    if (InsertControl(contents))
        ShowUtf8MessageBox("Dialog Editor", kControlInsertionError, MB_OK);
}

void DialogEditor::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != editorKeyDownMessage)
        return;

    if (static_cast<CDesktop*>(g_uiRootWindow)->GetFocus() != scriptTextControl)
        return;

    const unsigned int virtualKey = key & virtualKeyMask;
    if (virtualKey == 'S')
    {
        if (g_keyboardInput->IsKeyDown(VK_CONTROL))
            SaveScript(nullptr);
    }
    else if (virtualKey == VK_F2)
    {
        NavigateObjectReference();
    }
}

DialogEditor::~DialogEditor()
{
    g_deleteFile("TempDlg.ini");

    if (!g_uiRootWindow->HasChild(previewDialog))
        previewDialog = nullptr;

    if (previewDialog && g_mapView)
        g_mapView->InvalidateRectangle(&g_mapView->viewport);

    if (previewDialog)
    {
        delete previewDialog;
        previewDialog = nullptr;
    }
}
