#include "editor/SequenceEditor.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/MapEditorGame.h"
#include "editor/MapValidation.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptCompiler.h"
#include "engine/Sequence.h"
#include "game/NamedQuery.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapFileCodec.h"
#include "world/MapResourceData.h"
#include "world/SmartPathfinderBuilder.h"

#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum SequenceMode
{
    MapSequences = 0,
    CurrentGameSequences = 1
};

enum SequenceEditorTab
{
    PropertiesTab = 1,
    ScriptTab = 2
};

enum SequenceEditorControl
{
    TitleEdit = 0x1000603,
    DescriptionEdit = 0x1000606,
    ExistingSequenceButton = 0x1000607,
    EnabledCheckBox = 0x1000611,
    ScriptEdit = 0x2000609
};

enum FileOpenMode
{
    OpenForReading = 1,
    OpenNewFile = 15
};

const unsigned int WindowDisabledFlag = 0x200;
const unsigned int ScriptTextCapacity = 0x10000;
const int SequencePrefixLength = 3;

void* const SequenceSortContext = reinterpret_cast<void*>(1);

// Every browser that owns property entries is a window that starts with its browser interface.
struct BrowserWindow : public CBrowser, public CWindow
{
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

stl::deque<SequenceRecord>& GetSequences(int sequenceMode)
{
    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    return sequenceMode == CurrentGameSequences ? game->redoRecords : game->undoRecords;
}

// Returns the number of sequences when none is stored in the file.
unsigned int FindSequenceIndex(const stl::deque<SequenceRecord>& sequences, const char* filename)
{
    unsigned int index = 0;
    while (index < sequences.size() && strcmp(filename, sequences[index].filename.c_str()) != 0)
        ++index;
    return index;
}

// Kept out of line: inlined after a use of the file, the compiler drops the test for a file that did not open.
__declspec(noinline) static void CloseFile(CFile* file)
{
    delete file;
}

// Creates the sequence folder and an empty sequence list for a game that has none yet.
const char* CreateCurrentGameSequenceStorage()
{
    g_createDirectory("CurrentGame/", "Sequences");

    const char* error;
    CFile* file = g_openFile("Sequences.xml", OpenNewFile, &error);
    if (error)
        return error;

    const char* emptyList = "<sequences></sequences>";
    file->Write(emptyList, StringLength(emptyList), nullptr);
    CloseFile(file);
    return nullptr;
}

enum
{
    GameSequences = 1
};

enum SequenceControlId
{
    sequenceTitleControlId = 0x1000603,
    sequenceWizardControlId = 0x1000604,
    sequenceWizardBackgroundId = 0x1000605,
    sequenceDescriptionControlId = 0x1000606,
    sequenceScriptControlId = 0x2000609,
    sequenceEnabledControlId = 0x1000611
};

enum
{
    rewriteFileMode = 14,
    maximumScriptLength = 65536
};

struct SequenceScriptFile
{
    CFile* file;

    explicit SequenceScriptFile(CFile* openedFile) : file(openedFile)
    {
    }

    ~SequenceScriptFile()
    {
        delete file;
    }
};

enum
{
    gameSequenceMode = 1,
    sequenceOptionControlId = 0x1000607,
    sequenceFilenameLimit = 0xffffff,
    sequenceInsertionMode = 3,
    disabledControlFlag = 0x200
};

stl::deque<SequenceRecord>& GetEditedSequences(int mode)
{
    MapEditorGame* editor = static_cast<MapEditorGame*>(g_game);
    return mode == gameSequenceMode ? editor->redoRecords : editor->undoRecords;
}

void InsertNewSequenceBrowser(CBrowser* owner, CUIAdvBrowseable* browser, SequenceBrowser* newBrowser)
{
    owner->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(newBrowser)),
        static_cast<CUITreeBrowseable*>(browser->GetParentBrowseable()), sequenceInsertionMode);
}

