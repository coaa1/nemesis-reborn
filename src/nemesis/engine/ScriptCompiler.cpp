#include "engine/ScriptCompiler.h"

#include "base/Memory.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "editor/ConversationEditor.h"
#include "editor/DialogEditor.h"
#include "engine/BytecodeBuffer.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptInterpreter.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"
#include "world/RandomMapGenerator.h"
#include "world/SmartPathfinderBuilder.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const unsigned int kOperatorToken = 0x40000;
const unsigned int kTypeToken = 0x80000;
const unsigned int kClosingOperatorToken = 0x100000;
const unsigned int kConstantToken = 0x200000;
const unsigned char kPairedOperator = 4;
const unsigned int kTokenTableExtraCapacity = 22;

const unsigned char* TokenText(const char* text)
{
    return reinterpret_cast<const unsigned char*>(text);
}

enum KeywordToken
{
    kDotKeyword = 0x20001,
    kCommaKeyword,
    kSemicolonKeyword,
    kOpeningParenthesisKeyword,
    kClosingParenthesisKeyword,
    kOpeningSubscriptKeyword,
    kClosingSubscriptKeyword,
    kOpeningBraceKeyword,
    kClosingBraceKeyword,
    kIfKeyword,
    kThenKeyword,
    kElseKeyword,
    kWhileKeyword,
    kDoKeyword,
    kReturnKeyword,
    kFalseKeyword = 0x20012,
    kTrueKeyword,
    kBreakKeyword,
    kContinueKeyword,
    kForKeyword
};

void AppendScriptToken(
    LexerKeywordEntry* entries, int& count, const char* text, unsigned int token)
{
    entries[count].text = TokenText(text);
    entries[count].tokenKind = token;
    ++count;
}

enum ScriptOperatorKind
{
    PairedOperatorKind = 4
};

enum ScriptCompilerConstants
{
    PairedStringTextKind = 4,
    MaximumIdentifierLength = 41,
    InitialParameterFlags = 0x101,
    UnspecifiedParameterType = 0xffff,
    MaximumConversionCost = 0x7fffffff,
    ReferenceTypeBit = 0x100,
    TypeIndexMask = 0xfeff,
    AddReferenceConversion = 0x10000,
    RemoveReferenceConversion = 0x20000,
    ReferenceConversionCost = 10,
    ReferenceValueSize = 6,
    InitialPointerReferenceType = 25,
    InitialValueReferenceType = 24
};

bool IsIdentifierLetter(char character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           character == '_';
}

unsigned int ScriptValueSize(const ScriptTypeDefinition* types, unsigned short type)
{
    if (!type)
        return 0;
    return type & ReferenceTypeBit ? ReferenceValueSize : types[type & TypeIndexMask].valueSize;
}

enum ScriptEmissionConstants
{
    CallInstruction = 0x0a,
    AdjustedCallInstruction = 0x0b,
    ExtendedCallInstruction = 0x1e,
    ExplicitStackAdjustment = 1,
    CallArgumentReferenceTypeBit = 0x100,
    CallArgumentTypeIndexMask = 0xfeff,
    AllScopes = -1,
    ParameterScope = -1,
    UnresolvedFunction = 0xffff,
    MaximumCallConversionCost = 0x7fffffff,
    MaximumFunctionArguments = 16
};

