#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/Hero.h"
#include "game/Query.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"

class CVXAttachedUnitsQuery;
class CVXComplexQuery;
class CVXHero;
class CVXPartyQuery;
class CVXPersistStream;
class CVXPlayerFlagsQuery;
class CVXScriptObj;
class ScriptClassDefinition;

#pragma pack(push, 2)
class CVXAttachedUnitsQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXAttachedUnitsQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXAttachedUnitsQuery(CVXHero* hero, stl::string unitClass);
    explicit CVXAttachedUnitsQuery(int forLoading) : CVXComplexQuery(forLoading), hero(-1), unitClass()
    {
    }

    unsigned short hero;
    stl::string unitClass;
};

class CVXPartyQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXPartyQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    explicit CVXPartyQuery(int forLoading) : CVXComplexQuery(forLoading)
    {
    }
    CVXPartyQuery() : CVXComplexQuery(1000u)
    {
    }
};

class CVXPlayerFlagsQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXPlayerFlagsQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPlayerFlagsQuery(int player, unsigned int flags, stl::string className);
    explicit CVXPlayerFlagsQuery(int forLoading) : CVXComplexQuery(forLoading), className()
    {
    }

    int player;
    unsigned int flags;
    stl::string className;
    unsigned int isObjectClass;
    ScriptClassDefinition* classInfo;
};
#pragma pack(pop)

void* CreateCVXPlayerFlagsQuery();
void* CreateCVXAttachedUnitsQuery();
void* CreatePartyQuery();
void InitializePlayerFlagsQueryCacheLifetime();
void ResetPlayerFlagsQueryCacheStorage();
void ReleasePlayerFlagsQueryCacheOnce();
CVXPlayerFlagsQuery* GetOrCreatePlayerFlagsQuery(int player, unsigned int flags, stl::string className);
void DestroyCachedPlayerFlagsQueries();
void InitializeAttachedUnitsQueryRegistry();
void ConstructAttachedUnitsQueryRegistry();
void DestroyAttachedUnitsQueryRegistry();
CVXAttachedUnitsQuery* GetAttachedUnitsQuery(CVXHero* hero, stl::string unitClass);
void DeleteAllAttachedUnitsQueries();
void InvalidateAttachedUnitsQueriesForHero(CVXScriptObj* hero);
CVXPartyQuery* GetPartyQuery();

extern const char* g_playerFlagsQueryClassName;
extern const char* g_attachedUnitsQueryClassName;
extern const char* g_partyQueryClassName;
extern unsigned char g_attachedUnitsQueryRegistryDestroyed;
extern unsigned char g_playerFlagsQueryStorageReleased;
extern stl::vector<CVXAttachedUnitsQuery*> g_attachedUnitsQueries;
extern CVXAttachedUnitsQuery** g_attachedUnitsQueriesEnd;
extern CVXAttachedUnitsQuery** g_attachedUnitsQueriesCapacityEnd;
extern stl::vector<CVXPlayerFlagsQuery*> g_playerFlagsQueries;
extern CVXPlayerFlagsQuery** g_playerFlagsQueryCacheEnd;
extern CVXPlayerFlagsQuery** g_playerFlagsQueryCacheCapacityEnd;
