#include "engine/ScriptArrays.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Command.h"
#include "game/ScriptEnvironment.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/vector.h"

namespace
{
const unsigned short kInvalidStorageHandle = 0xffff;
const unsigned int kMaximumSignedInteger = 0x7fffffffU;

unsigned int RequiredIntegerStorageSize(int index)
{
    const unsigned int nextIndex = static_cast<unsigned int>(index) + 1;
    return (nextIndex > kMaximumSignedInteger ? 0U : nextIndex) + 1;
}

enum
{
    kDeleteObject = 1,
    kStringMapCleanupType = 14
};

enum ScriptArrayCleanupType
{
    IntArrayCleanup = 12,
    StringArrayCleanup = 13
};

void PushArrayCleanupRecord(ScriptStack& stack, unsigned short type)
{
    ScriptStack writer = stack;
    unsigned short distanceToPrevious = g_scriptVM->lastCleanupRecord
        ? static_cast<unsigned short>(writer.top - g_scriptVM->lastCleanupRecord) : 0;
    writer.Push(distanceToPrevious);
    writer.Push(type);
    g_scriptVM->lastCleanupRecord = stack.top;
    stack.top += sizeof(unsigned short) * 2;
}

const unsigned short kInvalidScriptHandle = 0xffff;
const unsigned int kReservedStringSlots = 1;
const unsigned short StringMapCleanupType = 0x0e;
const unsigned short InvalidScriptHandle = 0xffff;
const unsigned int ReservedStringSlots = 1;
const int kNoValueSlot = -1;
const int kArchiveLoading = 1;

struct ScriptReferenceRelease
{
    StringReference& reference;

    ~ScriptReferenceRelease()
    {
        if (reference.valid)
            ReleaseScriptString(reference.stringData);
        reference.valid = false;
    }
};

void ResizeStringReferences(stl::vector<StringReference>& values, unsigned int count)
{
    if (!g_defaultScriptString)
        g_defaultScriptString = CreateScriptString(kEmptyTextLiteral);
    StringReference empty;
    empty.stringData = g_defaultScriptString;
    RetainScriptString(empty.stringData);
    empty.valid = true;
    ScriptReferenceRelease release = {empty};
    values.resize(count, empty);
}

bool ScriptTextEquals(const char* left, const char* right)
{
    while (*left == *right && *left)
    {
        ++left;
        ++right;
    }
    return *left == *right;
}

void SerializeStringReference(StringReference& value, CVXPersistStream* archive)
{
    if (archive->loading == kArchiveLoading && value.valid)
        ReleaseScriptString(value.stringData);
    unsigned int valid = value.valid;
    archive->SerializeUnsignedInt(&valid, nullptr);
    value.valid = valid != 0;
    if (value.valid)
    {
        SerializeScriptString(&value.stringData, archive);
        return;
    }
    unsigned int payload = reinterpret_cast<unsigned int>(value.stringData);
    archive->SerializeUnsignedInt(&payload, nullptr);
    value.stringData = reinterpret_cast<ScriptString*>(payload);
}

ScriptString* GetDefaultArrayString()
{
    ScriptString* defaultText = g_defaultScriptString;
    if (defaultText)
        return defaultText;

    defaultText = CreateScriptString(kEmptyTextLiteral);
    g_defaultScriptString = defaultText;
    return defaultText;
}

void ResizeArrayReferences(stl::vector<StringReference>& references, unsigned int size)
{
    const StringReference defaultValue(GetDefaultArrayString());
    references.resize(size, defaultValue);
}

// Receives the handle for the duration of one allocation expression.
struct HandleResult
{
    HandleResult()
    {
    }
    unsigned short* Receive()
    {
        return &value;
    }

    unsigned short value;
};

constexpr int kLoading = 1;

enum
{
    StringElementStride = sizeof(StringReference),
    LoadingArchiveMode = 1
};
}

