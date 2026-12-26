#pragma once
#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/set.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Strings.h"
#include "engine/ScriptInterpreter.h"
#include "game/CommandSubmission.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"

class CVXCmdBase;
class CVXPersistStream;
class CVXScriptObj;
class CommandCatalog;
class CommandDefinition;
struct CommandFactory;
struct CommandMatch;
class CommandRegistrationData;
struct CommandRegistrationKey;
struct CommandRegistrationNameKey;
struct CommandSignatureSlot;
struct CommandSource;
struct OwnedStringPairRecord;
struct PendingRegistrationPrefix;
struct PendingRegistrationTree;
class Point32;
struct RegistrationTreeKeyLess;
struct ScriptBytecodeHeader;
class ScriptClassDefinition;
class ScriptObjectList;
class SharedBitmap;
class StringPairRecord;

#pragma pack(push, 2)
// Standard string followed by two independently allocated nullable C strings.
class StringPairRecord
{
public:
    StringPairRecord(const stl::string* text, const stl::pair<const char*, const char*>* strings);
    StringPairRecord(const StringPairRecord& other)
        : text(other.text), firstText(Duplicate(other.firstText)), secondText(Duplicate(other.secondText))
    {
    }
    bool operator<(const StringPairRecord& other) const
    {
        return text < other.text;
    }
    static char* Duplicate(const char* source)
    {
        return source ? CopyString(new char[StringLength(source) + 1], source) : 0;
    }
    inline ~StringPairRecord()
    {
        delete[] firstText;
        delete[] secondText;
    }

    stl::string text;
    char* firstText;
    char* secondText;
};

// One command as the definition files describe it: name, script, button images and conditions.
class CommandDefinition
{
public:
    int ResolveCommandTexts(stl::map<stl::string, ScriptClassDefinition*>* classes);
    void CopyControlText(stl::string* destination);
    bool ReadLocalizedCommandText(unsigned int playerIndex, stl::string* output);
    bool ReadLocalizedScriptText(ScriptObjectList* selection, stl::string* output);
    bool ExecuteItemActivationScript(CVXScriptObj* target, unsigned char mode);
    stl::string* GetName();
    unsigned char CompareNameToRepair();
    ~CommandDefinition();
    stl::string* GetActionNameText()
    {
        return &actionName;
    }
    CommandDefinition()
        : immediateSubmissionEnabled(0), usesSelectionScript(0), targetlessSubmissionEnabled(0), usesPlayerConditions(0),
          activationScript(0), buttonImage(0), queueIconColorKeyEnabled(0), multipleTrainingEnabled(0),
          interruptsCurrentCommand(false), executeImmediately(false), priority(17), adjustDestination(false), index(-1),
          goldCost(0), foodCost(0), populationCost(0), option(0)
    {
        availabilityKey[0] = 0;
        availabilityKey[1] = 0;
    }

    char availabilityKey[2];
    stl::string buttonImageName;
    stl::string name;
    stl::string actionName;
    stl::string requirements;
    stl::string objectClassName;
    short controlKeyMode;
    stl::string controlText;
    stl::string targetPromptKey;
    stl::string helpKey;
    stl::string additionalControlText;
    stl::string additionalTargetText;
    int immediateSubmissionEnabled;
    stl::string additionalHelpText;
    stl::string additionalActionText;
    const ScriptBytecodeHeader* usesSelectionScript;
    const ScriptBytecodeHeader* targetlessSubmissionEnabled;
    const ScriptBytecodeHeader* usesPlayerConditions;
    const ScriptBytecodeHeader* activationScript;
    SharedBitmap* buttonImage;
    SharedBitmap* queueIcon;
    stl::string cursorName;
    stl::map<ScriptClassDefinition*, stl::pair<const char*, const char*>> targetHints;
    stl::set<StringPairRecord> textMappings;
    unsigned char queueIconColorKeyEnabled;
    unsigned char multipleTrainingEnabled;
    bool interruptsCurrentCommand;
    bool executeImmediately;
    int priority;
    stl::string hotkeys;
    bool adjustDestination;
    int index;
    int goldCost;
    int foodCost;
    int populationCost;
    unsigned int option;
};

