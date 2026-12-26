#pragma once
#include "stl/deque.h"
#include "base/Object.h"
#include "game/ScriptObjects.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/MapObject.h"

class CObject;
class CVXMapObj;
class CVXPersistStream;
class CVXPersistent;
class ObjectIdStorage;
class ScriptObjectList;

#pragma pack(push, 2)
// Deque of sixteen-bit object identifiers; ScriptObjectList derives from it ahead of CVXPersistent, so the deque is built before and destroyed after the persistent part.
class ObjectIdStorage
{
public:

    stl::deque<unsigned short> objectIds;
};

class ScriptObjectList : public ObjectIdStorage, public CVXPersistent
{
public:
    virtual ~ScriptObjectList() = default;
    virtual void Persist(CVXPersistStream* stream);
    virtual void* CastTo(const char* className);
    static void DestroyScriptObjectStoreBin();
    ScriptObjectList() : ObjectIdStorage(), CVXPersistent(), referenceCount(0), owned(0)
    {
    }
    ScriptObjectList(const ScriptObjectList& source)
        : ObjectIdStorage(source), CVXPersistent(source),
          referenceCount(source.referenceCount), owned(source.owned)
    {
    }
    ScriptObjectList(unsigned int initialReferenceCount)
        : ObjectIdStorage(), CVXPersistent(), referenceCount(0), owned(initialReferenceCount)
    {
    }
    bool AppendUnitIdentifier(CVXMapObj* object)
    {
        CObject* candidate = object;
        if (candidate && candidate->CastTo(g_unitClassName))
        {
            objectIds.push_back(object->Handle);
        }
        return true;
    }

    unsigned int referenceCount;
    unsigned int owned;
};

// Packed list reference containing resource identifier, byte offset, and cached pointer.
class ScriptObjListReference
{
public:
    void* Resolve();
    ScriptObjectList* ResolveList(ScriptObjectList** result);

    unsigned short resourceId;
    unsigned int offset;
    ScriptObjectList* cachedObject;
};

// Packed script handle and object offset.
class ScriptObjectReference
{
public:
    ScriptObjectReference* Initialize(unsigned short identifier, unsigned int offset);

    unsigned short handle;
    unsigned int offset;
};
#pragma pack(pop)

int EmitScriptObjListReference(ScriptObjectList*** input, unsigned char** output);
const char* GetScriptObjectListClassName();
int SerializeScriptObjListReference(void** valueEnd, CVXPersistStream* stream);
int AreScriptObjectListsEquivalent(const ScriptObjectList* left, const ScriptObjectList* right);

extern const char* g_scriptObjectListClassName;