ScriptIntArray::ScriptIntArray()
    : storageHandle(kInvalidStorageHandle), values(1, 0)
{
    unsigned short allocatedHandle;
    storageHandle = *AllocateAsyncHandle(&allocatedHandle, values.data());
}

ScriptIntArray* ScriptIntArray::Destroy(unsigned char flags)
{
    ScriptIntArray* object = this;
    if (flags & kDeleteObject)
        delete object;
    else
        object->~ScriptIntArray();
    return object;
}

ScriptIntArray::ScriptIntArray(const ScriptIntArray& source)
    : storageHandle(kInvalidStorageHandle)
{
    values = source.values;
    unsigned short allocatedHandle;
    storageHandle = *AllocateAsyncHandle(&allocatedHandle, values.data());
}

ScriptIntArray::ScriptIntArray(const int& initialValue)
    : storageHandle(kInvalidStorageHandle)
{
}

void ScriptIntArray::Resize(int size)
{
    values.resize(static_cast<unsigned int>(size < 0 ? 0 : size) + 1, 0);
    RebindHandle(storageHandle, values.data());
}

int ScriptIntArray::GetSize()
{
    return static_cast<int>(values.size()) - 1;
}

int ScriptIntArray::GetOrCreateValueIndex(int index)
{
    if (index < 0)
        return 0;

    if (index >= static_cast<int>(values.size()) - 1)
    {
        values.resize(RequiredIntegerStorageSize(index), 0);
        RebindHandle(storageHandle, values.data());
    }
    return static_cast<int>(static_cast<unsigned int>(index) + 1);
}

int* ScriptIntArray::GetOrCreateValuePointer(int index)
{
    if (index < 0)
        return values.data();

    if (index >= static_cast<int>(values.size()) - 1)
    {
        values.resize(RequiredIntegerStorageSize(index), 0);
        RebindHandle(storageHandle, values.data());
    }
    return values.data() + static_cast<unsigned int>(index) + 1;
}

void ScriptIntArray::Assign(const ScriptIntArray* source)
{
    values = source->values;
    RebindHandle(storageHandle, values.data());
}

__declspec(noinline) unsigned short* ScriptIntArray::CopyReferenceTag(unsigned short* output)
{
    *output = storageHandle;
    return output;
}

void ScriptIntArray::Serialize(CVXPersistStream* archive)
{
    archive->SerializeHandle(&storageHandle, "base_handle");
    {
        PersistTagScope arrayScope(archive, "array");
        unsigned int count;
        unsigned int index = 0;
        bool propertiesPending = true;
        int value;

        while (propertiesPending || index < count)
        {
            XmlTagScope elementScope(archive, propertiesPending ? "properties" : "object");
            if (propertiesPending)
            {
                if (archive->loading == 0)
                {
                    count = values.size();
                    archive->SerializeInt(&count, "count");
                }
                else
                {
                    archive->SerializeInt(&count, "count");
                    values.clear();
                }
                propertiesPending = false;
                continue;
            }

            if (archive->loading == 0)
            {
                archive->SerializeLong(&values[index], "int");
            }
            else
            {
                DoNothing();
                archive->SerializeLong(&value, "int");
                values.push_back(value);
            }
            ++index;
        }
    }

    if (archive->loading == 1)
    {
        RebindHandle(storageHandle, values.data());
    }
}

ScriptStringArray::ScriptStringArray() : baseHandle(InvalidScriptHandle)
{
    if (!g_defaultScriptString)
        g_defaultScriptString = CreateScriptString(kEmptyTextLiteral);
    values.resize(ReservedStringSlots, StringReference(g_defaultScriptString));
    unsigned short handle;
    baseHandle = *AllocateAsyncHandle(&handle, values.data());
}

ScriptStringArray::ScriptStringArray(const ScriptStringArray& source)
    : baseHandle(kInvalidStorageHandle)
{
    values = source.values;
    unsigned short allocatedHandle;
    baseHandle = *AllocateAsyncHandle(&allocatedHandle, values.data());
}

