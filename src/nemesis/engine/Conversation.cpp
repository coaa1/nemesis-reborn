#include "engine/Conversation.h"

#include "base/Logger.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MultiplayerLobby.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum VariantSelectionMode
{
    SelectChoice = 0,
    SelectRandom = 1,
    SelectFirst = 2,
    SelectEnd = 3,
    SelectCycle = 4,
    SelectCycleThenFirst = 5,
    SelectCycleThenRandom = 6
};

struct VariantSelectionName
{
    const char* name;
    int mode;
};

bool SameText(const stl::string& text, const char* name)
{
    const unsigned int length = strlen(name);
    if (text.size() != length)
    {
        return false;
    }
    unsigned int index = 0;
    while (index < length && text[index] == name[index])
    {
        ++index;
    }
    return index == length;
}

const int kMissingConversationSpeaker = -1;
const unsigned int kUnlimitedConversationErrorCapacity = ~0u;

void CopyConversationString(stl::string& destination, const stl::string& source)
{
    destination.assign(source.begin(), source.end());
}

void AssignConversationAttribute(stl::string& destination, const stl::string& decoded)
{
    destination = decoded.c_str();
}

__forceinline void ReadConversationAttribute(stl::string& destination, const char* value)
{
    AssignConversationAttribute(destination, UnescapeXmlText(value));
}

int ParseConversationInteger(const stl::string& decoded)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(decoded.c_str()));
}

void TranslateConversationText(TranslationTable& table, stl::string& text)
{
    CopyConversationString(text, table.TranslateNoteText(text, kEmptyTextLiteral));
}

stl::string MakeConversationSoundPath(const stl::string& sound)
{
    stl::string basename;
    CopyConversationString(basename, sound.substr(sound.find_last_of('/') + 1));
    return stl::string("LocalMapData/conversations/") + basename;
}

void CopyConversationError(char* buffer, unsigned int capacity, const stl::string& message)
{
    if (!buffer)
        return;

    if (capacity == kUnlimitedConversationErrorCapacity || StringLength(message.c_str()) < capacity)
        CopyString(buffer, message.c_str());
    else
        CopyStringBoundedAndGetEnd(buffer, message.c_str(), capacity);
}

enum ConversationLoadFlags
{
    UseLocalGameData = 1,
    LoadConversationTranslations = 2
};

const unsigned int kConversationXmlBufferCapacity = 0x800;

Logger* GetConversationLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

stl::string GetConversationTranslationFilename(const char* filename)
{
    stl::string basename = filename;
    const stl::string::size_type slash = basename.find_last_of('/');
    if (slash != stl::string::npos && slash > 0)
    {
        basename.erase(0, slash + 1);
    }
    return stl::string(basename);
}

enum
{
    TranslationFileOpenMode = 15,
    TranslationTextCapacity = 2048,
    TranslationSoundPathCapacity = 8192
};

struct TranslationOutputFile
{
    CFile* file;

    explicit TranslationOutputFile(CFile* openedFile) : file(openedFile)
    {
    }

    ~TranslationOutputFile()
    {
        delete file;
    }
};

const char* WriteTranslationAttribute(CFile* file, char* buffer, const char* attribute, const char* value)
{
    const char* error = file->Write("\t\t\t", 3, 0);
    if (error)
    {
        return error;
    }

    sprintf(buffer, "%s", value);
    const stl::string escaped = EscapeXmlText(buffer);
    sprintf(buffer, "%s=\"%s\"", attribute, escaped.c_str());
    return file->Write(buffer, strlen(buffer), 0);
}

const unsigned int ConversationXmlBufferCapacity = 0x800;

enum
{
    FreeStringGroupsAllocation = 1
};
}

const char* ParseVariantSelectionMode(const stl::string& text, int& mode)
{
    // An empty name means "first" as well.
    const VariantSelectionName names[] = {
        { "choice", SelectChoice }, { "random", SelectRandom }, { "first", SelectFirst }, { kEmptyTextLiteral, SelectFirst },
        { "cycle", SelectCycle }, { "cycle then first", SelectCycleThenFirst }, { "cycle then random", SelectCycleThenRandom },
        { "end", SelectEnd } };
    for (unsigned int index = 0; index < sizeof(names) / sizeof(names[0]); ++index)
    {
        if (SameText(text, names[index].name))
        {
            mode = names[index].mode;
            return nullptr;
        }
    }
    return g_variantSelectionError;
}

