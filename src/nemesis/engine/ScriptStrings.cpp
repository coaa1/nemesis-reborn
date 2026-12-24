#include "engine/ScriptStrings.h"

#include "base/IntrusiveHashTable.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptStack.h"
#include "resource/PersistStream.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    ScriptStringStorageOverhead = 6,
    PackedScriptStringCapacity = 255,
    HashedStringBucketCount = 0xffffffffu
};

const char* FindScriptTextEnd(const char* text)
{
    while (*text)
        ++text;
    return text;
}

void ReleaseOwnedScriptString(ScriptString* string)
{
    if (string && --string->referenceCount == 0)
        GetMemoryPool()->Free(string);
}

constexpr unsigned short ScriptStringCleanupType = 0x0b;
constexpr unsigned short ScriptStringAllocationOverhead = 6;
constexpr unsigned int ScriptStringPayloadOverhead = sizeof(ScriptString);
constexpr int ScriptSuccess = 0;
constexpr int ScriptStringAllocationFailure = 2;

void ReleaseStringStorage(ScriptString* string)
{
    if (!string)
        return;
    if (--string->referenceCount == 0)
        GetMemoryPool()->Free(string);
}

// A short string of which only the used part is copied.
struct ShortStringValue : ScriptShortString
{
    ShortStringValue()
    {
        length = 0;
    }

    ShortStringValue& operator=(const ShortStringValue& other)
    {
        length = other.length;
        memcpy(text, other.text, other.length);
        return *this;
    }
};

struct CleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

// The interpreter releases the string when nobody pops it.
void PushOwnedString(ScriptStack& stack, ScriptString* string)
{
    stack.Push(string);

    const unsigned char* previous = g_scriptVM->lastCleanupRecord;
    CleanupRecord record;
    record.distanceToPrevious = previous ? static_cast<unsigned short>(stack.top - previous) : 0;
    record.valueType = ScriptStringCleanupType;
    stack.Push(record);
    g_scriptVM->lastCleanupRecord = stack.top - sizeof(CleanupRecord);
}

const unsigned short kScriptStringCleanupType = 11;
const unsigned int kScriptStringAllocationOverhead = 6;
const int kScriptAllocationFailure = 2;

int CompareScriptStringText(const char* left, const char* right)
{
    for (unsigned int index = 0; ; ++index)
    {
        unsigned char leftCharacter = static_cast<unsigned char>(left[index]);
        unsigned char rightCharacter = static_cast<unsigned char>(right[index]);
        if (leftCharacter != rightCharacter)
            return leftCharacter < rightCharacter ? -1 : 1;
        if (leftCharacter == 0)
            return 0;
    }
}

ScriptString* AllocateScriptStringCopy(const char* text)
{
    unsigned int allocationSize = strlen(text) + kScriptStringAllocationOverhead;
    ScriptString* string = static_cast<ScriptString*>(
        GetMemoryPool()->Allocate(static_cast<unsigned short>(allocationSize)));
    if (string)
    {
        string->size = static_cast<unsigned short>(allocationSize);
        string->referenceCount = 1;
        strcpy(string->text, text);
    }
    return string;
}

struct ScriptCleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

ScriptString* ImportScriptString(const char* text)
{
    // The header's text array already holds one character, so this leaves a spare byte behind the terminator.
    const unsigned int size = strlen(text) + 6;
    ScriptString* string = static_cast<ScriptString*>(GetMemoryPool()->Allocate(size & 0xffff));
    if (string)
    {
        string->size = static_cast<unsigned short>(size);
        string->referenceCount = 1;
        strcpy(string->text, text);
    }
    return string;
}

// Puts the string on top of the stack on the interpreter's cleanup list.
void PushStringCleanupRecord(ScriptStack& stack)
{
    const unsigned char* previous = g_scriptVM->lastCleanupRecord;
    ScriptCleanupRecord* record = reinterpret_cast<ScriptCleanupRecord*>(stack.top);
    record->distanceToPrevious = previous ? static_cast<unsigned short>(stack.top - previous) : 0;
    record->valueType = ScriptStringCleanupType;
    g_scriptVM->lastCleanupRecord = stack.top;
    stack.top += sizeof(ScriptCleanupRecord);
}

#pragma intrinsic(strlen, memcpy)
}

StringReference::StringReference(const StringReference& source)
    : stringData(source.stringData), valid(source.valid)
{
    if (valid)
        RetainScriptString(source.stringData);
}

bool StringReference::IsLessThan(const StringReference* other) const
{
    if (stringData == other->stringData)
        return false;

    for (unsigned int index = 0; ; ++index)
    {
        const unsigned char leftByte = static_cast<unsigned char>(stringData->text[index]);
        const unsigned char rightByte = static_cast<unsigned char>(other->stringData->text[index]);
        if (leftByte != rightByte)
            return leftByte < rightByte;
        if (leftByte == 0)
            return false;
    }
}

