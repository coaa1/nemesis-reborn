#include "engine/ScriptInterpreter.h"

#include "base/Memory.h"
#include "base/SortRecords.h"
#include "base/Strings.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptExecution.h"
#include "game/ScriptWaits.h"
#include "graphics/TextImage.h"
#include "platform/Diagnostics.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"

namespace
{
const unsigned short kScriptStringValueType = 11;
const unsigned short kInvalidScriptStackHandle = 0xffff;

ScriptString* AllocateScriptString(const char* text)
{
    const unsigned short allocationSize = static_cast<unsigned short>(strlen(text) + 6);
    ScriptString* string = static_cast<ScriptString*>(GetMemoryPool()->Allocate(allocationSize));
    if (string)
    {
        string->size = allocationSize;
        string->referenceCount = 1;
        strcpy(string->text, text);
    }
    return string;
}

const unsigned short InvalidStackHandle = 0xffff;
const unsigned short OutputParameter = 0x200;
const unsigned short ReferenceParameter = 0x100;
const unsigned short ReferenceTypeMask = 0xfeff;
const unsigned short OutputTypeMask = 0xff;
const unsigned char OpcodeMask = 0x7f;
const unsigned int UnsignedDecrement = 8;

enum ScriptOpcode
{
    Call = 0x0a,
    DebugCall,
    PushAddress,
    PushExternal,
    ConstructValue,
    ConstructInteger,
    ConstructReal,
    ConstructString,
    ConstructAddress,
    ConstructExternal,
    Jump,
    JumpIfFalse,
    End,
    SourceLine,
    ConstructBoolean,
    Dereference = 0x1a,
    NullInstruction,
    EnterAtomic,
    LeaveAtomic
};

template<class Value>
static Value ReadBytecodeValue(const unsigned char*& cursor)
{
    Value value;
    memcpy(&value, cursor, sizeof(value));
    cursor += sizeof(value);
    return value;
}

const unsigned int ArgumentTypeMask = 0xff;
const unsigned short ReferenceArgument = 0x100;
const unsigned int CleanupTypeMask = 0x1ff;
const unsigned int ReferenceSize = 6;
const unsigned int ArgumentAlignment = 4;
const unsigned int CleanupHandlerStride = 5;
const unsigned int CleanupHandlerOffset = 2;
const unsigned int AtomicLimitMultiplier = 10;
const unsigned int SuspendIndefinitely = 0xffffffff;

enum
{
    CallExtended = 0x0b,
    PushReference = 0x0c,
    Invoke = 0x0e,
    InvokeWord = 0x0f,
    InvokeTwoWords = 0x10,
    InvokeString = 0x11,
    InvokeStackAddress = 0x12,
    JumpIfHandlerFalse = 0x15,
    Finish = 0x16,
    InvokeByte = 0x18,
    InvokeReference = 0x1a,
    NoOperation = 0x1b,
    InvokePending = 0x1e,
    JumpIfByteZero = 0x40,
    JumpIfWordZero = 0x41,
    PushZero = 0x42,
    LoadWord = 0x43,
    LoadReference = 0x44,
    PreparedOpcode = 0x80
};

enum ScriptExecutionStatus
{
    Running,
    Finished,
    ExecutionError,
    HandlerStopped
};

enum ScriptHandlerResult
{
    HandlerComplete,
    HandlerPending,
    HandlerFailed,
    HandlerSuspended
};

struct ScriptCleanupRecord
{
    unsigned short previousDistance;
    unsigned short type;
};

template<class Value>
static Value ReadScriptValue(const unsigned char* bytes)
{
    Value value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

template<class Value>
static void WriteScriptValue(unsigned char* bytes, Value value)
{
    memcpy(bytes, &value, sizeof(value));
}

ScriptBytecodeHeader* BytecodeHeader(unsigned char* bytecode)
{
    return reinterpret_cast<ScriptBytecodeHeader*>(bytecode - sizeof(ScriptBytecodeHeader));
}

bool IsUnpreparedOpcode(unsigned char opcode)
{
    switch (opcode)
    {
    case Call:
    case CallExtended:
    case PushReference:
    case Invoke:
    case InvokeWord:
    case InvokeTwoWords:
    case InvokeString:
    case InvokeStackAddress:
    case Jump:
    case JumpIfHandlerFalse:
    case Finish:
    case SourceLine:
    case InvokeByte:
    case InvokeReference:
    case NoOperation:
    case EnterAtomic:
    case LeaveAtomic:
    case InvokePending:
        return true;
    default:
        return false;
    }
}

void CopyScriptReference(unsigned char* destination, const unsigned char* source)
{
    unsigned int low = ReadScriptValue<unsigned int>(source);
    unsigned short high = ReadScriptValue<unsigned short>(source + sizeof(low));
    WriteScriptValue(destination, low);
    WriteScriptValue(destination + sizeof(low), high);
}

enum
{
    kLoadInterpreterData = 1
};

struct PersistedScriptCleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

unsigned short ReadScriptCleanupType(const unsigned char* bytes)
{
    unsigned short valueType;
    memcpy(&valueType, bytes + sizeof(unsigned short), sizeof(valueType));
    return valueType;
}

unsigned short ReadScriptCleanupDistance(const unsigned char* bytes)
{
    unsigned short distance;
    memcpy(&distance, bytes, sizeof(distance));
    return distance;
}

ScriptValueHandlers& GetScriptValueHandlers(ScriptInterpreter& interpreter, unsigned short valueType)
{
    return reinterpret_cast<ScriptValueHandlers*>(interpreter.handlers)[valueType];
}

void ThrowScriptError(const char* message)
{
    throw message;
}

const unsigned int kScriptCommandInstructionLimit = 0x0fffffff;

struct ScriptCommandExecution
{
    explicit ScriptCommandExecution(ScriptInterpreter* interpreter) : interpreter(interpreter)
    {
    }

    ~ScriptCommandExecution()
    {
        delete interpreter;
    }

    ScriptInterpreter* volatile interpreter;
};
}

void ReportScriptError(const char* format, ...)
{
}

int ScriptVM_PushNullObjectReference(ScriptStack& stack)
{
    stack.PushNullObject();
    return 0;
}

int ScriptVM_PushObjectReference(ScriptStack& stack, const ScriptObjectReference* source)
{
    const ScriptObjectReference reference = *source;
    stack.Push(reference);
    return 0;
}

int ScriptVM_PopObjectReference(ScriptStack& stack)
{
    stack.Pop<ScriptObjectReference>();
    return 0;
}

int ScriptVM_AssignObjectReference(ScriptStack& stack)
{
    const ScriptObjectReference value = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference* destination = stack.PopObject<ScriptObjectReference>();
    if (destination)
    {
        *destination = value;
    }
    return 0;
}

int ScriptVM_PushUInt32(ScriptStack& stack, unsigned int value)
{
    stack.Push(value);
    return 0;
}

int AppendUnsignedPairAndAdvance(stl::pair<unsigned int, unsigned int>** cursor,
                                unsigned int first, unsigned int second)
{
    **cursor = stl::make_pair(first, second);
    ++*cursor;
    return 0;
}

int ScriptVM_PushString(ScriptStack& stack, const char* text)
{
    stack.Push<ScriptString*>(AllocateScriptString(text));
    stack.PushCleanupRecord(kScriptStringValueType);
    return 0;
}

int ScriptVM_PushBoolean(ScriptStack& stack, int value)
{
    stack.Push<bool>(value != 0);
    return 0;
}

int ScriptVM_YieldIfTrue(ScriptStack& stack)
{
    const unsigned char shouldYield = stack.Pop<unsigned char>();
    unsigned int* delay = stack.PopStorage<unsigned int>();
    if (!shouldYield)
    {
        return 0;
    }
    const unsigned int yieldDelay = *delay;
    stack.Push(yieldDelay);
    stack.Push(shouldYield);
    *g_scriptYieldDelay = yieldDelay;
    return 1;
}

int SubtractFourFromUnsigned(unsigned int* target)
{
    *target -= sizeof(unsigned int);
    return 0;
}

int IncrementUnsignedCounter(unsigned int* counter)
{
    ++*counter;
    return 0;
}

int DecrementUnsignedCounter(unsigned int* counter)
{
    --*counter;
    return 0;
}

int AddEightToUnsigned(unsigned int* target)
{
    *target += sizeof(stl::pair<unsigned int, unsigned int>);
    return 0;
}

int CopyUnsignedPairAndAdvance(stl::pair<unsigned int, unsigned int>** cursor,
    const stl::pair<unsigned int, unsigned int>* source)
{
    **cursor = *source;
    ++*cursor;
    return 0;
}

int SubtractEightFromUnsigned(unsigned int* target)
{
    *target -= UnsignedDecrement;
    return 0;
}

int FormatScriptInstruction(const void* instruction, char* output)
{
    const unsigned char* cursor = static_cast<const unsigned char*>(instruction);
    const unsigned char opcode = *cursor++ & OpcodeMask;
    switch (opcode)
    {
    case Call:
        sprintf(output, "CALL\t\tf:%d\n", ReadBytecodeValue<unsigned short>(cursor));
        return 3;
    case DebugCall:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const int stackOffset = ReadBytecodeValue<int>(cursor);
        sprintf(output, "DBG_CALL\t\tf:%d, st:%d\n", function, stackOffset);
        return 7;
    }
    case PushAddress:
        sprintf(output, "PUSH_A\t\tst:%d\n", ReadBytecodeValue<int>(cursor));
        return 5;
    case PushExternal:
        sprintf(output, "PUSH_E\t\tidx:%d\n", ReadBytecodeValue<unsigned short>(cursor));
        return 3;
    case ConstructValue:
        sprintf(output, "CONS_V\t\tf:%d\n", ReadBytecodeValue<unsigned short>(cursor));
        return 3;
    case ConstructInteger:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const int value = ReadBytecodeValue<int>(cursor);
        sprintf(output, "CONS_I\t\tf:%d, %d\n", function, value);
        return 7;
    }
    case ConstructReal:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const double value = ReadBytecodeValue<double>(cursor);
        sprintf(output, "CONS_F\t\tf:%d, %f\n", function, value);
        return 11;
    }
    case ConstructString:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const char* text = reinterpret_cast<const char*>(cursor);
        sprintf(output, "CONS_S\t\tf:%d, \"%s\"\n", function, text);
        return strlen(text) + 4;
    }
    case ConstructAddress:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const int stackOffset = ReadBytecodeValue<int>(cursor);
        sprintf(output, "CONS_A\t\tf:%d, st:%d\n", function, stackOffset);
        return 7;
    }
    case ConstructExternal:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const unsigned short index = ReadBytecodeValue<unsigned short>(cursor);
        sprintf(output, "CONS_E\t\tf:%d, idx:%d\n", function, index);
        return 5;
    }
    case Jump:
        sprintf(output, "JUMP\t\tcodeoff:%d\n", ReadBytecodeValue<int>(cursor));
        return 5;
    case JumpIfFalse:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const int codeOffset = ReadBytecodeValue<int>(cursor);
        sprintf(output, "JFALSE\t\tf:%d, codeoff:%d\n", function, codeOffset);
        return 7;
    }
    case End:
        sprintf(output, "END\n");
        return 1;
    case SourceLine:
        sprintf(output, "\n\tSRC_LINE - %d\n", ReadBytecodeValue<int>(cursor));
        return 5;
    case ConstructBoolean:
    {
        const unsigned short function = ReadBytecodeValue<unsigned short>(cursor);
        const bool value = ReadBytecodeValue<unsigned char>(cursor) != 0;
        sprintf(output, "CONS_B\t\tf:%d, %s\n", function, value ? "true" : "false");
        return 4;
    }
    case Dereference:
        sprintf(output, "DEREF\t\tf:%d\n", ReadBytecodeValue<unsigned short>(cursor));
        return 3;
    case NullInstruction:
        sprintf(output, "NULL_INSTR\n");
        return 1;
    case EnterAtomic:
        sprintf(output, "ENTERAS\n");
        return 1;
    case LeaveAtomic:
        sprintf(output, "LEAVEAS\n");
        return 1;
    default:
        return 0;
    }
}