#pragma pack(push, 1)
struct ScriptCallInstruction
{
    unsigned char opcode;
    unsigned short functionId;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptAdjustedCallInstruction
{
    unsigned char opcode;
    unsigned short functionId;
    int stackAdjustment;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptExtendedCallInstruction
{
    unsigned char opcode;
    unsigned short functionId;
    unsigned short extraStackAdjustment;
};
#pragma pack(pop)

const short MaximumSignatureWordLength = 40;
const unsigned int OutModifierLength = 3;
const unsigned int OutParameterBit = 0x200;
const unsigned int EmitDebugVariables = 4;
const unsigned int MaximumDebugVariables = 18;

void SkipSignatureSpaces(const char*& cursor)
{
    while (*cursor == ' ')
        ++cursor;
}

void ReadSignatureWord(const char*& cursor, char* word)
{
    short length = 0;
    while (isalnum(static_cast<signed char>(*cursor)) || *cursor == '_')
    {
        if (length < MaximumSignatureWordLength)
            word[length++] = *cursor;
        ++cursor;
    }
    word[length] = 0;
    SkipSignatureSpaces(cursor);
}

bool ConsumeOutModifier(const char*& cursor)
{
    if (strncmp(cursor, g_scriptOutModifier, OutModifierLength) != 0)
        return false;
    cursor += OutModifierLength;
    return true;
}

unsigned int ScriptParameterValueSize(const ScriptTypeDefinition* types, unsigned short type)
{
    if (type == 0)
        return 0;
    if (type & ReferenceTypeBit)
        return ReferenceValueSize;
    return types[type & TypeIndexMask].valueSize;
}

class ScriptParameterOwner
{
public:
    explicit ScriptParameterOwner(ScriptLocalSymbol* createdSymbol) : ownedSymbol(createdSymbol)
    {
    }

    ~ScriptParameterOwner()
    {
        if (ownedSymbol)
            delete ownedSymbol;
    }

    ScriptLocalSymbol* Get() const
    {
        return ownedSymbol;
    }

    ScriptLocalSymbol* Release()
    {
        ScriptLocalSymbol* releasedSymbol = ownedSymbol;
        ownedSymbol = nullptr;
        return releasedSymbol;
    }

private:
    ScriptParameterOwner(const ScriptParameterOwner&) = delete;
    ScriptParameterOwner& operator=(const ScriptParameterOwner&) = delete;

    ScriptLocalSymbol* ownedSymbol;
};

bool RegisterScriptParameter(ScriptCompiler& compiler, const char* name, unsigned short type,
                                    unsigned int frameOffset)
{
    bool accepted = false;
    ScriptParameterOwner owner(new ScriptLocalSymbol(name, type, frameOffset, compiler.localSymbols, accepted));
    if (!accepted)
        return false;
    owner.Get()->next = compiler.localSymbols;
    ScriptLocalSymbol* registered = owner.Release();
    compiler.localSymbols = registered;
    if ((compiler.compilationFlags & EmitDebugVariables) &&
        compiler.debugVariableCount < MaximumDebugVariables)
    {
        ScriptDebugVariable& variable = compiler.debugVariables[compiler.debugVariableCount];
        CopyString(variable.name, registered->name);
        variable.frameOffset = registered->frameOffset;
        variable.scope = registered->scope;
        variable.type = registered->type;
        ++compiler.debugVariableCount;
    }
    return true;
}

enum : unsigned int
{
    kReferenceType = 0x100,
    kOutParameter = 0x200,
    kTypeIndexMask = 0xfeff,
    kCreateReferenceConversion = 0x10000,
    kReadReferenceConversion = 0x20000
};

enum ScriptCompilationFlags : unsigned short
{
    kExplicitStackAdjustment = 1,
    kCompilationActive = 3,
    kDebugMetadata = 4
};

enum ScriptOpcode : unsigned char
{
    kCall = 0x0a,
    kCallWithStackAdjustment = 0x0b,
    kEndScript = 0x16,
    kCallWithExtraStackAdjustment = 0x1e
};

const unsigned int kDebugVariableCapacity = 18;
const unsigned int kEndOfInputToken = 0x1232;
const unsigned int kScriptOpeningBraceToken = 0x20008;
const unsigned int kTokenBufferSize = 0x400;
const unsigned char kCompiledScriptMarker = 0xff;

#pragma pack(push, 1)
struct ScriptExtraCallInstruction
{
    unsigned char opcode;
    unsigned short functionId;
    unsigned short extraStackAdjustment;
};
#pragma pack(pop)

template <class Instruction>
static void AppendScriptInstruction(BytecodeBuffer& bytecode, const Instruction& instruction)
{
    if (bytecode.ReserveForAppend(sizeof(instruction)))
        return;
    CopyMemory(bytecode.data + bytecode.size, &instruction, sizeof(instruction));
    bytecode.size += sizeof(instruction);
}

#pragma pack(push, 1)
struct ScriptOutputDebugMetadata
{
    char sourceName[128];
    unsigned short variableCount;
    unsigned short reserved;
    unsigned int reservedWords[2];
    ScriptDebugVariable variables[18];
};
#pragma pack(pop)

const unsigned int kDebugMetadataHeaderSize =
    sizeof(ScriptOutputDebugMetadata) - kDebugVariableCapacity * sizeof(ScriptDebugVariable);

ScriptBytecodeHeader MakeScriptBytecodeHeader(const ScriptCompiler& compiler)
{
    ScriptBytecodeHeader header;
    header.marker = compiler.outputMarker;
    header.extended = compiler.outputExtended;
    header.argumentDataOffset = compiler.initialFrameSize;
    header.stackSize = compiler.outputStackSize;
    header.codeSize = compiler.outputBytecodeSize;
    header.schedulingMarker = compiler.usesExtendedCalls;
    header.argumentTypes[0] = compiler.returnType;
    stl::copy(compiler.parameterTypes, compiler.parameterTypes + 16, header.argumentTypes + 1);
    header.lastArgumentIndex = compiler.parameterCount;
    return header;
}

void CopyScriptDebugMetadata(unsigned char* destination, const ScriptCompiler& compiler, unsigned int size)
{
    ScriptOutputDebugMetadata metadata;
    stl::copy(compiler.debugSourceName, compiler.debugSourceName + 128, metadata.sourceName);
    metadata.variableCount = compiler.debugVariableCount;
    metadata.reserved = compiler.debugReserved;
    stl::copy(compiler.debugReservedWords, compiler.debugReservedWords + 2, metadata.reservedWords);
    stl::copy(compiler.debugVariables, compiler.debugVariables + compiler.debugVariableCount, metadata.variables);
    memmove(destination, &metadata, size);
}

enum
{
    ScriptPointer = 0x100,
    ScriptTypeMask = 0xfeff,
    ScriptEndToken = 0x1232,
    ScriptTokenCapacity = 0x400,
    ScriptDetailedCalls = 1,
    ScriptPointerSize = 6,
    ScriptReferenceToValue = 0x10000,
    ScriptValueToReference = 0x20000,
    ScriptLoadReference = 0x12,
    ScriptLoadValue = 0x0c,
    ScriptConvertReference = 0x1a,
    ScriptCall = 0x0a,
    ScriptStackCall = 0x0b
};

#pragma pack(push, 1)
struct ScriptShortCommand
{
    unsigned char opcode;
    unsigned short value;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptStackCommand
{
    unsigned char opcode;
    unsigned short value;
    int stackAdjustment;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptValueCommand
{
    unsigned char opcode;
    int value;
};
#pragma pack(pop)

unsigned int ScriptConversionValueSize(const ScriptTypeDefinition* types, unsigned int type)
{
    if (static_cast<unsigned short>(type) == 0)
        return 0;
    if (type & ScriptPointer)
        return ScriptPointerSize;
    return types[type & ScriptTypeMask].valueSize;
}

template<class Command>
static void InsertScriptCommand(BytecodeBuffer& buffer, unsigned int position, const Command& command)
{
    if (buffer.ReserveForAppend(sizeof(command)))
        return;
    MoveMemory(buffer.data + position + sizeof(command), buffer.data + position, buffer.size - position);
    CopyMemory(buffer.data + position, &command, sizeof(command));
    buffer.size += sizeof(command);
}

enum ScriptInstructionOpcode : unsigned char
{
    CallFunction = 0x0a,
    CallFunctionWithStackAdjustment = 0x0b,
    CallFunctionWithExtraStackAdjustment = 0x1e
};

enum
{
    ExtendedCallFlag = 1,
    NoMatchingFunction = 0xffff,
    UpperWordMask = 0xffff0000u
};

template<class Instruction>
static void AppendInstruction(BytecodeBuffer& output, const Instruction& instruction)
{
    if (!output.ReserveForAppend(sizeof(Instruction)))
    {
        CopyMemory(output.data + output.size, &instruction, sizeof(Instruction));
        output.size += sizeof(Instruction);
    }
}

void AdjustStack(ScriptCompiler& compiler, int adjustment)
{
    compiler.currentStackSize = static_cast<int>(
        static_cast<unsigned int>(compiler.currentStackSize) + static_cast<unsigned int>(adjustment));
    if (compiler.currentStackSize > compiler.maximumStackSize)
        compiler.maximumStackSize = compiler.currentStackSize;
}

enum ScriptTokenKind : unsigned int
{
    IntegerLiteralToken = 0x1001,
    RealLiteralToken = 0x1002,
    StringLiteralToken = 0x1003,
    IdentifierToken = 0x1004,
    EndOfInputToken = 0x1232,
    CommaToken = 0x20002,
    SemicolonToken = 0x20003,
    LeftParenthesisToken = 0x20004,
    RightParenthesisToken = 0x20005,
    FalseLiteralToken = 0x20012,
    TrueLiteralToken = 0x20013
};

enum ScriptInstruction : unsigned char
{
    ConvertValueInstruction = 0x0a,
    DefaultConstructInstruction = 0x0e,
    IntegerConstantInstruction = 0x0f,
    RealConstantInstruction = 0x10,
    StringConstantInstruction = 0x11,
    BooleanConstantInstruction = 0x18
};

const unsigned int NamedConstantTokenFlag = 0x200000;
const unsigned int ReferenceTypeFlag = 0x100;
const unsigned int ReferenceStackBytes = 6;
const unsigned int CompilerTokenCapacity = 1024;
const unsigned int MaximumCallArguments = 16;
const unsigned short EmitDebugVariablesFlag = 4;

#pragma pack(push, 1)
struct ScriptWordInstruction
{
    unsigned char opcode;
    unsigned short operand;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptIntegerInstruction
{
    unsigned char opcode;
    unsigned short operationId;
    unsigned int value;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptRealInstruction
{
    unsigned char opcode;
    unsigned short operationId;
    double value;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptStringInstruction
{
    unsigned char opcode;
    unsigned short operationId;
    char text[256];
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptBooleanInstruction
{
    unsigned char opcode;
    unsigned short operationId;
    unsigned char value;
};
#pragma pack(pop)

union ScriptConstantInstruction
{
    ScriptWordInstruction conversion;
    ScriptIntegerInstruction integer;
    ScriptRealInstruction real;
    ScriptStringInstruction string;
    ScriptBooleanInstruction boolean;
};

template <typename Instruction>
static void AppendSizedScriptInstruction(BytecodeBuffer& output, const Instruction& instruction,
    int byteCount = sizeof(Instruction))
{
    if (output.ReserveForAppend(byteCount))
        return;

    CopyMemory(output.data + output.size, &instruction, byteCount);
    output.size += byteCount;
}

int AdvanceCompilerToken(ScriptCompiler& compiler)
{
    const char* error = compiler.tokenGenerator->ReadToken(compiler.currentToken, CompilerTokenCapacity);
    if (!error)
        return 1;

    if (error == g_errorReadPastEnd)
    {
        compiler.currentToken->tokenKind = EndOfInputToken;
        return 1;
    }

    return ReportScriptCompileError(&compiler,
        error == g_errorUnknownCharacter ? "Unknown character found" :
        "The token generator returned an error code (%ld).", error);
}

bool IsLiteralToken(unsigned int kind)
{
    return kind == IntegerLiteralToken || kind == RealLiteralToken || kind == StringLiteralToken ||
        kind == FalseLiteralToken || kind == TrueLiteralToken;
}

void AddCompilerStackBytes(ScriptCompiler& compiler, unsigned int byteCount)
{
    compiler.currentStackSize = static_cast<int>(
        static_cast<unsigned int>(compiler.currentStackSize) + byteCount);
    if (compiler.maximumStackSize < compiler.currentStackSize)
        compiler.maximumStackSize = compiler.currentStackSize;
}

double ReadRealLiteralValue(const LexerNumber& token)
{
    double value;
    memcpy(&value, token.valueWords, sizeof(value));
    return value;
}

enum
{
    PointerTypeFlag = 0x100,
    TypeWithoutPointerMask = 0xfeff,
    OperatorTokenFlag = 0x40000,
    IndexClosingTokenFlag = 0x100000,
    LiteralTokenFlag = 0x200000,
    FirstNumericOrTextLiteralToken = 0x1001,
    LastNumericOrTextLiteralToken = 0x1003,
    FirstBooleanLiteralToken = 0x20012,
    LastBooleanLiteralToken = 0x20013,
    MemberAccessToken = 0x20001,
    PrefixOperator = 1,
    InfixOperator = 2,
    PostfixOperator = 3,
    IndexOperator = 4,
    RightAssociative = 2,
    MaximumExpressionIdentifierLength = 39,
    ExpressionTokenBufferSize = 1024,
    MinimumValueStackSize = 6,
    EmitExplicitStackAdjustment = 1,
    DestroyValueOpcode = 10,
    DestroyAndAdjustStackOpcode = 11,
    LoadReferenceOpcode = 18,
    ScopeCleanupBoundary = -1,
    ConversionNotFound = -1,
    FirstOperandRequiresAddress = 1,
    SecondOperandRequiresAddress = 2
};

#pragma pack(push, 1)
struct ScriptCleanupInstruction
{
    unsigned char opcode;
    unsigned short operation;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptStackCleanupInstruction
{
    unsigned char opcode;
    unsigned short operation;
    int stackAdjustment;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptReferenceInstruction
{
    unsigned char opcode;
    unsigned short operation;
    unsigned int frameOffset;
};
#pragma pack(pop)

unsigned int ScriptTextLength(const char* text)
{
    unsigned int length = 0;
    while (text[length])
        ++length;
    return length;
}

bool SameScriptIdentifier(const char* left, const char* right)
{
    const unsigned int length = ScriptTextLength(left);
    return length == ScriptTextLength(right) && stl::equal(left, left + length, right);
}

int FindCompilerOperator(const ScriptCompiler& compiler, unsigned char kind, unsigned char precedence)
{
    const unsigned int token = compiler.currentToken->tokenKind;
    if (!(token & OperatorTokenFlag))
        return -1;

    int index = static_cast<int>(token & ~OperatorTokenFlag);
    const char* spelling = compiler.operators[index].name;
    for (; index < compiler.operatorCount; ++index)
    {
        const ScriptOperatorDefinition& candidate = compiler.operators[index];
        if (CompareStrings(reinterpret_cast<const unsigned char*>(candidate.name),
                           reinterpret_cast<const unsigned char*>(spelling)) != 0)
            break;
        if (candidate.kind == kind && candidate.precedence == precedence)
            return index;
    }
    return -1;
}

void CopyCompilerOperator(ScriptFunctionCallRequest& request, const char* name)
{
    stl::copy(name, name + ScriptTextLength(name) + 1, request.name);
}

int ReportBinaryOperatorError(
    ScriptCompiler& compiler, short status, const char* name, bool indexOperator)
{
    if (status == ConversionNotFound)
        return ReportScriptCompileError(
            &compiler, indexOperator ? "Index operator %s can not be applied."
                                     : "Infix operator %s can not be applied.", name);
    return ReportScriptCompileError(
        &compiler, status == FirstOperandRequiresAddress ? "Operand 1 of %s operator must be address"
                               : "Operand 2 of %s operator must be address", name);
}

enum
{
    ValueTypeMask = 0xfeff,
    EmitStackAdjustments = 1,
    EmitSourceLines = 2,
    TypeTokenFlag = 0x80000,
    SequenceSeparatorToken = 0x20007,
    OpeningBraceToken = 0x20008,
    ClosingBraceToken = 0x20009,
    ReturnToken = 0x2000f,
    CleanupOpcode = 10,
    AdjustedCleanupOpcode = 11,
    SourceLineOpcode = 0x17
};

#pragma pack(push, 1)
struct ScriptAdjustedCleanupInstruction
{
    unsigned char opcode;
    unsigned short operation;
    int stackAdjustment;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptSourceLineInstruction
{
    unsigned char opcode;
    unsigned int line;
};
#pragma pack(pop)

unsigned int LocalValueSize(const ScriptCompiler& compiler, unsigned short type)
{
    if (type == 0)
        return 0;
    if (type & ReferenceTypeFlag)
        return ReferenceValueSize;
    return compiler.types[type & ValueTypeMask].valueSize;
}

template<class Instruction>
static void AppendSequenceInstruction(BytecodeBuffer& bytecode, const Instruction& instruction)
{
    if (bytecode.ReserveForAppend(sizeof(instruction)))
        return;
    CopyMemory(bytecode.data + bytecode.size, &instruction, sizeof(instruction));
    bytecode.size += sizeof(instruction);
}

void EmitScriptLocalCleanup(ScriptCompiler& compiler, unsigned short type)
{
    if (type & ReferenceTypeFlag)
    {
        ScriptCleanupInstruction instruction = {CleanupOpcode, compiler.valueReferenceType};
        AppendSequenceInstruction(compiler.bytecode, instruction);
        return;
    }
    const unsigned short operation = compiler.types[type & ValueTypeMask].destructor;
    if (compiler.compilationFlags & EmitStackAdjustments)
    {
        ScriptAdjustedCleanupInstruction instruction =
        {
            AdjustedCleanupOpcode,
            operation,
            -static_cast<int>(LocalValueSize(compiler, type))
        };
        AppendSequenceInstruction(compiler.bytecode, instruction);
        return;
    }
    ScriptCleanupInstruction instruction = {CleanupOpcode, operation};
    AppendSequenceInstruction(compiler.bytecode, instruction);
}

bool ReadSequenceToken(ScriptCompiler& compiler)
{
    const char* error = compiler.tokenGenerator->ReadToken(compiler.currentToken, 0x400);
    if (!error)
        return true;
    if (error == g_errorReadPastEnd)
    {
        compiler.currentToken->tokenKind = EndOfInputToken;
        return true;
    }
    return ReportScriptCompileError(&compiler, error == g_errorUnknownCharacter
        ? "Unknown character found"
        : "The token generator returned an error code (%ld).", error) != 0;
}

void EmitSequenceSourceLine(ScriptCompiler& compiler)
{
    unsigned int line;
    unsigned int column;
    compiler.tokenGenerator->GetTokenLocation(&line, &column);
    ScriptSourceLineInstruction instruction = {SourceLineOpcode, line};
    AppendSequenceInstruction(compiler.bytecode, instruction);
}

bool IsSequenceBoundary(unsigned int token, unsigned int terminator)
{
    return token == ClosingBraceToken || token == SequenceSeparatorToken ||
        token == terminator || token == EndOfInputToken;
}

enum
{
    kReferenceTypeFlag = 0x100,
    kExtendedCallFlag = 1,
    kReturnCopyStackSize = 6
};

enum class ReturnInstructionOpcode : unsigned char
{
    Call = 0x0a,
    ExtendedCall = 0x0b,
    ReturnSlotAddress = 0x0c,
    ReturnReference = 0x12,
    Return = 0x16
};

struct IndexedReturnInstruction
{
    unsigned char bytes[3];

    IndexedReturnInstruction(ReturnInstructionOpcode opcode, unsigned short functionId)
        : bytes{static_cast<unsigned char>(opcode),
                static_cast<unsigned char>(functionId), static_cast<unsigned char>(functionId >> 8)}
    {
    }
};

struct ReturnSlotInstruction
{
    unsigned char bytes[5];

    ReturnSlotInstruction(ReturnInstructionOpcode opcode, unsigned int frameOffset)
        : bytes{static_cast<unsigned char>(opcode),
                static_cast<unsigned char>(frameOffset), static_cast<unsigned char>(frameOffset >> 8),
                static_cast<unsigned char>(frameOffset >> 16), static_cast<unsigned char>(frameOffset >> 24)}
    {
    }
};

struct ExtendedReturnInstruction
{
    unsigned char bytes[7];

    ExtendedReturnInstruction(ReturnInstructionOpcode opcode, unsigned short operand, unsigned int value)
        : bytes{static_cast<unsigned char>(opcode),
                static_cast<unsigned char>(operand), static_cast<unsigned char>(operand >> 8),
                static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
                static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)}
    {
    }
};

template<class Instruction>
static void AppendReturnInstruction(BytecodeBuffer& buffer, const Instruction& instruction)
{
    if (buffer.ReserveForAppend(sizeof(instruction)))
    {
        return;
    }
    CopyMemory(buffer.data + buffer.size, &instruction, sizeof(instruction));
    buffer.size += sizeof(instruction);
}

template<class Instruction>
static void InsertReturnInstruction(BytecodeBuffer& buffer, unsigned int offset, const Instruction& instruction)
{
    if (buffer.ReserveForAppend(sizeof(instruction)))
    {
        return;
    }
    unsigned char* position = buffer.data + offset;
    MoveMemory(position + sizeof(instruction), position, buffer.size - offset);
    CopyMemory(position, &instruction, sizeof(instruction));
    buffer.size += sizeof(instruction);
}

const unsigned short kScriptReferenceFlag = 0x100;
const unsigned short kScriptValueTypeMask = 0xfeff;
const unsigned short kEmitCallStackAdjustments = 1;
const unsigned int kScriptReferenceStackSize = 6;

enum ScriptCleanupOpcode : unsigned char
{
    kCallScriptFunction = 0x0a,
    kCallScriptFunctionWithAdjustment = 0x0b
};

#pragma pack(push, 1)
struct ScriptIndexedInstruction
{
    unsigned char opcode;
    unsigned short index;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ScriptIndexedOperandInstruction
{
    unsigned char opcode;
    unsigned short index;
    int operand;
};
#pragma pack(pop)

template<class Instruction>
static void AppendCleanupInstruction(BytecodeBuffer& buffer, const Instruction& instruction)
{
    if (buffer.ReserveForAppend(sizeof(instruction)))
        return;

    CopyMemory(buffer.data + buffer.size, &instruction, sizeof(instruction));
    buffer.size += sizeof(instruction);
}

void AdjustCompilerStack(ScriptCompiler& compiler, int adjustment)
{
    compiler.currentStackSize = static_cast<int>(
        static_cast<unsigned int>(compiler.currentStackSize) + static_cast<unsigned int>(adjustment));
    if (compiler.maximumStackSize < compiler.currentStackSize)
        compiler.maximumStackSize = compiler.currentStackSize;
}
}

char* ScriptOperatorDefinition::Initialize(const char* source, unsigned char operatorPrecedence,
    unsigned char operatorKind, unsigned char operatorAssociativity)
{
    precedence = operatorPrecedence;
    kind = operatorKind;
    associativity = operatorAssociativity;
    if (operatorKind != PairedOperatorKind)
    {
        return CopyString(name, source);
    }

    // A paired operator stores its closing spelling right after the opening one.
    CopyString(name, source);
    const char* closingText = source + StringLength(source) + 1;
    const int openingLength = StringLength(source);
    return CopyString(name + openingLength + 1, closingText);
}

ScriptCompiler::ScriptCompiler()
{
    status = kCompilerInitialStatusText;
    types = nullptr;
    typeCount = 0;
    operatorCount = 0;
    functions = nullptr;
    functionCount = 0;
    constantDefinitions = nullptr;
    constantCount = 0;
    localSymbols = nullptr;
    tokenTable = nullptr;
    tokenGenerator = nullptr;
    currentToken = nullptr;
    compilationFlags = 0;
    pointerReferenceType = InitialPointerReferenceType;
    valueReferenceType = InitialValueReferenceType;
}

void ScriptCompiler::ReleaseStorage()
{
    if (types)
    {
        GetMemoryPool()->Free(types);
        types = nullptr;
    }
    if (functions)
    {
        GetMemoryPool()->Free(functions);
        functions = nullptr;
    }
    if (tokenTable)
    {
        GetMemoryPool()->Free(tokenTable);
        tokenTable = nullptr;
    }
    if (currentToken)
    {
        GetMemoryPool()->Free(currentToken);
        currentToken = nullptr;
    }
    bytecode.ReleaseStorage();
}

ScriptTypeDefinition* ScriptCompiler::FindType(const char* name, int* hasAsterisk)
{
    for (unsigned int index = 1; index < typeCount; ++index)
    {
        ScriptTypeDefinition& type = types[index];
        unsigned int length = strlen(type.name);
        if (!length || strncmp(name, type.name, length) != 0)
            continue;
        if (name[length] == '\0')
        {
            *hasAsterisk = 0;
            return &type;
        }
        if (name[length] == '*' && name[length + 1] == '\0')
        {
            *hasAsterisk = 1;
            return &type;
        }
    }
    return nullptr;
}

unsigned int ScriptCompiler::CalculateCallStackAdjustment(const ScriptFunctionSignature* function)
{
    unsigned int adjustment = ScriptValueSize(types, function->returnType);
    for (unsigned int argument = 0; argument < function->argumentCount; ++argument)
        adjustment -= ScriptValueSize(types, function->argumentTypes[argument]);
    if (function->hasExtraStackAdjustment)
        adjustment -= function->extraStackAdjustment;
    return adjustment;
}

ScriptFunctionSignature* ScriptCompiler::ResolveFunctionCall(
    ScriptFunctionSignature* requested, ScriptConversionPlan* output)
{
    int bestCost = MaximumCallConversionCost;
    int previousCost = MaximumCallConversionCost;
    int bestIndex = -1;
    int previousIndex = -1;
    ScriptConversionPlan plan;
    for (int index = 0; index < functionCount; ++index)
    {
        ScriptFunctionSignature& candidate = functions[index];
        if (requested->argumentCount != candidate.argumentCount ||
            CompareStrings(reinterpret_cast<const unsigned char*>(requested->name),
                           reinterpret_cast<const unsigned char*>(candidate.name)) != 0)
            continue;
        int totalCost = 0;
        unsigned int argument = 0;
        for (; argument < candidate.argumentCount; ++argument)
        {
            unsigned int conversionCost;
            if (!FindTypeConversion(requested->argumentTypes[argument], candidate.argumentTypes[argument],
                                    &plan.argumentConversions[argument], &conversionCost))
                break;
            totalCost = static_cast<int>(static_cast<unsigned int>(totalCost) + conversionCost);
        }
        if (argument != candidate.argumentCount)
            continue;
        plan.flags = 0;
        if (totalCost != -1 && totalCost <= bestCost)
        {
            previousCost = bestCost;
            previousIndex = bestIndex;
            bestCost = totalCost;
            bestIndex = index;
            *output = plan;
        }
    }
    if (bestIndex == -1)
        return nullptr;
    if (previousIndex != -1 && bestCost == previousCost)
    {
        ReportScriptCompileError(this, "Cannot resolve function call for %s", requested->name);
        return nullptr;
    }
    return &functions[bestIndex];
}

int IsValidScriptIdentifier(const char* text)
{
    if (!IsIdentifierLetter(*text))
        return false;
    ++text;
    int length = 1;
    for (;;)
    {
        if (!IsIdentifierLetter(*text) && !(*text >= '0' && *text <= '9'))
        {
            while (*text == ' ')
                ++text;
            return *text == '\0';
        }
        ++text;
        if (++length > MaximumIdentifierLength)
            return false;
    }
}

void* ScriptCompiler::CompileWithParameterString(void* tokenizer, unsigned int* resultSize, void* output,
                                               const char* parameterString)
{
    ScriptParameterSignature parameters;
    parameters.flags = InitialParameterFlags;
    parameters.type = UnspecifiedParameterType;
    for (ScriptParameterEntry& entry : parameters.entries)
        entry.flags = InitialParameterFlags;
    if (ParseParameterSignature(&parameters, parameterString))
        return Compile(tokenizer, resultSize, output, &parameters);
    diagnosticOutput = static_cast<CFile*>(output);
    printf(kParameterParseFailureText);
    if (diagnosticOutput)
        diagnosticOutput->Write(kParameterParseFailureText,
                                strlen(kParameterParseFailureText), nullptr);
    return nullptr;
}

void* ScriptCompiler::Compile(void* tokenizer, unsigned int* resultSize, void* output, const void* parameters)
{
    ScriptParameterSignature signature = *static_cast<const ScriptParameterSignature*>(parameters);
    if (signature.flags && !signature.returnIsOut)
        signature.flags |= kReferenceType;

    diagnosticOutput = static_cast<CFile*>(output);
    localSymbols = nullptr;
    currentStackSize = 0;
    scope = 0;
    parenthesisDepth = 0;
    braceDepth = 0;
    diagnosticBuffer[0] = 0;
    loopDepth = 0;
    frameDepth = 0;
    outputMarker = 0;
    outputExtended = 0;
    initialFrameSize = 0;
    outputStackSize = 0;
    outputBytecodeSize = 0;
    usesExtendedCalls = 0;
    returnType = 0;
    stl::fill(parameterTypes, parameterTypes + 16, 0);
    parameterCount = 0;
    compilationFlags = kCompilationActive;
    debugSourceName[0] = 0;
    debugVariableCount = 0;
    debugReserved = 0;

    if (!InitializeParameters(&signature))
    {
        const char* message = g_parameterSignatureErrorText;
        printf(message);
        if (diagnosticOutput)
            diagnosticOutput->Write(message, strlen(message), nullptr);
        compilationFlags = 0;
        return nullptr;
    }

    TextLexer* lexer = static_cast<TextLexer*>(tokenizer);
    if (!lexer->InitializeKeywords(tokenTable))
    {
        compilationFlags = 0;
        return nullptr;
    }
    tokenGenerator = lexer;
    const char* error = lexer->ReadToken(currentToken, kTokenBufferSize);
    if (error)
    {
        if (error == g_errorReadPastEnd)
            currentToken->tokenKind = kEndOfInputToken;
        else
            ReportScriptCompileError(this, error == g_errorUnknownCharacter ? "Unknown character found" :
                "The token generator returned an error code (%ld).", error);
    }

    int parsed;
    int statementCount;
    if (currentToken->tokenKind == kEndOfInputToken)
        parsed = 1;
    else if (currentToken->tokenKind == kScriptOpeningBraceToken)
    {
        scope = -1;
        parsed = CompileStatement(nullptr);
    }
    else
        parsed = CompileStatementSequence(&statementCount);

    while (localSymbols)
    {
        ScriptLocalSymbol* symbol = localSymbols;
        localSymbols = symbol->next;
        delete symbol;
    }

    if (!parsed)
    {
        while (loopDepth)
        {
            ScriptLoopContext& loop = loopContexts[loopDepth - 1];
            if (loop.breakJumpOffsets)
            {
                GetMemoryPool()->Free(loop.breakJumpOffsets);
                loop.breakJumpOffsets = nullptr;
            }
            --loopDepth;
        }
        compilationFlags = 0;
        bytecode.ReleaseStorage();
        return nullptr;
    }

    unsigned char terminator = kEndScript;
    if (bytecode.data && bytecode.data[bytecode.size - 1] == terminator)
        CopyMemory(&terminator, bytecode.data + bytecode.size - 1, 1);
    else if (g_variantSelectionError && !bytecode.ReserveForAppend(1))
    {
        CopyMemory(bytecode.data + bytecode.size, &terminator, 1);
        ++bytecode.size;
    }

    outputMarker = kCompiledScriptMarker;
    outputStackSize = maximumStackSize;
    outputBytecodeSize = bytecode.size;
    outputExtended = (compilationFlags & kDebugMetadata) != 0;
    compilationFlags = 0;
    const unsigned int extensionSize = outputExtended
        ? debugVariableCount * sizeof(ScriptDebugVariable) + kDebugMetadataHeaderSize : 0;
    void* allocation = GetMemoryPool()->Allocate(
        outputBytecodeSize + sizeof(ScriptBytecodeHeader) + extensionSize);
    if (!allocation)
        return nullptr;

    *static_cast<ScriptBytecodeHeader*>(allocation) = MakeScriptBytecodeHeader(*this);
    unsigned char* compiled = static_cast<unsigned char*>(allocation);
    if (outputExtended)
    {
        CopyScriptDebugMetadata(compiled + sizeof(ScriptBytecodeHeader), *this, extensionSize);
        *resultSize = sizeof(ScriptBytecodeHeader) + extensionSize;
    }
    else
        *resultSize = sizeof(ScriptBytecodeHeader);

    CopyMemory(compiled + *resultSize, bytecode.data, bytecode.size);
    *resultSize += bytecode.size;
    ReportScriptError(compiled, 0);
    bytecode.ReleaseStorage();
    return compiled;
}

int ReportScriptCompileError(ScriptCompiler* compiler, const char* format, ...)
{
    unsigned int line;
    unsigned int column;
    compiler->tokenGenerator->GetTokenLocation(&line, &column);
    const char* name = compiler->tokenGenerator->GetDelegatedByteString();
    if (!name)
        name = &kDiagnosticLocationEmptyPrefix;
    sprintf(compiler->diagnosticBuffer, "%s(%lu, %lu): ", name, line, column);
    va_list arguments;
    va_start(arguments, format);
    int prefixLength = strlen(compiler->diagnosticBuffer);
    vsprintf(compiler->diagnosticBuffer + prefixLength, format, arguments);
    va_end(arguments);
    if (compiler->diagnosticOutput)
    {
        compiler->diagnosticOutput->Write(compiler->diagnosticBuffer, strlen(compiler->diagnosticBuffer), nullptr);
        compiler->diagnosticOutput->Write("\r\n", 2, nullptr);
    }
    return 0;
}

int ScriptCompiler::ReadNextToken()
{
    const char* error = tokenGenerator->ReadToken(currentToken, ScriptTokenCapacity);
    if (!error)
        return true;
    if (error == g_errorReadPastEnd)
    {
        currentToken->tokenKind = ScriptEndToken;
        return true;
    }
    return ReportScriptCompileError(this, error == g_errorUnknownCharacter
        ? "Unknown character found" : "The token generator returned an error code (%ld).", error);
}

int ScriptCompiler::ParseParameterSignature(ScriptParameterSignature* signature, const char* text)
{
    const char* cursor = text;
    SkipSignatureSpaces(cursor);
    char typeName[MaximumSignatureWordLength + 1];
    ReadSignatureWord(cursor, typeName);
    int hasAsterisk;
    if (strcmp(typeName, g_scriptVoidTypeName) == 0)
    {
        signature->flags = 0;
    }
    else
    {
        ScriptTypeDefinition* type = FindType(typeName, &hasAsterisk);
        if (!type)
            return false;
        signature->flags = type->typeId;
        signature->returnIsOut = ConsumeOutModifier(cursor);
    }
    signature->type = 0;
    for (ScriptParameterEntry* parameter = signature->entries; *cursor == ','; ++parameter)
    {
        ++cursor;
        SkipSignatureSpaces(cursor);
        ReadSignatureWord(cursor, typeName);
        const bool pointer = *cursor == '*';
        if (pointer)
        {
            ++cursor;
        }
        else
        {
            parameter->isOut = ConsumeOutModifier(cursor);
        }
        ScriptTypeDefinition* type = FindType(typeName, &hasAsterisk);
        if (!type)
            return false;
        parameter->flags = type->typeId | (pointer ? ReferenceTypeBit : 0);
        SkipSignatureSpaces(cursor);
        ReadSignatureWord(cursor, parameter->name);
        if (!IsValidScriptIdentifier(parameter->name))
            return false;
        ++signature->type;
    }
    return *cursor == 0;
}

int ScriptCompiler::InitializeParameters(const ScriptParameterSignature* signature)
{
    if (signature->flags == 0)
    {
        returnType = 0;
        parameterFrameSize = 0;
    }
    else
    {
        if (!RegisterScriptParameter(*this, kEmptyTextLiteral, signature->flags, 0))
            return false;
        returnType = signature->flags | (signature->returnIsOut ? OutParameterBit : 0);
        parameterFrameSize = ScriptParameterValueSize(types, signature->flags);
    }
    for (int index = 0; static_cast<short>(index) < signature->type; ++index)
    {
        const ScriptParameterEntry& parameter = signature->entries[static_cast<short>(index)];
        if (!RegisterScriptParameter(*this, parameter.name, parameter.flags, parameterFrameSize))
            return false;
        parameterTypes[static_cast<short>(index)] = parameter.flags | (parameter.isOut ? OutParameterBit : 0);
        parameterFrameSize += ScriptParameterValueSize(types, localSymbols->type);
    }
    const unsigned int frameSize = parameterFrameSize;
    const unsigned short inputParameterCount = signature->type;
    initialFrameSize = frameSize;
    localBytes = frameSize;
    currentStackSize = frameSize;
    maximumStackSize = frameSize;
    parameterCount = inputParameterCount;
    return true;
}

int ScriptCompiler::ApplyTypeConversion(unsigned int sourceType, unsigned int targetType,
    int start, int end, unsigned int conversion)
{
    if (conversion == ScriptReferenceToValue)
    {
        ScriptStackCommand original;
        original.opcode = ScriptLoadReference;
        if (bytecode.data && bytecode.data[start] == original.opcode)
            CopyMemory(&original, bytecode.data + start, sizeof(original));
        else if (g_variantSelectionError)
            return false;
        if (end != start + sizeof(original))
            return false;
        ScriptValueCommand replacement = {ScriptLoadValue, original.stackAdjustment};
        const int removedSize = sizeof(original) - sizeof(replacement);
        if (!bytecode.ReserveForAppend(-removedSize))
        {
            MoveMemory(bytecode.data + start + sizeof(replacement), bytecode.data + start + sizeof(original),
                bytecode.size - start - sizeof(original));
            CopyMemory(bytecode.data + start, &replacement, sizeof(replacement));
            bytecode.size -= removedSize;
        }
    }
    else if (conversion == ScriptValueToReference)
    {
        ScriptShortCommand command = {ScriptConvertReference, types[targetType & ScriptTypeMask].referenceConversion};
        InsertScriptCommand(bytecode, end, command);
    }
    else if (conversion)
    {
        if (compilationFlags & ScriptDetailedCalls)
        {
            ScriptStackCommand command = {ScriptStackCall, static_cast<unsigned short>(conversion),
                static_cast<int>(ScriptConversionValueSize(types, targetType) - ScriptConversionValueSize(types, sourceType))};
            InsertScriptCommand(bytecode, end, command);
        }
        else
        {
            ScriptShortCommand command = {ScriptCall, static_cast<unsigned short>(conversion)};
            InsertScriptCommand(bytecode, end, command);
        }
    }
    const unsigned int targetSize = ScriptConversionValueSize(types, targetType);
    const unsigned int sourceSize = ScriptConversionValueSize(types, sourceType);
    currentStackSize = static_cast<unsigned int>(currentStackSize) + targetSize - sourceSize;
    maximumStackSize = stl::max(maximumStackSize, currentStackSize);
    return true;
}

unsigned int ScriptCompiler::ResolveAndEmitFunctionCall(ScriptFunctionCallRequest* request,
                                                       unsigned short* resultType)
{
    ScriptConversionPlan conversions;
    const ScriptFunctionSignature* function =
        ResolveFunctionCall(reinterpret_cast<ScriptFunctionSignature*>(request), &conversions);
    if (!function)
        return NoMatchingFunction;

    if (function->hasExtraStackAdjustment)
        usesExtendedCalls = 1;

    for (int index = static_cast<int>(request->argumentCount) - 1; index >= 0; --index)
    {
        if (!ApplyTypeConversion(request->argumentTypes[index], function->argumentTypes[index],
                                 request->argumentPositions[index], request->argumentPositions[index + 1],
                                 conversions.argumentConversions[index]))
            return index + 1;
    }

    if (function->hasExtraStackAdjustment)
    {
        const ScriptExtraCallInstruction instruction =
            {CallFunctionWithExtraStackAdjustment, function->functionId, function->extraStackAdjustment};
        AppendInstruction(bytecode, instruction);
    }
    else if (compilationFlags & ExtendedCallFlag)
    {
        const ScriptAdjustedCallInstruction instruction =
            {CallFunctionWithStackAdjustment, function->functionId, function->stackAdjustment};
        AppendInstruction(bytecode, instruction);
    }
    else
    {
        const ScriptCallInstruction instruction = {CallFunction, function->functionId};
        AppendInstruction(bytecode, instruction);
    }

    if (function->hasExtraStackAdjustment)
        AdjustStack(*this, function->extraStackAdjustment);
    AdjustStack(*this, function->stackAdjustment);

    *resultType = function->returnType;
    return static_cast<unsigned int>(currentStackSize) & UpperWordMask;
}

int ScriptCompiler::CompileConstant(unsigned int requestedType, unsigned short* sourceType)
{
    const ScriptLiteralBinding* binding;
    switch (currentToken->tokenKind)
    {
        case IntegerLiteralToken:
            binding = &integerLiteral;
            break;
        case RealLiteralToken:
            binding = &realLiteral;
            break;
        case StringLiteralToken:
            binding = &stringLiteral;
            break;
        case FalseLiteralToken:
        case TrueLiteralToken:
            binding = &booleanLiteral;
            break;
        default:
            if (!(currentToken->tokenKind & NamedConstantTokenFlag))
                return false;
            binding = &integerLiteral;
            break;
    }

    const ScriptTypeConversion* conversion = nullptr;
    const unsigned short destinationType = static_cast<unsigned short>(requestedType);
    if (destinationType != 0 && binding->type != destinationType)
    {
        const ScriptTypeDefinition& definition = types[binding->type & TypeIndexMask];
        for (unsigned int index = 0; index < definition.conversionCount; ++index)
        {
            if (definition.conversions[index].destinationType == destinationType)
            {
                conversion = &definition.conversions[index];
                break;
            }
        }
        if (!conversion)
            return false;
    }

    const unsigned int kind = currentToken->tokenKind;
    const LexerNumber* number = reinterpret_cast<const LexerNumber*>(currentToken);
    ScriptConstantInstruction instruction;
    if (kind == StringLiteralToken)
    {
        instruction.string.opcode = StringConstantInstruction;
        instruction.string.operationId = binding->operationId;
        stl::fill(instruction.string.text, instruction.string.text + sizeof(instruction.string.text), '\0');
        const char* text = reinterpret_cast<const LexerStringToken*>(currentToken)->text;
        const stl::string literal(text);
        stl::copy(literal.c_str(), literal.c_str() + literal.size() + 1, instruction.string.text);
        const short byteCount = static_cast<short>(literal.size() + sizeof(ScriptWordInstruction) + 1);
        AppendSizedScriptInstruction(bytecode, instruction.string, byteCount);
    }
    else if (kind == RealLiteralToken)
    {
        instruction.real.value = ReadRealLiteralValue(*number);
        instruction.real.operationId = binding->operationId;
        instruction.real.opcode = RealConstantInstruction;
        AppendSizedScriptInstruction(bytecode, instruction.real);
    }
    else if (kind == FalseLiteralToken || kind == TrueLiteralToken)
    {
        instruction.boolean.operationId = binding->operationId;
        instruction.boolean.opcode = BooleanConstantInstruction;
        instruction.boolean.value = kind == TrueLiteralToken;
        AppendSizedScriptInstruction(bytecode, instruction.boolean);
    }
    else
    {
        instruction.integer.value = kind == IntegerLiteralToken ? number->valueWords[0] :
            constantDefinitions[kind & ~NamedConstantTokenFlag].value;
        instruction.integer.operationId = binding->operationId;
        instruction.integer.opcode = IntegerConstantInstruction;
        AppendSizedScriptInstruction(bytecode, instruction.integer);
    }

    if (conversion)
    {
        instruction.conversion.operand = conversion->flags;
        instruction.conversion.opcode = ConvertValueInstruction;
        AppendSizedScriptInstruction(bytecode, instruction.conversion);
    }

    *sourceType = binding->type;
    if (static_cast<unsigned short>(requestedType) == 0)
        requestedType = binding->type;

    unsigned int stackBytes = 0;
    if (static_cast<unsigned short>(requestedType) != 0)
    {
        stackBytes = requestedType & ReferenceTypeFlag ? ReferenceStackBytes :
            types[requestedType & TypeIndexMask].valueSize;
    }
    AddCompilerStackBytes(*this, stackBytes);
    return ReadNextToken();
}

int ScriptCompiler::CompileFunctionCall(unsigned short* resultType, const char* name,
    unsigned int receiverType, unsigned int receiverPosition)
{
    char functionName[40];
    ScriptFunctionCallRequest request;
    request.extraStackAdjustment = 0;
    request.hasExtraStackAdjustment = 0;
    CopyString(functionName, name);

    if (currentToken->tokenKind == IdentifierToken && !AdvanceCompilerToken(*this))
        return false;

    unsigned int argumentCount = 0;
    if (static_cast<unsigned short>(receiverType) != 0)
    {
        argumentCount = 1;
        request.argumentPositions[0] = receiverPosition;
        request.argumentTypes[0] = static_cast<unsigned short>(receiverType);
    }

    if (currentToken->tokenKind == LeftParenthesisToken)
    {
        if (!AdvanceCompilerToken(*this))
            return false;

        while (currentToken->tokenKind != RightParenthesisToken && argumentCount < MaximumCallArguments)
        {
            request.argumentPositions[argumentCount] = bytecode.size;
            if (!CompileExpression(expressionMode, &request.argumentTypes[argumentCount]))
                return false;
            if (request.argumentTypes[argumentCount] == 0)
            {
                return ReportScriptCompileError(this, "Parm %d of function %s has no value.",
                    argumentCount + 1, functionName);
            }

            ++argumentCount;
            if (currentToken->tokenKind == CommaToken)
            {
                if (!AdvanceCompilerToken(*this))
                    return false;
            }
            else if (currentToken->tokenKind != RightParenthesisToken)
            {
                return ReportScriptCompileError(this, "Right bracket or comma expected");
            }
        }

        if (currentToken->tokenKind != RightParenthesisToken)
            return ReportScriptCompileError(this, "Too many parameters for function.");
        if (!AdvanceCompilerToken(*this))
            return false;
    }

    request.argumentPositions[argumentCount] = bytecode.size;
    request.argumentCount = static_cast<unsigned short>(argumentCount);
    int match = -1;
    if (static_cast<unsigned short>(receiverType) == 0)
    {
        CopyString(request.name, functionName);
        match = static_cast<short>(ResolveAndEmitFunctionCall(&request, resultType));
    }
    else
    {
        unsigned short qualifiedType = static_cast<unsigned short>(receiverType);
        do
        {
            const ScriptTypeDefinition& definition = types[qualifiedType & TypeIndexMask];
            const int typeNameLength = StringLength(definition.name);
            const int functionNameLength = StringLength(functionName);
            if (static_cast<unsigned int>(typeNameLength + functionNameLength + 3) <= sizeof(request.name))
            {
                CopyString(request.name, definition.name);
                AppendString(request.name, "::");
                AppendString(request.name, functionName);
                match = static_cast<short>(ResolveAndEmitFunctionCall(&request, resultType));
                if (match >= 0)
                    break;
            }
            qualifiedType = definition.nextCompatibleType;
        }
        while (qualifiedType != 0);
    }

    if (match == -1)
        return ReportScriptCompileError(this, "No matching function with name %s", request.name);
    if (match > 0)
    {
        return ReportScriptCompileError(this, "Param %d of %s type mismatch: address is required.",
            match, request.name);
    }
    return true;
}

int ScriptCompiler::CompileVariableDeclarations(ScriptTypeDefinition* typeInfo)
{
    for (;;)
    {
        if (currentToken->tokenKind != IdentifierToken)
            return ReportScriptCompileError(this, "Identifier expected");

        char name[40];
        const stl::string variableName(currentToken->text);
        if (variableName.size() >= sizeof(name))
            return ReportScriptCompileError(this, "Too long variable name: %s", currentToken->text);
        stl::copy(variableName.c_str(), variableName.c_str() + variableName.size() + 1, name);

        ScriptLocalSymbol* variable = new ScriptLocalSymbol;
        variable->scope = scope;
        variable->frameOffset = localBytes;
        variable->enabled = 1;
        variable->type = typeInfo->typeId;
        stl::copy(variableName.c_str(), variableName.c_str() + variableName.size() + 1, variable->name);

        ScriptLocalSymbol* previous = localSymbols;
        for (; previous; previous = previous->next)
        {
            if (stl::string(previous->name) != variable->name)
                continue;

            if (previous->scope >= variable->scope)
            {
                delete variable;
                return ReportScriptCompileError(this, "Variable already declared: %s", name);
            }
            break;
        }

        variable->next = localSymbols;
        variable->previousVersion = previous;
        localSymbols = variable;

        if ((compilationFlags & EmitDebugVariablesFlag) &&
            debugVariableCount < sizeof(debugVariables) / sizeof(debugVariables[0]))
        {
            ScriptDebugVariable& entry = debugVariables[debugVariableCount];
            CopyString(entry.name, variable->name);
            entry.frameOffset = variable->frameOffset;
            entry.scope = variable->scope;
            entry.type = variable->type;
            ++debugVariableCount;
        }
        localBytes += typeInfo->valueSize;

        if (!AdvanceCompilerToken(*this))
            return ReportScriptCompileError(this, "Unexpected end of file.");

        if (currentToken->tokenKind == assignmentToken)
        {
            if (!AdvanceCompilerToken(*this))
                return ReportScriptCompileError(this, "Constant expected after %s=", name);
            if (!IsLiteralToken(currentToken->tokenKind))
                return ReportScriptCompileError(this, "Constant expected after %s=", name);

            unsigned short constantType;
            if (!CompileConstant(typeInfo->typeId, &constantType))
            {
                return ReportScriptCompileError(this,
                    "Type %s can not be constructed with this constant", typeInfo->name);
            }
        }
        else
        {
            if (!typeInfo->defaultConstructor)
            {
                return ReportScriptCompileError(this,
                    "Variable of type %s hasn't void constructor.", typeInfo->name);
            }
            const ScriptWordInstruction instruction = {DefaultConstructInstruction, typeInfo->defaultConstructor};
            AppendSizedScriptInstruction(bytecode, instruction);
            AddCompilerStackBytes(*this, typeInfo->valueSize);
        }

        if (currentToken->tokenKind == SemicolonToken)
            return AdvanceCompilerToken(*this);
        if (currentToken->tokenKind != CommaToken)
            return ReportScriptCompileError(this, "Comma or semicolon expected.");
        if (!AdvanceCompilerToken(*this))
            return ReportScriptCompileError(this, "Variable name expected after comma.");
    }
}

int ScriptCompiler::CompilePrimaryExpression(unsigned short* resultType)
{
    const unsigned int token = currentToken->tokenKind;
    if (token & LiteralTokenFlag)
        return CompileConstant(0, resultType);

    if (token == MemberAccessToken || token == IdentifierToken)
    {
        const bool implicitThis = token == MemberAccessToken;
        const char* name = implicitThis ? kImplicitReceiverName : currentToken->text;
        if (!implicitThis && ScriptTextLength(name) > MaximumExpressionIdentifierLength)
            return ReportScriptCompileError(this, "Too long identifier: %s", name);

        ScriptLocalSymbol* symbol = localSymbols;
        for (; symbol; symbol = symbol->next)
        {
            if (SameScriptIdentifier(symbol->name, name))
                break;
        }
        if (!symbol)
            return CompileFunctionCall(resultType, name, 0, 0);

        const ScriptTypeDefinition& type = types[symbol->type & TypeWithoutPointerMask];
        if (symbol->type & PointerTypeFlag)
        {
            const ScriptReferenceInstruction instruction =
                {LoadReferenceOpcode, pointerReferenceType, symbol->frameOffset};
            AppendScriptInstruction(bytecode, instruction);
            currentStackSize += MinimumValueStackSize;
        }
        else
        {
            const ScriptReferenceInstruction instruction =
                {LoadReferenceOpcode, type.referenceConversion, symbol->frameOffset};
            AppendScriptInstruction(bytecode, instruction);
            currentStackSize += type.valueSize > MinimumValueStackSize
                ? type.valueSize : MinimumValueStackSize;
        }
        if (currentStackSize > maximumStackSize)
            maximumStackSize = currentStackSize;

        *resultType = symbol->type;
        return implicitThis ? 1 : (AdvanceCompilerToken(*this) ? 1 : 0);
    }

    if ((token >= FirstNumericOrTextLiteralToken && token <= LastNumericOrTextLiteralToken)
        || (token >= FirstBooleanLiteralToken && token <= LastBooleanLiteralToken))
        return CompileConstant(0, resultType);

    if (token != LeftParenthesisToken)
        return ReportScriptCompileError(this, "Unexpected starting token for factor.");

    ++parenthesisDepth;
    if (!AdvanceCompilerToken(*this))
        return 0;
    if (!CompileExpression(expressionMode, resultType))
        return 0;
    if (currentToken->tokenKind != RightParenthesisToken)
        return ReportScriptCompileError(this, "Missing right bracket.");

    --parenthesisDepth;
    return AdvanceCompilerToken(*this);
}

int ScriptCompiler::CompileUnaryExpression(unsigned char precedence, unsigned short* resultType)
{
    int operatorIndices[2] = {-1, -1};
    ScriptFunctionCallRequest request;
    for (int phase = 0; phase < 2; ++phase)
    {
        operatorIndices[phase] = FindCompilerOperator(
            *this, phase == 0 ? PrefixOperator : PostfixOperator, precedence);
        if (operatorIndices[phase] != -1 && !AdvanceCompilerToken(*this))
            return 0;

        if (phase == 0)
        {
            request.argumentPositions[0] = bytecode.size;
            request.extraStackAdjustment = 0;
            request.hasExtraStackAdjustment = 0;
            request.argumentCount = 1;
            if (!CompileExpression(static_cast<unsigned char>(precedence - 1), &request.argumentTypes[0]))
                return 0;
            request.argumentPositions[1] = bytecode.size;
        }
    }

    for (int phase = 0; phase < 2; ++phase)
    {
        const int index = operatorIndices[phase];
        if (index == -1)
            continue;
        if (request.argumentTypes[0] == 0)
            return ReportScriptCompileError(
                this,
                phase == 0
                    ? "Attempt to apply prefix operator %s on missing value."
                    : "Attempt to apply postfix operator %s on missing value.",
                operators[index].name);

        CopyCompilerOperator(request, operators[index].name);
        const short status = ResolveAndEmitFunctionCall(&request, &request.argumentTypes[0]);
        if (status == ConversionNotFound)
        {
            const unsigned short type = request.argumentTypes[0];
            return ReportScriptCompileError(
                this,
                phase == 0
                    ? "Prefix operator %s can not be applied to %stype %s"
                    : "Postfix operator %s can not be applied to %stype %s",
                request.name, (type & PointerTypeFlag) ? "pointer to " : kEmptyTextLiteral,
                types[type & TypeWithoutPointerMask].name);
        }
        if (status == FirstOperandRequiresAddress)
            return ReportScriptCompileError(
                this,
                phase == 0 ? "Prefix operator %s expects address" : "Postfix operator %s expects address",
                request.name);
    }

    *resultType = request.argumentTypes[0];
    return 1;
}

int ScriptCompiler::CompileExpression(int precedence, unsigned short* resultType)
{
    if (static_cast<unsigned char>(precedence) == 0)
        return CompilePrimaryExpression(resultType);

    ScriptFunctionCallRequest request = {};
    request.extraStackAdjustment = 0;
    request.hasExtraStackAdjustment = 0;
    request.returnType = 0;
    request.argumentPositions[0] = bytecode.size;
    request.argumentCount = 2;
    if (!CompileUnaryExpression(static_cast<unsigned char>(precedence), &request.argumentTypes[0]))
        return 0;
    request.argumentPositions[1] = bytecode.size;

    for (;;)
    {
        const int index = FindCompilerOperator(*this, IndexOperator, 0);
        if (index != -1)
        {
            if (!AdvanceCompilerToken(*this))
                return ReportScriptCompileError(
                    this, "Operand expected after opening %s operator", operators[index].name);
            if (!CompileExpression(expressionMode, &request.argumentTypes[1]))
                return 0;
            request.argumentPositions[2] = bytecode.size;
            if (request.argumentTypes[0] == 0 || request.argumentTypes[1] == 0)
                return ReportScriptCompileError(
                    this, "Missing operand value for index operator %s.", operators[index].name);
            if (currentToken->tokenKind != (static_cast<unsigned int>(index) | IndexClosingTokenFlag))
                return ReportScriptCompileError(
                    this, "Can't find closing symbol of %s operator.", operators[index].name);
            if (!AdvanceCompilerToken(*this))
                return 0;

            CopyCompilerOperator(request, operators[index].name);
            const short status = ResolveAndEmitFunctionCall(&request, &request.argumentTypes[0]);
            if (status == ConversionNotFound || status == FirstOperandRequiresAddress || status == SecondOperandRequiresAddress)
                return ReportBinaryOperatorError(*this, status, request.name, true);
            request.argumentPositions[1] = bytecode.size;
            continue;
        }

        if (currentToken->tokenKind != MemberAccessToken)
            break;
        if (!AdvanceCompilerToken(*this))
            return ReportScriptCompileError(this, "Identifier expected after '.'");
        if (currentToken->tokenKind != IdentifierToken)
            return ReportScriptCompileError(this, "Identifier expected after '.'");

        const char* name = currentToken->text;
        if (static_cast<unsigned int>(StringLength(name) + 1) > sizeof(request.name))
            return ReportScriptCompileError(this, "Too long identifier");

        const unsigned int receiverType = request.argumentTypes[0]
            | (static_cast<unsigned int>(request.argumentTypes[1]) << 16);
        if (!CompileFunctionCall(
                &request.argumentTypes[0], name, receiverType, request.argumentPositions[0]))
            return 0;
        request.argumentPositions[1] = bytecode.size;
    }

    int index = FindCompilerOperator(*this, InfixOperator, static_cast<unsigned char>(precedence));
    if (index == -1)
    {
        *resultType = request.argumentTypes[0];
        return 1;
    }
    if (!AdvanceCompilerToken(*this))
        return ReportScriptCompileError(this, "Operand expected after %s operator", operators[index].name);

    if (operators[index].associativity == RightAssociative)
    {
        if (!CompileExpression(precedence, &request.argumentTypes[1]))
            return 0;
        request.argumentPositions[2] = bytecode.size;
        if (request.argumentTypes[0] == 0 || request.argumentTypes[1] == 0)
            return ReportScriptCompileError(
                this, "Missing operand value for infix operator %s.", operators[index].name);
        CopyCompilerOperator(request, operators[index].name);
        const short status = ResolveAndEmitFunctionCall(&request, resultType);
        if (status == ConversionNotFound || status == FirstOperandRequiresAddress || status == SecondOperandRequiresAddress)
            return ReportBinaryOperatorError(*this, status, request.name, false);
        return 1;
    }

    for (;;)
    {
        if (!CompileUnaryExpression(static_cast<unsigned char>(precedence), &request.argumentTypes[1]))
            return ReportScriptCompileError(
                this, "Invalid operand after infix operator %s", operators[index].name);
        request.argumentPositions[2] = bytecode.size;
        CopyCompilerOperator(request, operators[index].name);
        const short status = ResolveAndEmitFunctionCall(&request, resultType);
        if (status == ConversionNotFound || status == FirstOperandRequiresAddress || status == SecondOperandRequiresAddress)
            return ReportBinaryOperatorError(*this, status, request.name, false);

        request.argumentTypes[0] = *resultType;
        request.argumentPositions[1] = request.argumentPositions[2];
        index = FindCompilerOperator(*this, InfixOperator, static_cast<unsigned char>(precedence));
        if (index == -1)
            return 1;
        if (!AdvanceCompilerToken(*this))
            return 0;
    }
}

void ScriptCompiler::EmitScopeDestructors(short requestedScope)
{
    for (ScriptLocalSymbol* symbol = localSymbols; symbol; symbol = symbol->next)
    {
        if (symbol->scope == ScopeCleanupBoundary)
            return;
        if (requestedScope != AllScopes && symbol->scope != requestedScope)
            return;
        EmitScriptLocalCleanup(*this, symbol->type);
    }
}

int ScriptCompiler::CompileStatementSequence(int* statementCount)
{
    while (currentToken->tokenKind & TypeTokenFlag)
    {
        ScriptTypeDefinition* type = &types[static_cast<unsigned short>(currentToken->tokenKind) & ValueTypeMask];
        if (!ReadSequenceToken(*this))
            return 0;
        if (compilationFlags & EmitSourceLines)
            EmitSequenceSourceLine(*this);
        if (!CompileVariableDeclarations(type))
            return 0;
    }

    unsigned int previousToken = currentToken->tokenKind;
    if (scope == 0)
    {
        ScriptStatementExpression expression;
        expression.codeOffset = bytecode.size;
        expression.hasValue = 0;
        if (!CompileStatement(&expression))
            return 0;
        if (expression.hasValue)
        {
            unsigned int token = currentToken->tokenKind;
            if (token == ClosingBraceToken || token == EndOfInputToken)
            {
                if (token == ClosingBraceToken && braceDepth == 0)
                    return ReportScriptCompileError(this, "Closing } without corresponding opening.");
                previousToken = ReturnToken;
                ScriptReturnExpression returnExpression;
                returnExpression.codeOffset = expression.codeOffset;
                returnExpression.type = expression.type;
                returnExpression.hasValue = expression.hasValue;
                returnExpression.isExplicitReturn = 0;
                if (!EmitReturn(&returnExpression))
                    return 0;
            }
            else
            {
                EmitValueCleanup(expression.type);
            }
        }
    }
    else if (!CompileStatement(nullptr))
    {
        return 0;
    }

    *statementCount = 1;
    while (!IsSequenceBoundary(currentToken->tokenKind, blockCloseOperatorToken) && previousToken != ReturnToken)
    {
        previousToken = currentToken->tokenKind;
        if (!CompileStatement(nullptr))
            return 0;
        ++*statementCount;
    }

    unsigned int token = currentToken->tokenKind;
    if (!IsSequenceBoundary(token, blockCloseOperatorToken))
    {
        ReportScriptCompileError(this, "Code after return operator - skipped.");
        token = currentToken->tokenKind;
        short skippedBraceDepth = braceDepth;
        while (token != EndOfInputToken && (token != ClosingBraceToken || skippedBraceDepth > braceDepth))
        {
            if (token == OpeningBraceToken)
                skippedBraceDepth = static_cast<short>(static_cast<unsigned short>(skippedBraceDepth) + 1);
            if (token == ClosingBraceToken)
                skippedBraceDepth = static_cast<short>(static_cast<unsigned short>(skippedBraceDepth) - 1);
            if (!ReadSequenceToken(*this))
                return 0;
            token = currentToken->tokenKind;
        }
    }
    else if (token == ClosingBraceToken && braceDepth == 0)
    {
        return ReportScriptCompileError(this, "Closing } without correspond opening.");
    }

    EmitScopeDestructors(scope);
    while (localSymbols && localSymbols->scope == scope)
    {
        ScriptLocalSymbol* symbol = localSymbols;
        localBytes -= LocalValueSize(*this, symbol->type);
        currentStackSize = static_cast<int>(static_cast<unsigned int>(currentStackSize) -
            LocalValueSize(*this, symbol->type));
        if (maximumStackSize < currentStackSize)
            maximumStackSize = currentStackSize;
        localSymbols = symbol->next;
        delete symbol;
    }

    if (scope == 0)
    {
        for (ScriptLocalSymbol* symbol = localSymbols; symbol; symbol = symbol->next)
        {
            if (strcmp(symbol->name, kEmptyTextLiteral) == 0)
            {
                if (previousToken == ReturnToken)
                    return 1;
                return ReportScriptCompileError(this, "Missing return value.");
            }
        }
    }
    return 1;
}

int ScriptCompiler::EmitReturn(ScriptReturnExpression* expression)
{
    ScriptLocalSymbol* returnSymbol = localSymbols;
    while (returnSymbol && strcmp(returnSymbol->name, kEmptyTextLiteral) != 0)
    {
        returnSymbol = returnSymbol->next;
    }

    unsigned short cleanupType = 0;
    bool cleanExpression = true;
    if (expression->type == 0)
    {
        if (expression->isExplicitReturn != 0)
        {
            if (returnSymbol)
            {
                return ReportScriptCompileError(this, "No value in return statement.");
            }
            cleanExpression = false;
        }
    }
    else if (!returnSymbol)
    {
        if (expression->isExplicitReturn != 0)
        {
            return ReportScriptCompileError(this, "Unexpected return value.");
        }
        cleanupType = expression->type;
    }
    else
    {
        ScriptFunctionSignature request;
        ScriptConversionPlan conversionPlan;
        request.extraStackAdjustment = 0;
        request.hasExtraStackAdjustment = 0;
        currentStackSize += kReturnCopyStackSize;
        maximumStackSize += kReturnCopyStackSize;
        strcpy(request.name, kAssignmentOperatorText);
        request.argumentCount = 2;
        request.argumentTypes[0] = returnSymbol->type | kReferenceTypeFlag;
        request.argumentTypes[1] = expression->type;
        request.returnType = 0;

        ScriptFunctionSignature* conversion = ResolveFunctionCall(&request, &conversionPlan);
        if (!conversion || conversion->argumentTypes[0] != request.argumentTypes[0])
        {
            return ReportScriptCompileError(this, "Can not copy return value - no suitable conversion");
        }

        if (!ApplyTypeConversion(expression->type, conversion->argumentTypes[1],
                                 expression->codeOffset, bytecode.size, conversionPlan.argumentConversions[1]))
        {
            return ReportScriptCompileError(this, "Return expression must be address");
        }

        if (returnSymbol->type & kReferenceTypeFlag)
        {
            const ExtendedReturnInstruction instruction =
            {
                ReturnInstructionOpcode::ReturnReference, pointerReferenceType, 0
            };
            InsertReturnInstruction(bytecode, expression->codeOffset, instruction);
        }
        else
        {
            const ReturnSlotInstruction instruction = {ReturnInstructionOpcode::ReturnSlotAddress, 0};
            InsertReturnInstruction(bytecode, expression->codeOffset, instruction);
        }

        if (compilationFlags & kExtendedCallFlag)
        {
            const ExtendedReturnInstruction instruction =
            {
                ReturnInstructionOpcode::ExtendedCall, conversion->functionId,
                static_cast<unsigned int>(conversion->stackAdjustment)
            };
            AppendReturnInstruction(bytecode, instruction);
        }
        else
        {
            const IndexedReturnInstruction instruction = {ReturnInstructionOpcode::Call, conversion->functionId};
            AppendReturnInstruction(bytecode, instruction);
        }

        currentStackSize += conversion->stackAdjustment;
        if (maximumStackSize < currentStackSize)
        {
            maximumStackSize = currentStackSize;
        }
        cleanupType = conversion->returnType;
    }

    if (cleanExpression)
    {
        EmitValueCleanup(cleanupType);
    }
    EmitScopeDestructors(-1);
    AppendReturnInstruction(bytecode, ReturnInstructionOpcode::Return);
    return 1;
}

int ScriptCompiler::EmitValueCleanup(unsigned short type)
{
    if (type == 0)
        return true;

    if (type & kScriptReferenceFlag)
    {
        const ScriptIndexedInstruction instruction = {kCallScriptFunction, valueReferenceType};
        AppendCleanupInstruction(bytecode, instruction);
        AdjustCompilerStack(*this, -static_cast<int>(kScriptReferenceStackSize));
        return true;
    }

    const ScriptTypeDefinition& valueType = types[type & kScriptValueTypeMask];
    if (compilationFlags & kEmitCallStackAdjustments)
    {
        const ScriptIndexedOperandInstruction instruction = {
            kCallScriptFunctionWithAdjustment, valueType.destructor, -static_cast<int>(valueType.valueSize)};
        AppendCleanupInstruction(bytecode, instruction);
    }
    else
    {
        const ScriptIndexedInstruction instruction = {kCallScriptFunction, valueType.destructor};
        AppendCleanupInstruction(bytecode, instruction);
    }

    AdjustCompilerStack(*this, -static_cast<int>(valueType.valueSize));
    return true;
}

void ExtractLeadingLineComment(const char* input, char* output)
{
    stl::string text;
    const char* cursor = input;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r')
        ++cursor;
    if (cursor[0] == '/' && cursor[1] == '/')
    {
        cursor += 2;
        const char* carriageReturn = FindStringCharacter(const_cast<char*>(cursor), '\r');
        const char* lineFeed = FindStringCharacter(const_cast<char*>(cursor), '\n');
        const char* end = cursor + strlen(cursor);
        if (carriageReturn)
            end = carriageReturn;
        if (lineFeed && lineFeed < end)
            end = lineFeed;
        text.assign(cursor, end);
    }
    memcpy(output, text.c_str(), text.size() + 1);
}

void* CompileScriptWithParameterString(char* source, const char* parameters, unsigned int* resultSize)
{
    TextLexer lexer(source, 0, 2);
    void* compiled = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, resultSize, g_scriptCompilationOutput, parameters);
    lexer.TextLexer::GetTokenLocation(
        &g_lastScriptTokenLocationFirstComponent, &g_lastScriptTokenLocationSecondComponent);
    return compiled;
}

void ScriptCompiler::BuildTokenTable()
{
    unsigned int namedTypeCount = 0;
    for (unsigned int index = 1; index < static_cast<unsigned int>(typeCount); ++index)
    {
        if (types[index].name[0])
            ++namedTypeCount;
    }

    unsigned int capacity = operatorCount + constantCount + namedTypeCount + kTokenTableExtraCapacity;
    tokenTable = static_cast<LexerKeywordEntry*>(GetMemoryPool()->Allocate(capacity * sizeof(LexerKeywordEntry)));
    if (!tokenTable)
    {
        status = g_outOfMemoryError;
        return;
    }

    int used = 0;
    AppendScriptToken(tokenTable, used, kDirectoryAndExtensionDot, kDotKeyword);
    AppendScriptToken(tokenTable, used, kCommaTokenDelimiters, kCommaKeyword);
    AppendScriptToken(tokenTable, used, kSemicolonToken, kSemicolonKeyword);
    AppendScriptToken(tokenTable, used, kOpeningParenthesisText, kOpeningParenthesisKeyword);
    AppendScriptToken(tokenTable, used, kClosingParenthesisToken, kClosingParenthesisKeyword);
    AppendScriptToken(tokenTable, used, kSubscriptOperatorText, kOpeningSubscriptKeyword);
    AppendScriptToken(tokenTable, used, kClosingSquareBracketText, kClosingSubscriptKeyword);
    AppendScriptToken(tokenTable, used, kOpeningBraceToken, kOpeningBraceKeyword);
    AppendScriptToken(tokenTable, used, kClosingBraceToken, kClosingBraceKeyword);
    AppendScriptToken(tokenTable, used, kScriptIfKeyword, kIfKeyword);
    AppendScriptToken(tokenTable, used, kScriptThenKeyword, kThenKeyword);
    AppendScriptToken(tokenTable, used, kScriptElseKeyword, kElseKeyword);
    AppendScriptToken(tokenTable, used, kScriptWhileKeyword, kWhileKeyword);
    AppendScriptToken(tokenTable, used, kScriptDoKeyword, kDoKeyword);
    AppendScriptToken(tokenTable, used, kScriptReturnKeyword, kReturnKeyword);
    AppendScriptToken(tokenTable, used, kScriptFalseKeyword, kFalseKeyword);
    AppendScriptToken(tokenTable, used, kScriptTrueKeyword, kTrueKeyword);
    AppendScriptToken(tokenTable, used, kScriptBreakKeyword, kBreakKeyword);
    AppendScriptToken(tokenTable, used, kScriptContinueKeyword, kContinueKeyword);
    AppendScriptToken(tokenTable, used, kScriptForKeyword, kForKeyword);

    for (int index = 1; index < static_cast<int>(typeCount); ++index)
    {
        if (!types[index].name[0])
            continue;

        tokenTable[used].text = TokenText(types[index].name);
        tokenTable[used].tokenKind = kTypeToken | static_cast<unsigned int>(index);
        ++used;
    }
    for (int index = 0; index < constantCount; ++index)
    {
        tokenTable[used].text = TokenText(constantDefinitions[index].name);
        tokenTable[used].tokenKind = kConstantToken | static_cast<unsigned int>(index);
        ++used;
    }

    char previous[8] = "";
    blockCloseOperatorToken = 0;
    blockOpenOperatorToken = 0;
    assignmentToken = 0;
    for (unsigned int index = 0; index < operatorCount; ++index)
    {
        const ScriptOperatorDefinition& definition = operators[index];
        if (strcmp(previous, definition.name) == 0)
            continue;

        unsigned int token = kOperatorToken | index;
        tokenTable[used].text = TokenText(definition.name);
        tokenTable[used].tokenKind = token;
        ++used;
        if (strcmp(definition.name, kSubscriptOperatorText) == 0)
            blockOpenOperatorToken = token;

        if (definition.kind == kPairedOperator)
        {
            const char* closingName = definition.name + StringLength(definition.name) + 1;
            unsigned int closingToken = kClosingOperatorToken | index;
            tokenTable[used].text = TokenText(closingName);
            tokenTable[used].tokenKind = closingToken;
            ++used;
            if (strcmp(closingName, kClosingSquareBracketText) == 0)
                blockCloseOperatorToken = closingToken;
        }
        strcpy(previous, definition.name);
        if (strcmp(previous, kAssignmentOperatorText) == 0)
            assignmentToken = token;
    }

    tokenTable[used].text = 0;
    tokenTable[used].tokenKind = 0;
    if (!assignmentToken)
    {
        printf(kMissingAssignmentDiagnostic);
        status = kCompilerMissingAssignmentText;
    }
}