// A command catalog match with its catalog values, target class, and command definition.
struct CommandMatch
{

    unsigned int catalogValue;
    ScriptClassDefinition* catalogOption;
    ScriptClassDefinition* targetClass;
    CommandDefinition* command;
};

// Interface to all commands of the game, by name, index and type.
class CommandCatalog
{
public:
    virtual ~CommandCatalog()
    {
    }
    virtual int GetCommandCount() = 0;
    virtual CVXCmdBase* CreateCommand(unsigned int typeId) = 0;
    virtual int GetCommandIndex(const char* name) = 0;
    virtual CommandDefinition* GetCommandByIndex(int index) = 0;
    virtual CommandDefinition* FindCommandByName(const char* name) = 0;
    virtual CommandMatch FindAvailableCommand(CVXScriptObj* actor, CVXScriptObj* target, Point32* point, unsigned int* option) = 0;
    virtual void AddPendingRegistration(unsigned int id, const char* name, unsigned int value, unsigned char flag) = 0;
    virtual const char* RegisterBuiltinCommands(const char* directory) = 0;
    virtual int Resolve(void* commandMap) = 0;
    virtual void AssignCommandType(CVXCmdBase* command) = 0;
    virtual const char* TransferIndexedObject(CVXPersistStream* stream, CVXCmdBase** object) = 0;
    virtual void ReloadButtonImages(stl::string prefix) = 0;
    virtual unsigned int FindRegistryPayload(const void* query) = 0;
    void* FindAvailableCommand(void* output, void* actor, void* target, unsigned int point, int* option)
    {
        *static_cast<CommandMatch*>(output) = FindAvailableCommand(static_cast<CVXScriptObj*>(actor),
            static_cast<CVXScriptObj*>(target), reinterpret_cast<Point32*>(point),
            reinterpret_cast<unsigned int*>(option));
        return output;
    }
    template<class Match = CommandMatch>
    void* FindAvailableCommand(void* output, void* actor, void* target, unsigned int point, int* option)
    {
        *static_cast<Match*>(output) = FindAvailableCommand(static_cast<CVXScriptObj*>(actor),
            static_cast<CVXScriptObj*>(target), reinterpret_cast<Point32*>(point),
            reinterpret_cast<unsigned int*>(option));
        return output;
    }
};

#pragma pack(push, 1)
// How a unit class offers one command: normally, sticky or not at all.
struct CommandSource
{
    CommandSource() = default;
    CommandSource(const CommandSource& source) : mode(source.mode)
    {
    }

    unsigned char mode;
};
#pragma pack(pop)

// The identifier, unresolved name and flag that identify a pending registration.
struct CommandRegistrationNameKey
{
    CommandRegistrationNameKey(unsigned int registrationId, const char* name, unsigned char registrationFlag)
        : id(registrationId), text(name), flag(registrationFlag)
    {
    }
    CommandRegistrationNameKey(const CommandRegistrationNameKey& source) : text(source.text)
    {
        id = source.id;
        flag = source.flag;
    }
    bool operator<(const CommandRegistrationNameKey& other) const
    {
        if (id != other.id)
        {
            return id < other.id;
        }
        if (text != other.text)
        {
            return text < other.text;
        }
        return flag < other.flag;
    }
    CommandRegistrationNameKey() : text(kEmptyTextLiteral)
    {
    }

    unsigned int id;
    stl::string text;
    unsigned char flag;
};

// A pointer to a function that creates a command.
struct CommandFactory
{
    CommandFactory() : create(0)
    {
    }
    CommandFactory(CVXCmdBase* (*factory)()) : create(factory)
    {
    }

