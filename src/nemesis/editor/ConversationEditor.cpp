#include "editor/ConversationEditor.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/MapValidation.h"
#include "editor/ObjectProperties.h"
#include "editor/TerrainPaintTool.h"
#include "engine/Conversation.h"
#include "engine/ScriptCompiler.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/Browseable.h"
#include "resource/File.h"
#include "resource/NativeFile.h"
#include "resource/XmlParser.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/DragDrop.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapFileCodec.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"
#include "stl/hash_set.h"
#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum ConversationSelectionMode
{
    SelectChoice,
    SelectRandom,
    SelectFirst,
    SelectEnd,
    SelectCycle,
    SelectCycleThenFirst,
    SelectCycleThenRandom
};

enum ConversationStorageMode
{
    CurrentGameConversations,
    CurrentMapConversations,
    AlternateGameConversations
};

enum BrowserPlacement
{
    InsertFolder = 2,
    InsertConversation = 3
};

const unsigned int kConversationParseBufferCapacity = 2048;

const char* ConversationDirectory(unsigned int mode)
{
    switch (mode)
    {
    case CurrentGameConversations:
    case AlternateGameConversations:
        return "CurrentGame/Conversations";
    case CurrentMapConversations:
        return "CurrentMap/Conversations";
    default:
        return nullptr;
    }
}

enum
{
    ConversationFileWriteMode = 15,
    ConversationFilenameLimit = 0xffffff,
    SaveConversationButton = 0x3007003,
    DisabledControlFlag = 0x200
};

const char* ConversationModeName(int mode)
{
    switch (mode)
    {
    case 0: return "choice";
    case 1: return "random";
    case 2: return "first";
    case 3: return "end";
    case 4: return "cycle";
    case 5: return "cycle then first";
    case 6: return "cycle then random";
    default: return "!error!";
    }
}

struct ConversationFileOwner
{
    CFile* file;

    explicit ConversationFileOwner(CFile* value) : file(value)
    {
    }

    ~ConversationFileOwner()
    {
        delete file;
    }
};

int ConversationFileError(const char* error)
{
    return reinterpret_cast<int>(error);
}

const char* WriteConversationIndent(CFile* file, char* buffer, unsigned int depth)
{
    if (!depth)
        return nullptr;
    for (unsigned int index = 0; index < depth; ++index)
        buffer[index] = '\t';
    return file->Write(buffer, depth, nullptr);
}

const char* WriteConversationTag(CFile* file, char* buffer, const char* format, const char* tag)
{
    unsigned int length = sprintf(buffer, format, tag, 0);
    return file->Write(buffer, length, nullptr);
}

const char* BeginConversationAttribute(CFile* file, char* buffer, unsigned int depth)
{
    sprintf(buffer, "\r\n");
    const char* error = file->Write(buffer, strlen(buffer), nullptr);
    return error ? error : WriteConversationIndent(file, buffer, depth);
}

const char* WriteEscapedConversationAttribute(CFile* file, char* buffer, const char* name)
{
    sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
    return file->Write(buffer, strlen(buffer), nullptr);
}

const char* WriteConversationAttribute(CFile* file, char* buffer, unsigned int depth,
    const char* name, const char* value)
{
    const char* error = BeginConversationAttribute(file, buffer, depth);
    if (error)
        return error;
    sprintf(buffer, "%s", value);
    return WriteEscapedConversationAttribute(file, buffer, name);
}

const char* WriteOptionalConversationAttribute(CFile* file, char* buffer, unsigned int depth,
    const char* name, const stl::string& value)
{
    return value.empty() ? nullptr : WriteConversationAttribute(file, buffer, depth, name, value.c_str());
}

const char* WriteConversationIntegerAttribute(CFile* file, char* buffer, unsigned int depth,
    const char* name, int value)
{
    const char* error = BeginConversationAttribute(file, buffer, depth);
    if (error)
        return error;
    sprintf(buffer, "%d", value);
    return WriteEscapedConversationAttribute(file, buffer, name);
}

const char* WriteConversationPhrase(CFile* output, char* buffer, const ConversationPhrase& phrase,
    const stl::vector<stl::string>& actors)
{
    stl::string tag("phrase");
    const char* error;
    if ((error = WriteConversationIndent(output, buffer, 2))
        || (error = WriteConversationTag(output, buffer, "<%s", "phrase"))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "label", phrase.name)))
        return error;
    if (phrase.speakerIndex != -1)
    {
        error = WriteConversationAttribute(output, buffer, 3, "actor", actors[phrase.speakerIndex].c_str());
        if (error)
            return error;
    }
    if ((error = WriteOptionalConversationAttribute(output, buffer, 3, "text", phrase.text))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "choice_text", phrase.choiceText))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "condition", phrase.conditionScript))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "action", phrase.actionScript))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "return", phrase.returnScript))
        || (error = WriteConversationAttribute(output, buffer, 3, "followup", ConversationModeName(phrase.followUp)))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "followup_phrases", phrase.followUps))
        || (error = WriteOptionalConversationAttribute(output, buffer, 3, "comments", phrase.comments))
        || (error = WriteConversationTag(output, buffer, "/>\r\n", "phrase")))
        return error;
    return nullptr;
}

class ConversationPropertyBrowser : public CBrowser, public CDDObject
{
public:
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

unsigned int GetTerminatedTextSize(const char* text)
{
    unsigned int size = 0;
    do
    {
        ++size;
    } while (text[size - 1] != '\0');
    return size;
}

const unsigned int kConversationTextBufferSize = 4096;
const unsigned int kConversationSpeakerBufferSize = 256;
const int kNoConversationSelection = -1;

enum ConversationControlId
{
    PhraseNameControl = 0x2007004,
    PhraseChoiceControl = 0x2007007,
    PhraseTextControl = 0x200700c,
    PhraseFollowUpsControl = 0x200700f,
    PhraseConditionControl = 0x2007013,
    PhraseActionControl = 0x2007016,
    PhraseReturnControl = 0x2007455,
    PhraseCommentsControl = 0x2007019,
    PhraseFollowUpControl = 0x200a000,
    PhraseSpeakerControl = 0x2006000,
    ConversationNameControl = 0x300701d,
    ConversationSelectionControl = 0x300a000,
    ConversationPhraseControl = 0x3007023,
    ConversationActorsControl = 0x3007024,
    ConversationActorControl = 0x3007029,
    ConversationOptionControl = 0x3000901
};

int ConversationPhraseCount(const ConversationData& conversation)
{
    return stl::distance(conversation.phrases.begin(), conversation.phrases.end());
}

int ConversationActorCount(const ConversationData& conversation)
{
    return stl::distance(conversation.actorNames.begin(), conversation.actorNames.end());
}

void ReadConversationText(CUITextW* control, stl::string& text, char* buffer)
{
    control->CopyText(buffer, kConversationTextBufferSize - 1);
    text = buffer;
}

void UpdateConversationSpeaker(ConversationData& conversation, const char* speakerName,
    unsigned int phraseIndex)
{
    if (!speakerName)
    {
        return;
    }

    ConversationPhrase& phrase = conversation.phrases[phraseIndex];
    unsigned int speakerIndex = phrase.speakerIndex;
    unsigned int found = 0;
    for (; found < static_cast<unsigned int>(ConversationActorCount(conversation)); ++found)
    {
        if (conversation.actorNames[found] == speakerName)
        {
            phrase.speakerIndex = found;
            break;
        }
    }

    if (found == static_cast<unsigned int>(ConversationActorCount(conversation)))
    {
        for (unsigned int index = 0; index < static_cast<unsigned int>(ConversationPhraseCount(conversation)); ++index)
        {
            if (static_cast<unsigned int>(phrase.speakerIndex) == speakerIndex && index != phraseIndex)
            {
                conversation.actorNames.resize(static_cast<unsigned int>(ConversationActorCount(conversation)) + 1);
                speakerIndex = static_cast<unsigned int>(ConversationActorCount(conversation)) - 1;
                break;
            }
        }

        if (*speakerName == '\0')
        {
            phrase.speakerIndex = kNoConversationSelection;
        }
        else
        {
            if (speakerIndex == static_cast<unsigned int>(kNoConversationSelection))
            {
                speakerIndex = static_cast<unsigned int>(ConversationActorCount(conversation));
                conversation.actorNames.resize(speakerIndex + 1);
            }
            conversation.actorNames[speakerIndex] = speakerName;
            phrase.speakerIndex = speakerIndex;
        }
    }

    unsigned int index = 0;
    while (index < static_cast<unsigned int>(ConversationActorCount(conversation)))
    {
        bool used = false;
        for (unsigned int phraseIndex = 0;
             phraseIndex < static_cast<unsigned int>(ConversationPhraseCount(conversation)); ++phraseIndex)
        {
            const ConversationPhrase& candidate = conversation.phrases[phraseIndex];
            if (static_cast<unsigned int>(candidate.speakerIndex) == index)
            {
                used = true;
                break;
            }
        }
        if (used)
        {
            ++index;
            continue;
        }

        for (unsigned int next = index + 1; next < static_cast<unsigned int>(ConversationActorCount(conversation)); ++next)
        {
            conversation.actorNames[next - 1] = conversation.actorNames[next];
        }
        conversation.actorNames.resize(static_cast<unsigned int>(ConversationActorCount(conversation)) - 1);
        for (unsigned int phraseIndex = 0;
             phraseIndex < static_cast<unsigned int>(ConversationPhraseCount(conversation)); ++phraseIndex)
        {
            ConversationPhrase& candidate = conversation.phrases[phraseIndex];
            if (candidate.speakerIndex > static_cast<int>(index))
            {
                --candidate.speakerIndex;
            }
        }
    }
}

enum ConversationControl
{
    ConditionScriptControl = 0x02007013,
    ActionScriptControl = 0x02007016,
    ReturnScriptControl = 0x02007455,
    CompilationStatusControl = 0x0200701b,
    StartupSelectionControl = 0x0300a000,
    PendingPhraseControl = 0x03007023,
    ActorNamesControl = 0x03007024,
    PendingActorControl = 0x03007029,
    OptionButtonControl = 0x03000901
};

void SetCompilationStatus(CUITextW& status, const stl::string& message)
{
    status.SetText(GetTranslatedStringData(message), 1);
}

void SetCompilationStatusByPointer(CUITextW* status, const stl::string& message)
{
    status->SetText(GetTranslatedStringData(message), 1);
}

int CompileConversationScript(ConversationEditor& dialog, const stl::string& source,
    const char* signature, int editorControl, const char* successMessage, int reportSuccess)
{
    TextLexer lexer(const_cast<char*>(source.data()), 0, 1);
    auto* status = static_cast<CUITextW*>(
        dialog.FindChildOfClass(CompilationStatusControl, g_cUITextWClassName));
    unsigned int compiledSize;
    void* compiled = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &compiledSize, g_scriptCompilationOutput, signature);
    if (!compiled)
    {
        unsigned int line;
        unsigned int column;
        lexer.TextLexer::GetTokenLocation(&line, &column);
        SetCompilationStatusByPointer(status, g_gameLocalization->TranslateNoteText(
            stl::string(SkipDiagnosticPrefix(g_scriptCompilerDiagnostics->diagnosticBuffer)), stl::string("")));
        auto* editor = static_cast<CUITextW*>(dialog.FindChildOfClass(editorControl, g_cUITextWClassName));
        editor->SetCaretRowColumn(line - 1, column - 1, 1, 0);
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(editor);
        return 0;
    }
    if (reportSuccess)
    {
        SetCompilationStatusByPointer(status, g_gameLocalization->TranslateNoteText(
            stl::string(successMessage), stl::string("")));
    }
    GetMemoryPool()->Free(compiled);
    return 1;
}

