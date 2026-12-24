#include "game/CommandRegistry.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "game/CommandPump.h"
#include "game/CommandSubmission.h"
#include "game/MessageCommand.h"
#include "game/PlayerCommand.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/SelectionCommand.h"
#include "game/SimulationCommand.h"
#include "game/UserCommand.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/InterfaceCommand.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned short kInitialSignatureHeader = 0x0101;
constexpr unsigned short kInvalidSignatureWord = 0xffff;
constexpr unsigned char kCommandParameterCleanup = 1;

void InitializeSignatureStorage(unsigned short& header, unsigned short& invalidWord,
                                       CommandSignatureSlot (&slots)[16])
{
    header = kInitialSignatureHeader;
    invalidWord = kInvalidSignatureWord;
    for (auto& slot : slots)
    {
        slot.header = kInitialSignatureHeader;
    }
}

const unsigned char kRolloverTextDestroyed = 2;

Logger* GetLoggerInline()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

const unsigned int kScriptInstructionLimit = 0x0fffffff;
const unsigned int kLocalizedTextBufferSize = 1024;
const int kLocalizedTextParameter = 2;
const int kCommandTextScriptMode = 1;

struct ScopedScriptResultHandle
{
    explicit ScopedScriptResultHandle(void* value)
    {
        unsigned short storage;
        handle = *AllocateAsyncHandle(&storage, value);
    }

    ~ScopedScriptResultHandle()
    {
        ReleaseHandle(handle);
    }

    unsigned short handle;
};

void ReleaseCommandScript(const ScriptBytecodeHeader* script)
{
    if (script)
    {
        GetMemoryPool()->Free(const_cast<ScriptBytecodeHeader*>(script));
    }
}

enum BuiltinCommandType
{
    kCommandUI = 0,
    kCommandDefault = 1,
    kCommandCancel = 2,
    kCommandSetSpeed = 3,
    kCommandSelectionFilter = 4,
    kCommandSelectionAdd = 5,
    kCommandSelectionRemove = 6,
    kCommandSelectionShortcut = 7,
    kCommandSelectionSetNumber = 8,
    kCommandUseItem = 9,
    kCommandGiveItem = 10,
    kCommandToggleFog = 12,
    kCommandSummonObject = 13,
    kCommandMessage = 14,
    kCommandUIMultiple = 15,
    kCommandChatMessage = 16,
    kCommandDiplomacyChange = 17,
    kCommandPlayerWantsToQuit = 18,
    kCommandPlayerSurrender = 19,
    kCommandNetworkSplit = 20,
    kCommandSetFog = 21
};

const short kCommandDirectoryDepth = 16;
const unsigned int kCommandXmlBufferCapacity = 2048;

struct BuiltinCommand
{
    unsigned int type;
    const char* className;
    CommandFactory factory;
    unsigned int flags;
};

struct SignatureDescription
{
    void* signature;
    const char* text;
};

template<class... Arguments>
static void LogCommandError(const char* format, Arguments... arguments)
{
    if (!GetLoggerInline()->reportInvalidThread)
        return;
    LogFormatted(GetLoggerInline(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetLoggerInline(), format, arguments...);
}

void ParseCommandFiles(DirectoryEnumerator& files, XmlTagHandler* handler)
{
    for (; !files.finished && !files.error; files.Advance())
    {
        if (!files.currentMatches)
            continue;
        XmlParseContext parser(handler, g_memoryPointerPool, 0);
        if (parser.ParseFile(files.path, kCommandXmlBufferCapacity))
            LogCommandError("Error registering commands: %s", files.path);
    }
}

unsigned int SumActionNameChecksums(const stl::vector<CommandDefinition*>& commands)
{
    unsigned int sum = 0;
    for (const CommandDefinition* command : commands)
        sum += CalculateStringChecksum(command->actionName.c_str(), 0) * 2u;
    return sum;
}

bool ParseCommandScriptSignatures()
{
    const SignatureDescription descriptions[] = {
        {&g_boolObjectPairSignature, "bool, Obj this, Obj other"},
        {&g_voidObjectPairSignature, "void, Obj this, Obj other"},
        {&g_boolObjectPointSignature, "bool, Obj this, point pt"},
        {&g_voidObjectPointSignature, "void, Obj this, point pt"},
        {&g_voidObjectSignature, "void, Obj this"},
        {&g_boolObjectSignature, "bool, Obj this"},
        {&g_voidObjectCancellationSignature, "void, Obj This, bool bCanceled"},
        {&g_onKillSignatureHeader, "void, Obj This, Obj Victim"},
        {&g_onEnterSignatureHeader, "void, Obj This, Settlement sett"},
        {&g_onDieSignatureHeader, "void, Obj This"},
        {&g_objectCanceledSignatureHeader, "void, Obj This, bool bCanceled"},
    };
    for (const SignatureDescription& description : descriptions)
    {
        if (!g_scriptCompilerDiagnostics->ParseParameterSignature(description.signature, description.text))
            return false;
    }
    return true;
}

enum CommandSourceMode
{
    CommandSourceNormal,
    CommandSourceSticky,
    CommandSourceExcluded
};

enum CommandAvailabilityFlag
{
    CommandOneTime,
    CommandPlayerResearch
};

enum CommandControlKeyMode
{
    CommandControlKeyDisabled,
    CommandControlKeyEnabled,
    CommandControlKeyUnspecified
};

bool EqualsIgnoreCase(const char* left, const char* right)
{
    return stricmp(left, right) == 0;
}

void LogDefinitionError(const char* message)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), message);
    }
}

void LogDefinitionFileError(const char* message, const char* filename)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), message, filename);
    }
}

void ReadCommandAttribute(stl::string& destination, const XmlAttribute& attribute)
{
    destination.assign(UnescapeXmlText(attribute.value).c_str());
}

