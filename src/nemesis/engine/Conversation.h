#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/XmlParser.h"

class ConversationDefinition;
class ConversationPhrase;
class TranslationTable;

#pragma pack(push, 2)
// Conversation phrase record containing seven strings, scalar settings, and two owned buffers.
class ConversationPhrase
{
public:
    ~ConversationPhrase();
    ConversationPhrase(const ConversationPhrase& source);
    ConversationPhrase* Assign(const ConversationPhrase* source);
    __forceinline ConversationPhrase()
    {
    }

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

// Conversation XML definition containing startup settings, strings, collections, and error output.
class ConversationDefinition : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ConversationDefinition() : restoreView(0)
    {
    }

    stl::string name;
    int startupMode;
    stl::string startupPhrases;
    stl::string comments;
    int restoreView;
    stl::vector<stl::string> actors;
    stl::vector<ConversationPhrase> phrases;
    char* errorBuffer;
    unsigned int errorCapacity;
};

// Provisional conversation XML loader containing strings, phrase records, and loading context.
class ConversationData
{
public:
    const char* Load(const char* filename, unsigned char flags, char* errorBuffer, unsigned int errorCapacity);
    const char* ExportSoundTranslationTable(const char* filename, const char* soundDirectory);
    ~ConversationData()
    {
    }
    int& GetStartupSelectionMode() { return xmlHandler.startupMode; }
    void SetStartupSelectionMode(int value) { xmlHandler.startupMode = value; }
    __declspec(property(get=GetStartupSelectionMode, put=SetStartupSelectionMode)) int startupSelectionMode;
    stl::string& GetPendingPhraseName() { return xmlHandler.startupPhrases; }
    void SetPendingPhraseName(const stl::string& value) { xmlHandler.startupPhrases = value; }
    __declspec(property(get=GetPendingPhraseName, put=SetPendingPhraseName)) stl::string pendingPhraseName;
    stl::string& GetPendingActorName() { return xmlHandler.comments; }
    void SetPendingActorName(const stl::string& value) { xmlHandler.comments = value; }
    __declspec(property(get=GetPendingActorName, put=SetPendingActorName)) stl::string pendingActorName;
    int& GetOptionEnabled() { return xmlHandler.restoreView; }
    void SetOptionEnabled(int value) { xmlHandler.restoreView = value; }
    __declspec(property(get=GetOptionEnabled, put=SetOptionEnabled)) int optionEnabled;
    stl::vector<stl::string>& GetActorNames() { return xmlHandler.actors; }
    __declspec(property(get=GetActorNames)) stl::vector<stl::string> actorNames;
    stl::string& GetName() { return xmlHandler.name; }
    void SetName(const stl::string& value) { xmlHandler.name = value; }
    __declspec(property(get=GetName, put=SetName)) stl::string name;
    stl::vector<ConversationPhrase>& GetPhrases() { return xmlHandler.phrases; }
    __declspec(property(get=GetPhrases)) stl::vector<ConversationPhrase> phrases;

    const stl::string& GetName() const { return xmlHandler.name; }
    int GetStartupSelectionMode() const { return xmlHandler.startupMode; }
    const stl::string& GetPendingPhraseName() const { return xmlHandler.startupPhrases; }
    const stl::string& GetPendingActorName() const { return xmlHandler.comments; }
    int GetOptionEnabled() const { return xmlHandler.restoreView; }
    const stl::vector<stl::string>& GetActorNames() const { return xmlHandler.actors; }
    const stl::vector<ConversationPhrase>& GetPhrases() const { return xmlHandler.phrases; }

    ConversationDefinition xmlHandler;
};

class CVXConvRegistry : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    void* Load(const char* directory);
    stl::string GetConversationFilename(const char* name);
    ~CVXConvRegistry();

    stl::map<stl::string, stl::string> conversationFilenames;
    stl::string currentFilename;
};

// Three groups of three strings, separated by two four-byte gaps.
class ConversationStringGroups
{
public:
    ConversationStringGroups* DestroyAndOptionallyFree(unsigned char flags);
    ~ConversationStringGroups()
    {
    }

    stl::string group1String1;
    stl::string group1String2;
    stl::string group1String3;
    int speakerIndex;
    stl::string group2String1;
    stl::string group2String2;
    stl::string group2String3;
    int followUp;
    stl::string group3String1;
    stl::string group3String2;
    stl::string group3String3;
};

// An XML attribute name and value.
struct ConversationXmlAttribute
{

    const char* name;
    const char* value;
};
#pragma pack(pop)

const char* ParseVariantSelectionMode(const stl::string& text, int& mode);

extern TranslationTable* g_conversationTranslations;
extern TranslationTable* g_conversationSoundTranslations;