enum ConversationScriptControl
{
    conditionScriptControl = 0x2007013,
    actionScriptControl = 0x2007016,
    compilationStatusControl = 0x200701b,
    returnScriptControl = 0x2007455
};

enum
{
    scriptTab = 2,
    compileScriptAction = 0x19,
    keyReleaseMessage = 0x202
};

CUITextW* FindTextControl(ConversationEditor& editor, ConversationScriptControl controlId)
{
    return static_cast<CUITextW*>(editor.FindChildOfClass(controlId, g_cUITextWClassName));
}

int CompileConversationScript(ConversationEditor& editor, TextLexer& lexer, const char* signature,
    ConversationScriptControl scriptControl, const char* successMessage, int reportSuccess)
{
    CUITextW* status = FindTextControl(editor, compilationStatusControl);
    unsigned int compiledSize;
    void* compiled = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &compiledSize, g_scriptCompilationOutput, signature);
    if (!compiled)
    {
        unsigned int errorLine;
        unsigned int errorColumn;
        lexer.TextLexer::GetTokenLocation(&errorLine, &errorColumn);
        SetCompilationStatusByPointer(status, g_gameLocalization->TranslateNoteText(
            SkipDiagnosticPrefix(g_scriptCompilerDiagnostics->diagnosticBuffer), ""));

        CUITextW* scriptText = FindTextControl(editor, scriptControl);
        scriptText->SetCaretRowColumn(errorLine - 1, errorColumn - 1, 1, 0);
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(scriptText);
        return 0;
    }

    if (reportSuccess)
        SetCompilationStatusByPointer(status, g_gameLocalization->TranslateNoteText(successMessage, ""));
    GetMemoryPool()->Free(compiled);
    return 1;
}

enum ConversationEditorControl
{
    phraseConditionScriptControl = 0x02007013,
    phraseActionScriptControl = 0x02007016,
    phraseReturnScriptControl = 0x02007455,
    scriptStatusControl = 0x0200701b,
    previousPhraseControl = 0x02008000,
    nextPhraseControl = 0x02008001
};

const unsigned int disabledWindowFlag = 0x200;
const int clearedPhraseFollowUp = 2;
const int noSpeaker = -1;

enum ConversationEditorNotification
{
    PhraseSelectionChanged = 0x0f,
    PhraseActivated = 0x10,
    ConversationTextChanged = 0x02babde1,
    ConversationOptionChanged = 0x1a000003,
    ConversationSelectionChanged = 0x1a000004,
    ConversationButtonPressed = 0x12345604
};

enum
{
    PhraseList = 0x01000001,
    PhraseCounter = 0x600,
    ConversationSaveButton = 0x30002,
    MovePhraseUpButton = 0x01005003,
    MovePhraseDownButton = 0x01005004,
    AddPhraseButton = 0x01007001,
    DeletePhraseButton = 0x01007002,
    ConditionScriptText = 0x02007013,
    ActionScriptText = 0x02007016,
    ReturnScriptText = 0x02007455,
    CompileMessageText = 0x0200701b,
    CompileScriptsButton = 0x0200701c,
    PreviousPhraseButton = 0x02008000,
    NextPhraseButton = 0x02008001,
    InsertPhraseButton = 0x02008002,
    ApplyConversationButton = 0x03000901,
    DeleteConversationButton = 0x03007003,
    ConversationNameText = 0x0300701d
};

enum
{
    SharedConversationStorage = 0,
    MapConversationStorage = 1,
    AlternateSharedConversationStorage = 2
};

struct PhraseReorderBuffer
{
    stl::string name;
    stl::string choiceText;
    stl::string text;
    int speakerIndex;
    stl::string conditionScript;
    stl::string actionScript;
    stl::string returnScript;
    int followUp;
    stl::string followUps;
    stl::string comments;
    stl::string additionalText;
};

template<class Destination, class Source>
static void CopyPhraseContents(Destination& destination, const Source& source)
{
    destination.name = source.name;
    destination.choiceText = source.choiceText;
    destination.text = source.text;
    destination.speakerIndex = source.speakerIndex;
    destination.conditionScript = source.conditionScript;
    destination.actionScript = source.actionScript;
    destination.returnScript = source.returnScript;
    destination.followUp = source.followUp;
    destination.followUps = source.followUps;
    destination.comments = source.comments;
    destination.additionalText = source.additionalText;
}

void ExchangePhraseContents(ConversationPhrase& first, ConversationPhrase& second, PhraseReorderBuffer& saved)
{
    CopyPhraseContents(saved, first);
    CopyPhraseContents(first, second);
    CopyPhraseContents(second, saved);
}

stl::string ConversationBrowserPath(int storageMode, const char* filename)
{
    stl::string directory;
    switch (storageMode)
    {
    case SharedConversationStorage:
    case AlternateSharedConversationStorage:
        directory = "Conversations";
        break;
    case MapConversationStorage:
        directory = "CurMap/Conversations";
        break;
    }
    return directory + "/" + filename;
}

const unsigned int kConversationPhraseListId = 0x1000001;
const int kDefaultPhraseFollowUp = 2;

void AppendConversationRowLabel(stl::string& row, const char* label, const char* prefix)
{
    const stl::string translated = g_gameLocalization->TranslateNoteText(stl::string(label), stl::string(""));
    const char* labelText = GetTranslatedStringData(translated);
    stl::string header(prefix);
    header.append(labelText);
    header.append(kConversationHeaderTextSuffix);
    row.append(header);
}