enum
{
    currentGameSequenceMode = 1,
    sequenceScriptTab = 2,
    keyReleaseMessage = 0x202,
    compileSequenceAction = 0x19,
    sequenceTitleControl = 0x01000603,
    primaryOptionTextControl = 0x01000606,
    secondaryOptionTextControl = 0x01000604,
    optionBackgroundControl = 0x01000605,
    optionToggleControl = 0x01000611,
    deleteSequenceControl = 0x01000607,
    scriptInputControl = 0x02000609,
    compileSequenceControl = 0x0200060a,
    scriptOutputControl = 0x0200060c,
    caretCoordinatesControl = 0x02000855,
    textChangedNotification = 0x02babde1,
    controlActivatedNotification = 0x12345604,
    optionControlFlag = 2,
    createdSequenceButtonFlag = 0x200,
    insertAfter = 3
};

enum
{
    sequenceScriptEditorId = 0x02000609,
    compilationStatusTextId = 0x0200060c,
    scriptBufferSize = 65536,
    scriptTabWidth = 1
};

stl::string BuildSequenceSource(const char* scriptText)
{
    return BuildQueryScriptDeclarations() + scriptText + "\n}";
}

void ShowTranslatedStatus(CUITextW* statusText, const char* message)
{
    statusText->SetText(GetTranslatedStringData(
        g_gameLocalization->TranslateNoteText(stl::string(message), stl::string(""))), 1);
}

enum
{
    scriptTabId = 2,
    compileScriptAction = 0x19
};

constexpr unsigned int kControlChangedNotification = 0x02babde1;
constexpr unsigned int kControlCommandNotification = 0x12345604;
constexpr unsigned int kDeleteSequenceControlId = 0x01000607;
constexpr unsigned int kSequenceOptionsControlId = 0x01000611;
constexpr unsigned int kScriptInputControlId = 0x02000609;
constexpr unsigned int kCompileScriptControlId = 0x0200060a;
constexpr unsigned int kScriptFeedbackControlId = 0x0200060c;
constexpr unsigned int kCaretCoordinatesControlId = 0x02000855;

enum NodePlacement
{
    PlaceAsLastRoot = 2,
    PlaceAsChild = 3
};

const int kSequenceSortContext = 1;

void InsertEntry(CBrowser* tree, CUITreeBrowseable* root, SequenceBrowser* entry)
{
    RegisterEditorObject(entry);
    tree->InsertNode(entry, root, PlaceAsChild);
}

void AddSequenceEntry(CBrowser* tree, CUITreeBrowseable* root, const SequenceRecord& record, int mode)
{
    SequenceBrowser* entry = new SequenceBrowser(
        record.title.empty()
            ? g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral).c_str()
            : record.title.c_str(),
        record.filename.c_str(), mode);
    InsertEntry(tree, root, entry);
}

void AddNewSequenceEntry(CBrowser* tree, CUITreeBrowseable* root, int mode)
{
    SequenceBrowser* entry = new SequenceBrowser(
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(kNewSequenceCaption, kEmptyTextLiteral)),
        nullptr, mode);
    InsertEntry(tree, root, entry);
}

enum SequenceBrowserMode
{
    BrowseCurrentMapSequences = 0,
    BrowseGameSequences = 1
};

bool HasBrowserName(const CUIAdvBrowseable* browseable, const char* name)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(browseable->storedText),
        reinterpret_cast<const unsigned char*>(name)) == 0;
}

CUIAdvBrowseable* FindNamedBrowseable(CBrowseable* node, const char* name)
{
    if (!node)
    {
        return nullptr;
    }
    CUIAdvBrowseable* browseable =
        static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
    return browseable && HasBrowserName(browseable, name) ? browseable : nullptr;
}

enum
{
    kSequenceModeWithFallback = 0,
    kFallbackSequenceSource = 1,
    kScriptFileOpenMode = 1,
    kScriptBufferSize = 65536
};

