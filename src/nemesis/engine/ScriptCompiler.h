#pragma once
#include "base/TextLexer.h"
#include "engine/BytecodeBuffer.h"
#include "engine/ScriptRegistry.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "unsorted/Types.h"

class BytecodeBuffer;
class CFile;
struct LexerIdentifierToken;
struct LexerKeywordEntry;
struct ScriptBytecodeHeader;
class ScriptCompiler;
struct ScriptConstantDefinition;
struct ScriptConversionPlan;
struct ScriptDebugVariable;
struct ScriptFunctionCallRequest;
struct ScriptFunctionSignature;
struct ScriptLiteralBinding;
struct ScriptLocalSymbol;
struct ScriptLoopContext;
struct ScriptOperatorDefinition;
struct ScriptParameterEntry;
struct ScriptParameterSignature;
struct ScriptReturnExpression;
struct ScriptStatementExpression;
struct ScriptTypeConversion;
struct ScriptTypeDefinition;
class TextLexer;

#pragma pack(push, 2)
// The instruction operand and script type used for a literal category.
struct ScriptLiteralBinding
{

    unsigned short operationId;
    unsigned short type;
};

#pragma pack(push, 1)
// An operator spelling with precedence, kind, and associativity.
struct ScriptOperatorDefinition
{
    char* Initialize(const char* source, unsigned char precedence, unsigned char kind, unsigned char associativity);

    char name[8];
    unsigned char precedence;
    unsigned char kind;
    unsigned char associativity;
};
#pragma pack(pop)

// A debug variable with its type, frame position, and scope.
struct ScriptDebugVariable
{

    char name[40];
    unsigned short type;
    unsigned int frameOffset;
    short scope;
};

// Overload-resolution result containing a leading word and sixteen argument conversion flags.
struct ScriptConversionPlan
{

    unsigned int flags;
    unsigned int argumentConversions[16];
};

// A function signature request with argument bytecode boundaries.
struct ScriptFunctionCallRequest
{

    char name[40];
    unsigned short argumentCount;
    unsigned short argumentTypes[16];
    unsigned short returnType;
    unsigned short extraStackAdjustment;
    unsigned int hasExtraStackAdjustment;
    int stackAdjustment;
    unsigned int argumentPositions[17];
};

// Named function record containing argument types, likely return type, and additional metadata.
struct ScriptFunctionSignature
{

    char name[40];
    unsigned short argumentCount;
    unsigned short argumentTypes[16];
    unsigned short returnType;
    unsigned short extraStackAdjustment;
    unsigned int hasExtraStackAdjustment;
    int stackAdjustment;
    unsigned short functionId;
};

// A scoped local symbol and the symbol it shadows.
struct ScriptLocalSymbol
{
    ScriptLocalSymbol() = default;

    ScriptLocalSymbol(const char* parameterName, unsigned short parameterType, unsigned int parameterOffset,
                      ScriptLocalSymbol* visibleSymbols, bool& accepted)
    {
        const short parameterScope = -1;
        accepted = false;
        scope = parameterScope;
        strcpy(name, parameterName);
        frameOffset = parameterOffset;
        enabled = 1;
        type = parameterType;
        ScriptLocalSymbol* shadowed = visibleSymbols;
        while (shadowed)
        {
            if (strcmp(shadowed->name, name) == 0)
            {
                if (shadowed->scope >= scope)
                    return;
                break;
            }
            shadowed = shadowed->next;
        }
        previousVersion = shadowed;
        accepted = true;
    }

    char name[40];
    unsigned short type;
    unsigned short enabled;
    unsigned int frameOffset;
    short scope;
    ScriptLocalSymbol* next;
    ScriptLocalSymbol* previousVersion;
};

// A parameter type, OUT modifier, and name.
struct ScriptParameterEntry
{

    unsigned short flags;
    int isOut;
    char name[40];
};

// A return type and up to sixteen named parameter definitions.
struct ScriptParameterSignature
{