// The game's variadic constructor, ScriptInterpreter(const ScriptBytecodeHeader* header, ...). VC6 gave it no hidden
// most-derived argument: it read that flag from the first variadic slot and its callers pushed only `this`, the header and
// the script arguments. Modern MSVC would pass a hidden flag before the header, so the constructor is spelled as a
// variadic member, which takes `this` on the stack the same way, and constructs the interpreter in place.
// Compiler gap: not proven equal to the original (different: 55 of 93 trials agree. First difference: memory at 0x10026504: original leaves 0x425c8000, rebuilt leaves 0x0073bbbc). The game runs the original machine code for this function.
ScriptInterpreter* ScriptInterpreter::Construct(const ScriptBytecodeHeader* header, ...)
{
    va_list arguments;
    va_start(arguments, header);
    new (this) ScriptInterpreter(header, reinterpret_cast<unsigned char*>(arguments));
    va_end(arguments);
    return this;
}

const char* ScriptInterpreter::EncodeArguments(const ScriptBytecodeHeader* header, unsigned char* arguments)
{
    ScriptBytecodeHeader signature = *header;
    ReportScriptError();
    stackHandle = InvalidStackHandle;
    Initialize(header, &g_scriptRegistry);
    if (error)
    {
        return error;
    }

    ScriptInterpreter* previousInterpreter = g_scriptVM;
    g_scriptVM = this;
    for (int index = 0; index <= signature.lastArgumentIndex; ++index)
    {
        unsigned short descriptor = signature.argumentTypes[index];
        unsigned int type = descriptor & ArgumentTypeMask;
        const ScriptTypeDefinition& definition = g_scriptCompilerDiagnostics->types[type];
        unsigned short valueSize = definition.valueSize;
        auto encode = definition.encode;
        if (type == 0)
        {
            if (index != 0)
            {
                g_scriptVM = previousInterpreter;
                return g_invalidCompressionArgumentError;
            }
        }
        else if (descriptor & ReferenceArgument)
        {
            if (encode)
            {
                return g_invalidCompressionArgumentError;
            }
            CopyScriptReference(stackPointer, arguments);
            stackPointer += ReferenceSize;
            arguments += ArgumentAlignment * 2;
        }
        else if (encode)
        {
            if (!encode(&arguments, &stackPointer))
            {
                g_scriptVM = previousInterpreter;
                return g_invalidCompressionArgumentError;
            }
        }
        else
        {
            memcpy(stackPointer, arguments, valueSize);
            arguments += (valueSize + ArgumentAlignment - 1) & ~(ArgumentAlignment - 1);
            stackPointer += valueSize;
        }
    }
    g_scriptVM = previousInterpreter;
    return 0;
}