    CVXCmdBase* (*create)();
};

#pragma pack(push, 1)
// Orders registration-tree keys the way CompareCommandRegistrationKeys does: unflagged keys first, then by class.
struct RegistrationTreeKeyLess
{
    bool operator()(const stl::pair<ScriptClassDefinition*, unsigned char>& left, const stl::pair<ScriptClassDefinition*, unsigned char>& right) const
    {
        const bool leftFlagged = left.second != 0;
        const bool rightFlagged = right.second != 0;
        if (leftFlagged != rightFlagged)
        {
            return rightFlagged;
        }
        return left.first < right.first;
    }
};
#pragma pack(pop)

// All commands of the game, read from the command definition files.
class CCmdRegistry : virtual public CommandCatalog, virtual public XmlTagHandler
{
public:
    virtual unsigned int FindRegistryPayload(const void* query);
    CCmdRegistry();
    ~CCmdRegistry();
    virtual const char* RegisterBuiltinCommands(const char* directory);
    virtual void AssignCommandType(CVXCmdBase* command);
    virtual void ReloadButtonImages(stl::string prefix);
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual int GetCommandIndex(const char* name);
    virtual CommandDefinition* FindCommandByName(const char* name);
    virtual CommandDefinition* GetCommandByIndex(int index);
    virtual CVXCmdBase* CreateCommand(unsigned int typeId);
    virtual int Resolve(void* commandMap);
    virtual CommandMatch FindAvailableCommand(CVXScriptObj* actor, CVXScriptObj* target, Point32* point, unsigned int* option);
    virtual void AddPendingRegistration(unsigned int id, const char* name, unsigned int value, unsigned char flag);
    void ResolvePendingRegistrations(stl::map<stl::string, unsigned int>* nameLookup);
    virtual const char* TransferIndexedObject(CVXPersistStream* stream, CVXCmdBase** object);
    virtual int GetCommandCount();

    stl::map<stl::string, stl::map<unsigned int, CommandSource>> classCommandLists;
    stl::map<stl::pair<ScriptClassDefinition*, unsigned char>, stl::map<ScriptClassDefinition*, stl::vector<CommandDefinition*>>, RegistrationTreeKeyLess> registrationTrees;
    stl::map<CommandRegistrationNameKey, stl::vector<unsigned int>> pendingRegistrations;
    unsigned int checksumFactor;
    unsigned int checksumTerm;
    unsigned int checksum;
    stl::map<unsigned int, CommandFactory> commandFactories;
    stl::map<const char*, unsigned int> commandTypes;
    stl::map<unsigned int, unsigned int> commandFlags;
    stl::vector<CommandDefinition*> commands;
};

// Registration record containing a scalar, string, flag, and unsigned-integer vector.
class CommandRegistrationData
{
public:
    CommandRegistrationData(CommandRegistrationNameKey* source, stl::vector<unsigned int>* values);
    CommandRegistrationData(const CommandRegistrationData& source) : key(source.key), values(source.values)
    {
    }
    CommandRegistrationData(unsigned int registrationId, const char* name, unsigned char registrationFlag) : key(registrationId, name, registrationFlag) {}
    ~CommandRegistrationData()
    {
    }
    unsigned char CopyIdAndReadFlag(const CommandRegistrationData& source)
    {
        key.id = source.key.id;
        return source.key.flag;
    }

    CommandRegistrationNameKey key;
    stl::vector<unsigned int> values;
};

// Record with an initialized leading word and forty-four unexamined bytes.
struct EntryMarkerRecord
{

    unsigned short marker;
    int isOut;
    char name[40];
};

// Twelve-byte standard string followed by two independently owned nullable C strings.
class OwnedTextRecord
{
public:
    OwnedTextRecord(const OwnedTextRecord& source);

    stl::string text;
    char* firstText;
    char* secondText;
};