    unsigned short flags;
    unsigned short type;
    int returnIsOut;
    ScriptParameterEntry entries[16];
};

// A return expression with its bytecode position, type, value availability, and explicit-return marker.
struct ScriptReturnExpression
{

    unsigned int codeOffset;
    unsigned short type;
    unsigned int hasValue;
    unsigned int isExplicitReturn;
};

// A statement expression's bytecode start, value type, and value availability.
struct ScriptStatementExpression
{

    unsigned int codeOffset;
    unsigned short type;
    unsigned int hasValue;
};

// Destination type identifier, conversion flags, and overload-ranking cost.
struct ScriptTypeConversion
{

    unsigned short destinationType;
    unsigned short flags;
    unsigned short cost;
};

// Named type record containing value size, compatibility chain, and conversion entries.
struct ScriptTypeDefinition
{

    char name[40];
    unsigned short typeId;
    unsigned short valueSize;
    unsigned short defaultConstructor;
    unsigned short referenceConversion;
    unsigned short destructor;
    unsigned short auxiliaryCallback;
    ScriptTypeConversion conversions[16];
    unsigned short conversionCount;
    unsigned short nextCompatibleType;
    int (__cdecl*encode)(unsigned char**, unsigned char**);
    int (__cdecl*decode)(const void*, void*);
};

