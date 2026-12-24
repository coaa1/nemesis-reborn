#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/PlayerState.h"
#include "game/Query.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/Area.h"
#include "world/MapObject.h"

class CVXAQuery;
class CVXArea;
class CVXClassPlayerAreaQuery;
class CVXComplexQuery;
class CVXMapAreaQuery;
class CVXMapObj;
class CVXPersistStream;
class CVXPersistent;
class CVXScriptObj;
class Circle;
class PlayerState;
class RectangleArea;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXClassPlayerAreaQuery : public CVXComplexQuery, virtual public CObject
{
public:
    virtual ~CVXClassPlayerAreaQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXClassPlayerAreaQuery(PlayerState* player, stl::string className, CVXArea* area);
    explicit CVXClassPlayerAreaQuery(int forLoading) : CVXComplexQuery(forLoading), Class()
    {
    }

    PlayerState* player;
    ScriptClassDefinition* classInfo;
    stl::string Class;
    CVXArea* Area;
};

class CVXMapAreaQuery : public CVXComplexQuery
{
public:
    virtual ~CVXMapAreaQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXMapAreaQuery(int centerX, int centerY, int radius, int radiusSquared, stl::string classNames);
    explicit CVXMapAreaQuery(int forLoading) : CVXComplexQuery(forLoading), classNames()
    {
    }

    Circle circle;
    stl::string classNames;
};

class FilteredRectangleQuery : public CVXComplexQuery
{
public:
    virtual ~FilteredRectangleQuery();
    virtual void Persist(CVXPersistStream* stream);
    virtual void RefreshResults();
    virtual int Contains(const unsigned short* objectId);
    virtual int IsEmpty();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    FilteredRectangleQuery(RectangleArea bounds, stl::string filter);
    explicit FilteredRectangleQuery(int forLoading) : CVXComplexQuery(forLoading), bounds(), filter()
    {
    }

    RectangleArea bounds;
    stl::string filter;
};

// Spatial enumeration context containing player mask, player, class filter, and results.
class ClassPlayerAreaQueryCollector
{
public:
    bool CollectObject(CVXMapObj* object);

    unsigned int playerMask;
    PlayerState* player;
    ScriptClassDefinition* classInfo;
    ScriptObjectList* results;
};

// Spatial visitor with object mask, output query, class filters, and collection state.
class MapAreaQueryVisitor
{
public:

    unsigned int objectMask;
    ScriptObjectList* output;
    stl::list<ScriptClassDefinition*> classes;
    unsigned int collectIds;
    int foundMatch;
};

// Player-mask and class filter collecting object identifiers or testing existence.
class PlayerClassQueryVisitor
{
public:
    PlayerClassQueryVisitor(unsigned int collectResults, ScriptObjectList* resultCollection, unsigned int playerMask, stl::string className, unsigned int skipFlaggedObjects);
    int MatchesObject(CVXMapObj* object);
    bool VisitObject(CVXMapObj* object);

    unsigned int playerMask;
    ScriptObjectList* resultCollection;
    ScriptClassDefinition* classInfo;
    unsigned int collectResults;
    int foundMatch;
    unsigned int skipFlaggedObjects;
};

// Rectangle query parameters containing an object mask, two class filters, and collected pointers.
struct RectangleScriptObjectQuery
{

    unsigned int objectMask;
    ScriptClassDefinition* firstClassFilter;
    ScriptClassDefinition* secondClassFilter;
    stl::vector<CVXScriptObj*> results;
};
#pragma pack(pop)

void* CreateClassPlayerAreaQuery();
void* CreateThreadableWithNestedVirtualBaseAndText();
void* CreateThreadableWithObjectListAndText();
void InitializeClassPlayerAreaQueryRegistryAndRegisterCleanup();
void InitializeClassPlayerAreaQueryRegistry();
void DestroyClassPlayerAreaQueryRegistry();
CVXClassPlayerAreaQuery* GetOrCreateClassPlayerAreaQuery(PlayerState* player, stl::string className, CVXArea* area);
CVXAQuery* FindOrCreateCachedRectangleQuery(RectangleArea bounds, stl::string filter);
void DestroyCachedRectangleAreaQueries();
CVXMapAreaQuery* GetOrCreateCircleAreaQuery(int centerX, int centerY, int radius, int radiusSquared, stl::string classNames);
void DestroyCachedCircleAreaQueries();
void InitializeAreaQueryCachesAndRegisterCleanup();
void InitializeRectangleAreaQueryCacheOnce();
void InitializeCircleAreaQueryCacheOnce();
void ReleaseCircleAreaQueryCacheStorageOnce();
void ReleaseRectangleAreaQueryCacheStorageOnce();

extern const char* g_classPlayerAreaQueryClassName;
extern const char* const kRectangleFilteredQueryTypeName;
extern const char* const kAlternateComplexQueryTypeName;
extern unsigned char g_circleAreaQueryCacheCleanupFlags;
extern unsigned char g_rectangleAreaQueryCacheCleanupFlags;
extern unsigned char g_classPlayerAreaQueryRegistryCleanupFlags;
extern stl::vector<CVXPersistent*> g_classPlayerAreaQueries;
extern CVXClassPlayerAreaQuery** g_classPlayerAreaQueriesEnd;
extern CVXClassPlayerAreaQuery** g_classPlayerAreaQueriesCapacityEnd;
extern unsigned char g_circleAreaQueryCacheInitializationFlags;
extern unsigned char g_rectangleAreaQueryCacheInitializationFlags;
extern stl::vector<CVXPersistent*> g_circleAreaQueries;
extern CVXMapAreaQuery** g_cachedCircleAreaQueriesEnd;
extern CVXMapAreaQuery** g_cachedCircleAreaQueriesCapacityEnd;
extern stl::vector<CVXPersistent*> g_rectangleAreaQueries;
extern CVXMapAreaQuery** g_cachedRectangleAreaQueriesEnd;
extern CVXMapAreaQuery** g_cachedRectangleAreaQueriesCapacityEnd;