ScriptStringArray::ScriptStringArray(const int& initialValue)
    : baseHandle(kInvalidScriptHandle)
{
}

void ScriptStringArray::Resize(int size)
{
    const unsigned int requested = static_cast<unsigned int>(size < 0 ? 0 : size) + kReservedStringSlots;
    ResizeArrayReferences(values, requested);
    RebindHandle(baseHandle, values.data());
}

int ScriptStringArray::GetSize()
{
    return static_cast<int>(values.size()) - 1;
}

int ScriptStringArray::GetOrCreateElementIndex(int index)
{
    if (index < 0)
        return 0;

    // The first slot is reserved: element i lives at i + 1.
    const unsigned int elementIndex = static_cast<unsigned int>(index) + kReservedStringSlots;
    const int currentCount = static_cast<int>(values.end() - values.begin());
    if (index < currentCount - static_cast<int>(kReservedStringSlots))
        return static_cast<int>(elementIndex);

    int requestedIndex = static_cast<int>(elementIndex);
    if (requestedIndex < 0)
        requestedIndex = 0;
    const unsigned int requestedCount = static_cast<unsigned int>(requestedIndex) + kReservedStringSlots;
    if (!g_defaultScriptString)
        g_defaultScriptString = CreateScriptString(kEmptyTextLiteral);
    {
        StringReference defaultValue(g_defaultScriptString);
        values.resize(requestedCount, defaultValue);
    }
    RebindHandle(baseHandle, values.data());
    return static_cast<int>(elementIndex);
}

void ScriptStringArray::Assign(ScriptStringArray* source)
{
    if (source != this)
        values = source->values;
    RebindHandle(baseHandle, values.data());
}

void ScriptStringArray::Serialize(CVXPersistStream* archive)
{
    archive->SerializeHandle(&baseHandle, "base_handle");
    const bool loading = archive->loading == kArchiveLoading;
    int count;
    if (!loading)
        count = static_cast<int>(values.size());
    archive->SerializeInt(&count, "count");
    if (loading)
        ResizeStringReferences(values, static_cast<unsigned int>(count));
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
        SerializeStringReference(values[index], archive);
    if (loading)
        RebindHandle(baseHandle, values.data());
}

ScriptStringMap::ScriptStringMap()
    : baseHandle(kInvalidScriptHandle), nameIndices(stl::less<StringReference>())
{
    baseHandle = *AllocateAsyncHandle(HandleResult().Receive(), this);
    freeSlotHead = kNoValueSlot;
}

// Compiler gap: not proven equal to the original (different: 267 of 269 trials agree. First difference: memory at 0x24: original leaves 0x00001700, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
ScriptStringMap::ScriptStringMap(ScriptStringMap* source)
    : baseHandle(kInvalidScriptHandle), nameIndices(source->nameIndices.key_comp())
{
    nameIndices = source->nameIndices;
    values = source->values;
    freeSlotHead = source->freeSlotHead;
    unsigned short allocatedHandle;
    baseHandle = *AllocateAsyncHandle(&allocatedHandle, values.data());
}

// Compiler gap: not proven equal to the original (different: 13 of 14 trials agree. First difference: memory at 0x4: original leaves 0xbb8c0000, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
ScriptStringMap::ScriptStringMap(const unsigned int& initialValue)
    : baseHandle(kInvalidScriptHandle), nameIndices(stl::less<StringReference>())
{
}

unsigned int ScriptStringMap::GetSize()
{
    return nameIndices.size();
}

int ScriptStringMap::FindValueIndex(const char* name)
{
    for (const auto& entry : nameIndices)
    {
        if (ScriptTextEquals(entry.first.stringData->text, name))
            return static_cast<int>(entry.second);
    }
    return kNoValueSlot;
}