int CountSequenceTitles(const stl::deque<SequenceRecord>& sequences, const stl::string& title)
{
    int count = 0;
    for (const SequenceRecord& sequence : sequences)
    {
        if (sequence.title == title)
        {
            ++count;
        }
    }
    return count;
}

void ReportSequenceError(
    const stl::string& message, const char* diagnostic, int diagnosticFlag, int* errors,
    void (*report)(const stl::string*, const char*, int))
{
    if (errors)
    {
        ++*errors;
    }
    if (report)
    {
        report(&message, diagnostic, diagnosticFlag);
    }
}
}

int SequenceEditorDialog::Initialize()
{
    if (sequenceMode == CurrentGameSequences && !g_fileExists("CurrentGame/Sequences"))
    {
        if (const char* error = CreateCurrentGameSequenceStorage())
            return reinterpret_cast<int>(error);
    }

    if (sequenceFilename)
    {
        sequenceIndex = FindSequenceIndex(GetSequences(sequenceMode), sequenceFilename);
    }
    else
    {
        CWindow* button = static_cast<CUIControl*>(FindChildOfClass(ExistingSequenceButton, g_classNameCUIImgButton));
        button->ModifyFlags(WindowDisabledFlag, 0, 1);
    }

    InstallFallbackEditCharacterSet(static_cast<CUITextW*>(FindChildOfClass(DescriptionEdit, g_cUITextWClassName)));

    int result = UpdatingPropertyDialog::Initialize();
    ClearQueuedDialogAndComboEvents();
    SynchronizeOptionControlFlags();

    CObject* container = GetParentWindow();
    CUIAdvPropertyDlg* propertyWindow = container
        ? static_cast<CUIAdvPropertyDlg*>(container->CastTo(g_cuiAdvPropertyDlgClassName))
        : nullptr;
    if (!propertyWindow)
        return reinterpret_cast<int>(g_variantSelectionError);

    if (!sequenceFilename)
    {
        SelectTab(PropertiesTab);
        return result;
    }

    SelectTab(propertyWindow->layoutMode);
    if (propertyWindow->layoutMode == ScriptTab)
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(FindChildById(ScriptEdit));
    return result;
}

void SequenceEditorDialog::HandlePropertyNotification(const char* notification)
{
    if (strncmp(notification, g_sequenceChangedFormat, SequencePrefixLength) == 0 &&
        strcmp(notification + SequencePrefixLength, sequenceFilename) == 0)
    {
        Refresh();
    }
    else if (strcmp(notification, g_reindexSequencesCommand) == 0)
    {
        sequenceIndex = FindSequenceIndex(GetSequences(sequenceMode), sequenceFilename);
    }

    if (strcmp(notification, g_sortSequencesCommand) == 0)
        SortBrowseableChildren(browseable->GetParentBrowseable(), SequenceSortContext);
}