void AppendConversationRowField(stl::string& row, const char* label, const stl::string& value)
{
    if (value.empty())
    {
        return;
    }

    AppendConversationRowLabel(row, label, kConversationMultilineLabelPrefix);
    row.append(value);
}

void JoinActorNames(const stl::vector<stl::string>& actors, stl::string& joined)
{
    const int actorCount = static_cast<int>(actors.size());
    if (actorCount == 0)
        return;
    joined.assign(actors.front().begin(), actors.front().end());
    for (int index = 1; index < actorCount; ++index)
    {
        joined += "; ";
        joined.append(actors[index].begin(), actors[index].end());
    }
}

enum ConversationNodePlacement
{
    ConversationFolderPlacement = 2,
    ConversationActionPlacement = 3
};

const unsigned int kConversationXmlBufferCapacity = 0x800;

void ReplaceText(char*& destination, const char* value)
{
    delete[] destination;
    destination = new char[GetTerminatedTextSize(value)];
    stl::copy(value, value + GetTerminatedTextSize(value), destination);
}

enum BrowseableSortContext
{
    ConversationFolderSortContext = 1
};

const char* GetConversationDirectory(int mode)
{
    switch (mode)
    {
    case CurrentGameConversations:
    case AlternateGameConversations:
        return "CurrentGame/Conversations";
    case CurrentMapConversations:
        return "CurrentMap/Conversations";
    default:
        return nullptr;
    }
}

#pragma optimize("", off)
bool HasConversationEntryName(CUIAdvBrowseable* entry, const char* name)
{
    return entry && CompareStrings(reinterpret_cast<const unsigned char*>(entry->storedText),
        reinterpret_cast<const unsigned char*>(name)) == 0;
}
#pragma optimize("", on)

#pragma optimize("", off)
CUIAdvBrowseable* FindNamedConversationSibling(CBrowseable*& node, const char* name)
{
    do
    {
        auto* entry = node
            ? static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName)) : nullptr;
        if (HasConversationEntryName(entry, name))
            return entry;
        node = node->GetNextSiblingBrowseable();
    } while (node);
    return nullptr;
}
#pragma optimize("", on)

#pragma optimize("", off)
CUIAdvBrowseable* FindConversationFolder(CBrowseable* node, bool mapConversations)
{
    if (!mapConversations)
    {
        CUIAdvBrowseable* folder = FindNamedConversationSibling(node, "Conversations");
        if (folder)
            return folder;
    }

    do
    {
        auto* entry = node
            ? static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName)) : nullptr;
        if (HasConversationEntryName(entry, "CurMap"))
        {
            node = node->GetFirstChildBrowseable();
            CUIAdvBrowseable* folder = FindNamedConversationSibling(node, "Conversations");
            if (folder)
                return folder;
        }
        node = node->GetNextSiblingBrowseable();
    } while (node);
    return nullptr;
}
#pragma optimize("", on)

#pragma optimize("", off)
void RemoveConversationEntriesFromDialog(CObject* window, bool mapConversations)
{
    if (!window)
        return;

    auto* explorer = static_cast<CUIAdvExplorerDlg*>(window->CastTo(g_cuiAdvExplorerDlgClassName));
    if (!explorer)
        return;

    CBrowseable* root = explorer->browser->GetFirstNode();
    CUIAdvBrowseable* folder = FindConversationFolder(root->GetFirstChildBrowseable(), mapConversations);
    CBrowseable* node = folder->GetFirstChildBrowseable();
    while (node->GetNextSiblingBrowseable())
    {
        if (node == explorer->browser->GetCurrentNode())
            folder->CreatePropertyDialog();
        auto* entry = node ? static_cast<CUITreeBrowseable*>(node->CastTo(g_treeBrowseableClassName)) : nullptr;
        explorer->browser->RemoveNode(entry);
        node = node->GetNextSiblingBrowseable();
    }
}
#pragma optimize("", on)

#pragma optimize("", off)
void DeleteConversationFiles(bool mapConversations)
{
    const char* directory = ConversationDirectory(mapConversations);

    DialogFileSearch search;
    if (!g_findFirst(&search, directory))
    {
        do
        {
            unsigned int suffixLength = StringLength(".conv.xml");
            const char* filenameEnd = search.filename;
            while (*filenameEnd)
                ++filenameEnd;

            if (static_cast<unsigned int>(filenameEnd - search.filename) > suffixLength)
            {
                unsigned int extensionLength = StringLength(".conv.xml");
                const char* filename = search.filename;
                unsigned int filenameLength = StringLength(filename);
                if (stricmp(filename + filenameLength - extensionLength, ".conv.xml") == 0)
                {
                    stl::string path(directory);
                    path += '/';
                    path += search.filename;
                    g_deleteFile(path.c_str());
                }
            }

            const char* error = g_findNext(&search);
            if (error)
            {
                if (error != g_errorNoMoreFiles)
                    g_findClose(&search);
                break;
            }
        } while (g_errorNoMoreFiles);
    }
}
#pragma optimize("", on)

enum ConversationDiagnosticCategory
{
    GeneralConversationDiagnostic = 0,
    InvalidNameDiagnostic = 1
};

const unsigned int kConversationDiagnosticBufferCapacity = 65536;
const unsigned int kPhraseLabelBucketCount = 100;
const unsigned int kMaximumConversationErrorCapacity = ~0u;

void ReportConversationDiagnostic(
    stl::string& message, int* errorCount, void (__cdecl *report)(stl::string*, const char*, int),
    const char* code, ConversationDiagnosticCategory category)
{
    if (errorCount)
    {
        ++*errorCount;
    }
    if (report)
    {
        report(&message, code, category);
    }
}

const unsigned int kConversationNameBucketCount = 100;
}

const char* ConversationNameReader::EndTag(unsigned int context, void* element)
{
    return nullptr;
}

const char* GetConversationSelectionModeName(unsigned int selectionMode)
{
    switch (selectionMode)
    {
    case SelectChoice: return "choice";
    case SelectRandom: return "random";
    case SelectFirst: return "first";
    case SelectEnd: return "end";
    case SelectCycle: return "cycle";
    case SelectCycleThenFirst: return "cycle then first";
    case SelectCycleThenRandom: return "cycle then random";
    default: return "!error!";
    }
}

ConversationEditor::~ConversationEditor()
{
    if (!filename)
    {
        return;
    }

    CObject* owner = GetParentWindow();
    if (!owner)
    {
        return;
    }

    CUIAdvPropertyDlg* propertyDialog =
        static_cast<CUIAdvPropertyDlg*>(owner->CastTo(g_cuiAdvPropertyDlgClassName));
    if (propertyDialog)
    {
        propertyDialog->horizontalLayoutMode = interfaceState;
    }
}