bool StringReferencesEqual(const StringReference* left, const StringReference* right)
{
    if (!left->valid || !right->valid)
        return false;
    return left->stringData == right->stringData
        || strcmp(left->stringData->text, right->stringData->text) == 0;
}

int Script_ConvertBoolToShortString(ScriptStack& stack)
{
    const bool value = stack.Pop<unsigned char>() != 0;
    ScriptShortString string;
    sprintf(string.text, "%s", value ? "true" : "false");
    string.length = static_cast<unsigned char>(strlen(string.text));
    stack.Push(string);
    return ScriptSuccess;
}

int Script_ConvertIntToString(ScriptStack& stack)
{
    char text[20];
    sprintf(text, "%d", stack.Pop<int>());
    const unsigned int length = strlen(text);
    const unsigned short size = static_cast<unsigned short>(length + ScriptStringAllocationOverhead);
    ScriptString* string = EnsureUniqueScriptString(nullptr, size);
    if (!string)
        return ScriptStringAllocationFailure;
    stl::copy(text, text + length + 1, string->text);
    stack.Push(string);
    stack.PushCleanupRecord(ScriptStringCleanupType);
    return ScriptSuccess;
}

int Script_PushEmptyShortString(ScriptStack& stack)
{
    stack.Push(ShortStringValue());
    return ScriptSuccess;
}

int Script_CopyStringLiteral(ScriptStack& stack, const ScriptShortString* source)
{
    stack.Push(*source);
    return ScriptSuccess;
}

int Script_DiscardStringLiteral(ScriptStack& stack)
{
    stack.PopStorage<ScriptShortString>();
    return ScriptSuccess;
}

int Script_PushStringLiteral(ScriptStack& stack)
{
    const ScriptShortString* literal = stack.PopStorage<ScriptShortString>();
    ScriptString* string = static_cast<ScriptString*>(
        GetMemoryPool()->Allocate(literal->length + ScriptStringAllocationOverhead));
    if (string)
    {
        string->referenceCount = 1;
        string->size = literal->length + ScriptStringAllocationOverhead;
        strncpy(string->text, literal->text, literal->length);
        string->text[literal->length] = '\0';
    }
    stack.Push(string);
    stack.PushCleanupRecord(ScriptStringCleanupType);
    return ScriptSuccess;
}

int Script_PushNullString(ScriptStack& stack)
{
    PushOwnedString(stack, 0);
    return ScriptSuccess;
}

int Script_PushString(ScriptStack& stack, ScriptString** string)
{
    if (*string)
        ++(*string)->referenceCount;
    PushOwnedString(stack, *string);
    return ScriptSuccess;
}

int Script_PopString(ScriptStack& stack)
{
    ReleaseStringStorage(stack.PopString());
    return ScriptSuccess;
}

void SerializeScriptString(ScriptString** string, CVXPersistStream* stream)
{
    if (stream->loading == 1)
    {
        unsigned short size;
        stream->SerializeUShort(&size, "size");
        if (!size)
        {
            *string = nullptr;
            return;
        }
        *string = static_cast<ScriptString*>(GetMemoryPool()->Allocate(size));
        (*string)->referenceCount = 1;
        (*string)->size = size;
        stream->SerializeBytes((*string)->text, size - ScriptStringPayloadOverhead, "data");
        return;
    }
    if (*string)
    {
        stream->SerializeUShort(&(*string)->size, "size");
        stream->SerializeBytes((*string)->text, (*string)->size - ScriptStringPayloadOverhead, "data");
        return;
    }
    unsigned short size = 0;
    stream->SerializeUShort(&size, "size");
}

int SerializeScriptStringReference(ScriptStack& stack, CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "StringRef");
    ScriptStack position = stack;
    position.Pop<unsigned int>();
    SerializeScriptString(position.PopStorage<ScriptString*>(), stream);
    return ScriptSuccess;
}

int Script_AssignPStr(ScriptStack& stack)
{
    const ScriptShortString* source = stack.PopStorage<ScriptShortString>();
    ScriptShortString* destination = stack.PopObject<ScriptShortString>();
    memcpy(destination, source, source->length + 1);
    return ScriptSuccess;
}

int Script_Write_2(ScriptStack& stack)
{
    const ScriptShortString literal = stack.Pop<ScriptShortString>();
    char message[256];
    stl::copy(literal.text, literal.text + literal.length, message);
    message[literal.length] = '\0';
    FormatSharedString("%s", message);
    return ScriptSuccess;
}

int Script_Write_3(ScriptStack& stack)
{
    ScriptString* string = stack.PopString();
    FormatSharedString("%s", string->text);
    ReleaseOwnedScriptString(string);
    return 0;
}