void SequenceEditorDialog::Refresh()
{
    if (!sequenceFilename)
        return;

    CUITextW* titleEdit = static_cast<CUITextW*>(FindChildOfClass(TitleEdit, g_cUITextWClassName));
    CUITextW* descriptionEdit = static_cast<CUITextW*>(FindChildOfClass(DescriptionEdit, g_cUITextWClassName));
    CUITextW* scriptEdit = static_cast<CUITextW*>(FindChildOfClass(ScriptEdit, g_cUITextWClassName));
    CUIButton* enabledCheckBox = static_cast<CUIButton*>(FindChildOfClass(EnabledCheckBox, g_cUIButtonClassName));

    const SequenceRecord& sequence = GetSequences(sequenceMode)[sequenceIndex];
    titleEdit->SetText(sequence.title.c_str(), 1);
    descriptionEdit->SetText(sequence.description.c_str(), 1);
    enabledCheckBox->SetValue(sequence.enabled != 0, 1);

    const char* error;
    CFile* file = g_openFile(sequenceFilename, OpenForReading, &error);
    char script[ScriptTextCapacity];
    unsigned int scriptLength;
    file->Read(script, ScriptTextCapacity - 1, &scriptLength);
    script[scriptLength] = '\0';
    CloseFile(file);

    scriptEdit->SetText(script, 1);
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

// Compiler gap: not proven equal to the original (different: 186 of 269 trials agree. First difference: memory at 0x34: original leaves 0x1001a400, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
int SequenceEditorDialog::ApplyChanges()
{
    CUITextW* titleControl = static_cast<CUITextW*>(FindChildOfClass(sequenceTitleControlId, g_cUITextWClassName));
    FindChildOfClass(sequenceWizardControlId, g_cUITextWClassName);
    FindChildOfClass(sequenceWizardBackgroundId, g_cUIBkgndClassName);
    CUITextW* descriptionControl =
        static_cast<CUITextW*>(FindChildOfClass(sequenceDescriptionControlId, g_cUITextWClassName));
    CUITextW* scriptControl = static_cast<CUITextW*>(FindChildOfClass(sequenceScriptControlId, g_cUITextWClassName));
    CUIButton* enabledButton =
        static_cast<CUIButton*>(FindChildOfClass(sequenceEnabledControlId, g_cUIButtonClassName));

    SequenceRecord& sequence = GetSequences(sequenceMode)[sequenceIndex];
    const char* error;
    __declspec(align(16)) char text[maximumScriptLength];
    {
    SequenceScriptFile scriptFile(g_openFile(sequenceFilename, rewriteFileMode, &error));
    descriptionControl->CopyText(text, sizeof(text) - 1);
    sequence.description = text;
    sequence.enabled = enabledButton->value != 0;

    scriptControl->CopyText(text, sizeof(text));
    if (strlen(text) != 0)
    {
        error = scriptFile.file->Write(text, strlen(text), nullptr);
    }
    }

    titleControl->CopyText(text, sizeof(text) - 1);
    sequence.title = text;

    char browserPath[512];
    sprintf(browserPath, "%s/%s", sequenceMode == MapSequences ? "CurMap/Sequences" : "Sequences",
        sequenceFilename);
    if (text[0])
    {
        SetPropertyBrowserEntryText(browserPath, text);
    }
    else
    {
        SetPropertyBrowserEntryText(browserPath,
            g_gameLocalization->TranslateNoteText("Unnamed", kEmptyTextLiteral).data());
    }

    SortBrowseableChildren(browseable->GetParentBrowseable(1), reinterpret_cast<void*>(1));
    modified = 0;
    return 0;
}

// Compiler gap: not proven equal to the original (different: 62 of 243 trials agree. First difference: call #55: original calls 1002a600, rebuilt calls 00000000). The game runs the original machine code for this function.
void SequenceEditorDialog::CreateSequence()
{
    SequenceRecord* created = new SequenceRecord;
    GetEditedSequences(sequenceMode).push_back(*created);
    sequenceIndex = GetEditedSequences(sequenceMode).size() - 1;
    stl::deque<SequenceRecord>::iterator createdSequence = GetEditedSequences(sequenceMode).begin();
    stl::advance(createdSequence, sequenceIndex);
    SequenceRecord& sequence = *createdSequence;

    char path[512];
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(sequenceTitleControlId, g_cUITextWClassName));
    title->CopyText(path, sizeof(path) - 1);
    sequence.title = path;

    sprintf(path, "%s/%s",
        sequenceMode == gameSequenceMode ? "CurrentGame/sequences" : "CurrentMap/sequences", "seq");
    char* filenameNumber = path + strlen(path);
    for (unsigned int number = 0; number < sequenceFilenameLimit; ++number)
    {
        sprintf(filenameNumber, "%u.vs", number);
        if (!g_fileExists(path))
            break;
    }

    CUIAdvBrowseable* browser = browseable
        ? static_cast<CUIAdvBrowseable*>(browseable->CastTo(kAdventureBrowseableClassName)) : nullptr;
    browser->ReplaceStoredText(path);
    sequenceFilename = browser->storedText;
    sequence.filename = path;
    delete[] browser->text;
    if (!sequence.title.empty())
    {
        browser->text = new char[sequence.title.size() + 1];
        strcpy(browser->text, sequence.title.c_str());
    }
    else
    {
        browser->text = new char[strlen(g_gameLocalization->TranslateNoteText(
            "Unnamed", kEmptyTextLiteral).c_str()) + 1];
        strcpy(browser->text, g_gameLocalization->TranslateNoteText("Unnamed", kEmptyTextLiteral).c_str());
    }

    CBrowser* owner = browser->GetBrowseToken();
    InsertNewSequenceBrowser(owner, browser, new SequenceBrowser(GetTranslatedStringData(
        g_gameLocalization->TranslateNoteText("New sequence", kEmptyTextLiteral)), nullptr, sequenceMode));

    SequenceEditorOpenVisitor visitor(browser->GetBrowseToken(), browser->text, browser->storedText, sequenceMode);
    InsertPropertyBrowserEntry(sequenceMode == gameSequenceMode ? "Sequences" : "CurMap/Sequences",
        &visitor, sequenceInsertionMode);
    SortBrowseableChildren(browser->GetParentBrowseable(), reinterpret_cast<void*>(1));
    ApplyAndNotifyPropertyChange("SortSeq");

    CWindow* option = static_cast<CWindow*>(FindChildOfClass(sequenceOptionControlId, g_classNameCUIImgButton));
    option->ModifyFlags(0, disabledControlFlag, 1);
    ApplyChanges();
}

