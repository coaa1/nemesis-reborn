#include "engine/ScriptBuiltins.h"

#include "base/Geometry.h"
#include "base/IntrusiveHashTable.h"
#include "base/Strings.h"
#include "engine/ScriptArrays.h"
#include "engine/ScriptGeometry.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"

#include "stl/algorithm.h"

enum ScriptBuiltinType
{
    ScriptVoid = 0,
    ScriptInt = 1,
    ScriptFloat = 3,
    ScriptPoint = 6,
    ScriptBool = 7,
    ScriptRect = 8,
    ScriptShortString = 10,
    ScriptStringType = 11,
    ScriptIntArrayType = 12,
    ScriptStringArrayType = 13,
    ScriptStringMapType = 14,
    ScriptReference = 0x100
};

namespace
{
enum
{
    ScriptExecutionKilled = 2
};

enum ScriptOperatorForm
{
    ScriptUnary = 1,
    ScriptBinary = 2,
    ScriptSubscript = 4
};

enum ScriptAssociativity
{
    ScriptLeftAssociative = 1,
    ScriptRightAssociative = 2
};

enum ScriptOperatorPrecedence
{
    ScriptSubscriptPrecedence = 0,
    ScriptProductPrecedence = 2,
    ScriptSumPrecedence = 3,
    ScriptComparisonPrecedence = 4,
    ScriptNotPrecedence = 5,
    ScriptAndPrecedence = 6,
    ScriptOrPrecedence = 7,
    ScriptCompoundAssignmentPrecedence = 8,
    ScriptAssignmentPrecedence = 10
};

enum ScriptConversionPriority
{
    ScriptDirectConversionPriority = 15,
    ScriptNumericConversionPriority = 30,
    ScriptTextConversionPriority = 50
};

const unsigned short kShortStringStorageSize = 256;
const unsigned short kManagedScriptValueSize = 8;
const unsigned int kBuiltinVersionHashDivisor = 0x10000000;

template<class Callback>
static unsigned int NativeBindingAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

template<class Callback>
static void* NativeBindingPointer(Callback callback)
{
    return reinterpret_cast<void*>(callback);
}
}

int Script_KillScript(ScriptStack& stack)
{
    return ScriptExecutionKilled;
}

int Script_PopIntAsBool(ScriptStack& stack)
{
    return stack.Pop<int>() != 0;
}

int Script_PushIntZero(ScriptStack& stack)
{
    stack.Push<unsigned int>(0);
    return 0;
}

int Script_PushInt(ScriptStack& stack, const unsigned int* value)
{
    stack.Push<unsigned int>(*value);
    return 0;
}

int Script_ConvertIntToDouble(ScriptStack& stack)
{
    const int value = stack.Pop<int>();
    stack.Push<double>(static_cast<double>(value));
    return 0;
}

int Script_PopBool(ScriptStack& stack)
{
    return stack.Pop<unsigned char>() != 0;
}

int Script_PushBool(ScriptStack& stack, const unsigned char* value)
{
    stack.Push<unsigned char>(*value != 0);
    return 0;
}

int Script_ConvertBoolToInt(ScriptStack& stack)
{
    const unsigned char value = stack.Pop<unsigned char>();
    stack.Push<unsigned int>(value);
    return 0;
}

int Script_AddAssign(ScriptStack& stack)
{
    const unsigned int amount = stack.Pop<unsigned int>();
    unsigned int* destination = stack.PopObject<unsigned int>();
    const unsigned int sum = *destination + amount;
    *destination = sum;
    stack.Push<unsigned int>(sum);
    return 0;
}

int Script_SubAssign(ScriptStack& stack)
{
    const unsigned int amount = stack.Pop<unsigned int>();
    unsigned int* destination = stack.PopObject<unsigned int>();
    const unsigned int difference = *destination - amount;
    *destination = difference;
    stack.Push<unsigned int>(difference);
    return 0;
}

