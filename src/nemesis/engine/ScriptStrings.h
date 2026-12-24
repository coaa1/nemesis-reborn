#pragma once
#include <stdarg.h>
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"

class CPtrPool;
class CVXPersistStream;
struct PackedScriptString;
struct ScriptShortString;
class ScriptStack;
struct ScriptString;
class StringReference;

int ReleaseScriptString(ScriptString* string);
void RetainScriptString(ScriptString* string);

#pragma pack(push, 2)
#pragma pack(push, 1)
// Header and text of a reference-counted script string.
struct ScriptString
{

    unsigned short size;
    unsigned short referenceCount;
    char text[1];
};
#pragma pack(pop)

// String allocation pointer and conditional reference-counting flag; trailing byte unidentified.
class StringReference
{
public:
    StringReference(const StringReference& source);
    bool IsLessThan(const StringReference* other) const;
    ~StringReference()
    {
        Destroy();
    }
    StringReference() : stringData(nullptr), valid(false)
    {
    }
    bool operator<(const StringReference& other) const
    {
        return IsLessThan(&other);
    }
    template<class T> static void RetainStringData(T* text)
    {
        RetainScriptString(text);
    }
    StringReference(ScriptString* text) : stringData(text), valid(true)
    {
        RetainStringData(text);
    }
    template<class T> static void ReleaseStringData(T* text)
    {
        ReleaseScriptString(text);
    }
    void Destroy()
    {
        if (valid)
            ReleaseStringData(stringData);
    }
    static void Destroy(StringReference& reference)
    {
        reference.Destroy();
    }

    ScriptString* stringData;
    bool valid;
};

// Owned character string paired with its unsigned hash.
class HashedString
{
public:
    HashedString(const char* source);
    HashedString() {}
    bool operator<(const HashedString& other) const { return hash < other.hash; }
    HashedString(const HashedString& source) : hash(source.hash) { CPtrPool* pool = GetMemoryPool(); text = static_cast<char*>(pool->Allocate(StringLength(source.text) + 1)); CopyString(text, source.text); }
    void ReleaseText() { GetMemoryPool()->Free(text); }
    ~HashedString() { ReleaseText(); }

    unsigned int hash;
    char* text;
};

#pragma pack(push, 1)
// Text bytes with three associated tags.
struct ScriptTextRecord
{

    char text[8];
    unsigned char leadingTag;
    unsigned char textKind;
    unsigned char trailingTag;
};
#pragma pack(pop)

#pragma pack(push, 1)
// A byte length followed by 255 bytes of script string storage.
struct ScriptShortString
{

    unsigned char length;
    char text[255];
};
#pragma pack(pop)

#pragma pack(push, 1)
// A fixed-size string record with a byte length and 255 text bytes.
struct PackedScriptString
{

    unsigned char length;
    char text[255];
};
#pragma pack(pop)
#pragma pack(pop)

bool StringReferencesEqual(const StringReference* left, const StringReference* right);
int Script_ConvertBoolToShortString(ScriptStack& stack);
int Script_ConvertIntToString(ScriptStack& stack);
int Script_PushEmptyShortString(ScriptStack& stack);
int Script_CopyStringLiteral(ScriptStack& stack, const ScriptShortString* source);
int Script_DiscardStringLiteral(ScriptStack& stack);
int Script_PushStringLiteral(ScriptStack& stack);
int Script_PushNullString(ScriptStack& stack);
int Script_PushString(ScriptStack& stack, ScriptString** string);
int Script_PopString(ScriptStack& stack);
void SerializeScriptString(ScriptString** string, CVXPersistStream* stream);
int SerializeScriptStringReference(ScriptStack& stack, CVXPersistStream* stream);
int Script_AssignPStr(ScriptStack& stack);
int Script_Write_2(ScriptStack& stack);
int Script_Write_3(ScriptStack& stack);
int Script_AssignStr(ScriptStack& stack);
int Script_StrCmp(ScriptStack& stack);
int Script_Equal_4(ScriptStack& stack);
int Script_NotEqual_3(ScriptStack& stack);
int Script_StrCat(ScriptStack& stack);
int Script_ParseStr(ScriptStack& stack);
int Script_StrMid(ScriptStack& stack);
int Script_ConcatStrings(ScriptStack& stack);
int Script_FindChrPos(ScriptStack& stack);
int Script_GetChr(ScriptStack& stack);
int Script_Str2Int(ScriptStack& stack);
int Script_IsNull(ScriptStack& stack);
int Script_StrLen(ScriptStack& stack);
int Script_ImportPString(const char*** input, PackedScriptString** output);
int Script_ExportPString(const PackedScriptString* source, char* destination);
int Script_ImportString(va_list* arguments, ScriptStack& output, ...);
int Script_ExportString(ScriptString* const* source, char* destination, ...);
ScriptString* CreateScriptString(const char* text, ...);
ScriptString* EnsureUniqueScriptString(ScriptString* string, unsigned short requestedSize);
