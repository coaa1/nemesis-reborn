#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "base/Object.h"
#include "engine/Conversation.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/Browser.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"

class CBrowseable;
class CBrowser;
class CFile;
class CObject;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class ConversationData;
class ConversationPhrase;
struct DialogFileSearch;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class ConversationPropertiesEntry : public CUIAdvBrowseable
{
public:
    virtual ~ConversationPropertiesEntry();
    virtual void CreatePropertyDialog();
    ConversationPropertiesEntry(const char* label, const char* filename, unsigned int mode)
        : CUIAdvBrowseable(label, "EditorIni/AdvConverse.ini", filename, 1), storageMode(mode)
    {
    }
    ConversationPropertiesEntry(unsigned int mode)
        : CUIAdvBrowseable(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(
            stl::string("New conversation"), stl::string(kEmptyTextLiteral))),
            "EditorIni/AdvConverse.ini", nullptr, 1), storageMode(mode)
    {
    }
    ConversationPropertiesEntry(unsigned int mode, const stl::string& label)
        : CUIAdvBrowseable(GetTranslatedStringData(label), "EditorIni/AdvConverse.ini", nullptr, 1), storageMode(mode)
    {
    }
    ConversationPropertiesEntry(const char* filename, unsigned int mode,
        const char* label = GetTranslatedStringData(g_gameLocalization->TranslateNoteText(
            stl::string("New conversation"), stl::string(kEmptyTextLiteral))))
        : CUIAdvBrowseable(label, "EditorIni/AdvConverse.ini", filename, 1), storageMode(mode)
    {
    }

    unsigned int storageMode;
};

class ConversationEditor : public UpdatingPropertyDialog
{
public:
    virtual ~ConversationEditor();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void SaveAsNewConversation();
    int CompileConditionScript(ConversationPhrase* phrase, int reportSuccess);
    int CompileActionScript(ConversationPhrase* phrase, int reportSuccess);
    int CompileReturnScript(ConversationPhrase* phrase, int reportSuccess);
    void UpdateNavigationButtons();
    void InsertPhrase();
    void RefreshPhraseList();
    void RefreshPhraseControls();
    void RefreshConversationControls();
    unsigned int ReadControls();
    void UpdatePhraseSpeaker(const char* speakerName, unsigned int phraseIndex);
    ConversationEditor(unsigned int context, CUIAdvBrowseable* owner, const char* sourceFilename, unsigned int mode)
        : UpdatingPropertyDialog(context, owner, 500), filename(sourceFilename), storageMode(mode),
          savedFirstVisibleIndex(0), savedLastSelectedIndex(0)
    {
    }

    const char* filename;
    ConversationData conversationData;
    int selectedPhrase;
    int storageMode;
    unsigned int savedFirstVisibleIndex;
    unsigned int savedLastSelectedIndex;
};

// Polymorphic XML receiver owning the extracted conversation name.
class ConversationNameReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ConversationNameReader() : conversationName(nullptr)
    {
    }
    ~ConversationNameReader()
    {
        delete[] conversationName;
    }

    char* conversationName;
};

// Polymorphic selection callback storing selected identifier and conversation browseable construction arguments.
class ConversationEntrySelection
{
public:
    virtual CObject* OpenChangedConversationEntry(CBrowseable* item);

    CBrowser* selectedBrowser;
    const char* browserText;
    const char* storedText;
    unsigned int storageMode;
};
#pragma pack(pop)

const char* GetConversationSelectionModeName(unsigned int selectionMode);
char* SkipDiagnosticPrefix(char* text);
void ReadConversationName(const char* filename, stl::string* output);
void* EnumerateConversationFiles(const char* directory, CBrowser* receiver, CUITreeBrowseable* parent, unsigned int context);
void PopulateConversationBrowser(int mode, CBrowser* owner, CUITreeBrowseable* parent);
void DeleteAllConversations(CUIAdvBrowseable* context);
int IsEmptyOrSpaces(const char* text);
stl::string ReadSemicolonDelimitedToken(const stl::string* source, unsigned int* position);
int ValidateConversation(const char* filename, int* errorCount, void (__cdecl *report)(stl::string*, const char*, int));
const char* CollectConversationFilenames(const char* pattern, stl::list<stl::string>* destination);
unsigned int ValidateConversations(int mapMode, int* errors, void (*report)(const stl::string*, const char*, int));

extern const char* (__cdecl *g_deleteFile)(const char*);
extern const char* (__cdecl *g_findNext)(DialogFileSearch*);
extern const char kConversationRootTag[13];
extern const char* const kXmlStopParseSentinel;
extern const char kSortConversationCommand[9];
extern const char kConversationTranslatedRowSuffix[3];
extern const char kConversationEmptyRowPrefix[7];
extern const char kConversationIndentedLabelPrefix[5];
extern const char kConversationHeaderTextSuffix[3];
extern const char kConversationMultilineLabelPrefix[9];
extern const char kConversationSpeakerTextSeparator[4];
extern const char kConversationSpeakerIndentPrefix[8];
extern const char kConversationPhraseNameClosingText[4];
extern const char kConversationPhraseNameOpeningText[3];
extern const char* const kScriptInputFailureDiagnostic;
extern const char* const kAdventureValidationFailureDiagnostic;
extern const char* const kConversationStartupFollowupDiagnosticCode;
extern const char* const kConversationLabelDiagnosticCode;
extern const char* const kConversationConditionDiagnosticCode;
extern const char* const kConversationActionDiagnosticCode;
extern const char* const kConversationReturnScriptDiagnosticCode;
extern const char* const kPathValidationFailureDiagnosticCode;
extern const char* const kConversationFollowupDiagnosticCode;
extern const char kConversationUnknownStartupFollowupPrefix[34];
extern const char kConversationNameSeparator[21];
extern const char kConversationInvalidNamePrefix[31];
extern const char kConversationFilenameSeparator[6];
extern const char kConversationLoadFailurePrefix[37];
extern const char kConversationLoadFailureSeparator[4];
extern CFile* g_scriptCompilationOutput;