int ScriptStringMap::GetOrCreateValueIndex(ScriptString* name)
{
    for (const auto& entry : nameIndices)
    {
        if (ScriptTextEquals(entry.first.stringData->text, name->text))
        {
            if (static_cast<int>(entry.second) >= 0)
                return static_cast<int>(entry.second);
            break;
        }
    }

    int index = freeSlotHead;
    if (index >= 0)
    {
        StringReference& value = values[index];
        freeSlotHead = reinterpret_cast<int>(value.stringData);
        if (!value.valid)
        {
            value.stringData = g_defaultScriptString;
            RetainScriptString(g_defaultScriptString);
            value.valid = true;
        }
        return index;
    }

    index = static_cast<int>(values.size());
    if (!g_defaultScriptString)
        g_defaultScriptString = CreateScriptString(kEmptyTextLiteral);
    {
        StringReference empty;
        empty.stringData = g_defaultScriptString;
        RetainScriptString(empty.stringData);
        empty.valid = true;
        ScriptReferenceRelease release = {empty};
        values.push_back(empty);
    }

    {
        StringReference key;
        key.stringData = name;
        key.valid = true;
        RetainScriptString(name);
        ScriptReferenceRelease release = {key};
        nameIndices[key] = index;
    }
    if (!values.empty())
        RebindHandle(baseHandle, values.data());
    return index;
}

void ScriptStringMap::Erase(ScriptString* key)
{
    for (auto entry = nameIndices.begin(); entry != nameIndices.end();)
    {
        if (entry->first.stringData != key && strcmp(key->text, entry->first.stringData->text) != 0)
        {
            ++entry;
            continue;
        }

        unsigned int slotIndex = entry->second;
        StringReference& value = values[slotIndex];
        if (value.valid)
        {
            ReleaseScriptString(value.stringData);
            value.valid = false;
        }
        value.stringData = reinterpret_cast<ScriptString*>(freeSlotHead);
        freeSlotHead = slotIndex;
        nameIndices.erase(entry++);
    }
}

void ScriptStringMap::Assign(const ScriptStringMap* source)
{
    values = source->values;
    nameIndices = source->nameIndices;
    freeSlotHead = source->freeSlotHead;

    if (values.size() != 0)
        RebindHandle(baseHandle, &values.front());
}

void ScriptStringMap::Serialize(CVXPersistStream* stream)
{
    stream->SerializeHandle(&baseHandle, "base_handle");
    stream->SerializeLong(&freeSlotHead, nullptr);

    unsigned int count;
    if (stream->loading == kLoading)
    {
        stream->SerializeLong(&count, nullptr);
        if (!g_defaultScriptString)
            g_defaultScriptString = CreateScriptString(kEmptyTextLiteral);

        StringReference reference(g_defaultScriptString);
        for (; count != 0; --count)
        {
            SerializeStringReference(reference, stream);
            unsigned int valueIndex;
            stream->SerializeLong(&valueIndex, nullptr);
            nameIndices[reference] = valueIndex;
        }

        stream->SerializeLong(&count, nullptr);
        for (; count != 0; --count)
        {
            SerializeStringReference(reference, stream);
            values.push_back(reference);
        }

        if (values.size() != 0)
            RebindHandle(baseHandle, &values.front());
        return;
    }

    count = nameIndices.size();
    stream->SerializeLong(&count, nullptr);
    for (auto& entry : nameIndices)
    {
        SerializeStringReference(const_cast<StringReference&>(entry.first), stream);
        stream->SerializeLong(&entry.second, nullptr);
    }

    count = values.size();
    stream->SerializeLong(&count, nullptr);
    for (StringReference& reference : values)
        SerializeStringReference(reference, stream);
}

int Script_IntArray_Construct(ScriptStack& stack)
{
    ScriptIntArray* array = new ScriptIntArray();
    stack.Push(array);
    PushArrayCleanupRecord(stack, IntArrayCleanup);
    return 0;
}