ScriptInterpreter::ScriptInterpreter(void* handlers, const ScriptBytecodeHeader* header)
    : stackHandle(InvalidStackHandle)
{
    Initialize(header, handlers);
}

unsigned int ScriptInterpreter::Initialize(const ScriptBytecodeHeader* header, void* handlerTable)
{
    if (header)
    {
        ScriptBytecodeHeader requirements = *header;
        ReportScriptError();
        code = reinterpret_cast<unsigned char*>(const_cast<ScriptBytecodeHeader*>(header + 1));
        stack = static_cast<unsigned char*>(GetMemoryPool()->Allocate(requirements.stackSize + 1));
        if (!stack && requirements.stackSize)
        {
            error = g_outOfMemoryError;
            return 0;
        }
        unsigned short allocatedHandle;
        unsigned short handle = *AllocateAsyncHandle(&allocatedHandle, stack);
        codeSize = requirements.codeSize;
        stackHandle = handle;
        stackSize = requirements.stackSize;
    }

    stackPointer = stack;
    sourceLineCallback = 0;
    sourceLineCallbackState = 0;
    instructionPointer = code;
    lastCleanupRecord = 0;
    sourceLine = 0;
    handlers = static_cast<decltype(handlers)>(handlerTable);
    ownsCode = 0;
    error = 0;
    status = Running;
    pendingInstruction = 0;
    context = 0;
    atomicDepth = 0;
    return 0;
}