void ConversationEditor::Refresh()
{
    if (filename)
    {
        conversationData.Load(filename, 0, 0, -1u);
        RefreshPhraseList();
        RefreshPhraseControls();
        RefreshConversationControls();
    }
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

// Compiler gap: not proven equal to the original (different: 144 of 269 trials agree. First difference: call #11 to 0070aa80: stack argument 1 is 0x1001870d in the original, a stack address in the rebuilt). The game runs the original machine code for this function.
int ConversationEditor::ApplyChanges()
{
    ReadControls();
    const char* error = nullptr;
    CFile* output = g_openFile(filename, ConversationFileWriteMode, &error);
    {
        ConversationFileOwner owner(output);
        if (error)
            return ConversationFileError(error);
        char buffer[2048];
        stl::string rootTag(kConversationRootTag);
        if ((error = WriteConversationIndent(output, buffer, 1))
            || (error = WriteConversationTag(output, buffer, "<%s", kConversationRootTag))
            || (error = WriteOptionalConversationAttribute(output, buffer, 2, "name", conversationData.name))
            || (error = WriteConversationAttribute(output, buffer, 2, "startup",
                ConversationModeName(conversationData.startupSelectionMode)))
            || (error = WriteOptionalConversationAttribute(
                output, buffer, 2, "startup_phrases", conversationData.pendingPhraseName))
            || (error = WriteOptionalConversationAttribute(
                output, buffer, 2, "comments", conversationData.pendingActorName))
            || (error = WriteConversationIntegerAttribute(output, buffer, 2, "restore_view", conversationData.optionEnabled))
            || (error = WriteConversationTag(output, buffer, ">\r\n", nullptr)))
            return ConversationFileError(error);

        for (const stl::string& actor : conversationData.actorNames)
        {
            stl::string tag("actor");
            if ((error = WriteConversationIndent(output, buffer, 2))
                || (error = WriteConversationTag(output, buffer, "<%s", "actor"))
                || (error = WriteConversationAttribute(output, buffer, 3, "name", actor.c_str()))
                || (error = WriteConversationTag(output, buffer, "/>\r\n", "actor")))
                return ConversationFileError(error);
        }

        for (const ConversationPhrase& phrase : conversationData.phrases)
        {
            error = WriteConversationPhrase(output, buffer, phrase, conversationData.actorNames);
            if (error)
                return ConversationFileError(error);
        }

        if ((error = WriteConversationIndent(output, buffer, 1))
            || (error = WriteConversationTag(output, buffer, "</%s>\r\n", kConversationRootTag)))
            return ConversationFileError(error);
    }
    modified = 0;
    return 0;
}

void ConversationEditor::HandlePropertyNotification(const char* notification)
{
    if (strncmp(notification, "conv%s", 4) == 0 && filename && strcmp(notification + 4, filename) == 0)
        Refresh();

    if (strcmp(notification, kSortConversationCommand) == 0)
    {
        CBrowseable* parentEntry = browseable->GetParentBrowseable();
        void* tree = parentEntry ? parentEntry->CastTo(kTreeBrowseableClassName) : nullptr;
        SortBrowseableChildren(tree, reinterpret_cast<void*>(1));
    }
}

// Compiler gap: not proven equal to the original (different: 153 of 185 trials agree. First difference: call #35: original calls 00000000, rebuilt calls 0070aa80). The game runs the original machine code for this function.
void ConversationEditor::SaveAsNewConversation()
{
    ReadControls();
    const char* directory = nullptr;
    switch (storageMode)
    {
    case 0:
    case 2:
        directory = "CurrentGame/Conversations";
        break;
    case 1:
        directory = "CurrentMap/Conversations";
        break;
    }
    char path[1024];
    strcpy(path, directory);
    strcat(path, "/cnv");
    char* suffix = path + strlen(path);
    unsigned int number = 0;
    do
    {
        sprintf(suffix, "%u.conv.xml", number);
        if (!g_fileExists(path))
            break;
        ++number;
    } while (number < ConversationFilenameLimit);
    CUIAdvBrowseable* entry = browseable
        ? static_cast<CUIAdvBrowseable*>(browseable->CastTo(kAdventureBrowseableClassName)) : nullptr;
    CWindow* saveButton = static_cast<CWindow*>(FindChildOfClass(SaveConversationButton, g_classNameCUIImgButton));
    saveButton->ModifyFlags(0, DisabledControlFlag, 1);
    delete entry->text;
    if (!conversationData.name.empty())
    {
        entry->text = new char[strlen(conversationData.name.c_str()) + 1];
        strcpy(entry->text, conversationData.name.c_str());
    }
    else
    {
        {
            stl::string title = g_gameLocalization->TranslateNoteText(stl::string("Unnamed"), stl::string(""));
            entry->text = new char[strlen(title.c_str()) + 1];
        }
        stl::string title = g_gameLocalization->TranslateNoteText(stl::string("Unnamed"), stl::string(""));
        strcpy(entry->text, title.c_str());
    }
    entry->ReplaceStoredText(path);
    filename = entry->storedText;

    CBrowser* browser = entry->GetBrowseToken();
    ConversationPropertiesEntry* newEntry = new ConversationPropertiesEntry(storageMode);
    browser->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(newEntry)),
        static_cast<CUITreeBrowseable*>(entry->GetParentBrowseable()), 3);
    SortBrowseableChildren(entry->GetParentBrowseable(), reinterpret_cast<void*>(1));
    ApplyAndNotifyPropertyChange("SortConv");
    ApplyChanges();

    ConversationEntrySelection selection;
    selection.selectedBrowser = entry->GetBrowseToken();
    selection.browserText = entry->text;
    selection.storedText = entry->storedText;
    selection.storageMode = storageMode;
    switch (storageMode)
    {
    case 0:
    case 2:
        strcpy(path, "Conversations");
        break;
    case 1:
        strcpy(path, "CurMap/Conversations");
        break;
    }
    InsertPropertyBrowserEntry(path, &selection, 3);
}

void ConversationPropertiesEntry::CreatePropertyDialog()
{
    propertyDialog = new ConversationEditor(
        static_cast<ConversationPropertyBrowser*>(GetBrowseToken())->CDDObject::ReadFirstStoredDragWord(),
        this, storedText, storageMode);
    CUIAdvBrowseable::CreatePropertyDialog();
}

CObject* ConversationEntrySelection::OpenChangedConversationEntry(CBrowseable* item)
{
    if (item->GetBrowseToken() == selectedBrowser)
    {
        return nullptr;
    }
    return RegisterEditorObject(new ConversationPropertiesEntry(browserText, storedText, storageMode));
}

// Compiler gap: not proven equal to the original (different: 124 of 254 trials agree. First difference: original: return ; rebuilt: fault too many calls (after 200 calls)). The game runs the original machine code for this function.
int ConversationEditor::CompileConditionScript(ConversationPhrase* phrase, int reportSuccess)
{
    if (phrase->conditionScript.empty())
        return 1;
    TextLexer lexer(const_cast<char*>(phrase->conditionScript.data()), 0, 1);
    auto* status = static_cast<CUITextW*>(FindChildOfClass(CompilationStatusControl, g_cUITextWClassName));
    unsigned int compiledSize;
    void* compiled = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &compiledSize, g_scriptCompilationOutput, "bool, Unit prev_actor, Unit actor");
    if (!compiled)
    {
        unsigned int line;
        unsigned int column;
        lexer.GetTokenLocation(&line, &column);
        {
            SetCompilationStatus(*status, g_gameLocalization->TranslateNoteText(
                SkipDiagnosticPrefix(g_scriptCompilerDiagnostics->diagnosticBuffer), ""));
        }
        auto* editor = static_cast<CUITextW*>(FindChildOfClass(ConditionScriptControl, g_cUITextWClassName));
        editor->SetCaretRowColumn(line - 1, column - 1, 1, 0);
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(editor);
        return 0;
    }
    if (reportSuccess)
    {
        SetCompilationStatus(*status, g_gameLocalization->TranslateNoteText("Condition script compiled successfully", ""));
    }
    GetMemoryPool()->Free(compiled);
    return 1;
}

char* SkipDiagnosticPrefix(char* text)
{
    char* separator = text;
    while (*separator && *separator != ':')
        ++separator;
    return *separator ? separator + 2 : text;
}

// Compiler gap: not proven equal to the original (different: 93 of 245 trials agree. First difference: call #5: original calls 0070aa80, rebuilt calls 0041bd40). The game runs the original machine code for this function.
int ConversationEditor::CompileActionScript(ConversationPhrase* phrase, int reportSuccess)
{
    if (phrase->actionScript.empty())
        return 1;

    return CompileConversationScript(*this, phrase->actionScript, "void, Unit prev_actor, Unit actor", ActionScriptControl,
        "Action script compiled successfully", reportSuccess);
}

// Compiler gap: not proven equal to the original (different: 140 of 264 trials agree. First difference: call #5: original calls 0070aa80, rebuilt calls 0041bd40). The game runs the original machine code for this function.
int ConversationEditor::CompileReturnScript(ConversationPhrase* phrase, int reportSuccess)
{
    if (phrase->returnScript.empty())
        return 1;

    return CompileConversationScript(*this, phrase->returnScript, "str OUT, Unit prev_actor, Unit actor", ReturnScriptControl,
        "Return script compiled successfully", reportSuccess);
}

void ConversationEditor::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (g_actionShortcuts.FindActionForKeyEvent(keyReleaseMessage, key, keyData) != compileScriptAction)
    {
        HandleTabNavigation(message, key, keyData);
        return;
    }

    CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);
    CWindow* focused = root->GetFocus();
    CUITextW* conditionText = FindTextControl(*this, conditionScriptControl);
    CUITextW* actionText = FindTextControl(*this, actionScriptControl);
    CUITextW* returnText = FindTextControl(*this, returnScriptControl);
    ConversationPhrase* phrase = &conversationData.phrases[selectedPhrase];

    if (interfaceState != scriptTab)
        SelectTab(scriptTab);

    if (focused == conditionText)
        CompileConditionScript(phrase, 1);
    else if (focused != actionText && focused != returnText)
        root->SetFocus(conditionText);

    if (focused == actionText)
        CompileActionScript(phrase, 1);
    if (focused == returnText)
        CompileReturnScript(phrase, 1);
}

