#pragma once
#include "stl/map.h"
#include "stl/vector.h"
#include "engine/ScriptStrings.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class ScriptIntArray;
class ScriptStack;
struct ScriptString;
class ScriptStringArray;
class ScriptStringMap;
class StringReference;

#pragma pack(push, 2)
// Packed polymorphic script integer array owning vector storage and a registered handle.
class ScriptIntArray
{
public:
    virtual ScriptIntArray* Destroy(unsigned char flags);
    ScriptIntArray();
    ScriptIntArray(const ScriptIntArray& source);
    ScriptIntArray(const int& initialValue);
    void Resize(int size);
    int GetSize();
    int GetOrCreateValueIndex(int index);
    int* GetOrCreateValuePointer(int index);
    void Assign(const ScriptIntArray* source);
    unsigned short* CopyReferenceTag(unsigned short* output);
    void Serialize(CVXPersistStream* archive);
    ~ScriptIntArray()
    {
        ReleaseHandle(storageHandle);
    }

    unsigned short storageHandle;
    stl::vector<int> values;
};

// Polymorphic handle-backed string-reference vector with a reserved default string.
class ScriptStringArray
{
public:
    virtual ~ScriptStringArray();
    ScriptStringArray();
    ScriptStringArray(const ScriptStringArray& source);
    ScriptStringArray(const int& initialValue);
    void Resize(int size);
    int GetSize();
    int GetOrCreateElementIndex(int index);
    void Assign(ScriptStringArray* source);
    void Serialize(CVXPersistStream* archive);
    __declspec(noinline) unsigned short* CopyReferenceTag(unsigned short* output)
    {
        *output = baseHandle;
        return output;
    }

    unsigned short baseHandle;
    stl::vector<StringReference> values;
};

// Polymorphic script string map with name indices, value slots, and free chain.
class ScriptStringMap
{
public:
    virtual ~ScriptStringMap();
    ScriptStringMap();
    ScriptStringMap(ScriptStringMap* source);
    ScriptStringMap(const unsigned int& initialValue);
    unsigned int GetSize();
    int FindValueIndex(const char* name);
    int GetOrCreateValueIndex(ScriptString* name);
    void Erase(ScriptString* key);
    void Assign(const ScriptStringMap* source);
    void Serialize(CVXPersistStream* stream);
    __declspec(noinline) unsigned short* CopyReferenceTag(unsigned short* output)
    {
        *output = baseHandle;
        return output;
    }

    unsigned short baseHandle;
    stl::map<StringReference, unsigned int> nameIndices;
    stl::vector<StringReference> values;
    int freeSlotHead;
};
#pragma pack(pop)

int Script_IntArray_Construct(ScriptStack& stack);
int Script_IntArray_CopyConstruct(ScriptStack& stack, const ScriptIntArray* const* source);
int Script_IntArray_Assign(ScriptStack& stack);
int Script_IntArray_GetElementReference(ScriptStack& stack);
int Script_IntArray_resize(ScriptStack& stack);
int Script_IntArray_size(ScriptStack& stack);
int Script_IntArray_find(ScriptStack& stack);
int Script_IntArray_PersistReference(ScriptStack& stack, CVXPersistStream* stream);
int Script_StringArray_Construct(ScriptStack& stack);
int Script_StringArray_CopyConstruct(ScriptStack& stack, const ScriptStringArray* const* source);
int Script_StringArray_Assign(ScriptStack& stack);
int Script_StringArray_GetElementReference(ScriptStack& stack);
int Script_StrArray_resize(ScriptStack& stack);
int Script_StrArray_size(ScriptStack& stack);
int Script_StrArray_find(ScriptStack& stack);
int SerializeStrArrayReference(ScriptStack& stack, CVXPersistStream* stream);
int Script_ConstructStrMap(ScriptStack& stack);
int Script_CopyConstructStrMap(ScriptStack& stack, ScriptStringMap* const* value);
int Script_DestroyStrMap(ScriptStack& stack);
int Script_AssignStrMap(ScriptStack& stack);
int Script_GetStrMapValueReference(ScriptStack& stack);
int Script_StrMap_erase(ScriptStack& stack);
int Script_StrMap_exists(ScriptStack& stack);
int Script_StrMap_size(ScriptStack& stack);
int SerializeStrMapReference(ScriptStack& stack, CVXPersistStream* stream);

extern ScriptString* g_defaultScriptString;