// Provisional compiler state; minimum observed extent includes the embedded bytecode buffer's first byte.
class ScriptCompiler
{
public:
    ScriptCompiler();
    void ReleaseStorage();
    ScriptTypeDefinition* FindType(const char* name, int* hasAsterisk);
    unsigned int CalculateCallStackAdjustment(const ScriptFunctionSignature* function);
    ScriptFunctionSignature* ResolveFunctionCall(ScriptFunctionSignature* requested, ScriptConversionPlan* output);
    void* CompileWithParameterString(void* tokenizer, unsigned int* resultSize, void* output, const char* parameterString);
    void* Compile(void* tokenizer, unsigned int* resultSize, void* output, const void* parameters);
    int ReadNextToken();
    int ParseParameterSignature(ScriptParameterSignature* signature, const char* text);
    int InitializeParameters(const ScriptParameterSignature* signature);
    int ApplyTypeConversion(unsigned int sourceType, unsigned int targetType, int start, int end, unsigned int conversion);
    unsigned int ResolveAndEmitFunctionCall(ScriptFunctionCallRequest* request, unsigned short* resultType);
    int CompileConstant(unsigned int requestedType, unsigned short* sourceType);
    int CompileFunctionCall(unsigned short* resultType, const char* name, unsigned int receiverType, unsigned int receiverPosition);
    int CompileVariableDeclarations(ScriptTypeDefinition* typeInfo);
    int CompilePrimaryExpression(unsigned short* resultType);
    int CompileUnaryExpression(unsigned char precedence, unsigned short* resultType);
    int CompileExpression(int precedence, unsigned short* resultType);
    void EmitScopeDestructors(short requestedScope);
    int CompileStatementSequence(int* statementCount);
    int CompileStatement(ScriptStatementExpression* expression);
    void BuildTokenTable();
    int EmitReturn(ScriptReturnExpression* expression);
    int EmitValueCleanup(unsigned short type);
    ~ScriptCompiler()
    {
        ReleaseStorage();
    }
    template<class TypeRecord = ScriptTypeDefinition>
    int FindTypeConversion(unsigned int sourceType, unsigned int destinationType,
                                          unsigned int* conversionFlags, unsigned int* conversionCost)
    {
        enum
        {
            TypeIndexMask = 0xfeff,
            ReferenceTypeBit = 0x100,
            AddReferenceConversion = 0x10000,
            RemoveReferenceConversion = 0x20000,
            ReferenceConversionCost = 10
        };
        TypeRecord* typeTable = types;
    if (static_cast<unsigned short>(sourceType) == 0)
            return 0;
        if (static_cast<unsigned short>(sourceType) == static_cast<unsigned short>(destinationType))
        {
            *conversionFlags = 0;
            *conversionCost = 0;
            return 1;
        }
        const TypeRecord& origin = typeTable[sourceType & TypeIndexMask];
        const unsigned short target = static_cast<unsigned short>(destinationType & TypeIndexMask);
        unsigned short link = origin.nextCompatibleType;
        while (link != target && link)
            link = typeTable[link & TypeIndexMask].nextCompatibleType;
        const bool linked = link == target;
        if (sourceType & ReferenceTypeBit)
        {
            if (destinationType & ReferenceTypeBit)
            {
                if (!linked)
                    return 0;
                *conversionFlags = 0;
                *conversionCost = 0;
                return 1;
            }
            if (!linked && (sourceType & TypeIndexMask) != (destinationType & 0xffff))
                return 0;
            *conversionFlags = RemoveReferenceConversion;
            *conversionCost = ReferenceConversionCost;
            return 1;
        }
        if ((destinationType & ReferenceTypeBit) &&
            (linked || (sourceType & 0xffff) == (destinationType & TypeIndexMask)))
        {
            *conversionFlags = AddReferenceConversion;
            *conversionCost = ReferenceConversionCost;
            return 1;
        }
        if (linked && typeTable[destinationType & TypeIndexMask].valueSize == origin.valueSize)
        {
            *conversionFlags = 0;
            *conversionCost = 0;
            return 1;
        }
        for (unsigned int index = 0; index < origin.conversionCount; ++index)
        {
            const auto& conversion = origin.conversions[index];
            if (conversion.destinationType == static_cast<unsigned short>(destinationType))
            {
                *conversionFlags = conversion.flags;
                *conversionCost = conversion.cost;
                return 1;
            }
        }
        return 0;
    }
    int FindTypeConversion(unsigned int sourceType, unsigned int destinationType,
                                          unsigned int* conversionFlags, unsigned int* conversionCost)
    {
        enum
        {
            TypeIndexMask = 0xfeff,
            TypeValueMask = 0xffff,
            ReferenceTypeBit = 0x100,
            AddReferenceConversion = 0x10000,
            RemoveReferenceConversion = 0x20000,
            ReferenceConversionCost = 10
        };
        // Defer table access until the type definitions are complete.
        return [=](auto* typeTable) -> int
        {
        if (static_cast<unsigned short>(sourceType) == 0)
                return 0;
            if (static_cast<unsigned short>(sourceType) == static_cast<unsigned short>(destinationType))
            {
                *conversionFlags = 0;
                *conversionCost = 0;
                return 1;
            }
            const auto& origin = typeTable[sourceType & TypeIndexMask];
            const unsigned short target = static_cast<unsigned short>(destinationType & TypeIndexMask);
            unsigned short link = origin.nextCompatibleType;
            while (link != target && link)
                link = typeTable[link & TypeIndexMask].nextCompatibleType;
            const bool linked = link == target;
            if (sourceType & ReferenceTypeBit)
            {
                if (destinationType & ReferenceTypeBit)
                {
                    if (!linked)
                        return 0;
                    *conversionFlags = 0;
                    *conversionCost = 0;
                    return 1;
                }
                if (!linked && (sourceType & TypeIndexMask) != (destinationType & TypeValueMask))
                    return 0;
                *conversionFlags = RemoveReferenceConversion;
                *conversionCost = ReferenceConversionCost;
                return 1;
            }
            if ((destinationType & ReferenceTypeBit) &&
                (linked || (sourceType & TypeValueMask) == (destinationType & TypeIndexMask)))
            {
                *conversionFlags = AddReferenceConversion;
                *conversionCost = ReferenceConversionCost;
                return 1;
            }
            if (linked && typeTable[destinationType & TypeIndexMask].valueSize == origin.valueSize)
            {
                *conversionFlags = 0;
                *conversionCost = 0;
                return 1;
            }
            for (unsigned int index = 0; index < origin.conversionCount; ++index)
            {
                const auto& conversion = origin.conversions[index];
                if (conversion.destinationType == static_cast<unsigned short>(destinationType))
                {
                    *conversionFlags = conversion.flags;
                    *conversionCost = conversion.cost;
                    return 1;
                }
            }
            return 0;
        }(types);
    }
    int ParseParameterSignature(void* result, const char* text)
    {
        return ParseParameterSignature(static_cast<ScriptParameterSignature*>(result), text);
    }
    int InitializeParameters(const void* signature)
    {
        return InitializeParameters(static_cast<const ScriptParameterSignature*>(signature));
    }