void SequenceBrowser::CreatePropertyDialog()
{
    propertyDialog = new SequenceEditorDialog(storedText, sequenceMode,
        static_cast<BrowserWindow*>(GetBrowseToken())->GetParentWindow(), this);
    CUIAdvBrowseable::CreatePropertyDialog();
}

CObject* SequenceEditorOpenVisitor::OpenSequenceBrowser(CBrowseable* selection)
{
    if (selection->GetBrowseToken() == excludedBrowser)
        return nullptr;

    return RegisterEditorObject(new SequenceBrowser(label, filename, sequenceMode));
}

void SequenceEditorDialog::DeleteEditedSequence()
{
    g_deleteFile(sequenceFilename);

    stl::deque<SequenceRecord>& sequences = GetEditedSequences(sequenceMode);
    stl::deque<SequenceRecord>::iterator edited = sequences.begin();
    for (unsigned int remaining = sequenceIndex; remaining != 0; --remaining)
        ++edited;
    sequences.erase(edited);

    char browserPath[1024];
    sprintf(browserPath, "%s/%s", sequenceMode == gameSequenceMode ? "Sequences" : "CurMap/Sequences",
        sequenceFilename);
    RemovePropertyBrowserEntry(browserPath, 0);
    BroadcastChange("reidx_seq");
}

// Compiler gap: not proven equal to the original (different: 19 of 144 trials agree. First difference: call #8: original calls 00007d0a, rebuilt calls 00100047). The game runs the original machine code for this function.
void SequenceEditorDialog::CompileSequenceScript()
{
    CUITextW* scriptEditor = static_cast<CUITextW*>(FindChildOfClass(sequenceScriptEditorId, g_cUITextWClassName));
    CUITextW* statusText = static_cast<CUITextW*>(FindChildOfClass(compilationStatusTextId, g_cUITextWClassName));

    char scriptText[scriptBufferSize];
    scriptEditor->CopyText(scriptText, scriptBufferSize - 1);

    CopyString(scriptText, BuildSequenceSource(scriptText).c_str());

    TextLexer lexer(scriptText, 0, scriptTabWidth);
    unsigned int bytecodeSize;
    void* bytecode = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &bytecodeSize, g_scriptCompilationOutput, g_scriptVoidTypeName);
    if (!bytecode)
    {
        unsigned int errorLine;
        unsigned int errorColumn;
        lexer.GetTokenLocation(&errorLine, &errorColumn);
        ShowTranslatedStatus(statusText, SkipDiagnosticPrefix(g_scriptCompilerDiagnostics->diagnosticBuffer));
        scriptEditor->SetCaretRowColumn(errorLine - 1, errorColumn - 1, 1, 0);
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(scriptEditor);
        return;
    }

    GetMemoryPool()->Free(bytecode);
    ShowTranslatedStatus(statusText, "Compiled successfully");
}

