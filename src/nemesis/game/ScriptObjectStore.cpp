#include "game/ScriptObjectStore.h"

#include "base/Strings.h"
#include "engine/ScriptObjectList.h"
#include "game/Command.h"
#include "game/NamedQuery.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"

#include "stl/deque.h"
#include "stl/string.h"

namespace
{
const unsigned short InvalidObjectHandle = 0xffff;

void PruneStoreBin()
{
    auto& handles = g_scriptObjectStoreBin.objectIds;
    for (auto position = handles.begin(); position != handles.end();)
    {
        auto* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (!object || object->IsDead())
        {
            position = handles.erase(position);
        }
        else
        {
            ++position;
        }
    }
}

constexpr unsigned short kInvalidObjectHandle = 0xffff;
}

void InitializeScriptObjectStoreBin()
{
    new (&g_scriptObjectStoreBin) ScriptObjectList();
    atexit(ScriptObjectList::DestroyScriptObjectStoreBin);
}

void PersistScriptObjectStoreBin(CVXPersistStream* archive)
{
    auto& objectIds = g_scriptObjectStoreBin.objectIds;
    for (auto position = objectIds.begin(); position != objectIds.end();)
    {
        auto* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (!object || object->IsDead())
        {
            position = objectIds.erase(position);
        }
        else
        {
            ++position;
        }
    }

    {
        PersistTagScope root(archive, "ScriptObjStoreBin");
        unsigned int count = 0;
        {
            XmlTagScope properties(archive, "properties");
            if (!archive->loading)
            {
                count = objectIds.size();
                archive->SerializeInt(&count, "count");
            }
            else
            {
                archive->SerializeInt(&count, "count");
                objectIds.clear();
            }
        }

        auto position = objectIds.begin();
        for (unsigned int index = 0; index < count; ++index, ++position)
        {
            XmlTagScope objectScope(archive, "object");
            if (!archive->loading)
            {
                archive->SerializeHandle(&*position, "list");
            }
            else
            {
                unsigned short handle = kInvalidObjectHandle;
                DispatchWordRecordAfterIdentifierLookup(&handle, archive, "list");
                objectIds.push_back(handle);
            }
        }
    }

    for (int index = 0; index < static_cast<int>(objectIds.size()); ++index)
    {
        auto* object = static_cast<CHandleObject*>(ResolveHandle(objectIds[index]));
        auto* storedObject = static_cast<CHandleObject*>(
            archive->SerializeObject(object, "store_bin_obj", 0));
        objectIds[index] = storedObject->Handle;
    }
}

void DestroyStoreBinObjects()
{
    auto& handles = g_scriptObjectStoreBin.objectIds;
    for (int index = 0; index < static_cast<int>(handles.size()); ++index)
    {
        delete static_cast<CHandleObject*>(ResolveHandle(handles[index]));
    }
    handles.clear();
}

CVXMapObj* FindStoreBinObject(CVXMapObj* reference, stl::string name)
{
    CVXMapObj* fallback = nullptr;
    PruneStoreBin();
    auto& handles = g_storeBinHandles;
    for (unsigned int index = 0; index < handles.size(); ++index)
    {
        auto* object = static_cast<CVXScriptObj*>(ResolveHandle(handles[index]));
        void* namedObject = ResolveHandle(object->name);
        if (namedObject && g_namedObjectQueryRegistry->FindNameEntryByIdentifier(namedObject)->c_str())
        {
            namedObject = ResolveHandle(object->name);
            const char* objectName = namedObject
                ? g_namedObjectQueryRegistry->FindNameEntryByIdentifier(namedObject)->c_str() : nullptr;
            if (name == objectName)
            {
                return object;
            }
        }
        stl::string objectName(object->definition->className.begin(), object->definition->className.end());
        stl::string referenceName(reference->definition->className.begin(), reference->definition->className.end());
        if (referenceName == objectName)
        {
            fallback = object;
        }
    }
    return fallback;
}

void DumpStoreBinContents()
{
    FormatSharedString("\nStore bin contents:\n");
    auto& handles = g_storeBinHandles;
    for (unsigned int index = 0; index < handles.size(); ++index)
    {
        if (handles[index] == InvalidObjectHandle)
        {
            FormatSharedString("[%d] : INVALID_HANDLE\n", index);
        }
        else
        {
            void* object = ResolveHandle(handles[index]);
            FormatSharedString("[%d] : this=0x%08x handle=%d\n", index, object,
                               static_cast<unsigned int>(handles[index]));
        }
    }
}

unsigned char DestroyDequeObjects(stl::deque<CVXPersistent*>::iterator first,
                                 stl::deque<CVXPersistent*>::iterator last, unsigned char result)
{
    for (; first != last; ++first)
    {
        delete *first;
    }
    return result;
}

void PersistObjectDeque(CVXPersistStream* stream, stl::deque<CVXCmd*>* objects, const char* tag,
                        const char* objectTag)
{
    PersistTagScope listScope(stream, tag);
    unsigned int count = 0;
    {
        XmlTagScope propertiesScope(stream, "properties");
        if (!stream->loading)
        {
            count = objects->size();
            stream->SerializeInt(&count, "count");
        }
        else
        {
            stream->SerializeInt(&count, "count");
            objects->clear();
        }
    }

    CVXCmd* loadedObject = nullptr;
    auto cursor = objects->begin();
    for (unsigned int index = 0; index < count; ++index, ++cursor)
    {
        XmlTagScope objectScope(stream, "object");
        if (!stream->loading)
        {
            stream->SerializeObject(*cursor, objectTag, 0);
        }
        else
        {
            // The stream is handed the previously loaded object, not a null one.
            loadedObject = static_cast<CVXCmd*>(stream->SerializeObject(loadedObject, objectTag, 0));
            objects->push_back(loadedObject);
        }
    }
}
