#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/Query.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/World.h"

class CHandleObject;
class CVXComplexQuery;
class CVXMapObj;
class CVXObjsInSightQuery;
class CVXPersistStream;
class CVXScriptObj;
struct ObjectPlayerQueryMasks;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXObjsInSightQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXObjsInSightQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXObjsInSightQuery(unsigned int objectHandle, stl::string classNames, int range, int visibleOnly);
    CVXObjsInSightQuery() : CVXComplexQuery(0), object(0xffffu), classNames() {}

    unsigned short object;
    stl::string classNames;
    int range;
    unsigned int visible_only;
};

// Spatial search context holding masks, match count, results, class filters, reference object, and visibility option.
class SightQuerySearchContext
{
public:
    SightQuerySearchContext(int option, void* results, CVXScriptObj* referenceObject, unsigned int playerMask, stl::string classNames, int visibleOnly);
    bool VisitObject(CVXMapObj* object);
    ~SightQuerySearchContext()
    {
    }

    ObjectPlayerQueryMasks masks;
    int collectResults;
    int matchCount;
    ScriptObjectList* results;
    stl::list<ScriptClassDefinition*> classFilters;
    CVXScriptObj* referenceObject;
    int visibleOnly;
};
#pragma pack(pop)

void* CreateCVXObjsInSightQuery();
void InitializeSightQueryCacheLifetime();
void ResetSightQueryCacheStorage();
void ReleaseSightQueryCacheOnce();
CVXObjsInSightQuery* GetOrCreateObjsInSightQuery(CVXScriptObj* object, stl::string classNames, int range, int visibleOnly);
void DeleteAllObjsInSightQueries();
void InvalidateObjsInSightQueriesForObject(const CHandleObject* object);

extern const char* g_objsInSightQueryClassName;
extern unsigned char g_sightQueryStorageReleased;
extern stl::vector<CVXObjsInSightQuery*> g_objsInSightQueries;
extern CVXObjsInSightQuery** g_objsInSightQueriesEnd;
extern CVXObjsInSightQuery** g_objsInSightQueriesCapacityEnd;