int Script_Add(ScriptStack& stack)
{
    const unsigned int right = stack.Pop<unsigned int>();
    const unsigned int left = stack.Pop<unsigned int>();
    stack.Push<unsigned int>(left + right);
    return 0;
}

int Script_Assign(ScriptStack& stack)
{
    const unsigned int value = stack.Pop<unsigned int>();
    unsigned int* destination = stack.PopObject<unsigned int>();
    *destination = value;
    return 0;
}

int Script_Multiply(ScriptStack& stack)
{
    const unsigned int right = stack.Pop<unsigned int>();
    const unsigned int left = stack.Pop<unsigned int>();
    stack.Push<unsigned int>(left * right);
    return 0;
}

int Script_Divide(ScriptStack& stack)
{
    const int divisor = stack.Pop<int>();
    const int dividend = stack.Pop<int>();
    if (divisor == 0)
    {
        ReportScriptError("Division by zero");
        stack.Push<int>(dividend);
        return 0;
    }
    stack.Push<int>(dividend / divisor);
    return 0;
}

int Script_Modulo(ScriptStack& stack)
{
    const int divisor = stack.Pop<int>();
    const int dividend = stack.Pop<int>();
    if (divisor == 0)
    {
        ReportScriptError("Division by zero");
        stack.Push<int>(0);
        return 0;
    }

    stack.Push<int>(dividend % divisor);
    return 0;
}

int Script_Equal_3(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left == right);
    return 0;
}

int Script_NotEqual_2(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left != right);
    return 0;
}

int Script_Subtract(ScriptStack& stack)
{
    const unsigned int right = stack.Pop<unsigned int>();
    const unsigned int left = stack.Pop<unsigned int>();
    stack.Push<unsigned int>(left - right);
    return 0;
}

int Script_Negate(ScriptStack& stack)
{
    const unsigned int value = stack.Pop<unsigned int>();
    stack.Push<unsigned int>(0u - value);
    return 0;
}

int Script_abs(ScriptStack& stack)
{
    const int value = stack.Pop<int>();
    const int magnitude = value < 0 ? static_cast<int>(0u - static_cast<unsigned int>(value)) : value;
    stack.Push<int>(magnitude);
    return 0;
}

int Script_Less(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left < right);
    return 0;
}

int Script_Greater(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left > right);
    return 0;
}

int Script_LessEqual(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left <= right);
    return 0;
}

int Script_GreaterEqual(ScriptStack& stack)
{
    const int right = stack.Pop<int>();
    const int left = stack.Pop<int>();
    stack.Push<bool>(left >= right);
    return 0;
}

int Script_Write(ScriptStack& stack)
{
    const int value = stack.Pop<int>();
    FormatSharedString("%ld", value);
    return 0;
}

int Script_AssignBool(ScriptStack& stack)
{
    const unsigned char value = stack.Pop<unsigned char>();
    unsigned char* destination = stack.PopObject<unsigned char>();
    *destination = value;
    return 0;
}

int Script_And(ScriptStack& stack)
{
    const unsigned char right = stack.Pop<unsigned char>();
    const unsigned char left = stack.Pop<unsigned char>();
    stack.Push<bool>(left != 0 && right != 0);
    return 0;
}

int Script_Not(ScriptStack& stack)
{
    const unsigned char value = stack.Pop<unsigned char>();
    stack.Push<bool>(value == 0);
    return 0;
}

int Script_Or(ScriptStack& stack)
{
    const bool right = stack.Pop<unsigned char>() != 0;
    const bool left = stack.Pop<unsigned char>() != 0;
    stack.Push<bool>(left || right);
    return 0;
}

int Script_Xor(ScriptStack& stack)
{
    const bool right = stack.Pop<unsigned char>() != 0;
    const bool left = stack.Pop<unsigned char>() != 0;
    stack.Push<bool>(left != right);
    return 0;
}

int Script_AddFloat(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<double>(left + right);
    return 0;
}