void SequenceEditorDialog::SynchronizeOptionControlFlags()
{
    CWindow* primaryText = static_cast<CWindow*>(FindChildOfClass(primaryOptionTextControl, g_cUITextWClassName));
    CWindow* secondaryText = static_cast<CWindow*>(FindChildOfClass(secondaryOptionTextControl, g_cUITextWClassName));
    CWindow* background = static_cast<CWindow*>(FindChildOfClass(optionBackgroundControl, g_cUIBkgndClassName));
    CUIButton* toggle = static_cast<CUIButton*>(FindChildOfClass(optionToggleControl, g_cUIButtonClassName));

    const bool checked = toggle->value != 0;
    const unsigned int setFlags = checked ? optionControlFlag : 0;
    const unsigned int clearFlags = checked ? 0 : optionControlFlag;
    primaryText->ModifyFlags(setFlags, clearFlags, 1);
    secondaryText->ModifyFlags(setFlags, clearFlags, 1);
    background->ModifyFlags(setFlags, clearFlags, 1);
}

void SequenceEditorDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (g_actionShortcuts.FindActionForKeyEvent(keyReleaseMessage, key, keyData) == compileScriptAction)
    {
        if (interfaceState != scriptTabId)
            SelectTab(scriptTabId);
        CompileSequenceScript();
        return;
    }
    HandleTabNavigation(message, key, keyData);
}

int SequenceEditorDialog::HandleEvent(void* event)
{
    auto* notification = static_cast<LayoutNotification*>(event);
    CObject* sourceObject = notification->source;
    CUIControl* control = sourceObject
        ? static_cast<CUIControl*>(sourceObject->CastTo(g_uiControlClassName))
        : nullptr;

    if (notification->code == kControlChangedNotification)
    {
        unsigned int sourceId = notification->source->GetId();
        if (sourceId == kScriptInputControlId)
        {
            auto* feedback = static_cast<CUITextW*>(
                FindChildOfClass(kScriptFeedbackControlId, g_cUITextWClassName));
            feedback->SetText(kEmptyTextLiteral, 1);
        }

        if (control->controlId != kScriptFeedbackControlId && control->controlId != kCaretCoordinatesControlId)
        {
            if (!sequenceFilename)
            {
                CreateSequence();
            }
            else
            {
                FormatDialogValue(this, "seq%s", sequenceFilename);
            }
        }
    }
    else if (notification->code == kControlCommandNotification)
    {
        if (control)
        {
            switch (control->controlId)
            {
            case kDeleteSequenceControlId:
                DeleteEditedSequence();
                return 0;

            case kSequenceOptionsControlId:
                SynchronizeOptionControlFlags();
                if (!sequenceFilename)
                {
                    CreateSequence();
                }
                else
                {
                    FormatDialogValue(this, "seq%s", sequenceFilename);
                }
                break;

            case kCompileScriptControlId:
                CompileSequenceScript();
                break;
            }
        }
    }
    else
    {
        auto* input = static_cast<CUITextW*>(FindChildOfClass(kScriptInputControlId, g_cUITextWClassName));
        auto* output = static_cast<CUITextW*>(FindChildOfClass(kCaretCoordinatesControlId, g_cUITextWClassName));

        int line;
        int column;
        input->GetTextPositionMetrics(input->caretPosition, nullptr, &line, &column, nullptr, nullptr);

        char coordinates[256];
        sprintf(coordinates, "%d,%d", line + 1, column + 1);
        output->SetText(coordinates, 1);
    }

    return UpdatingPropertyDialog::HandleEvent(event);
}

