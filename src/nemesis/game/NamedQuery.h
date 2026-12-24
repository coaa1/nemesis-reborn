#pragma once
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/Query.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXArea;
class CVXGroupQuery;
class CVXMapObj;
class CVXNamedObjQuery;
class CVXPersistStream;
class CVXUnit;
class GroupQueryNameRegistry;
struct QueryFallbackName;
class World;

#pragma pack(push, 2)
class CVXNamedObjQuery : public CVXGroupQuery, virtual public CObject
{
public:
    virtual ~CVXNamedObjQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual int IsRegistered() const;
    virtual void AddObject(CVXMapObj* object);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    stl::string GetName();
    CVXUnit* Spawn();
    explicit CVXNamedObjQuery(int forLoading) : CVXGroupQuery(forLoading) {}
    CVXNamedObjQuery() : CVXGroupQuery()
    {
    }
};

// Group query name registry containing a mode and two tree containers.
class GroupQueryNameRegistry
{
public:
    const char* RegisterName(CVXGroupQuery* query, stl::string name);
    const char* RegisterNamedQuery(CVXNamedObjQuery* query, stl::string name);
    const char* EraseMatchingEntries(CVXGroupQuery* query);
    int ContainsId(CVXNamedObjQuery* query);
    const char* GetName(CVXNamedObjQuery* query, stl::string* output);
    const char* RenameNamedQuery(CVXNamedObjQuery* query, stl::string name);
    const char* RenameGroupQuery(CVXGroupQuery* query, stl::string name);
    const char* ResolveActiveName(CVXGroupQuery** group, stl::string name);
    CVXNamedObjQuery* FindNamedQuery(stl::string name);
    const stl::string* FindNameEntryByIdentifier(void* object);
    GroupQueryNameRegistry() : registryMode(1)
    {
    }
    ~GroupQueryNameRegistry()
    {
    }
    void Destroy()
    {
        GroupQueryNameRegistry::~GroupQueryNameRegistry();
    }

    int registryMode;
    stl::multimap<stl::string, CVXGroupQuery*> queries;
    stl::multimap<stl::string, CVXGroupQuery*> secondaryQueries;
};

// Named object query registry containing a mode and two tree containers.
class NamedObjectQueryNameRegistry
{
public:
    NamedObjectQueryNameRegistry() : registryMode(1)
    {
    }

    int registryMode;
    stl::multimap<stl::string, CVXNamedObjQuery*> queries;
    stl::multimap<stl::string, CVXNamedObjQuery*> secondaryQueries;
};

// A pair of deque iterators delimiting resolved object pointers.
struct ResolvedObjectRange
{

    stl::deque<CVXMapObj*>::iterator begin;
    stl::deque<CVXMapObj*>::iterator end;
};

// Owns the fallback query name and exposes its text to existing character-string callers.
struct QueryFallbackName
{
    explicit QueryFallbackName(const char* initialText) : text(initialText)
    {
    }
    const char* c_str() const
    {
        return text.c_str();
    }
    operator const char*() const
    {
        return c_str();
    }

    stl::string text;
};
#pragma pack(pop)

void InitializeFallbackNameString();
void ReleaseFallbackNameStringStorage();
void* CreateNamedObjQuery();
CVXArea* GetAreaByName(stl::string name);
stl::vector<CVXMapObj*>* __fastcall GetCachedGroupObjectCasts(World* owner);
unsigned int ContainsResolvedObjectLookupTarget(const void* iteratorRange, const CVXMapObj* object);
stl::string BuildQueryScriptDeclarations();

extern const char* g_iniKeyNotFoundError;
extern const char* g_duplicateQueryNameError;
extern const char* g_namedObjQueryClassName;
extern QueryFallbackName g_fallbackNameStringBegin;
extern char* g_fallbackNameStringEnd;
extern char* g_fallbackNameStringCapacityEnd;
extern GroupQueryNameRegistry* g_namedObjectQueryRegistry;
extern GroupQueryNameRegistry* g_templateNamedObjectQueryRegistry;