int Script_AssignFloat(ScriptStack& stack)
{
    const double value = stack.Pop<double>();
    double* destination = stack.PopObject<double>();
    *destination = value;
    return 0;
}

int Script_MultiplyFloat(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<double>(left * right);
    return 0;
}

int Script_DivideFloat(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<double>(left / right);
    return 0;
}

int Script_Equal_5(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<bool>(!(left < right || left > right));
    return 0;
}

int Script_NotEqual_4(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<bool>(left < right || left > right);
    return 0;
}

int Script_SubtractFloat(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<double>(left - right);
    return 0;
}

int Script_NegateFloat(ScriptStack& stack)
{
    const double value = stack.Pop<double>();
    stack.Push<double>(-value);
    return 0;
}

int Script_CompareFloatLessThan(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<bool>(!(left >= right));
    return 0;
}

int Script_CompareFloatGreaterThan(ScriptStack& stack)
{
    const double right = stack.Pop<double>();
    const double left = stack.Pop<double>();
    stack.Push<bool>(left > right);
    return 0;
}

int Script_Int(ScriptStack& stack)
{
    const double value = stack.Pop<double>();
    stack.Push<int>(static_cast<int>(value));
    return 0;
}

int Script_sqrt(ScriptStack& stack)
{
    const double value = stack.Pop<double>();
    stack.Push<double>(sqrt(value));
    return 0;
}

int Script_Write_4(ScriptStack& stack)
{
    FormatSharedString("%f", stack.Pop<double>());
    return 0;
}

int Script_DumpStack(ScriptStack& stack)
{
    ScriptStack inspection = stack;
    const unsigned char* stackEnd = inspection.PopStorage<unsigned char>() + 1;
    printf("Stack content:\n");
    for (const unsigned char* cursor = g_scriptVM->stack; cursor < stackEnd; ++cursor)
    {
        printf("%x  ", static_cast<unsigned int>(*cursor));
    }
    printf(kDumpLineBreak);
    return 0;
}

int Script_DumpCode(ScriptStack& stack)
{
    unsigned char* instruction = g_scriptVM->instructionPointer;
    int limit = stack.Pop<int>();
    unsigned long offset = static_cast<unsigned long>(instruction - g_scriptVM->code);
    int dumped = 0;
    int instructionSize = 1;
    char text[512];

    FormatSharedString("Code at offset %d:\n", offset);
    for (; instruction < g_scriptVM->code + g_scriptVM->codeSize && dumped < limit; ++dumped)
    {
        instructionSize = FormatScriptInstruction(instruction, text);
        if (instructionSize == 0)
        {
            break;
        }
        FormatSharedString("%lu: %s", offset, text);
        instruction += instructionSize;
        offset += instructionSize;
    }
    FormatSharedString("Instructions dumped: %ld.\n", dumped);
    if (instructionSize == 0)
    {
        FormatSharedString("Invalid instruction code found:%u.\n", static_cast<unsigned int>(*instruction));
    }
    return 0;
}