void PopulateSequenceBrowser(CBrowser* tree, CUITreeBrowseable* parent, int mode)
{
    const stl::string title = g_gameLocalization->TranslateNoteText("Sequences", kEditorTranslationSuffix);
    ConfiguredPropertiesEntry* root = new ConfiguredPropertiesEntry(title.c_str(), "Sequences", ClearSequences);
    tree->InsertNode(root, parent, PlaceAsLastRoot);

    stl::deque<SequenceRecord>& sequences = GetSequences(mode);
    for (stl::deque<SequenceRecord>::iterator sequence = sequences.begin(); sequence != sequences.end(); ++sequence)
    {
        AddSequenceEntry(tree, root, *sequence, mode);
    }
    AddNewSequenceEntry(tree, root, mode);
    SortBrowseableChildren(root, reinterpret_cast<void*>(kSequenceSortContext));
}

CUIAdvBrowseable* FindSequenceBrowserRoot(int mode, CBrowser* context)
{
    CBrowseable* node = context->GetFirstNode()->GetFirstChildBrowseable();
    if (mode == BrowseGameSequences)
    {
        do
        {
            if (CUIAdvBrowseable* sequence = FindNamedBrowseable(node, "Sequences"))
            {
                return sequence;
            }
            node = node->GetNextSiblingBrowseable();
        }
        while (node);
    }

    do
    {
        if (FindNamedBrowseable(node, "CurMap"))
        {
            node = node->GetFirstChildBrowseable();
            do
            {
                if (CUIAdvBrowseable* sequence = FindNamedBrowseable(node, "Sequences"))
                {
                    return sequence;
                }
                node = node->GetNextSiblingBrowseable();
            }
            while (node);
        }
        node = node->GetNextSiblingBrowseable();
    }
    while (node);
    return nullptr;
}

void ClearSequences(CUIAdvBrowseable* source)
{
    CBrowseable* parent = source->GetParentBrowseable();
    CUIAdvBrowseable* browseable = parent
        ? static_cast<CUIAdvBrowseable*>(parent->CastTo(kAdventureBrowseableClassName)) : nullptr;
    const bool useGameSequences = !browseable ||
        CompareStrings(reinterpret_cast<const unsigned char*>(browseable->storedText),
                       reinterpret_cast<const unsigned char*>("CurMap")) != 0;
    const int mode = useGameSequences ? GameSequences : MapSequences;

    stl::deque<SequenceRecord>& sequences = GetSequences(mode);
    for (SequenceRecord& sequence : sequences)
    {
        g_deleteFile(sequence.filename.data());
    }
    sequences.clear();

    for (CUIAdvExplorerDlg* propertyDialog : g_propertyDialogs)
    {
        CObject* object = propertyDialog;
        if (!object)
        {
            continue;
        }
        CUIAdvExplorerDlg* dialog =
            static_cast<CUIAdvExplorerDlg*>(object->CastTo(g_cuiAdvExplorerDlgClassName));
        if (!dialog)
        {
            continue;
        }

        CUIAdvBrowseable* root = FindSequenceBrowserRoot(mode, dialog->browser);
        CBrowseable* child = root->GetFirstChildBrowseable();
        while (child->GetNextSiblingBrowseable())
        {
            if (child == dialog->browser->GetCurrentNode())
            {
                root->CreatePropertyDialog();
            }
            CUITreeBrowseable* treeChild = child
                ? static_cast<CUITreeBrowseable*>(child->CastTo(g_treeBrowseableClassName)) : nullptr;
            dialog->browser->RemoveNode(treeChild);
            child = child->GetNextSiblingBrowseable();
        }
    }
    MarkEditorModified();
}