ScriptInterpreter::~ScriptInterpreter()
{
    DestroyStackValues();
    if (context)
    {
        delete context;
        context = 0;
    }
    if (stack)
    {
        GetMemoryPool()->Free(stack);
        stack = 0;
    }
    if (ownsCode && code)
    {
        GetMemoryPool()->Free(BytecodeHeader(code));
    }
    ReleaseHandle(stackHandle);
}

unsigned int ScriptInterpreter::Execute(unsigned int instructionLimit, unsigned int* yieldDelay, unsigned int unused)
{
    ScriptInterpreter* previousInterpreter = g_scriptVM;
    unsigned int* previousYieldDelay = g_scriptYieldDelay;
    g_scriptVM = this;
    g_scriptYieldDelay = yieldDelay;

    unsigned int executionStatus = codeSize == 0 ? Finished : Running;
    unsigned int instructionCount = 0;
    unsigned int scaledInstructionCount = 0;
    unsigned int atomicLimit = instructionLimit * AtomicLimitMultiplier;
    bool stopImmediately = false;
    while ((instructionCount < instructionLimit || atomicDepth != 0) && executionStatus == Running)
    {
        unsigned char* instruction = instructionPointer;
        unsigned char opcode = *instruction;
        if (IsUnpreparedOpcode(opcode))
        {
            opcode |= PreparedOpcode;
            *instruction = opcode;
        }

        switch (opcode)
        {
        case Call | PreparedOpcode:
        case CallExtended | PreparedOpcode:
        {
            int handlerResult = handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](&stackPointer);
            if (handlerResult == HandlerComplete)
            {
                instructionPointer += opcode == (Call | PreparedOpcode) ? 3 : 7;
            }
            else if (handlerResult == HandlerFailed)
            {
                executionStatus = HandlerStopped;
                stopImmediately = true;
            }
            break;
        }
        case PushReference | PreparedOpcode:
        {
            unsigned int offset = ReadScriptValue<unsigned int>(instructionPointer + 1);
            unsigned int low = stackHandle | (offset << 16);
            unsigned short high = static_cast<unsigned short>(offset >> 16);
            WriteScriptValue(stackPointer, low);
            WriteScriptValue(stackPointer + sizeof(low), high);
            stackPointer += ReferenceSize;
            instructionPointer += 5;
            break;
        }
        case Invoke | PreparedOpcode:
        {
            int handlerResult = handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](&stackPointer);
            if (handlerResult == HandlerFailed)
            {
                executionStatus = HandlerStopped;
                stopImmediately = true;
            }
            else
            {
                instructionPointer += 3;
            }
            break;
        }
        case InvokeWord | PreparedOpcode:
            handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](
                &stackPointer, ReadScriptValue<unsigned int>(instructionPointer + 3));
            instructionPointer += 7;
            break;
        case InvokeTwoWords | PreparedOpcode:
            handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](
                &stackPointer, ReadScriptValue<unsigned int>(instructionPointer + 3),
                ReadScriptValue<unsigned int>(instructionPointer + 7));
            instructionPointer += 11;
            break;
        case InvokeString | PreparedOpcode:
        {
            char* text = reinterpret_cast<char*>(instructionPointer + 3);
            handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](&stackPointer, text);
            unsigned int length = static_cast<unsigned int>(strlen(text)) + 1;
            instructionPointer += static_cast<short>(length + 3);
            break;
        }
        case InvokeStackAddress | PreparedOpcode:
        {
            int handlerResult = handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](
                &stackPointer, stack + ReadScriptValue<unsigned int>(instructionPointer + 3));
            if (handlerResult == HandlerFailed)
            {
                executionStatus = HandlerStopped;
                stopImmediately = true;
            }
            else
            {
                instructionPointer += 7;
            }
            break;
        }
        case Jump | PreparedOpcode:
            instructionPointer += ReadScriptValue<unsigned int>(instructionPointer + 1) + 5;
            break;
        case JumpIfHandlerFalse | PreparedOpcode:
        {
            unsigned char* branch = instructionPointer;
            int handlerResult = handlers[ReadScriptValue<unsigned short>(branch + 1)](&stackPointer);
            if (handlerResult == HandlerComplete)
            {
                instructionPointer += ReadScriptValue<unsigned int>(branch + 3);
            }
            instructionPointer += 7;
            break;
        }
        case Finish | PreparedOpcode:
            executionStatus = Finished;
            ++instructionPointer;
            break;
        case SourceLine | PreparedOpcode:
            sourceLine = ReadScriptValue<unsigned int>(instructionPointer + 1);
            instructionPointer += 5;
            if (sourceLineCallback)
            {
                sourceLineCallback(instruction);
            }
            break;
        case InvokeByte | PreparedOpcode:
            handlers[ReadScriptValue<unsigned short>(instructionPointer + 1)](
                &stackPointer, static_cast<unsigned int>(instructionPointer[3]));
            instructionPointer += 4;
            break;
        case InvokeReference | PreparedOpcode:
        {
            unsigned char* operation = instructionPointer;
            stackPointer -= ReferenceSize;
            unsigned char* reference = stackPointer;
            unsigned char* base = static_cast<unsigned char*>(
                ResolveHandle(ReadScriptValue<unsigned short>(reference)));
            int handlerResult = HandlerFailed;
            if (base)
            {
                unsigned char* address = base + ReadScriptValue<unsigned int>(reference + sizeof(unsigned short));
                if (address)
                {
                    handlerResult = handlers[ReadScriptValue<unsigned short>(operation + 1)](&stackPointer, address);
                }
            }
            if (handlerResult == HandlerFailed)
            {
                executionStatus = HandlerStopped;
                stopImmediately = true;
            }
            else
            {
                instructionPointer += 3;
            }
            break;
        }
        case NoOperation | PreparedOpcode:
            ++instructionPointer;
            break;
        case EnterAtomic | PreparedOpcode:
            ++atomicDepth;
            ++instructionPointer;
            break;
        case LeaveAtomic | PreparedOpcode:
            --atomicDepth;
            ++instructionPointer;
            break;
        case InvokePending | PreparedOpcode:
        {
            unsigned char* operation = instructionPointer;
            unsigned char* savedCleanupRecord = lastCleanupRecord;
            if (pendingInstruction == operation)
            {
                stackPointer[-1] = 0;
                if (sourceLineCallback)
                {
                    sourceLineCallback(instruction);
                }
            }
            else
            {
                pendingInstruction = operation;
                stackPointer += ReadScriptValue<unsigned short>(operation + 3);
                stackPointer[-1] = 1;
            }

            int handlerResult = handlers[ReadScriptValue<unsigned short>(operation + 1)](&stackPointer);
            switch (handlerResult)
            {
            case HandlerComplete:
                pendingInstruction = 0;
                instructionPointer += 5;
                break;
            case HandlerPending:
                lastCleanupRecord = savedCleanupRecord;
                instructionLimit = instructionCount;
                atomicLimit = scaledInstructionCount;
                break;
            case HandlerFailed:
                pendingInstruction = 0;
                executionStatus = HandlerStopped;
                stopImmediately = true;
                break;
            case HandlerSuspended:
                instructionPointer += 5;
                pendingInstruction = 0;
                *yieldDelay = SuspendIndefinitely;
                instructionLimit = instructionCount;
                atomicLimit = scaledInstructionCount;
                break;
            }
            break;
        }
        case JumpIfByteZero:
            --stackPointer;
            if (*stackPointer == 0)
            {
                instructionPointer += ReadScriptValue<unsigned int>(instruction + 3);
            }
            instructionPointer += 7;
            break;
        case JumpIfWordZero:
            stackPointer -= sizeof(unsigned int);
            if (ReadScriptValue<unsigned int>(stackPointer) == 0)
            {
                instructionPointer += ReadScriptValue<unsigned int>(instruction + 3);
            }
            instructionPointer += 7;
            break;
        case PushZero:
            WriteScriptValue(stackPointer, 0u);
            stackPointer += sizeof(unsigned int);
            instructionPointer += 3;
            break;
        case LoadWord:
            WriteScriptValue(stackPointer,
                ReadScriptValue<unsigned int>(stack + ReadScriptValue<unsigned int>(instruction + 3)));
            stackPointer += sizeof(unsigned int);
            instructionPointer += 7;
            break;
        case LoadReference:
            CopyScriptReference(stackPointer, stack + ReadScriptValue<unsigned int>(instruction + 3));
            stackPointer += ReferenceSize;
            instructionPointer += 7;
            break;
        default:
            error = g_invalidScriptOpcodeError;
            executionStatus = ExecutionError;
            stopImmediately = true;
            break;
        }

        if (stopImmediately)
        {
            break;
        }

        ++instructionCount;
        scaledInstructionCount += AtomicLimitMultiplier;
        if (instructionCount > atomicLimit + AtomicLimitMultiplier)
        {
            FormatSharedString("WARNING: Atomic section instruction limit exceeded! Breaking atomic section!!");
            error = g_scriptAtomicLimitError;
            atomicDepth = 0;
            executionStatus = ExecutionError;
            break;
        }
        if (static_cast<unsigned int>(instructionPointer - code) == codeSize)
        {
            executionStatus = Finished;
        }
    }

    g_scriptVM = previousInterpreter;
    g_scriptYieldDelay = previousYieldDelay;
    status = static_cast<unsigned char>(executionStatus);
    return instructionCount;
}