unsigned int RegisterBuiltinScriptBindings(ScriptBindingRegistry* registry)
{
    registry->RegisterPointerLifecycle(NativeBindingAddress(ScriptVM_PushObjectReference),
        NativeBindingAddress(ScriptVM_PopObjectReference));
    registry->RegisterBuiltinConversions(NativeBindingAddress(ScriptVM_PushUInt32),
        NativeBindingAddress(AppendUnsignedPairAndAdvance), NativeBindingAddress(ScriptVM_PushString),
        NativeBindingAddress(ScriptVM_PushBoolean));
    registry->RegisterType("int", ScriptInt, sizeof(int), NativeBindingAddress(Script_PushIntZero),
        NativeBindingAddress(Script_PushInt), NativeBindingAddress(SubtractFourFromUnsigned),
        NativeBindingAddress(Script_PopIntAsBool), 0);
    registry->RegisterType("float", ScriptFloat, sizeof(double), NativeBindingAddress(AddEightToUnsigned),
        NativeBindingAddress(CopyUnsignedPairAndAdvance), NativeBindingAddress(SubtractEightFromUnsigned), 0, 0);
    registry->RegisterType("bool", ScriptBool, sizeof(unsigned char), NativeBindingAddress(IncrementUnsignedCounter),
        NativeBindingAddress(Script_PushBool), NativeBindingAddress(DecrementUnsignedCounter),
        NativeBindingAddress(Script_PopBool), 0);
    registry->RegisterType("point", ScriptPoint, sizeof(stl::pair<int, int>),
        NativeBindingAddress(Script_point_DefaultConstruct), NativeBindingAddress(CopyUnsignedPairAndAdvance),
        NativeBindingAddress(SubtractEightFromUnsigned), 0, 0);
    registry->RegisterType("rect", ScriptRect, sizeof(Rect32), NativeBindingAddress(Script_PushDefaultRect),
        NativeBindingAddress(Script_PushRect), NativeBindingAddress(Script_PopRect), 0, 0);
    registry->RegisterType("pstr", ScriptShortString, kShortStringStorageSize,
        NativeBindingAddress(Script_PushEmptyShortString), NativeBindingAddress(Script_CopyStringLiteral),
        NativeBindingAddress(Script_DiscardStringLiteral), 0, 0);
    registry->RegisterType("str", ScriptStringType, kManagedScriptValueSize,
        NativeBindingAddress(Script_PushNullString), NativeBindingAddress(Script_PushString),
        NativeBindingAddress(Script_PopString), 0, NativeBindingAddress(SerializeScriptStringReference));
    registry->RegisterType("IntArray", ScriptIntArrayType, kManagedScriptValueSize,
        NativeBindingAddress(Script_IntArray_Construct), NativeBindingAddress(Script_IntArray_CopyConstruct),
        NativeBindingAddress(Script_DestroyStrMap), 0, NativeBindingAddress(Script_IntArray_PersistReference));
    registry->RegisterType("StrArray", ScriptStringArrayType, kManagedScriptValueSize,
        NativeBindingAddress(Script_StringArray_Construct), NativeBindingAddress(Script_StringArray_CopyConstruct),
        NativeBindingAddress(Script_DestroyStrMap), 0, NativeBindingAddress(SerializeStrArrayReference));
    registry->RegisterType("StrMap", ScriptStringMapType, kManagedScriptValueSize,
        NativeBindingAddress(Script_ConstructStrMap), NativeBindingAddress(Script_CopyConstructStrMap),
        NativeBindingAddress(Script_DestroyStrMap), 0, NativeBindingAddress(SerializeStrMapReference));
    registry->SetTypeImportExportCallbacks(ScriptShortString,
        NativeBindingPointer(Script_ImportPString),
        NativeBindingPointer(Script_ExportPString));
    registry->SetTypeImportExportCallbacks(ScriptStringType, NativeBindingPointer(Script_ImportString),
        NativeBindingPointer(Script_ExportString));
    registry->RegisterOperatorSyntax(kSubscriptDelimiterPair, ScriptSubscriptPrecedence, ScriptSubscript,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kAsteriskOperatorText, ScriptProductPrecedence, ScriptBinary,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kDirectorySlashSuffix, ScriptProductPrecedence, ScriptBinary,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kRemainderOperatorText, ScriptProductPrecedence, ScriptBinary,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kMinusOperatorText, ScriptProductPrecedence, ScriptUnary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kPlusOperatorText, ScriptProductPrecedence, ScriptUnary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kPlusOperatorText, ScriptSumPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kMinusOperatorText, ScriptSumPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("==", ScriptComparisonPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("!=", ScriptComparisonPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kLessThanOperatorText, ScriptComparisonPrecedence, ScriptBinary,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kGreaterThanOperatorText, ScriptComparisonPrecedence, ScriptBinary,
        ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("<=", ScriptComparisonPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(">=", ScriptComparisonPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kLogicalNotOperatorText, ScriptNotPrecedence, ScriptUnary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("&&", ScriptAndPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("||", ScriptOrPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax(kExclusiveOrOperatorText, ScriptOrPrecedence, ScriptBinary, ScriptLeftAssociative);
    registry->RegisterOperatorSyntax("+=", ScriptCompoundAssignmentPrecedence, ScriptBinary, ScriptRightAssociative);
    registry->RegisterOperatorSyntax("-=", ScriptCompoundAssignmentPrecedence, ScriptBinary, ScriptRightAssociative);
    registry->RegisterOperatorSyntax(kAssignmentOperatorText, ScriptAssignmentPrecedence, ScriptBinary,
        ScriptRightAssociative);
    RegisterLatentScriptFunction(registry, NativeBindingAddress(ScriptVM_YieldIfTrue), "Sleep", 0, ScriptVoid, 1,
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_KillScript), "KillScript",
        ScriptVoid, 0);
    registry->RegisterTypeCallback(ScriptInt, ScriptFloat, NativeBindingAddress(Script_ConvertIntToDouble),
        ScriptNumericConversionPriority);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AddAssign), "+=", ScriptInt, 2,
        (ScriptReference | ScriptInt), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_SubAssign), "-=", ScriptInt, 2,
        (ScriptReference | ScriptInt), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Add), kPlusOperatorText, ScriptInt, 2, ScriptInt,
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Subtract), kMinusOperatorText, ScriptInt, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Negate), kMinusOperatorText, ScriptInt, 1, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Assign), kAssignmentOperatorText, ScriptVoid, 2,
        (ScriptReference | ScriptInt), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Multiply), kAsteriskOperatorText, ScriptInt, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Divide), kDirectorySlashSuffix, ScriptInt, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Modulo), kRemainderOperatorText, ScriptInt, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Equal_3), "==", ScriptBool, 2, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NotEqual_2), "!=", ScriptBool, 2, ScriptInt,
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Less), kLessThanOperatorText, ScriptBool, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Greater), kGreaterThanOperatorText, ScriptBool, 2,
        ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_LessEqual), "<=", ScriptBool, 2, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_GreaterEqual), ">=", ScriptBool, 2, ScriptInt,
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_abs), "abs", ScriptInt, 1, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Write), "Write", ScriptVoid, 1, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AddFloat), kPlusOperatorText, ScriptFloat, 2,
        ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_SubtractFloat), kMinusOperatorText, ScriptFloat, 2,
        ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NegateFloat), kMinusOperatorText, ScriptFloat, 1,
        ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AssignFloat), kAssignmentOperatorText, ScriptVoid,
        2, (ScriptReference | ScriptFloat), ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_MultiplyFloat), kAsteriskOperatorText, ScriptFloat,
        2, ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_DivideFloat), kDirectorySlashSuffix, ScriptFloat, 2,
        ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Equal_5), "==", ScriptBool, 2, ScriptFloat,
        ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NotEqual_4), "!=", ScriptBool, 2, ScriptFloat,
        ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_CompareFloatLessThan), kLessThanOperatorText,
        ScriptBool, 2, ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_CompareFloatGreaterThan), kGreaterThanOperatorText,
        ScriptBool, 2, ScriptFloat, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_sqrt), "sqrt", ScriptFloat, 1, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Int), "Int", ScriptInt, 1, ScriptFloat);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Write_4), "Write", ScriptVoid, 1, ScriptFloat);
    registry->RegisterTypeCallback(ScriptBool, ScriptShortString,
        NativeBindingAddress(Script_ConvertBoolToShortString), ScriptTextConversionPriority);
    registry->RegisterTypeCallback(ScriptBool, ScriptInt, NativeBindingAddress(Script_ConvertBoolToInt),
        ScriptDirectConversionPriority);
    registry->RegisterTypeCallback(ScriptInt, ScriptStringType, NativeBindingAddress(Script_ConvertIntToString),
        ScriptTextConversionPriority);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AssignBool), kAssignmentOperatorText, ScriptVoid, 2,
        (ScriptReference | ScriptBool), ScriptBool);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Not), kLogicalNotOperatorText, ScriptBool, 1,
        ScriptBool);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_And), "&&", ScriptBool, 2, ScriptBool, ScriptBool);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Or), "||", ScriptBool, 2, ScriptBool, ScriptBool);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Xor), kExclusiveOrOperatorText, ScriptBool, 2,
        ScriptBool, ScriptBool);
    registry->RegisterTypeCallback(ScriptShortString, ScriptStringType,
        NativeBindingAddress(Script_PushStringLiteral), ScriptDirectConversionPriority);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Write_2), "Write", ScriptVoid, 1, ScriptShortString);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Write_3), "Write", ScriptVoid, 1, ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AssignPStr), kAssignmentOperatorText, ScriptVoid, 2,
        (ScriptReference | ScriptShortString), ScriptShortString);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AssignStr), kAssignmentOperatorText, ScriptVoid, 2,
        (ScriptReference | ScriptStringType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrCmp), "StrCmp", ScriptInt, 2, ScriptStringType,
        ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrCat), "StrCat", ScriptVoid, 2,
        (ScriptReference | ScriptStringType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_ParseStr), "ParseStr", ScriptStringType, 2,
        ScriptStringType, (ScriptReference | ScriptStringType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_ConcatStrings), kPlusOperatorText, ScriptStringType,
        2, ScriptStringType, ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_FindChrPos), "FindChrPos", ScriptInt, 2,
        ScriptStringType, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_GetChr), "GetChr", ScriptInt, 2, ScriptStringType,
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IsNull), "IsNull", ScriptBool, 1, ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrLen), "StrLen", ScriptInt, 1, ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrMid), "StrMid", ScriptStringType, 3,
        ScriptStringType, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Str2Int), "Str2Int", ScriptInt, 1, ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Equal_4), "==", ScriptBool, 2, ScriptStringType,
        ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NotEqual_3), "!=", ScriptBool, 2, ScriptStringType,
        ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point), "Point", ScriptPoint, 2, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_x), "point::x", (ScriptReference | ScriptInt),
        1, (ScriptReference | ScriptPoint));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_y), "point::y", (ScriptReference | ScriptInt),
        1, (ScriptReference | ScriptPoint));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_x_2), "point::x", ScriptInt, 1, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_y_2), "point::y", ScriptInt, 1, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_Set), "point::Set", ScriptPoint, 3,
        (ScriptReference | ScriptPoint), ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_SetLen), "point::SetLen", ScriptVoid, 2,
        (ScriptReference | ScriptPoint), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_Len), "point::Len", ScriptInt, 1, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_Rot), "point::Rot", ScriptVoid, 2,
        (ScriptReference | ScriptPoint), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_InRect), "point::InRect", ScriptBool, 2,
        ScriptPoint, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_IntoRect), "point::IntoRect", ScriptVoid, 2,
        (ScriptReference | ScriptPoint), ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Dist), "point::Dist", ScriptInt, 2, ScriptPoint,
        ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point_Add), kPlusOperatorText, ScriptPoint, 2,
        ScriptPoint, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point_Subtract), kMinusOperatorText, ScriptPoint, 2,
        ScriptPoint, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point_Multiply), kAsteriskOperatorText, ScriptPoint,
        2, ScriptPoint, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point_Divide), kDirectorySlashSuffix, ScriptPoint,
        2, ScriptPoint, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Dist), "Dist", ScriptInt, 2, ScriptPoint, ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Point_Assign), kAssignmentOperatorText, ScriptVoid,
        2, (ScriptReference | ScriptPoint), ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Equal_7), "==", ScriptBool, 2, ScriptPoint,
        ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NotEqual_6), "!=", ScriptBool, 2, ScriptPoint,
        ScriptPoint);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_left), "rect::left", ScriptInt, 1, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_top), "rect::top", ScriptInt, 1, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_right_2), "rect::right", ScriptInt, 1,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_bottom_2), "rect::bottom", ScriptInt, 1,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_width), "rect::width", ScriptInt, 1, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_height), "rect::height", ScriptInt, 1,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_x), "rect::left",
        (ScriptReference | ScriptInt), 1, (ScriptReference | ScriptRect));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_point_y), "rect::top",
        (ScriptReference | ScriptInt), 1, (ScriptReference | ScriptRect));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_right), "rect::right",
        (ScriptReference | ScriptInt), 1, (ScriptReference | ScriptRect));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_bottom), "rect::bottom",
        (ScriptReference | ScriptInt), 1, (ScriptReference | ScriptRect));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_Set), "rect::Set", ScriptVoid, 5,
        (ScriptReference | ScriptRect), ScriptInt, ScriptInt, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_Center), "rect::Center", ScriptPoint, 1,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntersectRects), "IntersectRects", ScriptRect, 2,
        ScriptRect, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AddRects), "AddRects", ScriptRect, 2, ScriptRect,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_rect_Assign), kAssignmentOperatorText, ScriptVoid,
        2, (ScriptReference | ScriptRect), ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_Equal_6), "==", ScriptBool, 2, ScriptRect, ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_NotEqual_5), "!=", ScriptBool, 2, ScriptRect,
        ScriptRect);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntArray_Assign), kAssignmentOperatorText,
        ScriptVoid, 2, (ScriptReference | ScriptIntArrayType), (ScriptReference | ScriptIntArrayType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntArray_GetElementReference),
        kSubscriptOperatorText, (ScriptReference | ScriptInt), 2, (ScriptReference | ScriptIntArrayType), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntArray_resize), "IntArray::resize", ScriptVoid, 2,
        (ScriptReference | ScriptIntArrayType), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntArray_size), "IntArray::size", ScriptInt, 1,
        (ScriptReference | ScriptIntArrayType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_IntArray_find), "IntArray::find", ScriptInt, 2,
        (ScriptReference | ScriptIntArrayType), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StringArray_Assign), kAssignmentOperatorText,
        ScriptVoid, 2, (ScriptReference | ScriptStringArrayType), (ScriptReference | ScriptStringArrayType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StringArray_GetElementReference),
        kSubscriptOperatorText, (ScriptReference | ScriptStringType), 2, (ScriptReference | ScriptStringArrayType),
        ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrArray_resize), "StrArray::resize", ScriptVoid, 2,
        (ScriptReference | ScriptStringArrayType), ScriptInt);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrArray_size), "StrArray::size", ScriptInt, 1,
        (ScriptReference | ScriptStringArrayType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrArray_find), "StrArray::find", ScriptInt, 2,
        (ScriptReference | ScriptStringArrayType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_AssignStrMap), kAssignmentOperatorText, ScriptVoid,
        2, (ScriptReference | ScriptStringMapType), (ScriptReference | ScriptStringMapType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_GetStrMapValueReference), kSubscriptOperatorText,
        (ScriptReference | ScriptStringType), 2, (ScriptReference | ScriptStringMapType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrMap_size), "StrMap::size", ScriptInt, 1,
        (ScriptReference | ScriptStringMapType));
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrMap_erase), "StrMap::erase", ScriptVoid, 2,
        (ScriptReference | ScriptStringMapType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_StrMap_exists), "StrMap::exists", ScriptBool, 2,
        (ScriptReference | ScriptStringMapType), ScriptStringType);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_DumpStack), "DumpStack", ScriptVoid, 0);
    RegisterScriptFunction(registry, NativeBindingAddress(Script_DumpCode), "DumpCode", ScriptVoid, 1, ScriptInt);
    return HashStringByCharacterSum("Wed Sep 24 19:07:27 2003", kBuiltinVersionHashDivisor);
}