const char* ConversationDefinition::ParseTag(unsigned int unused, void* element)
{
    stl::string errorMessage;
    const XmlElement& node = *static_cast<XmlElement*>(element);
    if (_stricmp(node.name, "conversation") == 0)
    {
        stl::string startup;
        for (unsigned int index = 0; index < node.attributeCount;)
        {
            bool consumedAttribute = false;
            if (_stricmp(node.attributes[index].name, "name") == 0)
            {
                ReadConversationAttribute(name, node.attributes[index].value);
                if (++index >= node.attributeCount)
                    break;
                consumedAttribute = true;
            }
            if (_stricmp(node.attributes[index].name, "startup") == 0)
            {
                ReadConversationAttribute(startup, node.attributes[index].value);
                if (++index >= node.attributeCount)
                    break;
                consumedAttribute = true;
            }
            if (_stricmp(node.attributes[index].name, "startup_phrases") == 0)
            {
                ReadConversationAttribute(startupPhrases, node.attributes[index].value);
                if (++index >= node.attributeCount)
                    break;
                consumedAttribute = true;
            }
            if (_stricmp(node.attributes[index].name, "comments") == 0)
            {
                ReadConversationAttribute(comments, node.attributes[index].value);
                if (++index >= node.attributeCount)
                    break;
                consumedAttribute = true;
            }
            if (_stricmp(node.attributes[index].name, "restore_view") == 0)
            {
                restoreView = ParseConversationInteger(UnescapeXmlText(node.attributes[index].value));
                if (++index >= node.attributeCount)
                    break;
                consumedAttribute = true;
            }
            if (!consumedAttribute)
                ++index;
        }

        const char* error = ParseVariantSelectionMode(startup, startupMode);
        if (!error)
            return nullptr;

        CopyConversationString(errorMessage,
            g_gameLocalization->TranslateNoteText("Bad conversation startup string", "conv"));
        CopyConversationError(errorBuffer, errorCapacity, errorMessage);
        return error;
    }

    if (_stricmp(node.name, "actor") == 0)
    {
        stl::string actor;
        for (unsigned int index = 0; index < node.attributeCount; ++index)
        {
            const XmlAttribute& attribute = node.attributes[index];
            if (_stricmp(attribute.name, "name") == 0)
                ReadConversationAttribute(actor, attribute.value);
        }
        if (g_conversationTranslations)
            TranslateConversationText(*g_conversationTranslations, actor);
        actors.push_back(actor);
        return nullptr;
    }

    if (_stricmp(node.name, "phrase") != 0)
        return nullptr;

    ConversationPhrase phrase;
    stl::string actor;
    stl::string followUp;
    for (unsigned int index = 0; index < node.attributeCount;)
    {
        bool consumedAttribute = false;
        if (_stricmp(node.attributes[index].name, "label") == 0)
        {
            ReadConversationAttribute(phrase.name, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "choice_text") == 0)
        {
            ReadConversationAttribute(phrase.choiceText, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "text") == 0)
        {
            ReadConversationAttribute(phrase.text, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "actor") == 0)
        {
            ReadConversationAttribute(actor, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "condition") == 0)
        {
            ReadConversationAttribute(phrase.conditionScript, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "action") == 0)
        {
            ReadConversationAttribute(phrase.actionScript, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "return") == 0)
        {
            ReadConversationAttribute(phrase.returnScript, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "followup") == 0)
        {
            ReadConversationAttribute(followUp, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "followup_phrases") == 0)
        {
            ReadConversationAttribute(phrase.followUps, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (_stricmp(node.attributes[index].name, "comments") == 0)
        {
            ReadConversationAttribute(phrase.comments, node.attributes[index].value);
            if (++index >= node.attributeCount)
                break;
            consumedAttribute = true;
        }
        if (!consumedAttribute)
            ++index;
    }

    bool clearSound = true;
    if (g_conversationSoundTranslations)
    {
        CopyConversationString(phrase.additionalText, MakeConversationSoundPath(
            g_conversationSoundTranslations->TranslateNoteText(phrase.text, kEmptyTextLiteral)));
        clearSound = g_fileExists(phrase.additionalText.c_str()) == 0;
    }
    if (clearSound)
        phrase.additionalText = kEmptyTextLiteral;

    if (g_conversationTranslations)
    {
        stl::string* localizedTexts[] = {&phrase.text, &phrase.choiceText};
        for (stl::string* text : localizedTexts)
            TranslateConversationText(*g_conversationTranslations, *text);
    }

    const stl::vector<stl::string>::iterator speaker = stl::find(actors.begin(), actors.end(), actor);
    phrase.speakerIndex = speaker == actors.end()
        ? kMissingConversationSpeaker
        : static_cast<int>(stl::distance(actors.begin(), speaker));

    ParseVariantSelectionMode(followUp, phrase.followUp);
    phrases.push_back(phrase);
    return nullptr;
}

ConversationPhrase::~ConversationPhrase() = default;

const char* ConversationData::Load(const char* filename, unsigned char flags, char* errorBuffer,
    unsigned int errorCapacity)
{
    xmlHandler.actors.clear();
    xmlHandler.phrases.clear();
    xmlHandler.name.clear();
    xmlHandler.startupPhrases.clear();
    xmlHandler.comments.clear();
    xmlHandler.errorBuffer = errorBuffer;
    xmlHandler.errorCapacity = errorCapacity;

    if (flags & LoadConversationTranslations)
    {
        const stl::string translationFilename = GetConversationTranslationFilename(filename);

        stl::string translationPath;
        if (flags & UseLocalGameData)
        {
            const stl::string conversationsDirectory = "conversations/";
            const stl::string gameDirectory = "LocalGameData/";
            const stl::string prefix = gameDirectory + conversationsDirectory;
            translationPath = prefix + translationFilename;
        }
        else
        {
            translationPath = stl::string("LocalMapData/") + stl::string("conversations/") + translationFilename;
        }

        g_conversationTranslations =
            g_localizationMountState.CreateTranslationsWhenEnabled(translationPath.c_str());
        g_conversationSoundTranslations = new TranslationTable;
        if (g_conversationSoundTranslations->LoadForLanguage(translationPath.c_str(), "sound") != 0)
        {
            delete g_conversationSoundTranslations;
            g_conversationSoundTranslations = nullptr;
        }
    }
    else
    {
        g_conversationTranslations = nullptr;
        g_conversationSoundTranslations = nullptr;
    }

    XmlParseContext parser(&xmlHandler, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(parser.ParseFile(filename, kConversationXmlBufferCapacity));
    if (g_conversationTranslations)
    {
        delete g_conversationTranslations;
        g_conversationTranslations = nullptr;
    }
    return error;
}

const char* ConversationData::ExportSoundTranslationTable(const char* filename, const char* soundDirectory)
{
    char buffer[TranslationTextCapacity];
    char basename[TranslationTextCapacity];
    char soundPath[TranslationSoundPathCapacity];

    int basenameStart = static_cast<int>(strlen(filename)) - 1;
    while (basenameStart >= 0)
    {
        if (filename[basenameStart] == '/')
        {
            ++basenameStart;
            break;
        }
        --basenameStart;
    }

    const unsigned int basenameLength = strlen(filename) - basenameStart - strlen(".conv.xml");
    strncpy(basename, filename + basenameStart, basenameLength);
    basename[basenameLength] = '\0';

    const char* error = 0;
    TranslationOutputFile output(g_openFile(filename, TranslationFileOpenMode, &error));
    if (error)
    {
        return error;
    }

    error = output.file->Write("\t", 1, 0);
    if (error)
    {
        return error;
    }

    int length = sprintf(buffer, "<%s>\r\n", "translationtable");
    error = output.file->Write(buffer, length, 0);
    if (error)
    {
        return error;
    }

    for (int phraseIndex = 0; phraseIndex < static_cast<int>(phrases.size()); ++phraseIndex)
    {
        sprintf(soundPath, "%s%s_Phrase%d.wav", soundDirectory, basename, phraseIndex + 1);
        error = output.file->Write("\t\t", 2, 0);
        if (error)
        {
            return error;
        }

        length = sprintf(buffer, "<%s", "translationtableentry");
        error = output.file->Write(buffer, length, 0);
        if (error)
        {
            return error;
        }

        error = output.file->Write("\r\n", 2, 0);
        if (error)
        {
            return error;
        }

        error = WriteTranslationAttribute(output.file, buffer, "text", phrases[phraseIndex].text.c_str());
        if (error)
        {
            return error;
        }

        error = output.file->Write("\r\n", 2, 0);
        if (error)
        {
            return error;
        }

        error = WriteTranslationAttribute(output.file, buffer, "result", "");
        if (error)
        {
            return error;
        }

        error = output.file->Write("\r\n", 2, 0);
        if (error)
        {
            return error;
        }

        error = WriteTranslationAttribute(output.file, buffer, "sound", soundPath);
        if (error)
        {
            return error;
        }

        length = sprintf(buffer, "/>\r\n", "translationtableentry");
        error = output.file->Write(buffer, length, 0);
        if (error)
        {
            return error;
        }
    }

    error = output.file->Write("\t", 1, 0);
    if (error)
    {
        return error;
    }

    length = sprintf(buffer, "</%s>\r\n", "translationtable");
    return output.file->Write(buffer, length, 0);
}

void* CVXConvRegistry::Load(const char* directory)
{
    stl::string path(directory);
    path += '/';

    DialogFileSearch search;
    if (g_findFirst(&search, directory))
    {
        if (GetConversationLogger()->reportInvalidThread)
        {
            LogFormatted(GetConversationLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetConversationLogger(), "Empty or invalid directory specified for CVXConvRegistry::Load");
        }
        return 0;
    }

    for (;;)
    {
        const char* filename = search.filename;
        const int filenameLength = StringLength(filename);
        const int suffixLength = StringLength(".conv.xml");
        if (filenameLength >= suffixLength &&
            CompareStringsIgnoreAsciiCase(
                reinterpret_cast<const unsigned char*>(filename + filenameLength - suffixLength),
                reinterpret_cast<const unsigned char*>(".conv.xml")) == 0)
        {
            currentFilename = path + search.filename;
            XmlParseContext parser(this, g_memoryPointerPool, 0);
            parser.ParseFile(currentFilename.c_str(), ConversationXmlBufferCapacity);
        }

        const char* error = g_findNext(&search);
        if (!error)
        {
            continue;
        }

        g_findClose(&search);
        if (error == g_fileNotFoundError || error == g_errorNoMoreFiles)
        {
            return 0;
        }
        return const_cast<char*>(error);
    }
}

// Compiler gap: not proven equal to the original (different: 193 of 222 trials agree. First difference: call #11: original calls 0070aa80, rebuilt calls 004054c0). The game runs the original machine code for this function.
const char* CVXConvRegistry::ParseTag(unsigned int unused, void* element)
{
    const XmlElement* node = static_cast<const XmlElement*>(element);
    if (_stricmp(node->name, "conversation") != 0)
    {
        return nullptr;
    }

    stl::string conversationName;
    for (unsigned int index = 0; index < node->attributeCount; ++index)
    {
        const XmlAttribute& attribute = node->attributes[index];
        if (_stricmp(attribute.name, "name") == 0)
        {
            conversationName = UnescapeXmlText(attribute.value).c_str();
        }
    }

    const bool duplicate = GetConversationFilename(conversationName.c_str()) != kEmptyTextLiteral;
    if (duplicate)
    {
        if (GetConversationLogger()->reportInvalidThread)
        {
            LogFormatted(GetConversationLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetConversationLogger(),
                "Conversations with duplicate names detected ('%s')!", conversationName.c_str());
        }
        return g_variantSelectionError;
    }
    if (conversationName == kEmptyTextLiteral)
    {
        if (GetConversationLogger()->reportInvalidThread)
        {
            LogFormatted(GetConversationLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetConversationLogger(),
                "Conversation without a name attribute (file %s)!", currentFilename.c_str());
        }
        return g_variantSelectionError;
    }
    conversationFilenames[conversationName] = currentFilename;
    return nullptr;
}

stl::string CVXConvRegistry::GetConversationFilename(const char* name)
{
    const auto entry = conversationFilenames.find(stl::string(name));
    if (entry == conversationFilenames.end())
    {
        const stl::string fallback(kEmptyTextLiteral);
        return stl::string(fallback.begin(), fallback.end());
    }
    return stl::string(entry->second.begin(), entry->second.end());
}

ConversationPhrase::ConversationPhrase(const ConversationPhrase& source) = default;

ConversationStringGroups* ConversationStringGroups::DestroyAndOptionallyFree(unsigned char flags)
{
    if (flags & FreeStringGroupsAllocation)
    {
        delete this;
    }
    else
    {
        this->~ConversationStringGroups();
    }
    return this;
}

CVXConvRegistry::~CVXConvRegistry()
{
}

ConversationPhrase* ConversationPhrase::Assign(const ConversationPhrase* source)
{
    name = source->name;
    choiceText = source->choiceText;
    text = source->text;
    speakerIndex = source->speakerIndex;
    conditionScript = source->conditionScript;
    actionScript = source->actionScript;
    returnScript = source->returnScript;
    followUp = source->followUp;
    followUps = source->followUps;
    comments = source->comments;
    additionalText = source->additionalText;
    return this;
}