int Script_IntArray_CopyConstruct(ScriptStack& stack, const ScriptIntArray* const* source)
{
    ScriptIntArray* array = new ScriptIntArray(**source);
    stack.Push(array);
    PushArrayCleanupRecord(stack, IntArrayCleanup);
    return 0;
}

int Script_IntArray_Assign(ScriptStack& stack)
{
    ScriptIntArray** source = stack.PopObject<ScriptIntArray*>();
    ScriptIntArray** destination = stack.PopObject<ScriptIntArray*>();
    (*destination)->Assign(*source);
    return 0;
}

int Script_IntArray_GetElementReference(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    ScriptIntArray* array = *stack.PopObject<ScriptIntArray*>();
    unsigned int offset = static_cast<unsigned int>(array->GetOrCreateValueIndex(index)) << 2;
    unsigned short tag;
    unsigned short* copiedTag = array->CopyReferenceTag(&tag);
    ScriptObjectReference reference;
    reference.handle = *copiedTag;
    reference.offset = offset;
    stack.Push(reference);
    return 0;
}

int Script_IntArray_resize(ScriptStack& stack)
{
    int size = stack.Pop<int>();
    ScriptIntArray* array = *stack.PopObject<ScriptIntArray*>();
    array->Resize(size);
    return 0;
}

int Script_IntArray_size(ScriptStack& stack)
{
    ScriptIntArray* array = *stack.PopObject<ScriptIntArray*>();
    stack.Push(array->GetSize());
    return 0;
}

int Script_IntArray_find(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    ScriptIntArray* array = *stack.PopObject<ScriptIntArray*>();
    stl::vector<int>::iterator found = stl::find(array->values.begin(), array->values.end(), value);
    int index = found == array->values.end() ? -1 : static_cast<int>(found - array->values.begin());
    stack.Push(index);
    return 0;
}

int Script_IntArray_PersistReference(ScriptStack& stack, CVXPersistStream* stream)
{
    ScriptStack storedValue = stack;
    storedValue.Pop<unsigned int>();
    ScriptIntArray** array = storedValue.PopStorage<ScriptIntArray*>();
    PersistTagScope scope(stream, "IntArrayRef");
    if (stream->loading == LoadingArchiveMode)
        {
        int initialValue = 0;
        *array = new ScriptIntArray(initialValue);
    }
    (*array)->Serialize(stream);
    return 0;
}

int Script_StringArray_Construct(ScriptStack& stack)
{
    ScriptStringArray* array = new ScriptStringArray();
    stack.Push(array);
    PushArrayCleanupRecord(stack, StringArrayCleanup);
    return 0;
}

int Script_StringArray_CopyConstruct(ScriptStack& stack, const ScriptStringArray* const* source)
{
    ScriptStringArray* array = new ScriptStringArray(**source);
    stack.Push(array);
    PushArrayCleanupRecord(stack, StringArrayCleanup);
    return 0;
}

int Script_StringArray_Assign(ScriptStack& stack)
{
    ScriptStringArray** source = stack.PopObject<ScriptStringArray*>();
    ScriptStringArray** destination = stack.PopObject<ScriptStringArray*>();
    (*destination)->Assign(*source);
    return 0;
}

int Script_StringArray_GetElementReference(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    ScriptStringArray** array = stack.PopObject<ScriptStringArray*>();
    unsigned int offset = (*array)->GetOrCreateElementIndex(index) * StringElementStride;
    unsigned short handle;
    (*array)->CopyReferenceTag(&handle);
    ScriptObjectReference reference;
    reference.handle = handle;
    reference.offset = offset;
    stack.Push(reference);
    return 0;
}

int Script_StrArray_resize(ScriptStack& stack)
{
    int size = stack.Pop<int>();
    ScriptStringArray* array = *stack.PopObject<ScriptStringArray*>();
    array->Resize(size);
    return 0;
}

