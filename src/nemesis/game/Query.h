#pragma once
#include "stl/deque.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"

class CVXAQuery;
class CVXComplexQuery;
class CVXMapObj;
class CVXObjQuery;
class CVXPartyQuery;
class CVXPersistStream;
class CVXSetOpQuery;
class CVXThreadable;
class ScriptObjectList;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXAQuery : public CVXThreadable, virtual public CObject
{
public:
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Refresh();
    virtual ScriptObjectList* GetResults() = 0;
    virtual int ContainsObject(const unsigned short* objectId);
    virtual int IsResultEmpty();
    virtual int IsRegistered() const = 0;
    virtual unsigned int GetRefreshInterval() = 0;
    virtual unsigned int GetNextRefresh() = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void Initialize();
    void AddRef();
    CVXAQuery* Release();
    void OnRefreshTimer(ThreadRecord* thread);
    CVXAQuery() : CVXThreadable(g_game->threadManagers[0], 1, 1), results(), refcount(0)
    {
    }
    explicit CVXAQuery(int forLoading) : CVXThreadable(forLoading), results(0)
    {
    }

    ScriptObjectList results;
    int refcount;
};

class CVXComplexQuery : public CVXAQuery, virtual public CObject
{
public:
    virtual void Persist(CVXPersistStream* stream);
    virtual ScriptObjectList* GetResults();
    virtual int ContainsObject(const unsigned short* objectId);
    virtual int IsResultEmpty();
    virtual unsigned int GetRefreshInterval();
    virtual unsigned int GetNextRefresh();
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXComplexQuery(unsigned int interval) : CVXAQuery(), nextRefresh(g_game->commandTime), refreshInterval(interval)
    {
    }
    bool IsRegistered() { return true; }
    CVXComplexQuery() : CVXAQuery(0)
    {
    }
    explicit CVXComplexQuery(int forLoading) : CVXAQuery(forLoading) {}
    int IsRegistered() const
    {
        return 1;
    }

    unsigned int nextRefresh;
    unsigned int refreshInterval;
};

class CVXGroupQuery : public CVXAQuery, virtual public CObject
{
public:
    virtual ~CVXGroupQuery()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    virtual ScriptObjectList* GetResults();
    virtual int IsRegistered() const;
    virtual unsigned int GetRefreshInterval();
    virtual unsigned int GetNextRefresh();
    virtual int ContainsResultObject(CVXMapObj* target);
    virtual void AddObject(CVXMapObj* object);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void ModifyUnitLevels(int adjustment);
    void RemoveObject(CVXMapObj* object);
    ScriptObjectList* SpawnInHolder(unsigned int holderHandle);
    ScriptObjectList* Spawn();
    CVXGroupQuery() : CVXAQuery(), TemplatesList(), JustSpawnedList()
    {
        refcount = 1;
    }
    explicit CVXGroupQuery(int forLoading) : CVXAQuery(forLoading), TemplatesList(), JustSpawnedList() {}
    explicit CVXGroupQuery(unsigned int spawnedListOwnership) : CVXAQuery(0), TemplatesList(), JustSpawnedList(spawnedListOwnership) {}

    ScriptObjectList TemplatesList;
    ScriptObjectList JustSpawnedList;
};

class CVXObjQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXObjQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXObjQuery(unsigned short objectHandle) : CVXComplexQuery(), object_handle(-1)
    {
        object_handle = objectHandle;
    }
    CVXObjQuery(unsigned short objectHandle, unsigned int interval) : CVXComplexQuery(interval), object_handle(objectHandle)
    {
    }

    unsigned short object_handle;
};

class CVXSetOpQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXSetOpQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void RefreshResults();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXSetOpQuery(int operation, CVXAQuery* query1, CVXAQuery* query2);
    CVXSetOpQuery() : CVXComplexQuery(0) {}

    int operation;
    CVXAQuery* queries[2];
};
#pragma pack(pop)

void* CreateGroupQuery();
void* CreateCVXSetOpQuery();
void* CreateObjQuery();
void InitializeQueryIteratorCleanup();
void DestroyQueries();
void PersistQueryRegistries(CVXPersistStream* stream);
void InitializeSetOpQueryRegistryAndRegisterCleanup();
void InitializeSetOpQueryRegistry();
void DestroySetOpQueryRegistry();
CVXSetOpQuery* GetOrCreateSetOpQuery(int operation, CVXAQuery* query1, CVXAQuery* query2);
void PersistSetOpQueryRegistry(CVXPersistStream* archive);
void InitializeObjectQueryRegistryAtStartup();
void InitializeObjectQueryRegistry();
void DestroyObjectQueryRegistry();
CVXObjQuery* GetOrCreateObjectQuery(unsigned short objectHandle);
void DestroyObjectQueries();
unsigned int __stdcall PreserveUnsignedValue(unsigned int value);
stl::deque<unsigned short>::iterator RemoveDeadObjectIdsFromDequeRange(stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last, int mode);
void PersistObjectHandleList(CVXPersistStream* archive, ScriptObjectList* objects, const char* context, const char* objectType);
stl::deque<unsigned short>::iterator FindFirstDeadObjectIdDispatch(stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last, int mode);
stl::deque<unsigned short>::iterator CopyLiveObjectIdsToDequeRange(stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last, stl::deque<unsigned short>::iterator output);
stl::deque<unsigned short>::iterator FindFirstNullOrDeadObjectId(stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last);

extern const char* g_complexQueryClassName;
extern const char* g_setOpQueryClassName;
extern const char* g_objQueryClassName;
extern const char* g_aQueryClassName;
extern const char* g_groupQueryClassName;
extern unsigned char g_objectQueryRegistryStorageReleased;
extern unsigned char g_setOpQueryRegistryCleanupFlags;
extern stl::vector<CVXSetOpQuery*> g_setOpQueries;
extern CVXSetOpQuery** g_setOpQueriesEnd;
extern CVXSetOpQuery** g_setOpQueriesCapacityEnd;
extern stl::vector<CVXObjQuery*> g_objectQueries;
extern CVXObjQuery** g_objectQueriesEnd;
extern CVXObjQuery** g_objectQueriesCapacityEnd;
extern CVXPartyQuery* g_partyQuery;
