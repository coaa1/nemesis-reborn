#include "engine/ScriptObjectList.h"

#include "engine/ScriptInterpreter.h"
#include "game/Command.h"
#include "game/ScriptObjectStore.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"

#include "stl/algorithm.h"
#include "stl/deque.h"

namespace
{
__declspec(noinline) ScriptObjectList* GetReferencedList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        unsigned char* storage = static_cast<unsigned char*>(ResolveHandle(reference.resourceId));
        reference.cachedObject = storage ? reinterpret_cast<ScriptObjectList*>(storage + reference.offset) : nullptr;
    }
    return reference.cachedObject;
}

const unsigned short StandaloneListResource = 0xffff;
const unsigned short ListCleanupOpcode = 0x17;

#pragma pack(push, 1)
struct ListCleanupLink
    {
        unsigned short previousDistance;
        unsigned short opcode;
    };
#pragma pack(pop)

#pragma pack(push, 1)
struct ListReferenceInstruction
    {
        ScriptObjListReference reference;
        ListCleanupLink cleanup;
    };
#pragma pack(pop)

static_assert(sizeof(ScriptObjListReference) == 10, "List references must be packed");

static_assert(sizeof(ListReferenceInstruction) == 14, "List instructions must be packed");

void* ResolveRelativeObject(unsigned short resourceId, unsigned int offset)
    {
        unsigned char* storage = static_cast<unsigned char*>(ResolveHandle(resourceId));
        return storage ? storage + offset : nullptr;
    }

constexpr unsigned short kInvalidHandle = 0xffff;
}

__declspec(noinline) void* ScriptObjListReference::Resolve()
{
    return GetReferencedList(*this);
}

int EmitScriptObjListReference(ScriptObjectList*** input, unsigned char** output)
{
    ScriptObjectList** next = *input + 1;
    *input = next;
    ScriptObjectList* list = next[-1];
    ++list->referenceCount;

    ScriptObjListReference reference;
    reference.resourceId = StandaloneListResource;
    reference.offset = 0;
    reference.cachedObject = list;
    memcpy(*output, &reference, sizeof(reference));
    *output += sizeof(reference);

    ListCleanupLink* cleanup = reinterpret_cast<ListCleanupLink*>(*output);
    cleanup->previousDistance = g_scriptVM->lastCleanupRecord
        ? static_cast<unsigned short>(*output - g_scriptVM->lastCleanupRecord) : 0;
    cleanup->opcode = ListCleanupOpcode;
    g_scriptVM->lastCleanupRecord = *output;
    *output += sizeof(ListCleanupLink);
    return 1;
}

void ScriptObjectList::Persist(CVXPersistStream* stream)
{
    {
        PersistTagScope listScope(stream, "objlist");
        stl::deque<unsigned short>::iterator savedId = objectIds.begin();
        unsigned int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                count = objectIds.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                objectIds.clear();
            }
        }

        for (unsigned int index = 0; index < count; ++index, ++savedId)
        {
            XmlTagScope objectScope(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeHandle(&*savedId, "obj_handle");
            }
            else
            {
                unsigned short loadedId = kInvalidHandle;
                DoNothing();
                stream->SerializeHandle(&loadedId, "obj_handle");
                objectIds.push_back(loadedId);
            }
        }
    }
    stream->SerializeUnsignedInt(&owned, "owned");
    stream->SerializeInt(&referenceCount, "refcount");
}

const char* GetScriptObjectListClassName()
{
    return g_scriptObjectListClassName;
}

void* ScriptObjectList::CastTo(const char* className)
{
    if (className == g_scriptObjectListClassName)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

int SerializeScriptObjListReference(void** valueEnd, CVXPersistStream* stream)
{
    PersistTagScope referenceScope(stream, "ObjListReference");
    ScriptObjListReference& reference =
        reinterpret_cast<ListReferenceInstruction*>(*valueEnd)[-1].reference;

    if (!stream->loading)
    {
        PersistTagScope listScope(stream, "ObjList");
        if (reference.resourceId == StandaloneListResource)
        {
            stream->SerializeObjectReference(reference.cachedObject, "plistrefobj");
        }
        return 0;
    }

    if (reference.resourceId == StandaloneListResource)
    {
        reference.cachedObject = new ScriptObjectList;
        stream->SerializeObjectReference(reference.cachedObject, "plistrefobj");
        ++static_cast<ScriptObjectList*>(reference.cachedObject)->referenceCount;
    }
    else
    {
        reference.cachedObject = nullptr;
    }
    return 0;
}

ScriptObjectList* ScriptObjListReference::ResolveList(ScriptObjectList** result)
{
    *result = static_cast<ScriptObjectList*>(ResolveRelativeObject(resourceId, offset));
    return *result;
}

void ScriptObjectList::DestroyScriptObjectStoreBin()
{
    // The persistent base is torn down before the identifier storage is released.
    g_scriptObjectStoreBin.CVXPersistent::~CVXPersistent();
    g_scriptObjectStoreBin.objectIds.~deque();
}

ScriptObjectReference* ScriptObjectReference::Initialize(unsigned short identifier, unsigned int relativeOffset)
{
    handle = identifier;
    offset = relativeOffset;
    return this;
}

int AreScriptObjectListsEquivalent(const ScriptObjectList* left, const ScriptObjectList* right)
{
    if (left->objectIds.size() != right->objectIds.size())
    {
        return 0;
    }

    ScriptObjectList remaining(*right);
    for (unsigned short identifier : left->objectIds)
    {
        auto found = stl::find(remaining.objectIds.begin(), remaining.objectIds.end(), identifier);
        if (found == remaining.objectIds.end())
        {
            remaining.objectIds.clear();
            return 0;
        }
        remaining.objectIds.erase(found);
    }
    return remaining.objectIds.empty();
}