// Unsigned integer followed by an owned vector of unsigned integers.
class UintVectorRecord
{
public:
    UintVectorRecord(const UintVectorRecord& source);

    unsigned int value;
    stl::vector<unsigned int> values;
};

// One signature slot with an initialization header and preserved payload.
struct CommandSignatureSlot
{

    unsigned short header;
    unsigned char payload[44];
};

// An identifier and two independently owned nullable text strings.
struct OwnedStringPairRecord
{
    OwnedStringPairRecord(const OwnedStringPairRecord& source)
        : id(source.id), firstText(nullptr), secondText(nullptr)
    {
        const char* first = source.firstText;
        const char* second = source.secondText;
        if (first)
        {
            firstText = new char[static_cast<unsigned int>(StringLength(first)) + 1];
            CopyString(firstText, first);
        }
        if (second)
        {
            secondText = new char[static_cast<unsigned int>(StringLength(second)) + 1];
            CopyString(secondText, second);
        }
    }

    unsigned int id;
    char* firstText;
    char* secondText;
};

// An identifier and a registration flag.
struct PendingRegistrationPrefix
{

    unsigned int id;
    unsigned char flag;
};

// A registration identifier and flag followed by an unsigned value lookup.
struct PendingRegistrationTree
{
    PendingRegistrationTree(const PendingRegistrationPrefix* prefix, const stl::map<unsigned int, stl::vector<unsigned int>>* source);
    PendingRegistrationTree(const PendingRegistrationTree& source)
        : id(source.id), flag(source.flag), values(source.values)
    {
    }
    PendingRegistrationTree(unsigned int registrationId, unsigned char registrationFlag) : id(registrationId), flag(registrationFlag) {}

    unsigned int id;
    unsigned char flag;
    stl::map<unsigned int, stl::vector<unsigned int>> values;
};

// A numeric registration key with a flag controlling resolution order.
struct CommandRegistrationKey
{

    unsigned int key;
    unsigned char flag;
};

// Signature headers, a storage control word, and sixteen parameter slots.
struct ScriptSignatureStorage
{

    unsigned short header;
    unsigned short invalidWord;
    unsigned int storageWord;
    CommandSignatureSlot slots[16];
};
#pragma pack(pop)

void InitializeVoidObjectPairSignature();
void InitializeBoolObjectPairSignature();
void InitializeVoidObjectPointSignature();
void InitializeBoolObjectPointSignature();
void InitializeVoidObjectSignature();
void InitializeBoolObjectSignature();
void InitializeVoidObjectCancellationSignature();
void InitializeOnKillSignatureStorage();
void InitializeOnEnterSignatureStorage();
void InitializeOnDieSignatureStorage();
void InitializeObjectCanceledSignatureStorage();
void InitializeCommandParameterOverride();
void DestroyCommandParameterOverride();
void InitializeRolloverTextOverride();
void DestroyRolloverTextOverride();
bool ComparePendingCommandRegistrations(const CommandRegistrationNameKey* left, const CommandRegistrationNameKey* right);
bool CompareCommandRegistrationKeys(const CommandRegistrationKey* left, const CommandRegistrationKey* right);
void CreateCommandRegistry(const char* directory);
void DestroyCommandRegistry();
CVXCmdBase* AllocateFlaggedRecordWithTrailingStorage();
CVXCmdBase* AllocateFlaggedRecord();
CVXCmdBase* AllocateRecordWithInvalidTrailingWord();
CVXCmdBase* AllocateRecordWithInvalidIndex();
CVXCmdBase* CreateMinimalCommandInstance();
CVXCmdBase* CreateZeroedPayloadCommandInstance();
CVXCmdBase* CreateAlternateZeroedPayloadCommandInstance();
CVXCmdBase* CreateShortTailCommandInstance();
CVXCmdBase* CreateAlternateShortTailCommandInstance();
CVXCmdBase* CreateClearedPayloadCommandWithInvalidEndpoints();
CVXCmdBase* CreateCommandWithInvalidShortTriplet();
CVXCmdBase* CreateAlternateMinimalCommandInstance();
CVXCmdBase* CreateWordTailCommandInstance();
CVXCmdBase* CreateCommandWithTrailingEmptyString();
CVXCmdBase* CreateCommandWithImmediateEmptyString();
CVXCmdBase* CreateClearedPayloadCommandWithUntouchedTail();
CVXCmdBase* CreateEmptyStringCommandWithUntouchedTail();
CVXCmdBase* CreateCommandWithInvalidWordPair();
CVXCmdBase* CreateAdditionalMinimalCommandInstance();
CVXCmdBase* CreateCommandWithClearedTrailingWord();
void CopyConstructOwnedStringPairRecord(OwnedStringPairRecord* destination, const OwnedStringPairRecord* source);
void CopyConstructUintTreeRecord(PendingRegistrationTree* destination, const PendingRegistrationTree* source);
void CopyConstructStringVectorRecord(CommandRegistrationData* destination, const CommandRegistrationData* source);