void ScriptInterpreter::DestroyStackValues()
{
    ScriptInterpreter* previousInterpreter = g_scriptVM;
    ScriptBytecodeHeader* header = BytecodeHeader(code);
    unsigned char* boundary = stack + header->argumentDataOffset;
    g_scriptVM = this;

    unsigned char* recordAddress = lastCleanupRecord;
    while (recordAddress && recordAddress + sizeof(ScriptCleanupRecord) > boundary)
    {
        ScriptCleanupRecord record = ReadScriptValue<ScriptCleanupRecord>(recordAddress);
        stackPointer = recordAddress + sizeof(ScriptCleanupRecord);
        handlers[record.type * CleanupHandlerStride + CleanupHandlerOffset](&stackPointer);
        unsigned short previousDistance = ReadScriptValue<ScriptCleanupRecord>(recordAddress).previousDistance;
        if (!previousDistance)
        {
            break;
        }
        recordAddress -= previousDistance;
    }

    stackPointer = boundary;
    for (unsigned int remaining = static_cast<unsigned int>(header->lastArgumentIndex) + 1; remaining; --remaining)
    {
        unsigned int type = header->argumentTypes[remaining - 1] & CleanupTypeMask;
        if (type & ReferenceArgument)
        {
            handlers[g_scriptCompilerDiagnostics->valueReferenceType](&stackPointer);
        }
        else if (type)
        {
            handlers[type * CleanupHandlerStride + CleanupHandlerOffset](&stackPointer);
        }
    }

    g_scriptVM = previousInterpreter;
    instructionPointer = code;
    stackPointer = stack;
    sourceLine = 0;
    status = Running;
    lastCleanupRecord = 0;
}