int ReadCommandInteger(const XmlAttribute& attribute)
{
    return ParseDecimalTextInteger(
        reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
}

bool ReadNamedCommandText(
    const XmlElement* tag, unsigned int& index, const char* name, stl::string& destination)
{
    if (index >= tag->attributeCount || !EqualsIgnoreCase(tag->attributes[index].name, name))
    {
        return false;
    }
    ReadCommandAttribute(destination, tag->attributes[index]);
    ++index;
    return true;
}

bool ReadNamedCommandInteger(
    const XmlElement* tag, unsigned int& index, const char* name, int& destination)
{
    if (index >= tag->attributeCount || !EqualsIgnoreCase(tag->attributes[index].name, name))
    {
        return false;
    }
    destination = ReadCommandInteger(tag->attributes[index]);
    ++index;
    return true;
}

bool IsCommandFlagEnabled(const stl::string& value)
{
    return CompareStringsIgnoreAsciiCase(
        reinterpret_cast<const unsigned char*>(value.c_str()),
        reinterpret_cast<const unsigned char*>("no")) != 0;
}

void CompileCommandScript(
    const stl::string& filename,
    const char* parameters,
    const ScriptBytecodeHeader*& bytecode,
    const char* missingMessage,
    const char* failedMessage,
    bool reportFilename)
{
    if (filename.empty())
    {
        return;
    }
    char* source = LoadFileToBuffer(filename.c_str(), 0, 0);
    if (!source)
    {
        LogDefinitionFileError(missingMessage, filename.c_str());
        return;
    }

    char progress[256];
    sprintf(progress, "\r\nNow compiling '%s'...\r\n", filename.c_str());
    if (g_scriptCompilationOutput)
    {
        g_scriptCompilationOutput->Write(progress, strlen(progress), 0);
    }

    unsigned int compiledSize;
    bytecode = CompileScriptWithParameterString(source, parameters, &compiledSize);
    if (!bytecode)
    {
        if (reportFilename)
        {
            LogDefinitionFileError(failedMessage, filename.c_str());
        }
        else
        {
            LogDefinitionError(failedMessage);
        }
    }
    GetMemoryPool()->Free(source);
}

void StoreLocalizedCommandText(
    stl::string& destination, const stl::string& localized, bool append)
{
    if (append)
    {
        destination += localized;
    }
    else
    {
        destination = localized;
    }
}

template<class Suffix>
static void LocalizeCommandText(
    stl::string& destination, const stl::string& input, const Suffix& suffix, bool append)
{
    StoreLocalizedCommandText(destination, g_gameLocalization->TranslateNoteText(input, suffix), append);
}

struct CommandParseSettings
{
    CommandParseSettings()
        : trainCommand("no"), researchCommand("no"), immediate("no"), modifier(kEmptyTextLiteral),
          oneTime(kEmptyTextLiteral), playerResearch("no"), destinationOffset(0)
    {
    }

    stl::string objectClass;
    stl::string cursorName;
    stl::string queueIconName;
    stl::string trainCommand;
    stl::string researchCommand;
    stl::string immediate;
    stl::string hotkey;
    stl::string rollover;
    stl::string modifier;
    stl::string description;
    stl::string oneTime;
    stl::string playerResearch;
    int destinationOffset;
};

void ReadCommandAttributes(
    const XmlElement* tag, CommandDefinition* command, CommandParseSettings& settings)
{
    for (unsigned int index = 0; index < tag->attributeCount;)
    {
        const unsigned int previousIndex = index;
        int number;
        ReadNamedCommandText(tag, index, "name", command->name);
        ReadNamedCommandText(tag, index, "method", command->actionName);
        ReadNamedCommandText(tag, index, "param", command->requirements);
        if (ReadNamedCommandInteger(tag, index, "priority", number))
        {
            command->priority = static_cast<short>(number);
        }
        ReadNamedCommandText(tag, index, "button", command->buttonImageName);
        ReadNamedCommandText(tag, index, "cursor", settings.cursorName);
        ReadNamedCommandText(tag, index, "onaddremovescript", command->additionalActionText);
        ReadNamedCommandText(tag, index, "groupverifier", command->additionalControlText);
        ReadNamedCommandText(tag, index, "groupdispatch", command->additionalTargetText);
        if (ReadNamedCommandInteger(tag, index, "voidgroupdispatch", number))
        {
            command->immediateSubmissionEnabled = number;
        }
        ReadNamedCommandText(tag, index, "researchverifier", command->additionalHelpText);
        ReadNamedCommandText(tag, index, "queueicon", settings.queueIconName);
        ReadNamedCommandText(tag, index, "rollover", settings.rollover);
        ReadNamedCommandText(tag, index, "description", settings.description);
        ReadNamedCommandText(tag, index, "traincommand", settings.trainCommand);
        ReadNamedCommandText(tag, index, "researchcommand", settings.researchCommand);
        ReadNamedCommandText(tag, index, "immediate", settings.immediate);
        ReadNamedCommandText(tag, index, "key", settings.hotkey);
        ReadNamedCommandText(tag, index, "failtext", command->targetPromptKey);
        ReadNamedCommandText(tag, index, "mod", settings.modifier);
        ReadNamedCommandText(tag, index, "sclass", command->objectClassName);
        ReadNamedCommandText(tag, index, "onetime", settings.oneTime);
        ReadNamedCommandText(tag, index, "plrresearch", settings.playerResearch);
        if (ReadNamedCommandInteger(tag, index, "costgold", number))
        {
            command->goldCost = number;
        }
        if (ReadNamedCommandInteger(tag, index, "costfood", number))
        {
            command->foodCost = number;
        }
        if (ReadNamedCommandInteger(tag, index, "costpop", number))
        {
            command->populationCost = number;
        }
        if (ReadNamedCommandInteger(tag, index, "execdelay", number))
        {
            command->option = number;
        }
        if (ReadNamedCommandInteger(tag, index, "offset", number))
        {
            settings.destinationOffset = number;
        }
        if (ReadNamedCommandInteger(tag, index, "transpicon", number))
        {
            command->queueIconColorKeyEnabled = number != 0;
        }
        ReadNamedCommandText(tag, index, "help", command->helpKey);
        if (index == previousIndex)
        {
            ++index;
        }
    }
}

void ParseAndRegisterCommand(const XmlElement* tag, CCmdRegistry& registry)
{
    CommandDefinition* command = g_commandBeingParsed;
    CommandParseSettings settings;

    ReadCommandAttributes(tag, command, settings);

    char formatted[512];
    if (!settings.hotkey.empty())
    {
        stl::string upperHotkey = kUppercaseXText;
        upperHotkey[0] = static_cast<char>(toupper(static_cast<signed char>(settings.hotkey[0])));
        command->controlText = TranslateFormat(
            g_gameLocalization, formatted, "%s1 (Hotkey : %s2)", settings.rollover.c_str(), upperHotkey.c_str());
    }
    else
    {
        LocalizeCommandText(command->controlText, settings.rollover, kEmptyTextLiteral, false);
    }

    if (command->goldCost > 0)
    {
        const char* costText = TranslateFormat(
            g_gameLocalization, formatted, "(%d1 gold)\n%s2", command->goldCost, settings.description.c_str());
        command->controlText += stl::string(kSpaceSeparatorText) + costText;
    }
    else if (command->foodCost > 0)
    {
        const char* costText = TranslateFormat(
            g_gameLocalization, formatted, "(%d1 food)\n%s2", command->foodCost, settings.description.c_str());
        command->controlText += stl::string(kSpaceSeparatorText) + costText;
    }
    else
    {
        command->controlText += kDumpLineBreak;
        LocalizeCommandText(command->controlText, settings.description, kEmptyTextLiteral, true);
    }

    if (!settings.hotkey.empty())
    {
        LocalizeCommandText(settings.hotkey, settings.hotkey, stl::string("Shortcut for ") + settings.rollover, false);
    }
    if (command->actionName.empty())
    {
        command->actionName = command->name;
    }

    if (EqualsIgnoreCase(settings.modifier.c_str(), "no"))
    {
        command->controlKeyMode = CommandControlKeyDisabled;
    }
    else if (EqualsIgnoreCase(settings.modifier.c_str(), "yes"))
    {
        command->controlKeyMode = CommandControlKeyEnabled;
    }
    else
    {
        command->controlKeyMode = CommandControlKeyUnspecified;
    }

    CompileCommandScript(command->additionalActionText, "bool, Obj This, bool bAdd", command->activationScript,
        "Add/Remove Verifier not found: %s", "Error compiling On Add/Remove Verifier Script", false);
    CompileCommandScript(command->additionalControlText, "bool, ObjList objs, str OUT reasonText",
        command->usesSelectionScript, "Group verifier not found: %s",
        "Error compiling Group Verifier Script: %s", true);
    CompileCommandScript(command->additionalTargetText,
        "void, ObjList objs, point pt, Obj obj, bool bReplace, bool bModifier, int player",
        command->targetlessSubmissionEnabled, "Group dispatch not found: %s",
        "Error compiling Group Dispatch Script %s", true);
    CompileCommandScript(command->additionalHelpText, "bool, int player, str OUT reasonText",
        command->usesPlayerConditions, "Verifier not found: %s", "Can't compile verifier %s", true);

    command->cursorName = settings.cursorName;
    command->queueIcon = AcquireSharedBitmap(settings.queueIconName.c_str(), 0);
    command->multipleTrainingEnabled = IsCommandFlagEnabled(settings.trainCommand);
    command->interruptsCurrentCommand = IsCommandFlagEnabled(settings.researchCommand);
    command->availabilityKey[CommandPlayerResearch] = IsCommandFlagEnabled(settings.playerResearch);
    command->executeImmediately = IsCommandFlagEnabled(settings.immediate);
    command->adjustDestination = settings.destinationOffset != 0;
    if (command->availabilityKey[CommandPlayerResearch])
    {
        command->interruptsCurrentCommand = true;
    }
    if (EqualsIgnoreCase(settings.oneTime.c_str(), "yes"))
    {
        command->availabilityKey[CommandOneTime] = true;
    }
    else if (EqualsIgnoreCase(settings.oneTime.c_str(), "no"))
    {
        command->availabilityKey[CommandOneTime] = false;
    }
    else
    {
        command->availabilityKey[CommandOneTime] = command->interruptsCurrentCommand;
    }
    if (!settings.hotkey.empty())
    {
        command->hotkeys = settings.hotkey;
    }
    command->index = registry.checksumTerm++;
    registry.commands.push_back(command);
}

struct OwnedCommandTexts
{
    stl::pair<const char*, const char*> texts;

    ~OwnedCommandTexts()
    {
        delete[] texts.first;
        delete[] texts.second;
    }
};

void ParseTargetText(const XmlElement* tag, CommandDefinition* command)
{
    stl::string text;
    stl::string defaultText;
    stl::string target;
    for (unsigned int index = 0; index < tag->attributeCount;)
    {
        const unsigned int previousIndex = index;
        ReadNamedCommandText(tag, index, "text", text);
        ReadNamedCommandText(tag, index, "default-text", defaultText);
        ReadNamedCommandText(tag, index, "target", target);
        if (index == previousIndex)
        {
            ++index;
        }
    }
    stl::string* localizedTexts[] = {&text, &defaultText};
    for (stl::string** current = localizedTexts; current != localizedTexts + 2; ++current)
    {
        **current = g_gameLocalization->TranslateNoteText(**current, kEmptyTextLiteral);
    }
    const stl::string targetName(target.c_str());
    const char* defaultTextData = GetTranslatedStringData(defaultText);
    const char* textData = GetTranslatedStringData(text);
    {
        OwnedCommandTexts owned;
        owned.texts.first = StringPairRecord::Duplicate(textData);
        owned.texts.second = StringPairRecord::Duplicate(defaultTextData);
        command->textMappings.insert(StringPairRecord(&targetName, &owned.texts));
    }
}

bool IsInsideParsedCommand(const XmlElement* tag)
{
    return EqualsIgnoreCase(tag->previous->name, "cmd") && g_commandBeingParsed;
}

void ReadTranslatedCommandAttribute(stl::string& destination, const XmlAttribute& attribute)
{
    destination.assign(GetTranslatedStringData(UnescapeXmlText(attribute.value)));
}

void ReadNamedTranslatedCommandText(
    const XmlElement* tag, unsigned int& index, const char* name, stl::string& destination)
{
    if (index >= tag->attributeCount || !EqualsIgnoreCase(tag->attributes[index].name, name))
    {
        return;
    }
    ReadTranslatedCommandAttribute(destination, tag->attributes[index]);
    ++index;
}

enum
{
    COMMAND_SOURCE_NORMAL = 0,
    COMMAND_SOURCE_STICKY = 1,
    COMMAND_SOURCE_EXCLUDED = 2
};

const int kProgressTextSize = 256;

// A script file named by a command, and where its compiled form goes.
struct CommandScript
{
    stl::string CommandDefinition::* fileName;
    const ScriptBytecodeHeader* CommandDefinition::* bytecode;
    const char* parameters;
    const char* compileError;
    const char* missingError;
};

void LogDefinitionErrorWithSubject(const char* format, const char* subject = 0)
{
    if (GetLoggerInline()->reportInvalidThread)
    {
        LogFormatted(GetLoggerInline(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLoggerInline(), format, subject);
    }
}

void ReportCompilation(const char* fileName)
{
    char progress[kProgressTextSize];
    sprintf(progress, "\r\nNow compiling '%s'...\r\n", fileName);
    if (g_scriptCompilationOutput)
    {
        g_scriptCompilationOutput->Write(progress, strlen(progress), 0);
    }
}

void CompileCommandScript(const CommandScript& script, CommandDefinition* command)
{
    const stl::string& fileName = command->*script.fileName;
    if (fileName.empty())
    {
        return;
    }
    char* source = LoadFileToBuffer(fileName.c_str(), 0, 0);
    if (!source)
    {
        LogDefinitionErrorWithSubject(script.missingError, fileName.c_str());
        return;
    }

    ReportCompilation(fileName.c_str());
    unsigned int bytecodeSize;
    command->*script.bytecode = CompileScriptWithParameterString(source, script.parameters, &bytecodeSize);
    if (!(command->*script.bytecode))
    {
        LogDefinitionErrorWithSubject(script.compileError, fileName.c_str());
    }
    GetMemoryPool()->Free(source);
}

template<class T>
static T* GetRegistrationPointer(unsigned int id)
{
    return reinterpret_cast<T*>(id);
}

unsigned int GetRegistrationId(const void* pointer)
{
    return reinterpret_cast<unsigned int>(pointer);
}

bool RegistrationTreeKeyPrecedes(const CommandRegistrationNameKey& pending,
    const stl::pair<ScriptClassDefinition*, unsigned char>& registered)
{
    CommandRegistrationKey pendingKey;
    pendingKey.key = pending.id;
    pendingKey.flag = pending.flag;
    CommandRegistrationKey registeredKey;
    registeredKey.key = GetRegistrationId(registered.first);
    registeredKey.flag = registered.second;
    return CompareCommandRegistrationKeys(&pendingKey, &registeredKey);
}

enum class CommandAvailabilityKind : unsigned int
{
    Untargeted,
    Point,
    Object
};

void ClearCommandTextOverrides()
{
    g_commandParameterOverride = kEmptyTextLiteral;
    g_rolloverTextOverride = kEmptyTextLiteral;
}

bool ShouldEvaluateCommand(CommandDefinition* command, CVXScriptObj* actor,
    const stl::vector<CommandDefinition*>& evaluatedCommands)
{
    g_commandParameterOverride = command->requirements;
    g_rolloverTextOverride = command->controlText;
    if (stl::find(evaluatedCommands.begin(), evaluatedCommands.end(), command) != evaluatedCommands.end())
    {
        return false;
    }
    if (!command->usesPlayerConditions)
    {
        return true;
    }
    stl::string text;
    return command->ReadLocalizedCommandText(actor->player->playerIndex, &text);
}

char* CopyOwnedText(const char* text)
{
    if (!text)
    {
        return nullptr;
    }
    char* copy = new char[StringLength(text) + 1];
    CopyString(copy, text);
    return copy;
}

bool RegistrationTreeKeyPrecedes(const PendingRegistrationTree& left, const PendingRegistrationTree& right)
{
    CommandRegistrationKey leftKey;
    leftKey.key = left.id;
    leftKey.flag = left.flag;
    CommandRegistrationKey rightKey;
    rightKey.key = right.id;
    rightKey.flag = right.flag;
    return CompareCommandRegistrationKeys(&leftKey, &rightKey);
}
}

inline bool operator<(const PendingRegistrationTree& left, const PendingRegistrationTree& right)
{
    return left.id < right.id || (left.id == right.id && left.flag < right.flag);
}

void InitializeVoidObjectPairSignature()
{
    InitializeSignatureStorage(g_voidObjectPairSignature, g_voidObjectPairSignatureHeaderSentinel, g_voidObjectPairSignatureSlots);
}

void InitializeBoolObjectPairSignature()
{
    InitializeSignatureStorage(g_boolObjectPairSignature, g_boolObjectPairSignatureHeaderSentinel, g_boolObjectPairSignatureSlots);
}

void InitializeVoidObjectPointSignature()
{
    InitializeSignatureStorage(g_voidObjectPointSignature, g_voidObjectPointSignatureHeaderSentinel, g_voidObjectPointSignatureSlots);
}

void InitializeBoolObjectPointSignature()
{
    InitializeSignatureStorage(g_boolObjectPointSignature, g_boolObjectPointSignatureHeaderSentinel, g_boolObjectPointSignatureSlots);
}

void InitializeVoidObjectSignature()
{
    InitializeSignatureStorage(g_voidObjectSignature, g_voidObjectSignatureHeaderSentinel, g_voidObjectSignatureSlots);
}

void InitializeBoolObjectSignature()
{
    InitializeSignatureStorage(g_boolObjectSignature, g_boolObjectSignatureHeaderSentinel, g_boolObjectSignatureSlots);
}

void InitializeVoidObjectCancellationSignature()
{
    InitializeSignatureStorage(g_voidObjectCancellationSignature, g_voidObjectCancellationSignatureHeaderSentinel, g_voidObjectCancellationSignatureSlots);
}

void InitializeOnKillSignatureStorage()
{
    InitializeSignatureStorage(g_onKillSignatureHeader, g_onKillSignatureInvalidWord, g_onKillSignatureSlots);
}

void InitializeOnEnterSignatureStorage()
{
    InitializeSignatureStorage(g_onEnterSignatureHeader, g_onEnterSignatureInvalidWord, g_onEnterSignatureSlots);
}

void InitializeOnDieSignatureStorage()
{
    InitializeSignatureStorage(g_onDieSignatureHeader, g_onDieSignatureInvalidWord, g_onDieSignatureSlots);
}

void InitializeObjectCanceledSignatureStorage()
{
    InitializeSignatureStorage(g_objectCanceledSignatureHeader, g_objectCanceledSignatureInvalidWord, g_objectCanceledSignatureSlots);
}

void InitializeCommandParameterOverride()
{
    new (&g_commandParameterOverride) stl::string(kEmptyTextLiteral);
    atexit(DestroyCommandParameterOverride);
}

void DestroyCommandParameterOverride()
{
    if (g_commandOverrideCleanupFlags & kCommandParameterCleanup)
    {
        return;
    }
    g_commandOverrideCleanupFlags |= kCommandParameterCleanup;
    g_commandParameterOverride.~string();
}

void InitializeRolloverTextOverride()
{
    new (&g_rolloverTextOverride) stl::string(kEmptyTextLiteral);
    atexit(DestroyRolloverTextOverride);
}

void DestroyRolloverTextOverride()
{
    if (g_commandOverrideCleanupFlags & kRolloverTextDestroyed)
    {
        return;
    }
    g_commandOverrideCleanupFlags |= kRolloverTextDestroyed;
    g_rolloverTextOverride.~string();
}

int CommandDefinition::ResolveCommandTexts(stl::map<stl::string, ScriptClassDefinition*>* classes)
{
    int errorCount = 0;
    for (const StringPairRecord& pending : textMappings)
    {
        const auto found = classes->find(stl::string(pending.text.c_str()));
        ScriptClassDefinition* targetClass = found == classes->end() ? nullptr : found->second;
        if (!targetClass && !pending.text.empty())
        {
            if (GetLoggerInline()->reportInvalidThread)
            {
                LogFormatted(GetLoggerInline(), "\r\n ");
                LogFormattedWithContinuationPrefix(GetLoggerInline(), "Can't find class named %s when resolving cmd texts",
                                                   pending.text.c_str());
            }
            ++errorCount;
            continue;
        }

        const char* targetText = StringPairRecord::Duplicate(pending.firstText);
        const char* defaultText = StringPairRecord::Duplicate(pending.secondText);
        targetHints.insert(stl::make_pair(targetClass, stl::make_pair(targetText, defaultText)));
        delete[] targetText;
        delete[] defaultText;
    }
    textMappings.clear();
    return errorCount;
}

void CommandDefinition::CopyControlText(stl::string* destination)
{
    *destination = controlText;
}

// Compiler gap: not proven equal to the original (different: 38 of 94 trials agree. First difference: call #1 to 005f92d0: stack argument 2 is 0xc in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
bool CommandDefinition::ReadLocalizedCommandText(unsigned int playerIndex, stl::string* output)
{
    unsigned char pending = 1;
    if (!usesPlayerConditions)
    {
        return true;
    }

    {
        ScopedScriptResultHandle resultHandle(&pending);
        const ScriptObjectArgument resultArgument = {resultHandle.handle, 0};
        ScriptInterpreter interpreter(usesPlayerConditions, resultArgument,
            playerIndex + 1, kEmptyTextLiteral, kCommandTextScriptMode);
        interpreter.Execute(kScriptInstructionLimit, nullptr, 0);
        if (!pending)
        {
            char text[kLocalizedTextBufferSize];
            interpreter.DecodeOutputParameter(kLocalizedTextParameter, text);
            output->assign(text);
            const stl::string& translated = g_gameLocalization->TranslateNoteText(*output, "");
            *output = translated;
        }
    }
    return pending != 0;
}

// Compiler gap: not proven equal to the original (different: 15 of 152 trials agree. First difference: call #1 to 005f92d0: stack argument 2 is 0x10014400 in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
bool CommandDefinition::ReadLocalizedScriptText(ScriptObjectList* selection, stl::string* output)
{
    unsigned char pending = 1;
    if (!usesSelectionScript)
    {
        return true;
    }

    {
        ScopedScriptResultHandle resultHandle(&pending);
        const ScriptObjectArgument resultArgument = {resultHandle.handle, 0};
        ScriptInterpreter interpreter(usesSelectionScript, resultArgument, selection, kEmptyTextLiteral, 1);
        interpreter.Execute(kScriptInstructionLimit, nullptr, 0);
        char text[kLocalizedTextBufferSize];
        interpreter.DecodeOutputParameter(kLocalizedTextParameter, text);
        output->assign(text);
        const stl::string& translated = g_gameLocalization->TranslateNoteText(*output, "");
        *output = translated;
    }
    return pending != 0;
}

// Compiler gap: not proven equal to the original (different: 37 of 98 trials agree. First difference: call #1 to 005f92d0: stack argument 2 is 0x10018000 in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
bool CommandDefinition::ExecuteItemActivationScript(CVXScriptObj* target, unsigned char mode)
{
    unsigned char accepted = 1;
    if (!activationScript)
    {
        return true;
    }

    {
        ScopedScriptResultHandle resultHandle(&accepted);
        const ScriptObjectArgument resultArgument = {resultHandle.handle, 0};
        const ScriptObjectArgument targetArgument = {target->Handle, 0};
        ScriptInterpreter interpreter(activationScript, resultArgument, targetArgument,
            static_cast<unsigned int>(mode), 1);
        interpreter.Execute(kScriptInstructionLimit, nullptr, 0);
    }
    return accepted != 0;
}

stl::string* CommandDefinition::GetName()
{
    return &name;
}

unsigned char CommandDefinition::CompareNameToRepair()
{
    return strcmp(actionName.c_str(), kRepairCommandName) == 0;
}

bool ComparePendingCommandRegistrations(const CommandRegistrationData* left, const CommandRegistrationData* right)
{
    if (left->id != right->id)
    {
        return left->id < right->id;
    }
    if ((left->flag == 0) != (right->flag == 0))
    {
        return left->flag == 0;
    }
    return CompareStrings(reinterpret_cast<const unsigned char*>(left->text.c_str()),
        reinterpret_cast<const unsigned char*>(right->text.c_str())) < 0;
}

bool CompareCommandRegistrationKeys(const CommandRegistrationKey* left, const CommandRegistrationKey* right)
{
    const bool leftFlagged = left->flag != 0;
    const bool rightFlagged = right->flag != 0;
    if (leftFlagged != rightFlagged)
    {
        return !leftFlagged;
    }
    return left->key < right->key;
}

void CreateCommandRegistry(const char* directory)
{
    g_commandCatalog = new CCmdRegistry;
    g_commandCatalog->RegisterBuiltinCommands(directory);
}

void DestroyCommandRegistry()
{
    if (!g_commandCatalog)
    {
        return;
    }
    delete g_commandCatalog;
    g_commandCatalog = nullptr;
}

unsigned int CCmdRegistry::FindRegistryPayload(const void* query)
{
    const CVXCmdBase* command = static_cast<const CVXCmdBase*>(query);
    return commandFlags.find(command->commandTypeId)->second;
}

CCmdRegistry::CCmdRegistry()
    : classCommandLists(stl::less<stl::string>()),
      registrationTrees(decltype(registrationTrees)::key_compare()),
      pendingRegistrations(stl::less<CommandRegistrationNameKey>()),
      checksumFactor(0), checksumTerm(0), checksum(0),
      commandFactories(stl::less<unsigned int>()),
      commandTypes(stl::less<const char*>()),
      commandFlags(stl::less<unsigned int>())
{
}

CCmdRegistry::~CCmdRegistry()
{
    for (stl::vector<CommandDefinition*>::iterator command = commands.begin(); command != commands.end(); ++command)
    {
        delete *command;
    }
}

CommandDefinition::~CommandDefinition()
{
    if (buttonImage)
    {
        ReleaseSharedBitmap(buttonImage);
    }
    if (queueIcon)
    {
        ReleaseSharedBitmap(queueIcon);
    }
    ReleaseCommandScript(usesSelectionScript);
    ReleaseCommandScript(targetlessSubmissionEnabled);
    ReleaseCommandScript(activationScript);
}

CVXCmdBase* AllocateFlaggedRecordWithTrailingStorage()
{
    CObject* command = new CVXCmdUI;
    return static_cast<CVXCmdBase*>(command);
}

CVXCmdBase* AllocateFlaggedRecord()
{
    CObject* command = new CVXCmdDefault;
    return static_cast<CVXCmdBase*>(command);
}

CVXCmdBase* AllocateRecordWithInvalidTrailingWord()
{
    return new CVXCmdCancelCmd;
}

CVXCmdBase* AllocateRecordWithInvalidIndex()
{
    return new CVXCmdSetSpeed;
}

CVXCmdBase* CreateMinimalCommandInstance()
{
    return new CVXCmdSelFilter;
}

CVXCmdBase* CreateZeroedPayloadCommandInstance()
{
    return new CVXCmdSelAdd;
}

CVXCmdBase* CreateAlternateZeroedPayloadCommandInstance()
{
    return new CVXCmdSelRemove;
}

CVXCmdBase* CreateShortTailCommandInstance()
{
    return new CVXCmdSelShortcut;
}

CVXCmdBase* CreateAlternateShortTailCommandInstance()
{
    return new CVXCmdSelSetNum;
}

CVXCmdBase* CreateClearedPayloadCommandWithInvalidEndpoints()
{
    CObject* command = new CVXCmdUseItem;
    return static_cast<CVXCmdBase*>(command);
}

CVXCmdBase* CreateCommandWithInvalidShortTriplet()
{
    return new CVXCmdGiveItem;
}

CVXCmdBase* CreateAlternateMinimalCommandInstance()
{
    return new CVXCmdToggleFog;
}

CVXCmdBase* CreateWordTailCommandInstance()
{
    return new CVXCmdSetFog;
}

CVXCmdBase* CreateCommandWithTrailingEmptyString()
{
    return new CVXCmdSummonObject;
}

CVXCmdBase* CreateCommandWithImmediateEmptyString()
{
    return new CVXCmdMessage;
}

CVXCmdBase* CreateClearedPayloadCommandWithUntouchedTail()
{
    CObject* command = new CVXCmdUIMultiple;
    return static_cast<CVXCmdBase*>(command);
}

CVXCmdBase* CreateEmptyStringCommandWithUntouchedTail()
{
    return new CVXChatMessage;
}

CVXCmdBase* CreateCommandWithInvalidWordPair()
{
    return new CVXDiplomacyChange;
}

CVXCmdBase* CreateAdditionalMinimalCommandInstance()
{
    return new CVXCmdPlayerSurrender;
}

CVXCmdBase* CreateCommandWithClearedTrailingWord()
{
    return new CVXNetworkSplit;
}

const char* CCmdRegistry::RegisterBuiltinCommands(const char* directory)
{
    const BuiltinCommand builtinCommands[] = {
        {kCommandUI, g_cmdUIClassName, AllocateFlaggedRecordWithTrailingStorage, 1},
        {kCommandDefault, kCmdDefaultRuntimeName, AllocateFlaggedRecord, 1},
        {kCommandCancel, g_cvxCmdCancelCmdClassName, AllocateRecordWithInvalidTrailingWord, 1},
        {kCommandSetSpeed, kSetSpeedCommandClassName, AllocateRecordWithInvalidIndex, 0},
        {kCommandSelectionFilter, kSelectionFilterCommandClassName, CreateMinimalCommandInstance, 1},
        {kCommandSelectionAdd, kSelectionAddCommandClassName, CreateZeroedPayloadCommandInstance, 1},
        {kCommandSelectionRemove, g_classNameCVXCmdSelRemove, CreateAlternateZeroedPayloadCommandInstance, 1},
        {kCommandSelectionShortcut, g_classNameCVXCmdSelShortcut, CreateShortTailCommandInstance, 1},
        {kCommandSelectionSetNumber, g_classNameCVXCmdSelSetNum, CreateAlternateShortTailCommandInstance, 1},
        {kCommandUseItem, g_classNameCVXCmdUseItem, CreateClearedPayloadCommandWithInvalidEndpoints, 1},
        {kCommandGiveItem, g_cvxCmdGiveItemClassName, CreateCommandWithInvalidShortTriplet, 1},
        {kCommandToggleFog, g_cvxCmdToggleFogClassName, CreateAlternateMinimalCommandInstance, 0},
        {kCommandSummonObject, g_cvxCmdSummonObjectClassName, CreateCommandWithTrailingEmptyString, 1},
        {kCommandMessage, g_cvxCmdMessageClassName, CreateCommandWithImmediateEmptyString, 1},
        {kCommandUIMultiple, g_cvxCmdUIMultipleClassName, CreateClearedPayloadCommandWithUntouchedTail, 1},
        {kCommandChatMessage, g_cvxChatMessageClassName, CreateEmptyStringCommandWithUntouchedTail, 1},
        {kCommandDiplomacyChange, g_diplomacyChangeClassName, CreateCommandWithInvalidWordPair, 1},
        {kCommandPlayerWantsToQuit, g_playerWantsToQuitClassName, CreatePlayerWantsToQuit, 1},
        {kCommandPlayerSurrender, kPlayerSurrenderCommandClassName, CreateAdditionalMinimalCommandInstance, 1},
        {kCommandNetworkSplit, g_networkSplitClassName, CreateCommandWithClearedTrailingWord, 1},
        {kCommandSetFog, g_cvxCmdSetFogClassName, CreateWordTailCommandInstance, 0},
    };
    for (const BuiltinCommand& command : builtinCommands)
    {
        commandFlags[command.type] = command.flags;
        commandFactories[command.type] = command.factory;
        commandTypes[command.className] = command.type;
    }

    {
        DirectoryEnumerator files(directory, "*.xml", 0, kCommandDirectoryDepth);
        ParseCommandFiles(files, this);

        checksum = SumActionNameChecksums(commands);
        checksum ^= ~(checksumTerm * checksumFactor) ^ (checksumTerm + checksumFactor);
    }

    if (ParseCommandScriptSignatures())
        return nullptr;
    LogCommandError("Can't parse script description in RegisterCmds.");
    return g_variantSelectionError;
}

void CCmdRegistry::AssignCommandType(CVXCmdBase* command)
{
    if (!command)
    {
        return;
    }

    const char* className = command->GetClassName();
    command->commandTypeId = commandTypes.find(className)->second;
}

void CCmdRegistry::ReloadButtonImages(stl::string prefix)
{
    for (CommandDefinition* command : commands)
    {
        ReleaseSharedBitmap(command->buttonImage);
        command->buttonImage = 0;
        if (command->buttonImageName == "")
        {
            continue;
        }
        {
            stl::string filename = prefix + command->buttonImageName;
            command->buttonImage = AcquireSharedBitmap(filename.c_str(), 0);
        }
        if (!command->buttonImage && GetLoggerInline()->reportInvalidThread)
        {
            LogFormatted(GetLoggerInline(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLoggerInline(), "Cannot load button '%s'",
                command->buttonImageName.c_str());
        }
    }
}

// Compiler gap: not proven equal to the original (different: 196 of 200 trials agree. First difference: memory at 0x1002a610: original leaves 0x1002a500, rebuilt leaves 0x0002a500). The game runs the original machine code for this function.
const char* CCmdRegistry::ParseTag(unsigned int unused, void* node)
{
    const XmlElement* tag = static_cast<const XmlElement*>(node);
    if (EqualsIgnoreCase(tag->name, "commands"))
    {
        return 0;
    }

    if (EqualsIgnoreCase(tag->name, "cmd"))
    {
        if (EqualsIgnoreCase(tag->previous->name, "commands"))
        {
            g_commandBeingParsed = new CommandDefinition;
        }
        if (!g_commandBeingParsed)
        {
            LogDefinitionError("'cmd' tag should appear ONLY inside 'commands' tag");
            return 0;
        }
        ParseAndRegisterCommand(tag, *this);
        return 0;
    }

    if (EqualsIgnoreCase(tag->name, "cmdtext"))
    {
        if (IsInsideParsedCommand(tag))
        {
            ParseTargetText(tag, g_commandBeingParsed);
        }
        return 0;
    }

    if (EqualsIgnoreCase(tag->name, "src"))
    {
        if (!IsInsideParsedCommand(tag))
        {
            return 0;
        }
        stl::string unitClass;
        stl::string sticky = "no";
        for (unsigned int index = 0; index < tag->attributeCount;)
        {
            const unsigned int previousIndex = index;
            ReadNamedTranslatedCommandText(tag, index, "obj", unitClass);
            ReadNamedTranslatedCommandText(tag, index, "sticky", sticky);
            if (index == previousIndex)
            {
                ++index;
            }
        }
        const char* stickyText = GetTranslatedStringData(sticky);
        const bool isSticky = CompareStringsIgnoreAsciiCase(
            reinterpret_cast<const unsigned char*>(stickyText),
            reinterpret_cast<const unsigned char*>("no")) != 0;
        const unsigned char mode = isSticky ? CommandSourceSticky : CommandSourceNormal;
        classCommandLists[unitClass][g_commandBeingParsed->index].mode = mode;
        return 0;
    }

    if (EqualsIgnoreCase(tag->name, "nsrc"))
    {
        if (!IsInsideParsedCommand(tag))
        {
            return 0;
        }
        stl::string unitClass;
        for (unsigned int index = 0; index < tag->attributeCount; ++index)
        {
            const XmlAttribute& attribute = tag->attributes[index];
            if (EqualsIgnoreCase(attribute.name, "obj"))
            {
                ReadTranslatedCommandAttribute(unitClass, attribute);
            }
        }
        classCommandLists[unitClass][g_commandBeingParsed->index].mode = CommandSourceExcluded;
        return 0;
    }

    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Unrecognized tag in commands file: <%s>", tag->name);
    }
    return 0;
}

int CCmdRegistry::GetCommandIndex(const char* name)
{
    int index = 0;
    for (CommandDefinition* command : commands)
    {
        if (command->name == name)
            return index;
        ++index;
    }
    return -1;
}

CommandDefinition* CCmdRegistry::FindCommandByName(const char* name)
{
    int index = GetCommandIndex(name);
    return index == -1 ? nullptr : commands[index];
}

CommandDefinition* CCmdRegistry::GetCommandByIndex(int index)
{
    if (index < 0 || index >= static_cast<int>(checksumTerm))
        return nullptr;
    return commands[index];
}

CVXCmdBase* CCmdRegistry::CreateCommand(unsigned int typeId)
{
    auto factory = commandFactories.find(typeId);
    if (factory == commandFactories.end())
        return nullptr;
    CVXCmdBase* command = factory->second.create();
    command->commandTypeId = typeId;
    return command;
}

int CCmdRegistry::Resolve(void* commandMap)
{
    auto& classes = *static_cast<stl::map<stl::string, ScriptClassDefinition*>*>(commandMap);
    int total = 0;
    for (auto command = commands.begin(); command != commands.end(); ++command)
    {
        total += (*command)->ResolveCommandTexts(&classes);
    }

    for (const auto& classCommands : classCommandLists)
    {
        stl::string className(classCommands.first.c_str());
        auto found = classes.find(className);
        if (found == classes.end() || !found->second)
        {
            continue;
        }

        ScriptClassDefinition* definition = found->second;
        auto sources = classCommands.second;
        for (const auto& source : sources)
        {
            switch (source.second.mode)
            {
            case COMMAND_SOURCE_NORMAL:
                definition->InsertUniquePrimaryResolveEntry(source.first);
                break;
            case COMMAND_SOURCE_STICKY:
                definition->InsertUniqueSecondaryResolveEntry(source.first);
                break;
            case COMMAND_SOURCE_EXCLUDED:
                definition->InsertUniqueTertiaryResolveEntry(source.first);
                break;
            default:
                LogDefinitionErrorWithSubject("CCmdRegistry::Resolve::Invalid BYTE in TUCmdListInfo");
                break;
            }
        }
    }

    classes.clear();
    ResolvePendingRegistrations(static_cast<stl::map<stl::string, unsigned int>*>(commandMap));
    return total;
}

CommandMatch CCmdRegistry::FindAvailableCommand(CVXScriptObj* actor, CVXScriptObj* target, Point32* point,
    unsigned int* option)
{
    ScriptClassDefinition* actorClass = actor->GetSelectionClass();
    stl::vector<CommandDefinition*> evaluatedObjectCommands;
    stl::vector<CommandDefinition*> evaluatedPointCommands;
    stl::vector<CommandDefinition*> evaluatedUntargetedCommands;
    const unsigned char optionPresent = *option != 0;

    do
    {
        auto actorEntry = registrationTrees.find(stl::make_pair(actorClass, optionPresent));
        if (actorEntry != registrationTrees.end())
        {
            const auto& targetEntries = actorEntry->second;
            if (target)
            {
                for (ScriptClassDefinition* targetClass = target->GetSelectionClass(); targetClass;
                    targetClass = targetClass->parent)
                {
                    auto targetEntry = targetEntries.find(targetClass);
                    if (targetEntry == targetEntries.end())
                    {
                        continue;
                    }
                    for (CommandDefinition* command : targetEntry->second)
                    {
                        if (ShouldEvaluateCommand(command, actor, evaluatedObjectCommands) &&
                            actorClass->CheckObjectCommandAvailability(command->actionName.c_str(), actor, target) == 0)
                        {
                            ClearCommandTextOverrides();
                            return {static_cast<unsigned int>(CommandAvailabilityKind::Object), actorClass,
                                targetClass, command};
                        }
                        if (stl::find(evaluatedObjectCommands.begin(), evaluatedObjectCommands.end(), command) ==
                            evaluatedObjectCommands.end())
                        {
                            evaluatedObjectCommands.push_back(command);
                        }
                    }
                }
            }

            auto pointEntry = targetEntries.find(nullptr);
            if (pointEntry != targetEntries.end())
            {
                for (CommandDefinition* command : pointEntry->second)
                {
                    if (ShouldEvaluateCommand(command, actor, evaluatedPointCommands) &&
                        actorClass->CheckPointCommandAvailability(command->actionName.c_str(), actor, point) == 0)
                    {
                        ClearCommandTextOverrides();
                        return {static_cast<unsigned int>(CommandAvailabilityKind::Point), actorClass, nullptr, command};
                    }
                    if (stl::find(evaluatedPointCommands.begin(), evaluatedPointCommands.end(), command) ==
                        evaluatedPointCommands.end())
                    {
                        evaluatedPointCommands.push_back(command);
                    }
                }
            }

            auto untargetedEntry = targetEntries.find(nullptr);
            if (untargetedEntry != targetEntries.end())
            {
                for (CommandDefinition* command : untargetedEntry->second)
                {
                    if (ShouldEvaluateCommand(command, actor, evaluatedUntargetedCommands) &&
                        actorClass->CheckCommandAvailability(command->actionName.c_str(), actor) == 0)
                    {
                        ClearCommandTextOverrides();
                        return {static_cast<unsigned int>(CommandAvailabilityKind::Untargeted), actorClass, nullptr,
                            command};
                    }
                    if (stl::find(evaluatedUntargetedCommands.begin(), evaluatedUntargetedCommands.end(), command) ==
                        evaluatedUntargetedCommands.end())
                    {
                        evaluatedUntargetedCommands.push_back(command);
                    }
                }
            }
            ClearCommandTextOverrides();
        }

        if (actorClass->entityOptionEnabled)
        {
            break;
        }
        actorClass = actorClass->parent;
    } while (actorClass);

    return {0, nullptr, nullptr, nullptr};
}

void CCmdRegistry::AddPendingRegistration(unsigned int id, const char* name, unsigned int value, unsigned char flag)
{
    CommandRegistrationNameKey key;
    key.id = id;
    key.flag = 0;
    key.text = name;
    key.flag = flag;

    auto position = pendingRegistrations.lower_bound(key);
    if (position == pendingRegistrations.end() || ComparePendingCommandRegistrations(&key, &position->first))
    {
        stl::vector<unsigned int> values;
        CommandRegistrationData entry(&key, &values);
        position = pendingRegistrations.insert(position, stl::make_pair(key, entry.values));
    }
    position->second.push_back(value);
}

// Compiler gap: not proven equal to the original (different: 100 of 101 trials agree. First difference: call #0: original calls 00568730, rebuilt calls 0070aa80). The game runs the original machine code for this function.
void CCmdRegistry::ResolvePendingRegistrations(stl::map<stl::string, unsigned int>* nameLookup)
{
    for (const auto& pending : pendingRegistrations)
    {
        const CommandRegistrationNameKey& source = pending.first;
        stl::string name(source.text);
        auto found = nameLookup->find(stl::string(name.c_str()));
        unsigned int mappedValue = found == nameLookup->end() ? 0 : found->second;
        for (unsigned int value : pending.second)
        {
            auto key = stl::make_pair(GetRegistrationPointer<ScriptClassDefinition>(source.id), source.flag);
            auto position = registrationTrees.lower_bound(key);
            if (position == registrationTrees.end() || RegistrationTreeKeyPrecedes(source, position->first))
            {
                PendingRegistrationPrefix prefix;
                prefix.id = source.id;
                prefix.flag = source.flag;
                stl::map<unsigned int, stl::vector<unsigned int>> values;
                PendingRegistrationTree entry(&prefix, &values);
                stl::map<ScriptClassDefinition*, stl::vector<CommandDefinition*>> commandsByTarget;
                for (const auto& target : entry.values)
                {
                    auto& definitions = commandsByTarget[GetRegistrationPointer<ScriptClassDefinition>(target.first)];
                    for (unsigned int commandId : target.second)
                    {
                        definitions.push_back(GetRegistrationPointer<CommandDefinition>(commandId));
                    }
                }
                position = registrationTrees.insert(position, stl::make_pair(key, commandsByTarget));
            }
            position->second[GetRegistrationPointer<ScriptClassDefinition>(mappedValue)].push_back(
                GetRegistrationPointer<CommandDefinition>(value));
        }
    }
    pendingRegistrations.clear();
}

const char* CCmdRegistry::TransferIndexedObject(CVXPersistStream* stream, CVXCmdBase** object)
{
    if (!stream->loading)
    {
        unsigned char index = static_cast<unsigned char>((*object)->commandTypeId);
        stream->SerializeUChar(&index, "idx");
        (*object)->Serialize(stream);
        return nullptr;
    }
    unsigned char index;
    stream->SerializeUChar(&index, "idx");
    *object = CreateCommand(index);
    if (!*object)
    {
        return g_variantSelectionError;
    }
    (*object)->Serialize(stream);
    return nullptr;
}

StringPairRecord::StringPairRecord(const stl::string* sourceText, const stl::pair<const char*, const char*>* strings)
    : text(*sourceText), firstText(nullptr), secondText(nullptr)
{
    const char* first = strings->first;
    const char* second = strings->second;
    firstText = CopyOwnedText(first);
    secondText = CopyOwnedText(second);
}

// Compiler gap: not proven equal to the original (different: 69 of 70 trials agree. First difference: memory at 0x10: original leaves 0x00010000, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
PendingRegistrationTree::PendingRegistrationTree(
    const PendingRegistrationPrefix* prefix, const stl::map<unsigned int, stl::vector<unsigned int>>* source)
    : id(prefix->id), flag(prefix->flag), values(*source)
{
}

// Compiler gap: not proven equal to the original (different: 57 of 58 trials agree. First difference: memory at 0x20: original leaves 0x00c17b10, rebuilt leaves 0x00c17810). The game runs the original machine code for this function.
CommandRegistrationData::CommandRegistrationData(
    CommandRegistrationNameKey* source, stl::vector<unsigned int>* registrationValues)
    : text(source->text.data(), source->text.size())
{
    id = source->id;
    flag = source->flag;
    values.resize(registrationValues->size());
    stl::copy_backward(registrationValues->begin(), registrationValues->end(), values.end());
}

// Compiler gap: not proven equal to the original (different: 81 of 115 trials agree. First difference: original: return ; rebuilt: fault access to 0x1000 (after 0 calls)). The game runs the original machine code for this function.
UintVectorRecord::UintVectorRecord(const UintVectorRecord& source)
    : value(source.value), values(source.values)
{
}

void CopyConstructOwnedStringPairRecord(OwnedStringPairRecord* destination, const OwnedStringPairRecord* source)
{
    if (destination)
    {
        new (destination) OwnedStringPairRecord(*source);
    }
}

// Compiler gap: not proven equal to the original (different: 263 of 265 trials agree. First difference: memory at 0x8: original leaves 0x00040000, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
void CopyConstructUintTreeRecord(PendingRegistrationTree* destination, const PendingRegistrationTree* source)
{
    if (!destination)
    {
        return;
    }

    new (destination) PendingRegistrationTree(*source);
}

// Compiler gap: not proven equal to the original (different: 66 of 68 trials agree. First difference: original: return ; rebuilt: still running (a loop the original does not have, such as clearing a buffer it l). The game runs the original machine code for this function.
void CopyConstructStringVectorRecord(CommandRegistrationData* destination, const CommandRegistrationData* source)
{
    if (!destination)
    {
        return;
    }

    new (&destination->text) stl::string(source->text.c_str(), source->text.size());
    destination->id = source->id;
    destination->flag = source->flag;

    const unsigned int valueCount = source->values.size();
    new (&destination->values) stl::vector<unsigned int>;
    destination->values.reserve(valueCount);
    destination->values.insert(destination->values.end(), source->values.begin(), source->values.end());
}

OwnedTextRecord::OwnedTextRecord(const OwnedTextRecord& source)
    : text(source.text), firstText(nullptr), secondText(nullptr)
{
    const char* first = source.firstText;
    const char* second = source.secondText;
    firstText = CopyOwnedText(first);
    secondText = CopyOwnedText(second);
}

int CCmdRegistry::GetCommandCount()
{
    return checksum;
}