int Script_StrArray_size(ScriptStack& stack)
{
    ScriptStringArray* array = *stack.PopObject<ScriptStringArray*>();
    stack.Push(array->GetSize());
    return 0;
}

int Script_StrArray_find(ScriptStack& stack)
{
    ScriptString* text = stack.PopString();
    ScriptStringArray* array = *stack.PopObject<ScriptStringArray*>();
    auto current = array->values.begin();
    const auto end = array->values.end();
    {
        StringReference key(text);
        int remaining = static_cast<int>(end - current);
        while (remaining > 0 && !StringReferencesEqual(&*current, &key))
        {
            --remaining;
            ++current;
        }
        if (remaining <= 0)
            current = end;
    }
    stack.Push(current == array->values.end() ? -1 : static_cast<int>(current - array->values.begin()));
    return 0;
}

int SerializeStrArrayReference(ScriptStack& stack, CVXPersistStream* stream)
{
    ScriptStack storedValue = stack;
    storedValue.Pop<unsigned int>();
    ScriptStringArray** array = storedValue.PopStorage<ScriptStringArray*>();
    PersistTagScope scope(stream, "StrArrayRef");
    if (stream->loading == LoadingArchiveMode)
        {
        int initialValue = 0;
        *array = new ScriptStringArray(initialValue);
    }
    (*array)->Serialize(stream);
    return 0;
}

int Script_ConstructStrMap(ScriptStack& stack)
{
    ScriptStringMap* map = new ScriptStringMap();
    stack.Push(map);
    stack.PushCleanupRecord(StringMapCleanupType);
    return 0;
}

int Script_CopyConstructStrMap(ScriptStack& stack, ScriptStringMap* const* value)
{
    ScriptStringMap* map = new ScriptStringMap(*value);
    stack.Push(map);
    stack.PushCleanupRecord(StringMapCleanupType);
    return 0;
}

int Script_DestroyStrMap(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    delete stack.Pop<ScriptStringMap*>();
    return 0;
}

int Script_AssignStrMap(ScriptStack& stack)
{
    ScriptStringMap** source = stack.PopObject<ScriptStringMap*>();
    ScriptStringMap** destination = stack.PopObject<ScriptStringMap*>();
    (*destination)->Assign(*source);
    return 0;
}

int Script_GetStrMapValueReference(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    ScriptStringMap** map = stack.PopObject<ScriptStringMap*>();
    unsigned int offset = (*map)->GetOrCreateValueIndex(key) * StringElementStride;
    unsigned short handle;
    (*map)->CopyReferenceTag(&handle);
    ScriptObjectReference reference;
    reference.handle = handle;
    reference.offset = offset;
    stack.Push(reference);
    return 0;
}

int Script_StrMap_erase(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    ScriptStringMap* map = *stack.PopObject<ScriptStringMap*>();
    map->Erase(key);
    return 0;
}

int Script_StrMap_exists(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    ScriptStringMap* map = *stack.PopObject<ScriptStringMap*>();
    bool exists = map->FindValueIndex(key->text) >= 0;
    stack.Push(exists);
    return 0;
}

int Script_StrMap_size(ScriptStack& stack)
{
    ScriptStringMap* map = *stack.PopObject<ScriptStringMap*>();
    stack.Push(static_cast<int>(map->GetSize()));
    return 0;
}

int SerializeStrMapReference(ScriptStack& stack, CVXPersistStream* stream)
{
    ScriptStack storedValue = stack;
    storedValue.Pop<unsigned int>();
    ScriptStringMap** map = storedValue.PopStorage<ScriptStringMap*>();
    PersistTagScope scope(stream, "StrMapRef");
    if (stream->loading == LoadingArchiveMode)
        {
        unsigned int initialValue = 0;
        *map = new ScriptStringMap(initialValue);
    }
    (*map)->Serialize(stream);
    return 0;
}