void ConversationEditor::UpdateNavigationButtons()
{
    CWindow* previousButton = static_cast<CWindow*>(
        FindChildOfClass(previousPhraseControl, g_classNameCUIImgButton));
    CWindow* nextButton = static_cast<CWindow*>(
        FindChildOfClass(nextPhraseControl, g_classNameCUIImgButton));

    if (selectedPhrase != 0)
        previousButton->ModifyFlags(0, disabledWindowFlag, 1);
    else
        previousButton->ModifyFlags(disabledWindowFlag, 0, 1);

    const unsigned int phraseCount = conversationData.phrases.size();
    if (phraseCount != 0 && static_cast<unsigned int>(selectedPhrase) < phraseCount - 1)
        nextButton->ModifyFlags(0, disabledWindowFlag, 1);
    else
        nextButton->ModifyFlags(disabledWindowFlag, 0, 1);
}

void ConversationEditor::InsertPhrase()
{
    stl::vector<ConversationPhrase>& phrases = conversationData.phrases;
    phrases.resize(phrases.size() + 1, ConversationPhrase());
    ++selectedPhrase;

    for (int index = static_cast<int>(phrases.size()) - 1; index > selectedPhrase; --index)
        phrases[index] = phrases[index - 1];

    if (static_cast<unsigned int>(selectedPhrase) >= phrases.size())
        selectedPhrase = static_cast<int>(phrases.size()) - 1;

    ConversationPhrase& phrase = phrases[selectedPhrase];
    phrase.followUp = clearedPhraseFollowUp;
    phrase.speakerIndex = noSpeaker;
    phrase.actionScript.clear();
    phrase.choiceText.clear();
    phrase.comments.clear();
    phrase.conditionScript.clear();
    phrase.followUps.clear();
    phrase.name.clear();
    phrase.returnScript.clear();
    phrase.text.clear();

    RefreshPhraseList();
    RefreshPhraseControls();
    FormatDialogValue(this, "conv%s", filename);
    UpdateNavigationButtons();
}

int ConversationEditor::HandleEvent(void* event)
{
    PhraseReorderBuffer savedPhrase;
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    CUISList* phraseList = static_cast<CUISList*>(FindChildOfClass(PhraseList, g_cUISListClassName));

    const auto clearCompileMessage = [&]()
    {
        CUITextW* message = static_cast<CUITextW*>(FindChildOfClass(CompileMessageText, g_cUITextWClassName));
        message->SetText(kEmptyTextLiteral, 1);
    };

    const auto updateCounter = [&]()
    {
        CUITextW* counter = static_cast<CUITextW*>(FindChildOfClass(PhraseCounter, g_cUITextWClassName));
        char text[32];
        if (conversationData.phrases.empty())
        {
            strcpy(text, "0/0");
        }
        else
        {
            sprintf(text, "%d/%d", selectedPhrase + 1, static_cast<int>(conversationData.phrases.size()));
        }
        counter->SetText(text, 1);
    };

    const auto senderControl = [&]() -> CUIControl*
    {
        if (!notification.source)
            return nullptr;
        CObject* source = notification.source;
        return static_cast<CUIControl*>(source->CastTo(g_uiControlClassName));
    };

    bool processChanges = false;
    bool bypassBaseHandler = false;

    switch (notification.notificationCode)
    {
    case PhraseActivated:
        clearCompileMessage();
        selectedPhrase = notification.firstParameter;
        RefreshPhraseControls();
        SelectTab(2);
        break;

    case PhraseSelectionChanged:
        clearCompileMessage();
        selectedPhrase = notification.firstParameter;
        RefreshPhraseControls();
        updateCounter();
        break;

    case ConversationTextChanged:
    case ConversationOptionChanged:
    case ConversationSelectionChanged:
        processChanges = true;
        break;

    case ConversationButtonPressed:
    {
        CUIControl* control = senderControl();
        if (!control)
            break;

        switch (control->controlId)
        {
        case MovePhraseUpButton:
            if (selectedPhrase != 0)
            {
                ExchangePhraseContents(conversationData.phrases[selectedPhrase],
                    conversationData.phrases[selectedPhrase - 1], savedPhrase);
                --selectedPhrase;
                RefreshPhraseList();
                SelectListItem(phraseList, selectedPhrase, 1);
                FormatDialogValue(this, "conv%s", filename);
                UpdateNavigationButtons();
                updateCounter();
            }
            break;

        case MovePhraseDownButton:
            if (phraseList->itemCount != 0 &&
                static_cast<unsigned int>(selectedPhrase) != phraseList->itemCount - 1)
            {
                ExchangePhraseContents(conversationData.phrases[selectedPhrase],
                    conversationData.phrases[selectedPhrase + 1], savedPhrase);
                ++selectedPhrase;
                RefreshPhraseList();
                SelectListItem(phraseList, selectedPhrase, 1);
                FormatDialogValue(this, "conv%s", filename);
                UpdateNavigationButtons();
                updateCounter();
            }
            break;

        case AddPhraseButton:
            if (conversationData.phrases.empty())
            {
                CWindow* button = static_cast<CWindow*>(
                    FindChildOfClass(ConversationSaveButton, g_classNameCUIImgButton));
                button->ModifyFlags(2, 0, 1);
            }
            if (!filename)
                SaveAsNewConversation();
            InsertPhrase();
            SelectListItem(phraseList, selectedPhrase, 1);
            updateCounter();
            break;

        case DeletePhraseButton:
            if (static_cast<unsigned int>(selectedPhrase) < phraseList->itemCount)
            {
                for (unsigned int index = selectedPhrase; index < phraseList->itemCount - 1; ++index)
                    CopyPhraseContents(conversationData.phrases[index], conversationData.phrases[index + 1]);

                if (selectedPhrase != 0 &&
                    static_cast<unsigned int>(selectedPhrase) >= phraseList->itemCount - 1)
                    --selectedPhrase;

                const unsigned int remaining = conversationData.phrases.size() - 1;
                {
                    ConversationPhrase emptyPhrase;
                    conversationData.phrases.resize(remaining, emptyPhrase);
                }
                RefreshPhraseList();
                if (conversationData.phrases.empty())
                {
                    CWindow* button = static_cast<CWindow*>(
                        FindChildOfClass(ConversationSaveButton, g_classNameCUIImgButton));
                    button->SetFlags(0, 2);
                }
                else
                {
                    RefreshPhraseControls();
                }
                FormatDialogValue(this, "conv%s", filename);
                UpdateNavigationButtons();
                updateCounter();
            }
            break;

        case CompileScriptsButton:
        {
            ConversationPhrase* phrase = &conversationData.phrases[selectedPhrase];
            CUITextW* message = static_cast<CUITextW*>(FindChildOfClass(CompileMessageText, g_cUITextWClassName));
            if (CompileConditionScript(phrase, 0) && CompileActionScript(phrase, 0) && CompileReturnScript(phrase, 0))
            {
                message->SetText(
                    GetTranslatedStringData(g_gameLocalization->TranslateNoteText("Compiled successfully", "")), 1);
            }
            break;
        }

        case PreviousPhraseButton:
            --selectedPhrase;
            RefreshPhraseControls();
            SelectListItem(phraseList, selectedPhrase, 1);
            updateCounter();
            break;

        case NextPhraseButton:
            ++selectedPhrase;
            RefreshPhraseControls();
            SelectListItem(phraseList, selectedPhrase, 1);
            updateCounter();
            break;

        case InsertPhraseButton:
            InsertPhrase();
            SelectListItem(phraseList, selectedPhrase, 1);
            updateCounter();
            break;

        case ApplyConversationButton:
            processChanges = true;
            break;

        case DeleteConversationButton:
            if (filename)
            {
                g_deleteFile(filename);
                const stl::string path = ConversationBrowserPath(storageMode, filename);
                RemovePropertyBrowserEntry(path.c_str(), 0);
                bypassBaseHandler = true;
            }
            break;
        }
        break;
    }
    }

    if (processChanges)
    {
        if (notification.notificationCode == ConversationTextChanged &&
            (notification.source->GetId() == ConditionScriptText ||
             notification.source->GetId() == ActionScriptText ||
             notification.source->GetId() == ReturnScriptText))
            clearCompileMessage();

        if (!filename)
        {
            SaveAsNewConversation();
        }
        else
        {
            ReadControls();
            if (notification.notificationCode == ConversationTextChanged)
            {
                CUIControl* control = senderControl();
                if (control && control->controlId == ConversationNameText)
                {
                    const stl::string path = ConversationBrowserPath(storageMode, filename);
                    if (conversationData.name.empty())
                    {
                        SetPropertyBrowserEntryText(
                            path.c_str(), g_gameLocalization->TranslateNoteText("Unnamed", "").c_str());
                    }
                    else
                    {
                        SetPropertyBrowserEntryText(path.c_str(), conversationData.name.c_str());
                    }

                    ApplyAndNotifyPropertyChange("SortConv");
                    CBrowseable* parent = browseable->GetParentBrowseable();
                    CUITreeBrowseable* tree = parent
                        ? static_cast<CUITreeBrowseable*>(parent->CastTo(kTreeBrowseableClassName))
                        : nullptr;
                    SortBrowseableChildren(tree, reinterpret_cast<void*>(1));
                }
            }

            RefreshPhraseList();
            if (notification.notificationCode != ConversationTextChanged)
                RefreshConversationControls();
            FormatDialogValue(this, "conv%s", filename);
        }
    }

    return bypassBaseHandler ? 0 : UpdatingPropertyDialog::HandleEvent(event);
}