void ScriptInterpreter::Persist(CVXPersistStream* stream)
{
    PersistTagScope interpreterScope(stream, "Interpreter");

    int stackOffset = 0;
    int instructionOffset = 0;
    int pendingInstructionOffset = 0;
    int cleanupOffset = 0;

    if (!stream->loading)
    {
        stackOffset = static_cast<int>(stackPointer - stack);
        instructionOffset = static_cast<int>(instructionPointer - code);
        pendingInstructionOffset = static_cast<int>(pendingInstruction - code);
        cleanupOffset = lastCleanupRecord ? static_cast<int>(lastCleanupRecord - stack) : 0;
    }
    else if (stack)
    {
        GetMemoryPool()->Free(stack);
        stack = nullptr;
        ReleaseHandle(stackHandle);
    }

    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeLong(&sourceLine, "SrcLine");
        stream->SerializeInt(&stackOffset, "SP");
        stream->SerializeInt(&instructionOffset, "IP");
        stream->SerializeInt(&pendingInstructionOffset, "LastIP");
        stream->SerializeInt(&cleanupOffset, "CO");
        stream->SerializeInt(&codeSize, "CodeSize");
        stream->SerializeInt(&stackSize, "StackSize");
        stream->SerializeUChar(&status, "Status");
        stream->SerializeUnsignedInt(&ownsCode, "OwnCode");
        stream->SerializeUShort(&stackHandle, "StackHandle");
        stream->SerializeUShort(&atomicDepth, "AtomicSection");

        const bool loadingContext = stream->loading != 0;
        unsigned char hasContext;
        if (!loadingContext)
        {
            hasContext = context != nullptr;
        }
        stream->SerializeUChar(&hasContext, "validcontext");
        if (hasContext)
        {
            stream->SerializeStringValue(&context, "Context");
        }
        else if (loadingContext)
        {
            context = nullptr;
        }
    }

    {
        PersistTagScope codeScope(stream, "CodeData");
        if (ownsCode)
        {
            if (stream->loading == kLoadInterpreterData)
            {
                if (code)
                {
                    delete code;
                    code = nullptr;
                }
                code = static_cast<unsigned char*>(GetMemoryPool()->Allocate(codeSize + sizeof(ScriptBytecodeHeader)));
                if (!code)
                {
                    ThrowScriptError(g_outOfMemoryError);
                }
            }

            code += sizeof(ScriptBytecodeHeader);
            stream->SerializeBytes(code, codeSize, "Code");
        }
    }

    {
        PersistTagScope stackScope(stream, "StackData");
        if (stream->loading == kLoadInterpreterData)
        {
            stack = static_cast<unsigned char*>(GetMemoryPool()->Allocate(stackSize));
            if (!stack)
            {
                ThrowScriptError(g_outOfMemoryError);
            }

            RegisterHandle(stack, stackHandle);
            stackPointer = stack + stackOffset;
            instructionPointer = code + instructionOffset;
            pendingInstruction = code + pendingInstructionOffset;
            lastCleanupRecord = cleanupOffset ? stack + cleanupOffset : nullptr;
        }
        stream->SerializeBytes(stack, stackSize, "Stack");
    }

    unsigned char* recordBytes = lastCleanupRecord;
    ScriptInterpreter* previousInterpreter = g_scriptVM;
    g_scriptVM = this;

    if (recordBytes)
    {
        unsigned short valueType = ReadScriptCleanupType(recordBytes);
        if (!GetScriptValueHandlers(*this, valueType).serialize)
        {
            ThrowScriptError(g_missingScriptValueSerializerError);
        }

        for (;;)
        {
            unsigned char* payload = recordBytes + sizeof(PersistedScriptCleanupRecord);
            const char* serializationError = GetScriptValueHandlers(*this, valueType).serialize(&payload, stream);
            if (serializationError)
            {
                g_scriptVM = previousInterpreter;
                ThrowScriptError(serializationError);
            }

            const unsigned short distanceToPrevious = ReadScriptCleanupDistance(recordBytes);
            if (!distanceToPrevious)
            {
                break;
            }

            recordBytes -= distanceToPrevious;
            valueType = ReadScriptCleanupType(recordBytes);
        }
    }

    g_scriptVM = previousInterpreter;
}