int Script_AssignStr(ScriptStack& stack)
{
    ScriptString* replacement = stack.PopString();
    ScriptString** destination = stack.PopObject<ScriptString*>();
    ReleaseOwnedScriptString(*destination);
    *destination = replacement;
    return 0;
}

int Script_StrCmp(ScriptStack& stack)
{
    ScriptString* right = stack.PopString();
    ScriptString* left = stack.PopString();
    int comparison = CompareScriptStringText(left->text, right->text);
    ReleaseOwnedScriptString(right);
    ReleaseOwnedScriptString(left);
    stack.Push(comparison);
    return 0;
}

int Script_Equal_4(ScriptStack& stack)
{
    ScriptString* right = stack.PopString();
    ScriptString* left = stack.PopString();
    bool equal = CompareScriptStringText(left->text, right->text) == 0;
    ReleaseOwnedScriptString(right);
    ReleaseOwnedScriptString(left);
    stack.Push(equal);
    return 0;
}

int Script_NotEqual_3(ScriptStack& stack)
{
    ScriptString* right = stack.PopString();
    ScriptString* left = stack.PopString();
    bool different = CompareScriptStringText(left->text, right->text) != 0;
    ReleaseOwnedScriptString(right);
    ReleaseOwnedScriptString(left);
    stack.Push(different);
    return 0;
}

int Script_StrCat(ScriptStack& stack)
{
    ScriptString* source = stack.PopString();
    ScriptString** destination = stack.PopObject<ScriptString*>();
    ScriptString* previous = *destination;
    unsigned int destinationLength = strlen(previous->text);
    unsigned int sourceLength = strlen(source->text);
    ScriptString* combined = EnsureUniqueScriptString(
        previous, static_cast<unsigned short>(destinationLength + sourceLength + kScriptStringAllocationOverhead));
    if (!combined)
        return 0;

    strcat(combined->text, source->text);
    *destination = combined;
    ReleaseOwnedScriptString(source);
    return 0;
}

int Script_ParseStr(ScriptStack& stack)
{
    ScriptString** destination = stack.PopObject<ScriptString*>();
    ScriptString* source = stack.PopString();
    const char* begin = source->text;
    while (*begin == ' ')
        ++begin;

    const char* end = strchr(begin, ',');
    const char* remainder;
    if (end)
    {
        remainder = end + 1;
    }
    else
    {
        end = strchr(begin, '\0');
        remainder = end;
    }
    while (end > begin && end[-1] == ' ')
        --end;

    unsigned int length = static_cast<unsigned int>(end - begin);
    ScriptString* parsed = EnsureUniqueScriptString(
        0, static_cast<unsigned short>(length + kScriptStringAllocationOverhead));
    memcpy(parsed->text, begin, length);
    parsed->text[length] = '\0';
    stack.Push(parsed);
    stack.PushCleanupRecord(kScriptStringCleanupType);

    ReleaseOwnedScriptString(*destination);
    *destination = AllocateScriptStringCopy(remainder);
    ReleaseOwnedScriptString(source);
    return 0;
}

int Script_StrMid(ScriptStack& stack)
{
    int count = stack.Pop<int>();
    int start = stack.Pop<int>();
    ScriptString* source = stack.PopString();
    int available = static_cast<int>(strlen(source->text) - start);
    if (count >= available)
        count = available;
    if (count < 0)
        count = 0;

    ScriptString* substring = EnsureUniqueScriptString(
        0, static_cast<unsigned short>(count + kScriptStringAllocationOverhead));
    if (!substring)
        return kScriptAllocationFailure;

    memcpy(substring->text, source->text + start, count);
    substring->text[count] = '\0';
    ReleaseOwnedScriptString(source);
    stack.Push(substring);
    stack.PushCleanupRecord(kScriptStringCleanupType);
    return 0;
}

int Script_ConcatStrings(ScriptStack& stack)
{
    ScriptString* right = stack.PopString();
    ScriptString* left = stack.PopString();
    unsigned int leftLength = strlen(left->text);
    unsigned int rightLength = strlen(right->text);
    ScriptString* combined = EnsureUniqueScriptString(
        0, static_cast<unsigned short>(leftLength + rightLength + kScriptStringAllocationOverhead));
    if (!combined)
        return kScriptAllocationFailure;

    memcpy(combined->text, left->text, leftLength);
    memcpy(combined->text + leftLength, right->text, rightLength);
    combined->text[leftLength + rightLength] = '\0';
    ReleaseOwnedScriptString(left);
    ReleaseOwnedScriptString(right);
    stack.Push(combined);
    stack.PushCleanupRecord(kScriptStringCleanupType);
    return 0;
}