unsigned int ValidateSequences(
    int mode, int* errors, void (*report)(const stl::string*, const char*, int), stl::string scriptPrefix)
{
    stl::deque<SequenceRecord> fallbackSequences;
    stl::deque<SequenceRecord> sequences;
    const char* loadError = LoadSequences(&sequences, mode);
    stl::string message("");
    if (loadError)
    {
        return true;
    }
    if (mode == kSequenceModeWithFallback)
    {
        LoadSequences(&fallbackSequences, kFallbackSequenceSource);
    }

    bool valid = true;
    char buffer[kScriptBufferSize];
    for (const SequenceRecord& sequence : sequences)
    {
        int duplicateCount = CountSequenceTitles(sequences, sequence.title);
        duplicateCount += CountSequenceTitles(fallbackSequences, sequence.title);
        if (duplicateCount > 1)
        {
            valid = false;
            message = stl::string("[Seq] sequence name '") + sequence.title + "' used more than once";
            ReportSequenceError(message, kSequenceRecordFailureDiagnostic, 0, errors, report);
        }
        if (IsEmptyOrSpaces(sequence.title.c_str()))
        {
            valid = false;
            message = stl::string("[Seq] bad sequence name - '") + sequence.title + kClosingSingleQuoteText;
            ReportSequenceError(message, kAdventureValidationFailureDiagnostic, 1, errors, report);
        }

        unsigned int tokenOffset = 0;
        stl::string prerequisite("");
        while (sequence.description.c_str()[tokenOffset] != '\0')
        {
            prerequisite = ReadSemicolonDelimitedToken(&sequence.description, &tokenOffset);
            int prerequisiteCount = CountSequenceTitles(sequences, prerequisite);
            prerequisiteCount += CountSequenceTitles(fallbackSequences, prerequisite);
            if (prerequisiteCount == 0)
            {
                valid = false;
                message = stl::string("[Seq] unknown prerequisite name - '") + prerequisite
                    + "' in sequence " + sequence.title;
                ReportSequenceError(message, kAdventureValidationFailureDiagnostic, 0, errors, report);
            }
            if (IsEmptyOrSpaces(prerequisite.c_str()))
            {
                valid = false;
                message = stl::string("[Seq] bad prerequisite name - '") + prerequisite
                    + "' in sequence " + sequence.title;
                ReportSequenceError(message, kSequencePreloadFailureDiagnostic, 1, errors, report);
            }
        }

        const char* fileError;
        CFile* file = g_openFile(sequence.filename.c_str(), kScriptFileOpenMode, &fileError);
        if (fileError)
        {
            delete file;
            message = stl::string("[Seq] unable to found script file '") + sequence.filename
                + "' in sequence '" + sequence.title + kClosingSingleQuoteText;
            ReportSequenceError(message, kScriptInputFailureDiagnostic, 0, errors, report);
            continue;
        }

        unsigned int bytesRead;
        fileError = file->Read(buffer, kScriptBufferSize, &bytesRead);
        if (fileError)
        {
            delete file;
            stl::string readErrorDetail(fileError);
            message = stl::string("[Seq] unable to read from script file '") + sequence.filename
                + "' in sequence '" + sequence.title + "': " + readErrorDetail;
            ReportSequenceError(message, kScriptInputFailureDiagnostic, 0, errors, report);
            continue;
        }

        buffer[bytesRead] = '\0';
        delete file;
        stl::string compileError;
        stl::string source = scriptPrefix + buffer + "\n}";
        if (mode == kSequenceModeWithFallback)
        {
            CopyString(buffer, source.c_str());
        }
        unsigned int line;
        unsigned int column;
        if (CompileScriptForValidation(buffer, "void", &line, &column, &compileError) == 0)
        {
            source = stl::string("[Seq] unable to compile script for sequence '") + sequence.title
                + "': " + compileError;
            ReportSequenceError(source, kSequenceCompilationFailureDiagnostic, 0, errors, report);
        }
    }
    return valid;
}