extern const int kCommandRegistrationVirtualBaseOffsets[3];
extern const char kRepairCommandName[7];
extern const char kUppercaseXText[2];
extern unsigned short g_boolObjectPairSignature;
extern unsigned short g_boolObjectPairSignatureHeaderSentinel;
extern CommandSignatureSlot g_boolObjectPairSignatureSlots[16];
extern unsigned char g_commandOverrideCleanupFlags;
extern unsigned short g_voidObjectSignature;
extern unsigned short g_voidObjectSignatureHeaderSentinel;
extern CommandSignatureSlot g_voidObjectSignatureSlots[16];
extern char* g_commandParameterOverrideEnd;
extern char* g_commandParameterOverrideStorageLimit;
extern char* g_rolloverTextOverrideEnd;
extern char* g_rolloverTextOverrideStorageLimit;
extern unsigned short g_boolObjectPointSignature;
extern unsigned short g_boolObjectPointSignatureHeaderSentinel;
extern CommandSignatureSlot g_boolObjectPointSignatureSlots[16];
extern unsigned short g_boolObjectSignature;
extern unsigned short g_boolObjectSignatureHeaderSentinel;
extern CommandSignatureSlot g_boolObjectSignatureSlots[16];
extern unsigned short g_voidObjectCancellationSignature;
extern unsigned short g_voidObjectCancellationSignatureHeaderSentinel;
extern CommandSignatureSlot g_voidObjectCancellationSignatureSlots[16];
extern unsigned short g_objectCanceledSignatureHeader;
extern unsigned short g_objectCanceledSignatureInvalidWord;
extern CommandSignatureSlot g_objectCanceledSignatureSlots[16];
extern unsigned short g_onDieSignatureHeader;
extern unsigned short g_onDieSignatureInvalidWord;
extern CommandSignatureSlot g_onDieSignatureSlots[16];
extern unsigned short g_voidObjectPairSignature;
extern unsigned short g_voidObjectPairSignatureHeaderSentinel;
extern CommandSignatureSlot g_voidObjectPairSignatureSlots[16];
extern unsigned short g_voidObjectPointSignature;
extern unsigned short g_voidObjectPointSignatureHeaderSentinel;
extern CommandSignatureSlot g_voidObjectPointSignatureSlots[16];
extern unsigned short g_onKillSignatureHeader;
extern unsigned short g_onKillSignatureInvalidWord;
extern CommandSignatureSlot g_onKillSignatureSlots[16];
extern unsigned short g_onEnterSignatureHeader;
extern unsigned short g_onEnterSignatureInvalidWord;
extern CommandSignatureSlot g_onEnterSignatureSlots[16];
extern CommandCatalog* g_commandCatalog;
extern CommandDefinition* g_commandBeingParsed;