int Script_FindChrPos(ScriptStack& stack)
{
    int character = stack.Pop<int>();
    ScriptString* string = stack.PopString();
    const char* match = strchr(string->text, character);
    int position = match ? static_cast<int>(match - string->text) : -1;
    ReleaseOwnedScriptString(string);
    stack.Push(position);
    return 0;
}

int Script_GetChr(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    ScriptString* string = stack.PopString();
    int character = static_cast<signed char>(string->text[index]);
    ReleaseOwnedScriptString(string);
    stack.Push(character);
    return 0;
}

int Script_Str2Int(ScriptStack& stack)
{
    ScriptString* string = stack.PopString();
    int value = static_cast<int>(atol(string->text));
    stack.Push(value);
    ReleaseOwnedScriptString(string);
    return 0;
}

int Script_IsNull(ScriptStack& stack)
{
    ScriptString* string = stack.PopString();
    bool isNull = string == nullptr;
    ReleaseOwnedScriptString(string);
    stack.Push(isNull);
    return 0;
}

int Script_StrLen(ScriptStack& stack)
{
    ScriptString* string = stack.PopString();
    int length = string ? StringLength(string->text) : 0;
    ReleaseOwnedScriptString(string);
    stack.Push(length);
    return 0;
}

int Script_ImportPString(const char*** input, PackedScriptString** output)
{
    ++*input;
    const char* source = (*input)[-1];
    unsigned int length = static_cast<unsigned int>(FindScriptTextEnd(source) - source);
    if (length > PackedScriptStringCapacity)
        return 0;
    (*output)->length = static_cast<unsigned char>(length);
    stl::copy(source, source + length, (*output)->text);
    ++*output;
    return 1;
}

int Script_ExportPString(const PackedScriptString* source, char* destination)
{
    stl::copy(source->text, source->text + source->length, destination);
    destination[source->length] = '\0';
    return 1;
}

// The ellipsis gives this callback the C calling convention through which the interpreter calls importers.
int __fastcall Script_ImportString(va_list* arguments, ScriptStack& output, ...)
{
    const char* text = va_arg(*arguments, const char*);
    output.Push(ImportScriptString(text));
    PushStringCleanupRecord(output);
    return 1;
}

// The ellipsis gives this callback the C calling convention through which the interpreter calls exporters.
int __fastcall Script_ExportString(ScriptString* const* source, char* destination, ...)
{
    strcpy(destination, (*source)->text);
    return 1;
}

ScriptString* __fastcall CreateScriptString(const char* text, ...)
{
    const unsigned short allocationSize =
        static_cast<unsigned short>(strlen(text) + kScriptStringAllocationOverhead);
    ScriptString* string = static_cast<ScriptString*>(GetMemoryPool()->Allocate(allocationSize));
    if (!string)
    {
        return nullptr;
    }

    string->size = allocationSize;
    string->referenceCount = 1;
    strcpy(string->text, text);
    return string;
}

ScriptString* EnsureUniqueScriptString(ScriptString* string, unsigned short requestedSize)
{
    if (!string)
    {
        if (requestedSize <= ScriptStringStorageOverhead)
            requestedSize = ScriptStringStorageOverhead;
        ScriptString* replacement = static_cast<ScriptString*>(GetMemoryPool()->Allocate(requestedSize));
        if (!replacement)
            return nullptr;
        replacement->size = requestedSize;
        replacement->referenceCount = 1;
        replacement->text[0] = '\0';
        return replacement;
    }

    if (string->referenceCount == 1 && (requestedSize == 0 || requestedSize < string->size))
        return string;
    if (requestedSize == 0)
        requestedSize = string->size;

    ScriptString* replacement = static_cast<ScriptString*>(GetMemoryPool()->Allocate(requestedSize));
    if (!replacement)
        return nullptr;
    replacement->referenceCount = 1;
    replacement->size = requestedSize;
    unsigned int textCapacity = static_cast<unsigned int>(requestedSize) - ScriptStringStorageOverhead;
    strncpy(replacement->text, string->text, textCapacity);
    replacement->text[textCapacity] = '\0';
    ReleaseOwnedScriptString(string);
    return replacement;
}

void RetainScriptString(ScriptString* string)
{
    if (string)
        ++string->referenceCount;
}

int ReleaseScriptString(ScriptString* string)
{
    if (!string)
        return 0;
    if (--string->referenceCount != 0)
        return 1;
    GetMemoryPool()->Free(string);
    return 0;
}

HashedString::HashedString(const char* source)
{
    CPtrPool* pool = GetMemoryPool();
    text = static_cast<char*>(pool->Allocate(static_cast<unsigned int>(StringLength(source)) + 1));
    CopyString(text, source);
    hash = HashString(text, HashedStringBucketCount);
}