void ConversationEditor::RefreshPhraseList()
{
    stl::string row;
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(kConversationPhraseListId, g_cUISListClassName));
    if (list->itemCount != 0)
    {
        SelectableListControl* control = static_cast<SelectableListControl*>(
            FindChildOfClass(kConversationPhraseListId, g_uiControlClassName));
        savedFirstVisibleIndex = control->firstVisibleIndex;
        savedLastSelectedIndex = control->lastSelectedIndex;
    }

    list->RemoveItems(0, list->itemCount, 1);

    for (int phraseIndex = 0; phraseIndex < static_cast<int>(conversationData.phrases.size()); ++phraseIndex)
    {
        const ConversationPhrase& phrase = conversationData.phrases[phraseIndex];
        row.clear();

        if (!phrase.name.empty())
        {
            row += kConversationPhraseNameOpeningText;
            row += phrase.name;
            row += kConversationPhraseNameClosingText;
        }

        if (phrase.speakerIndex != -1)
        {
            row += kConversationSpeakerIndentPrefix;
            row += conversationData.actorNames[phrase.speakerIndex];
            row += kConversationSpeakerTextSeparator;
        }

        row += phrase.text;
        AppendConversationRowField(row, "Choice text:", phrase.choiceText);
        AppendConversationRowField(row, "Condition:", phrase.conditionScript);
        AppendConversationRowField(row, "Action:", phrase.actionScript);
        AppendConversationRowField(row, "Return:", phrase.returnScript);
        AppendConversationRowField(row, "Comments:", phrase.comments);

        if (phrase.followUp != kDefaultPhraseFollowUp || !phrase.followUps.empty())
        {
            AppendConversationRowLabel(row, "Follow-up:", kConversationMultilineLabelPrefix);
            const char* selectionModeName = GetConversationSelectionModeName(phrase.followUp);
            const stl::string translated = g_gameLocalization->TranslateNoteText(
                stl::string(selectionModeName), stl::string("conv editor"));
            row += translated;

            if (!phrase.followUps.empty())
            {
                AppendConversationRowLabel(row, "Follow-ups:", kConversationIndentedLabelPrefix);
                row += phrase.followUps;
            }
        }

        if (row.empty())
        {
            row = kConversationEmptyRowPrefix;
            const stl::string translated =
                g_gameLocalization->TranslateNoteText(stl::string("empty phrase"), stl::string(""));
            row += translated.c_str();
            row += kConversationTranslatedRowSuffix;
        }

        list->InsertItem(AllocateStringCopy(row.c_str()), nullptr, 0, 0, -1, 1);
    }

    SelectableListControl* control = static_cast<SelectableListControl*>(
        FindChildOfClass(kConversationPhraseListId, g_uiControlClassName));
    control->SetFirstVisibleItem(savedFirstVisibleIndex, 1, 1, 1);
    control->SetItemSelected(savedLastSelectedIndex, 1, 1, 1);
    list->InvalidateItem(selectedPhrase);
    SelectListItem(list, selectedPhrase, 1);
    ClearQueuedDialogAndComboEvents();
}

void ConversationEditor::RefreshPhraseControls()
{
    UpdateNavigationButtons();
    if ((ConversationPhraseCount(conversationData) == 0))
    {
        return;
    }

    auto* name = static_cast<CUITextW*>(FindChildOfClass(PhraseNameControl, g_cUITextWClassName));
    auto* choice = static_cast<CUITextW*>(FindChildOfClass(PhraseChoiceControl, g_cUITextWClassName));
    auto* text = static_cast<CUITextW*>(FindChildOfClass(PhraseTextControl, g_cUITextWClassName));
    FindChildOfClass(PhraseFollowUpControl, g_itemSelectionComboClassName);
    auto* followUps = static_cast<CUITextW*>(FindChildOfClass(PhraseFollowUpsControl, g_cUITextWClassName));
    auto* condition = static_cast<CUITextW*>(FindChildOfClass(PhraseConditionControl, g_cUITextWClassName));
    auto* action = static_cast<CUITextW*>(FindChildOfClass(PhraseActionControl, g_cUITextWClassName));
    auto* returnScript = static_cast<CUITextW*>(FindChildOfClass(PhraseReturnControl, g_cUITextWClassName));
    auto* comments = static_cast<CUITextW*>(FindChildOfClass(PhraseCommentsControl, g_cUITextWClassName));
    auto* followUp = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(PhraseFollowUpControl, g_itemSelectionComboClassName));
    auto* speaker = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(PhraseSpeakerControl, g_itemSelectionComboClassName));

    if (static_cast<unsigned int>(selectedPhrase) >= static_cast<unsigned int>(ConversationPhraseCount(conversationData)))
    {
        selectedPhrase = 0;
    }
    ConversationPhrase& phrase = conversationData.phrases[selectedPhrase];
    name->SetText(phrase.name.data(), 1);
    choice->SetText(phrase.choiceText.data(), 1);
    text->SetText(phrase.text.data(), 1);
    followUps->SetText(phrase.followUps.data(), 1);
    condition->SetText(phrase.conditionScript.data(), 1);
    action->SetText(phrase.actionScript.data(), 1);
    returnScript->SetText(phrase.returnScript.data(), 1);
    comments->SetText(phrase.comments.data(), 1);
    followUp->SetSelectedIndex(phrase.followUp, 1);
    UpdatePhraseSpeaker(nullptr, 0);
    speaker->SetSelectedIndex(phrase.speakerIndex, 1);
    ClearQueuedDialogAndComboEvents();
}

// Compiler gap: not proven equal to the original (different: 127 of 128 trials agree. First difference: call #10 to 00447770: stack argument 1 is 0x42808000 in the original, 0x1000c700 in the rebuilt). The game runs the original machine code for this function.
void ConversationEditor::RefreshConversationControls()
{
    stl::string joinedActorNames;
    auto* name = static_cast<CUITextW*>(FindChildOfClass(ConversationNameControl, g_cUITextWClassName));
    FindChildOfClass(StartupSelectionControl, g_itemSelectionComboClassName);
    auto* pendingPhrase = static_cast<CUITextW*>(FindChildOfClass(PendingPhraseControl, g_cUITextWClassName));
    auto* actorNames = static_cast<CUITextW*>(FindChildOfClass(ActorNamesControl, g_cUITextWClassName));
    auto* pendingActor = static_cast<CUITextW*>(FindChildOfClass(PendingActorControl, g_cUITextWClassName));
    auto* startupSelection = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(StartupSelectionControl, g_itemSelectionComboClassName));
    auto* optionButton = static_cast<CUIButton*>(FindChildOfClass(OptionButtonControl, g_cUIButtonClassName));

    name->SetText(conversationData.name.data(), 1);
    pendingActor->SetText(conversationData.pendingActorName.data(), 1);
    pendingPhrase->SetText(conversationData.pendingPhraseName.data(), 1);
    JoinActorNames(conversationData.actorNames, joinedActorNames);
    unsigned int caretPosition = actorNames->caretPosition;
    actorNames->SetText(joinedActorNames.data(), 1);
    actorNames->SetCaretPosition(caretPosition, 1, 0);
    startupSelection->SetSelectedIndex(conversationData.startupSelectionMode, 1);
    optionButton->SetValue(conversationData.optionEnabled != 0, 1);
    ClearQueuedDialogAndComboEvents();
}