const char* ScriptInterpreter::DecodeOutputParameter(int index, void* output)
{
    ScriptBytecodeHeader header;
    memcpy(&header, code - sizeof(header), sizeof(header));
    ReportScriptError();
    const unsigned short parameter = header.argumentTypes[index];
    if (!(parameter & OutputParameter) || index > header.lastArgumentIndex)
        return g_invalidCompressionArgumentError;

    unsigned int offset = 0;
    for (int preceding = 0; preceding < index; ++preceding)
    {
        const unsigned short type = header.argumentTypes[preceding];
        if (type != 0)
        {
            offset += (type & ReferenceParameter)
                ? sizeof(ScriptObjectArgument)
                : g_scriptCompilerDiagnostics->types[type & ReferenceTypeMask].valueSize;
        }
    }

    const ScriptTypeDefinition& type = g_scriptCompilerDiagnostics->types[parameter & OutputTypeMask];
    if (type.decode)
    {
        if (!type.decode(stack + offset, output))
            return g_variantSelectionError;
    }
    else
    {
        memcpy(output, stack + offset, type.valueSize);
    }
    return 0;
}

const char* ScriptInterpreter::DecodeFirstOutputParameter(unsigned char* output)
{
    return DecodeOutputParameter(0, output);
}

const char* ExecuteScriptCommandWithArguments(const ScriptBytecodeHeader* header, void* arguments)
{
    ScriptCommandExecution execution(new ScriptInterpreter(header, static_cast<unsigned char*>(arguments)));
    const char* initializationError = execution.interpreter->error;
    if (initializationError)
        return initializationError;
    execution.interpreter->Execute(kScriptCommandInstructionLimit, nullptr, 0);
    return nullptr;
}

