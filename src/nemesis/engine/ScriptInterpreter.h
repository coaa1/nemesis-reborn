#pragma once
#include "stl/algorithm.h"
#include "stl/deque.h"
#include "base/SortRecords.h"
#include "engine/ScriptRegistry.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;
struct IntPair;
class ScriptBindingRegistry;
struct ScriptBytecodeHeader;
class ScriptInterpreter;
class ScriptObjectReference;
class ScriptStack;

#pragma pack(push, 2)
// Packed bytecode header containing stack requirements, code size, and typed argument descriptors.
struct ScriptBytecodeHeader
{

    unsigned char marker;
    unsigned char extended;
    unsigned int argumentDataOffset;
    unsigned int stackSize;
    unsigned int codeSize;
    unsigned int schedulingMarker;
    unsigned short argumentTypes[17];
    unsigned short lastArgumentIndex;
};

class ScriptInterpreter : public CVXPersistent
{
public:
    virtual ~ScriptInterpreter();
    virtual void Persist(CVXPersistStream* stream);
    ScriptInterpreter(const ScriptBytecodeHeader* header, ...);
    const char* EncodeArguments(const ScriptBytecodeHeader* header, unsigned char* arguments);
    ScriptInterpreter(void* handlers, const ScriptBytecodeHeader* header);
    unsigned int Initialize(const ScriptBytecodeHeader* header, void* handlers);
    unsigned int Execute(unsigned int instructionLimit, unsigned int* yieldDelay, unsigned int unused);
    void DestroyStackValues();
    const char* DecodeOutputParameter(int index, void* output);
    const char* DecodeFirstOutputParameter(unsigned char* output);
    void ReplaceText(const char* source);
    ScriptInterpreter(const ScriptBytecodeHeader* header, unsigned char* arguments) : stackHandle(0xffff)
    {
        error = EncodeArguments(header, arguments);
    }
    ScriptInterpreter() : stackHandle(0xffff)
    {
    }

    unsigned char* stack;
    unsigned char* stackPointer;
    unsigned char* code;
    unsigned char* instructionPointer;
    unsigned char* lastCleanupRecord;
    unsigned int sourceLine;
    int (__cdecl**handlers)(unsigned char**, ...);
    unsigned int stackSize;
    unsigned int codeSize;
    const char* error;
    unsigned int ownsCode;
    unsigned char* pendingInstruction;
    unsigned short atomicDepth;
    unsigned char status;
    const unsigned char* context;
    void (__thiscall*sourceLineCallback)(void*);
    unsigned int sourceLineCallbackState;
    unsigned short stackHandle;
};

// Executed script identifier paired with its source-line number.
struct ScriptExecutionLine
{

    unsigned int scriptId;
    unsigned int lineNumber;
};

// Object handle and zero-initialized script argument payload.
struct ScriptObjectArgument
{

    unsigned short handle;
    unsigned int payload;
};

// Callbacks for a script value type, including persistence.
struct ScriptValueHandlers
{

    int (__cdecl*defaultConstructor)(unsigned char**, ...);
    int (__cdecl*copyConstructor)(unsigned char**, ...);
    int (__cdecl*destroyValue)(unsigned char**, ...);
    int (__cdecl*booleanConversion)(unsigned char**, ...);
    const char* (__cdecl*serialize)(unsigned char**, CVXPersistStream*);
};

// A ScriptInterpreter on the stack, built by its variadic constructor and destroyed by ~ScriptInterpreter alone at the end of its scope, as the game did.
class ScopedScriptInterpreter
{
public:
    template<class... Arguments>
    ScopedScriptInterpreter(const ScriptBytecodeHeader* header, const Arguments&... arguments)
        : interpreter(header, arguments...)
    {
    }
    ~ScopedScriptInterpreter()
    {
        interpreter.ScriptInterpreter::~ScriptInterpreter();
    }
    ScriptInterpreter* operator->()
    {
        return &interpreter;
    }

    // A union member, so that only ~ScriptInterpreter runs at the end of the scope, not the destructor of the virtual base.
    union
    {
        ScriptInterpreter interpreter;
    };
};
#pragma pack(pop)

void ReportScriptError(...);
int ScriptVM_PushNullObjectReference(ScriptStack& stack);
int ScriptVM_PushObjectReference(ScriptStack& stack, const ScriptObjectReference* source);
int ScriptVM_PopObjectReference(ScriptStack& stack);
int ScriptVM_AssignObjectReference(ScriptStack& stack);
int ScriptVM_PushUInt32(ScriptStack& stack, unsigned int value);
int AppendUnsignedPairAndAdvance(stl::pair<unsigned int, unsigned int>** cursor, unsigned int first, unsigned int second);
int ScriptVM_PushString(ScriptStack& stack, const char* text);
int ScriptVM_PushBoolean(ScriptStack& stack, int value);
int ScriptVM_YieldIfTrue(ScriptStack& stack);
int SubtractFourFromUnsigned(unsigned int* target);
int IncrementUnsignedCounter(unsigned int* counter);
int DecrementUnsignedCounter(unsigned int* counter);
int AddEightToUnsigned(unsigned int* target);
int CopyUnsignedPairAndAdvance(stl::pair<unsigned int, unsigned int>** cursor, const stl::pair<unsigned int, unsigned int>* source);
int SubtractEightFromUnsigned(unsigned int* target);
int FormatScriptInstruction(const void* instruction, char* output);
const char* ExecuteScriptCommandWithArguments(const ScriptBytecodeHeader* header, void* arguments);
const char* ExecuteScriptCommand(const ScriptBytecodeHeader* header, ...);
const char* FindExecutingScriptName();
char* FormatScriptSourceLine(const char* filename, int lineNumber);
void InitializeScriptExecutionHistory();
void DestroyScriptExecutionHistory();
void DumpScriptExecutionHistory(unsigned int count);

extern const char* g_scriptAtomicLimitError;
extern const char* g_invalidScriptOpcodeError;
extern char g_scriptLineNotFoundText[22];
extern char g_scriptFileOpenFailureText[19];
extern ScriptBindingRegistry g_scriptRegistry;
extern ScriptInterpreter* g_scriptVM;
extern stl::deque<IntPair> g_scriptExecutionHistory;
extern void* g_scriptHistoryBeginBlockEnd;
extern void** g_scriptHistoryBeginMapSlot;
extern void* g_scriptHistoryEndCurrent;
extern void* g_scriptHistoryEndBlockBegin;
extern void* g_scriptHistoryEndBlockEnd;
extern void** g_scriptHistoryEndMapSlot;
extern void** g_scriptHistoryBlockMap;
extern unsigned int g_scriptHistoryBlockMapCapacity;
extern char g_scriptSourceLineBuffer[1024];