unsigned int ConversationEditor::ReadControls()
{
    char buffer[kConversationTextBufferSize];
    char speakerName[kConversationSpeakerBufferSize];
    if (!(ConversationPhraseCount(conversationData) == 0))
    {
        auto* name = static_cast<CUITextW*>(FindChildOfClass(PhraseNameControl, g_cUITextWClassName));
        auto* choice = static_cast<CUITextW*>(FindChildOfClass(PhraseChoiceControl, g_cUITextWClassName));
        auto* text = static_cast<CUITextW*>(FindChildOfClass(PhraseTextControl, g_cUITextWClassName));
        FindChildOfClass(PhraseFollowUpControl, g_itemSelectionComboClassName);
        auto* followUps = static_cast<CUITextW*>(FindChildOfClass(PhraseFollowUpsControl, g_cUITextWClassName));
        auto* condition = static_cast<CUITextW*>(FindChildOfClass(PhraseConditionControl, g_cUITextWClassName));
        auto* action = static_cast<CUITextW*>(FindChildOfClass(PhraseActionControl, g_cUITextWClassName));
        auto* returnScript = static_cast<CUITextW*>(FindChildOfClass(PhraseReturnControl, g_cUITextWClassName));
        auto* comments = static_cast<CUITextW*>(FindChildOfClass(PhraseCommentsControl, g_cUITextWClassName));
        auto* followUp = static_cast<CUIComboBox*>(
            FindChildOfClass(PhraseFollowUpControl, g_itemSelectionComboClassName));
        auto* speaker = static_cast<CUIComboBox*>(
            FindChildOfClass(PhraseSpeakerControl, g_itemSelectionComboClassName));
        ConversationPhrase& phrase = conversationData.phrases[selectedPhrase];
        ReadConversationText(name, phrase.name, buffer);
        ReadConversationText(choice, phrase.choiceText, buffer);
        ReadConversationText(text, phrase.text, buffer);
        ReadConversationText(followUps, phrase.followUps, buffer);
        ReadConversationText(condition, phrase.conditionScript, buffer);
        ReadConversationText(action, phrase.actionScript, buffer);
        ReadConversationText(returnScript, phrase.returnScript, buffer);
        ReadConversationText(comments, phrase.comments, buffer);
        phrase.followUp = followUp->GetSelectedIndex();
        speaker->textControl->CopyText(speakerName, sizeof(speakerName));
        UpdatePhraseSpeaker(speakerName, selectedPhrase);
    }

    auto* name = static_cast<CUITextW*>(FindChildOfClass(ConversationNameControl, g_cUITextWClassName));
    FindChildOfClass(ConversationSelectionControl, g_itemSelectionComboClassName);
    auto* phrase = static_cast<CUITextW*>(FindChildOfClass(ConversationPhraseControl, g_cUITextWClassName));
    FindChildOfClass(ConversationActorsControl, g_cUITextWClassName);
    auto* actor = static_cast<CUITextW*>(FindChildOfClass(ConversationActorControl, g_cUITextWClassName));
    auto* selection = static_cast<CUIComboBox*>(
        FindChildOfClass(ConversationSelectionControl, g_itemSelectionComboClassName));
    auto* option = static_cast<CUIButton*>(FindChildOfClass(ConversationOptionControl, g_cUIButtonClassName));
    ReadConversationText(name, conversationData.name, buffer);
    ReadConversationText(phrase, conversationData.pendingPhraseName, buffer);
    ReadConversationText(actor, conversationData.pendingActorName, buffer);
    conversationData.startupSelectionMode = selection->GetSelectedIndex();
    conversationData.optionEnabled = option->value != 0;
    return conversationData.optionEnabled;
}

void ConversationEditor::UpdatePhraseSpeaker(const char* speakerName, unsigned int phraseIndex)
{
    UpdateConversationSpeaker(conversationData, speakerName, phraseIndex);

    auto* combo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(PhraseSpeakerControl, g_itemSelectionComboClassName));
    combo->listControl->RemoveItems(0, combo->listControl->itemCount, 1);
    int selected = kNoConversationSelection;
    for (unsigned int index = 0; index < static_cast<unsigned int>(ConversationActorCount(conversationData)); ++index)
    {
        if (speakerName && strcmp(speakerName, conversationData.actorNames[index].data()) == 0)
        {
            selected = index;
        }
        char* item = AllocateStringCopy(conversationData.actorNames[index].data());
        combo->listControl->InsertItem(item, nullptr, 0, 0, static_cast<unsigned int>(kNoConversationSelection), 1);
    }

    if (speakerName && *speakerName)
    {
        unsigned int caretPosition = combo->textControl->caretPosition;
        combo->SetSelectedIndex(selected < 0 ? 0 : static_cast<unsigned int>(selected), 0);
        combo->textControl->SetCaretPosition(caretPosition, true, false);
    }
    ClearQueuedDialogAndComboEvents();
}

void ReadConversationName(const char* filename, stl::string* output)
{
    ConversationNameReader receiver;
    const char* name;
    {
        XmlParseContext parser(&receiver, g_memoryPointerPool, 0);
        void* error = parser.ParseFile(filename, kConversationXmlBufferCapacity);
        name = !error || error == kXmlStopParseSentinel ? receiver.conversationName : nullptr;
    }
    output->assign(name ? name : kEmptyTextLiteral);
}

const char* ConversationNameReader::ParseTag(unsigned int unused, void* element)
{
    XmlElement* node = static_cast<XmlElement*>(element);
    if (_stricmp(node->name, "conversation") != 0)
    {
        return nullptr;
    }
    for (unsigned int index = 0; index < node->attributeCount; ++index)
    {
        const XmlAttribute& attribute = node->attributes[index];
        if (_stricmp(attribute.name, "name") != 0)
        {
            continue;
        }
        ReplaceText(conversationName, UnescapeXmlText(attribute.value).data());
    }
    return kXmlStopParseSentinel;
}

void* EnumerateConversationFiles(
    const char* directory, CBrowser* receiver, CUITreeBrowseable* parent, unsigned int context)
{
    ConversationNameReader reader;
    DialogFileSearch search;
    const char* error = g_findFirst(&search, directory);
    if (error)
        return const_cast<char*>(error);

    for (;;)
    {
        unsigned int suffixLength = StringLength(".conv.xml");
            const char* filenameEnd = search.filename;
            while (*filenameEnd)
                ++filenameEnd;
            bool isConversation = false;
            if (static_cast<unsigned int>(filenameEnd - search.filename) > suffixLength)
            {
                suffixLength = StringLength(".conv.xml");
                unsigned int filenameLength = StringLength(search.filename);
                isConversation = stricmp(search.filename + filenameLength - suffixLength, ".conv.xml") == 0;
            }
            if (isConversation)
        {
            stl::string path(directory);
            path += '/';
            path += search.filename;
            const char* name = nullptr;
            {
                XmlParseContext parser(&reader, g_memoryPointerPool, 0);
                void* parseError = parser.ParseFile(path.c_str(), kConversationParseBufferCapacity);
                if (!parseError || parseError == kXmlStopParseSentinel)
                    name = reader.conversationName;
            }

            if (name)
            {
                auto* entry = new ConversationPropertiesEntry(name, path.c_str(), context);
                receiver->InsertNode(
                    static_cast<CUITreeBrowseable*>(RegisterEditorObject(entry)), parent, InsertConversation);
            }
        }

        error = g_findNext(&search);
        if (error == g_errorNoMoreFiles)
        {
            g_findClose(&search);
            return nullptr;
        }
        if (error)
        {
            g_findClose(&search);
            return const_cast<char*>(error);
        }
    }
}

// Compiler gap: not proven equal to the original (different: 229 of 258 trials agree. First difference: call #5 to 004a0320: stack argument 3 is 0x19 in the original, 0x18 in the rebuilt). The game runs the original machine code for this function.
void PopulateConversationBrowser(int mode, CBrowser* owner, CUITreeBrowseable* parent)
{
    auto* folder = new ConfiguredPropertiesEntry("Conversations", "Conversations", DeleteAllConversations);
    owner->InsertNode(folder, parent, ConversationFolderPlacement);

    const char* directory = GetConversationDirectory(mode);
    void* error = EnumerateConversationFiles(directory, owner, folder, mode);
    owner->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(
        new ConversationPropertiesEntry(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(
            stl::string("New conversation"), stl::string(kEmptyTextLiteral))), nullptr, mode))),
        folder, ConversationActionPlacement);

    if (error)
    {
        FormatSharedString("[ERROR]: unable to read %s directory", directory);
        return;
    }
    SortBrowseableChildren(folder, reinterpret_cast<void*>(ConversationFolderSortContext));
}

#pragma optimize("", off)
void DeleteAllConversations(CUIAdvBrowseable* context)
{
    CBrowseable* parent = context->GetParentBrowseable();
    CUIAdvBrowseable* parentEntry = parent
        ? static_cast<CUIAdvBrowseable*>(parent->CastTo(kAdventureBrowseableClassName)) : nullptr;
    const bool mapConversations = HasConversationEntryName(parentEntry, "CurMap");
    DeleteConversationFiles(mapConversations);

    for (auto dialogPosition = g_propertyDialogs.begin(); dialogPosition != g_propertyDialogs.end(); ++dialogPosition)
        RemoveConversationEntriesFromDialog(*dialogPosition, mapConversations);

    MarkEditorModified();
}
#pragma optimize("", on)