const char* ExecuteScriptCommand(const ScriptBytecodeHeader* header, ...)
{
    va_list arguments;
    va_start(arguments, header);
    ScriptCommandExecution execution(new ScriptInterpreter(header, reinterpret_cast<unsigned char*>(arguments)));
    va_end(arguments);
    const char* initializationError = execution.interpreter->error;
    if (initializationError)
        return initializationError;
    execution.interpreter->Execute(kScriptCommandInstructionLimit, nullptr, 0);
    return nullptr;
}

const char* FindExecutingScriptName()
{
    if (!g_scriptVM)
        return 0;
    const void* compiledScript = g_scriptVM->code - sizeof(ScriptBytecodeHeader);
    if (!compiledScript)
        return 0;
    return g_scriptLibrary->FindScriptName(compiledScript);
}

char* FormatScriptSourceLine(const char* filename, int lineNumber)
{
    if (!filename)
        return const_cast<char*>("<ID is NULL>");

    char* output = g_scriptSourceLineBuffer + sprintf(g_scriptSourceLineBuffer, "%s(%3d): ", filename, lineNumber);
    CFile* file = g_openFile(filename, 1, 0);
    if (!file)
    {
        strcpy(output, g_scriptFileOpenFailureText);
        return g_scriptSourceLineBuffer;
    }

    const int length = file->GetSize();
    char* buffer = static_cast<char*>(GetMemoryPool()->Allocate(static_cast<unsigned int>(length) + 1));
    file->ReadAt(buffer, 0, length, 0);
    buffer[length] = 0;
    delete file;

    char* line = buffer;
    for (int currentLine = 1; currentLine < lineNumber; ++currentLine)
    {
        while (*line && *line != '\n' && *line != '\r')
            ++line;
        if (!*line)
        {
            strcpy(output, g_scriptLineNotFoundText);
            if (buffer)
                GetMemoryPool()->Free(buffer);
            return line;
        }
        if (static_cast<signed char>(line[1]) == '\n' + '\r' - static_cast<signed char>(*line))
            ++line;
        ++line;
    }

    char* end = line;
    while (*end && *end != '\n' && *end != '\r')
        ++end;
    *end = 0;
    for (; *line; ++line)
    {
        if (*line == '\t')
            *output++ = ' ';
        *output++ = *line == '\t' ? ' ' : *line;
    }
    *output = 0;
    if (buffer)
        GetMemoryPool()->Free(buffer);
    return g_scriptSourceLineBuffer;
}

void InitializeScriptExecutionHistory()
{
    new (&g_scriptExecutionHistory) stl::deque<IntPair>();
    atexit(DestroyScriptExecutionHistory);
}

void DestroyScriptExecutionHistory()
{
    g_scriptExecutionHistory.~deque();
}

void DumpScriptExecutionHistory(unsigned int count)
{
    if (count > g_scriptExecutionHistory.size())
        count = g_scriptExecutionHistory.size();
    AppendDiagnosticText("\r\n--- [ Last %d script lines executed] ---\r\n", count);
    stl::deque<IntPair>::const_iterator position = g_scriptExecutionHistory.end() - count;
    for (; count != 0 && position != g_scriptExecutionHistory.end(); --count, ++position)
    {
        const char* filename = reinterpret_cast<const void*>(position->x)
            ? g_scriptLibrary->FindScriptName(reinterpret_cast<const void*>(position->x))
            : 0;
        char* text = FormatScriptSourceLine(filename, position->y);
        AppendDiagnosticText("%s\r\n", text);
    }
}

void ScriptInterpreter::ReplaceText(const char* source)
{
    if (context)
    {
        operator delete(const_cast<unsigned char*>(context));
        context = 0;
    }

    const unsigned int length = static_cast<unsigned int>(strlen(source)) + 1;
    unsigned char* text = static_cast<unsigned char*>(operator new(length));
    context = text;
    memcpy(text, source, strlen(source) + 1);
}
