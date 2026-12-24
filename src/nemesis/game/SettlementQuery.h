#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/Query.h"
#include "resource/PersistStream.h"

class CVXBuildingsInSettlementQuery;
class CVXComplexQuery;
class CVXPersistStream;
class CVXUnitsInSettlementQuery;

#pragma pack(push, 2)
class CVXBuildingsInSettlementQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXBuildingsInSettlementQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXBuildingsInSettlementQuery(stl::string settlementName, stl::string buildingClass);
    CVXBuildingsInSettlementQuery() : CVXComplexQuery() {}

    stl::string settlement_name;
    stl::string class_;
};

class CVXUnitsInSettlementQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXUnitsInSettlementQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUnitsInSettlementQuery(stl::string settlementName, stl::string unitClass, int whichUnits);
    CVXUnitsInSettlementQuery() : CVXComplexQuery() {}

    int whichUnits;
    stl::string settlement_name;
    stl::string class_;
};
#pragma pack(pop)

void* CreateCVXBuildingsInSettlementQuery();
void* CreateCVXUnitsInSettlementQuery();
void InitializeUnitsInSettlementQueryStorage();
void InitializeUnitsInSettlementQueryVector();
void DestroyUnitsInSettlementQueryVector();
CVXUnitsInSettlementQuery* GetOrCreateUnitsInSettlementQuery(stl::string settlementName, stl::string unitClass, int whichUnits);
void PersistUnitsInSettlementQueries(CVXPersistStream* archive);
void DestroyUnitsInSettlementQueries();
void InitializeBuildingsInSettlementQueryCacheLifetime();
void InitializeBuildingsInSettlementQueryCache();
void DestroyBuildingsInSettlementQueryCacheStorage();
CVXBuildingsInSettlementQuery* GetOrCreateBuildingsInSettlementQuery(stl::string settlementName, stl::string buildingClass);

extern const char* g_buildingsInSettlementQueryClassName;
extern const char* g_unitsInSettlementQueryClassName;
extern unsigned char g_unitsInSettlementQueryStorageReleased;
extern unsigned char g_buildingsInSettlementQueryCacheCleanupFlags;
extern stl::vector<CVXBuildingsInSettlementQuery*> g_buildingsInSettlementQueries;
extern CVXBuildingsInSettlementQuery** g_buildingsInSettlementQueriesEnd;
extern CVXBuildingsInSettlementQuery** g_buildingsInSettlementQueriesCapacityEnd;
extern stl::vector<CVXUnitsInSettlementQuery*> g_unitsInSettlementQueries;
extern CVXUnitsInSettlementQuery** g_unitsInSettlementQueriesEnd;
extern CVXUnitsInSettlementQuery** g_unitsInSettlementQueriesCapacityEnd;