int IsEmptyOrSpaces(const char* text)
{
    while (*text == ' ')
        ++text;
    return *text == '\0' ? 1 : 0;
}

stl::string ReadSemicolonDelimitedToken(const stl::string* source, unsigned int* position)
{
    unsigned int start = *position;
    unsigned int finish = start;
    const char* text = source->c_str();
    while (text[finish] != '\0' && text[finish] != ';')
        ++finish;

    *position = finish;
    if (text[finish] == ';')
        ++*position;

    return source->substr(start, finish - start);
}

int ValidateConversation(const char* filename, int* errorCount,
                         void (__cdecl *report)(stl::string*, const char*, int))
{
    ConversationData conversation;
    const char* loadError = conversation.Load(filename, 0, nullptr, kMaximumConversationErrorCapacity);
    bool valid = true;
    stl::string message;
    stl::hash_set<stl::string> labels(kPhraseLabelBucketCount);

    if (loadError)
    {
        message = stl::string(kConversationLoadFailurePrefix) + stl::string(filename) +
                  stl::string(kConversationLoadFailureSeparator) + stl::string(loadError);
        ReportConversationDiagnostic(message, errorCount, report,
                                     kScriptInputFailureDiagnostic, GeneralConversationDiagnostic);
        return false;
    }

    if (IsEmptyOrSpaces(conversation.xmlHandler.name.c_str()))
    {
        valid = false;
        message = stl::string(kConversationInvalidNamePrefix) + conversation.xmlHandler.name +
                  stl::string(kConversationFilenameSeparator) + stl::string(filename);
        ReportConversationDiagnostic(message, errorCount, report,
                                     kAdventureValidationFailureDiagnostic, InvalidNameDiagnostic);
    }

    for (const ConversationPhrase& phrase : conversation.xmlHandler.phrases)
    {
        if (!phrase.name.empty())
        {
            labels.insert(phrase.name);
        }
    }

    unsigned int position = 0;
    const stl::string& startupPhrases = conversation.xmlHandler.startupPhrases;
    while (startupPhrases[position])
    {
        stl::string followup = ReadSemicolonDelimitedToken(&startupPhrases, &position);
        if (labels.find(followup) != labels.end())
        {
            continue;
        }

        valid = false;
        message = stl::string(kConversationUnknownStartupFollowupPrefix) + followup +
                  stl::string(kConversationNameSeparator) + conversation.xmlHandler.name +
                  stl::string(kClosingSingleQuoteText);
        ReportConversationDiagnostic(message, errorCount, report,
                                     kConversationStartupFollowupDiagnosticCode, GeneralConversationDiagnostic);
    }

    char buffer[kConversationDiagnosticBufferCapacity];
    unsigned int line;
    unsigned int column;
    for (int phraseIndex = 0; phraseIndex < static_cast<int>(conversation.xmlHandler.phrases.size()); ++phraseIndex)
    {
        const ConversationPhrase& phrase = conversation.xmlHandler.phrases[phraseIndex];
        stl::string scriptDiagnostic;
        if (!phrase.name.empty() && IsEmptyOrSpaces(phrase.name.c_str()))
        {
            valid = false;
            sprintf(buffer, "[Conv] bad label '%s' in phrase %d in conversation '%s'",
                    phrase.name.c_str(), phraseIndex + 1, conversation.xmlHandler.name.c_str());
            message = buffer;
            ReportConversationDiagnostic(message, errorCount, report,
                                         kConversationLabelDiagnosticCode, InvalidNameDiagnostic);
        }

        if (!phrase.conditionScript.empty() &&
            !CompileScriptForValidation(phrase.conditionScript.c_str(), "bool, Unit prev_actor, Unit actor",
                                        &line, &column, &scriptDiagnostic))
        {
            valid = false;
            sprintf(buffer,
                    "[Conv] unable to compile condition script in phrase %d in conversation '%s', "
                    "line %d, col %d: %s",
                    phraseIndex + 1, conversation.xmlHandler.name.c_str(), line, column, scriptDiagnostic.c_str());
            message = buffer;
            ReportConversationDiagnostic(message, errorCount, report,
                                         kConversationConditionDiagnosticCode, GeneralConversationDiagnostic);
        }

        if (!phrase.actionScript.empty() &&
            !CompileScriptForValidation(phrase.actionScript.c_str(), "void, Unit prev_actor, Unit actor",
                                        &line, &column, &scriptDiagnostic))
        {
            valid = false;
            sprintf(buffer,
                    "[Conv] unable to compile action script in phrase %d in conversation '%s', "
                    "line %d, col %d: %s",
                    phraseIndex + 1, conversation.xmlHandler.name.c_str(), line, column, scriptDiagnostic.c_str());
            message = buffer;
            ReportConversationDiagnostic(message, errorCount, report,
                                         kConversationActionDiagnosticCode, GeneralConversationDiagnostic);
        }

        if (!phrase.returnScript.empty() &&
            !CompileScriptForValidation(phrase.returnScript.c_str(), "str OUT, Unit prev_actor, Unit actor",
                                        &line, &column, &scriptDiagnostic))
        {
            valid = false;
            sprintf(buffer,
                    "[Conv] unable to compile return script in phrase %d in conversation '%s', "
                    "line %d, col %d: %s",
                    phraseIndex + 1, conversation.xmlHandler.name.c_str(), line, column, scriptDiagnostic.c_str());
            message = buffer;
            ReportConversationDiagnostic(message, errorCount, report,
                                         kConversationReturnScriptDiagnosticCode, GeneralConversationDiagnostic);
        }

        position = 0;
        while (phrase.followUps[position])
        {
            stl::string followup = ReadSemicolonDelimitedToken(&phrase.followUps, &position);
            if (labels.find(followup) != labels.end())
            {
                continue;
            }

            valid = false;
            sprintf(buffer, "[Conv] unknown followup '%s' in phrase %d in conversaion '%s'",
                    followup.c_str(), phraseIndex + 1, conversation.xmlHandler.name.c_str());
            message = buffer;
            ReportConversationDiagnostic(message, errorCount, report,
                                         kConversationFollowupDiagnosticCode, GeneralConversationDiagnostic);
        }
    }

    return valid;
}

const char* CollectConversationFilenames(const char* pattern, stl::list<stl::string>* destination)
{
    DialogFileSearch search;
    const char* status = g_findFirst(&search, pattern);
    if (status)
    {
        return status;
    }

    for (;;)
    {
        unsigned int filenameLength = StringLength(search.filename);
        unsigned int suffixLength = StringLength(".conv.xml");
        if (filenameLength > suffixLength)
        {
            unsigned int suffixSize = StringLength(".conv.xml");
            const char* filename = search.filename;
            unsigned int length = StringLength(filename);
            if (CompareStringsIgnoreAsciiCase(
                    reinterpret_cast<const unsigned char*>(filename + length - suffixSize),
                    reinterpret_cast<const unsigned char*>(".conv.xml")) == 0)
            {
                destination->push_back(stl::string(search.filename));
            }
        }

        status = g_findNext(&search);
        if (status == g_errorNoMoreFiles)
        {
            return nullptr;
        }
        if (status)
        {
            g_findClose(&search);
            return status;
        }
    }
}

unsigned int ValidateConversations(
    int mapMode, int* errorCount, void (__cdecl *reportError)(stl::string*, const char*, int))
{
    const char* directory = mapMode ? "CurrentMap/Conversations" : "CurrentGame/Conversations";
    unsigned int success = 1;
    stl::string conversationName;
    stl::list<stl::string> filenames;
    stl::hash_set<stl::string> names(kConversationNameBucketCount);
    stl::string errorMessage;

    if (mapMode)
    {
        CollectConversationFilenames("CurrentGame/Conversations", &filenames);
        for (const stl::string& filename : filenames)
        {
            names.insert(filename);
        }
        filenames.clear();
    }

    const char* status = CollectConversationFilenames(directory, &filenames);
    if (status)
    {
        return status == g_errorNoMoreFiles;
    }

    for (const stl::string& filename : filenames)
    {
        stl::string path = stl::string(directory) + kDirectorySlashSuffix + filename;
        success &= ValidateConversation(path.c_str(), errorCount, reportError);
        ReadConversationName(path.c_str(), &conversationName);
        if (conversationName.empty())
        {
            continue;
        }
        if (names.find(conversationName) == names.end())
        {
            names.insert(conversationName);
            continue;
        }

        success = 0;
        errorMessage = stl::string("[Conv] conversation name '") + conversationName + "' already used";
        if (errorCount)
        {
            ++*errorCount;
        }
        if (reportError)
        {
            reportError(&errorMessage, kPathValidationFailureDiagnosticCode, 0);
        }
    }

    return success;
}