    const char* status;
    ScriptTypeDefinition* types;
    unsigned int typeCount;
    ScriptLiteralBinding integerLiteral;
    ScriptLiteralBinding realLiteral;
    ScriptLiteralBinding stringLiteral;
    ScriptLiteralBinding booleanLiteral;
    unsigned short pointerReferenceType;
    unsigned short valueReferenceType;
    ScriptFunctionSignature* functions;
    int functionCount;
    ScriptConstantDefinition* constantDefinitions;
    int constantCount;
    ScriptOperatorDefinition operators[40];
    unsigned short operatorCount;
    unsigned int assignmentToken;
    unsigned int blockOpenOperatorToken;
    unsigned int blockCloseOperatorToken;
    LexerKeywordEntry* tokenTable;
    ScriptLocalSymbol* localSymbols;
    unsigned int parameterFrameSize;
    unsigned int localBytes;
    int maximumStackSize;
    int currentStackSize;
    unsigned char outputMarker;
    unsigned char outputExtended;
    unsigned int initialFrameSize;
    unsigned int outputStackSize;
    unsigned int outputBytecodeSize;
    int usesExtendedCalls;
    unsigned short returnType;
    unsigned short parameterTypes[16];
    unsigned short parameterCount;
    TextLexer* tokenGenerator;
    LexerIdentifierToken* currentToken;
    short scope;
    unsigned char expressionMode;
    unsigned char maximumOperatorPrecedence;
    int parenthesisDepth;
    short braceDepth;
    CFile* diagnosticOutput;
    char diagnosticBuffer[256];
    unsigned short compilationFlags;
    char debugSourceName[128];
    unsigned short debugVariableCount;
    unsigned short debugReserved;
    unsigned int debugReservedWords[2];
    ScriptDebugVariable debugVariables[18];
    unsigned char reserved[20];   // tail of the 0x400-byte debug metadata block: at most 18 variables fit, so these bytes are never written
    BytecodeBuffer bytecode;
    ScriptLoopContext loopContexts[8];
    int loopDepth;
    unsigned int frameDepth;
};

// A stored script name and compiled code pointer.
struct CompiledScriptRecord
{

    const char* name;
    void* compiledScript;
};

// A compiled allocation followed by its bytecode checksum.
struct ScriptCompilationResult
{

    void* compiledScript;
    unsigned int checksum;
};
#pragma pack(pop)

int IsValidScriptIdentifier(const char* text);
int ReportScriptCompileError(ScriptCompiler* compiler, const char* format, ...);
void ExtractLeadingLineComment(const char* input, char* output);
ScriptBytecodeHeader* CompileScriptWithParameterString(const char* source, const char* parameters, unsigned int* resultSize);

extern const char kDiagnosticLocationEmptyPrefix;
extern const char* g_errorReadPastEnd;
extern const char* const kCompilerInitialStatusText;
extern const char kParameterParseFailureText[31];
extern const char g_parameterSignatureErrorText[24];
extern const char g_scriptOutModifier[4];
extern const char kImplicitReceiverName[5];
extern const char* g_errorUnknownCharacter;
extern unsigned int g_lastScriptTokenLocationSecondComponent;
extern unsigned int g_lastScriptTokenLocationFirstComponent;
