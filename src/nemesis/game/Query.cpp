#include "game/Query.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "base/Strings.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Command.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/NamedQuery.h"
#include "game/RelationshipQuery.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/SettlementQuery.h"
#include "game/SightQuery.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kUnitObjectFlag = 0x400000;

void AdjustQueryUnitLevel(CVXUnit* unit, int adjustment)
{
    const int level = GetLevelFromExperience(unit->experience);
    const int adjustedLevel = static_cast<int>(
        static_cast<unsigned int>(level) + static_cast<unsigned int>(adjustment));
    const unsigned int experience = GetLevelExperienceThreshold(adjustedLevel);
    unit->AddExperience(experience, 1);
}

const unsigned short InvalidPersistentObjectHandle = 0xffffu;

enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};

const unsigned int RefreshThreadId = 62;
const unsigned int RefreshDelay = 7000;
const unsigned short InvalidObjectId = 0xffff;

enum
{
    QueryResultsThreadId = 13,
    QueryRefreshThreadId = 62,
    InvalidQueryThreadId = 0x12345678,
    QueryThreadCount = 1,
    ObjectQueryRefreshInterval = 1000
};

enum
{
    EmptyIteratorInitialized = 1
};

const unsigned int kSetOperationRefreshInterval = 2000;
const unsigned short kInvalidObjectHandle = 0xffff;
const unsigned int kLastSetOperation = 2;
const unsigned int kDebugTextCapacity = 1024;

template <class Query>
static void UnregisterQuery(stl::vector<Query*>& queries, Query* query)
{
    const auto entry = stl::find(queries.begin(), queries.end(), query);
    if (entry != queries.end())
    {
        queries.erase(entry);
    }
}

void PersistComplexQuery(CVXComplexQuery& query, CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXComplexQuery");
    query.CVXAQuery::Persist(stream);
    stream->SerializeInt(&query.nextRefresh, "next_refresh");
    stream->SerializeInt(&query.refreshInterval, "refresh_interval");
}

enum
{
    UseSecondaryQueryNames = 0
};

void EraseGroupQueryNames(GroupQueryNameRegistry& registry, CVXGroupQuery* query)
{
    auto& names = registry.registryMode == UseSecondaryQueryNames ? registry.secondaryQueries : registry.queries;
    for (auto entry = names.begin(); entry != names.end();)
    {
        if (entry->second != query)
        {
            ++entry;
            continue;
        }
        names.erase(entry++);
    }
}

void DestroyQueryRegistry(GroupQueryNameRegistry*& registry, bool useRegistryErasure)
{
    while (!registry->queries.empty())
    {
        CVXGroupQuery* query = registry->queries.begin()->second;
        if (useRegistryErasure)
        {
            registry->EraseMatchingEntries(query);
        }
        else
        {
            EraseGroupQueryNames(*registry, query);
        }
        delete query;
    }
    if (registry)
    {
        delete registry;
        registry = nullptr;
    }
}

template <class Query>
static void DestroyCachedQueries(stl::vector<Query*>& queries)
{
    while (!queries.empty())
    {
        if (Query* query = queries.front())
        {
            delete query;
        }
    }
}

// Loads the entries of a name registry; every stored object must be of the query class that className names.
template<class Query>
static void LoadQueryNames(CVXPersistStream* stream, GroupQueryNameRegistry* registry, const char* tag,
                           const char* className,
                           const char* (GroupQueryNameRegistry::*registerQuery)(Query*, stl::string))
{
    PersistTagScope registryScope(stream, tag);
    stl::string name;
    Query* query = nullptr;
    unsigned int count;
    stream->SerializeInt(&count, "count");
    for (unsigned int remaining = count; remaining > 0; --remaining)
    {
        stream->SerializeString(&name, "name");
        CObject* object = stream->SerializeObject(query, "data", 0);
        query = object ? static_cast<Query*>(object->CastTo(className)) : nullptr;
        if (!query)
        {
            const char* error = g_iniInvalidIntegerError;
            throw error;
        }
        (registry->*registerQuery)(query, name);
    }
}

void SaveQueryNames(CVXPersistStream* stream, const GroupQueryNameRegistry* registry, const char* tag,
                           bool logHandles)
{
    PersistTagScope registryScope(stream, tag);
    unsigned int count = registry->queries.size();
    stream->SerializeInt(&count, "count");
    for (const auto& entry : registry->queries)
    {
        stl::string name = entry.first;
        CVXGroupQuery* query = entry.second;
        stream->SerializeString(&name, "name");
        stream->SerializeObject(query, "data", 0);
        if (logHandles)
        {
            FormatSharedString("NOQ saved: %s -> %d\n", name.c_str(), query->Handle);
        }
    }
}

void LoadNameRegistries(CVXPersistStream* stream)
{
    delete g_groupQueryNameRegistry;
    g_groupQueryNameRegistry = new GroupQueryNameRegistry();
    LoadQueryNames(stream, g_groupQueryNameRegistry, "GroupsRegMap", g_groupQueryClassName,
                   &GroupQueryNameRegistry::RegisterName);

    delete g_namedObjectQueryRegistry;
    g_namedObjectQueryRegistry = new GroupQueryNameRegistry();
    LoadQueryNames(stream, g_namedObjectQueryRegistry, "NamedObjectsRegMap", g_namedObjQueryClassName,
                   &GroupQueryNameRegistry::RegisterNamedQuery);

    delete g_templateNamedObjectQueryRegistry;
    g_templateNamedObjectQueryRegistry = new GroupQueryNameRegistry();
    LoadQueryNames(stream, g_templateNamedObjectQueryRegistry, "g_pTemplateNamedObjRegistry",
                   g_namedObjQueryClassName, &GroupQueryNameRegistry::RegisterNamedQuery);
}

void SaveNameRegistries(CVXPersistStream* stream)
{
    SaveQueryNames(stream, g_groupQueryNameRegistry, "GroupsRegMap", false);
    SaveQueryNames(stream, g_namedObjectQueryRegistry, "NamedObjectsRegMap", true);
    SaveQueryNames(stream, g_templateNamedObjectQueryRegistry, "TemplateNamedObjectsRegMap", true);
}

// Returns the number of stored queries; loading also empties the collection for the queries that follow.
template<class Query>
static unsigned int PersistQueryCount(CVXPersistStream* stream, stl::vector<Query*>& queries)
{
    XmlTagScope properties(stream, "properties");
    unsigned int count = queries.size();
    stream->SerializeInt(&count, "count");
    if (stream->loading)
    {
        queries.clear();
    }
    return count;
}

template<class Query>
static void PersistQueryReferences(CVXPersistStream* stream, stl::vector<Query*>& queries, const char* collectionTag,
                                   const char* queryTag, CVXPersistent*& loadedQuery)
{
    PersistTagScope collectionScope(stream, collectionTag);
    const unsigned int count = PersistQueryCount(stream, queries);
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (stream->loading)
        {
            PersistObjectReference(&loadedQuery, stream, queryTag);
            queries.push_back(static_cast<Query*>(loadedQuery));
        }
        else
        {
            stream->SerializeObject(queries[index], queryTag, 0);
        }
    }
}

void PersistObjectQueries(CVXPersistStream* stream, CVXPersistent* loadedQuery)
{
    PersistTagScope collectionScope(stream, "ObjQueries");
    const unsigned int count = PersistQueryCount(stream, g_objectQueries);
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (stream->loading)
        {
            loadedQuery = stream->SerializeObject(loadedQuery, "obj-query", 0);
            g_objectQueries.push_back(static_cast<CVXObjQuery*>(loadedQuery));
        }
        else
        {
            stream->SerializeObject(g_objectQueries[index], "obj-query", 0);
        }
    }
}

void PersistPartyQuery(CVXPersistStream* stream)
{
    PersistTagScope partyScope(stream, "PartyQuery");
    g_partyQuery = static_cast<CVXPartyQuery*>(stream->SerializeObject(g_partyQuery, "query", 0));
}

const unsigned char kRegistryStorageReleased = 1;

void LoadQueryNames(CVXPersistStream* stream, GroupQueryNameRegistry* registry,
                          const char* tag, const char* className, bool namedObjects)
{
    PersistTagScope scope(stream, tag);
    stl::string name;
    int count;
    CVXAQuery* query = nullptr;
    stream->SerializeInt(&count, "count");
    while (count--)
    {
        stream->SerializeString(&name, "name");
        CVXPersistent* object = stream->SerializeObject(query, "data", 0);
        query = object ? static_cast<CVXAQuery*>(static_cast<CObject*>(object)->CastTo(className)) : nullptr;
        if (!query)
        {
            throw g_iniInvalidIntegerError;
        }
        if (namedObjects)
        {
            registry->RegisterNamedQuery(static_cast<CVXNamedObjQuery*>(query), name);
        }
        else
        {
            registry->RegisterName(static_cast<CVXGroupQuery*>(query), name);
        }
    }
}

constexpr unsigned int kSpawnTemplateFlag = 0x08000000;
constexpr unsigned int kSpawnedObjectFlag = 0x00400000;
constexpr unsigned int kSpawnedHeroFlag = 0x01000000;
constexpr int kLoadingMode = 1;

void PrepareSpawnedUnit(CVXUnit* unit)
{
    unit->dwFlags &= ~kSpawnTemplateFlag;
    if (unit->spatialCell)
    {
        RecalculateSpatialCellFlags(unit->spatialCell);
    }
    unit->dwFlags |= kSpawnedObjectFlag;
    if (unit->spatialCell)
    {
        unit->spatialCell->objectFlags |= kSpawnedObjectFlag;
    }
}

enum SetQueryOperation
{
    SetQueryUnion,
    SetQueryIntersection,
    SetQueryDifference
};

const unsigned short InvalidQueryObjectId = 0xffff;

stl::deque<unsigned short>::iterator MergeQueryObjectIds(
    const stl::deque<unsigned short>& left, const stl::deque<unsigned short>& right,
    stl::deque<unsigned short>::iterator output)
{
    auto leftObject = left.begin();
    auto rightObject = right.begin();
    while (leftObject != left.end() && rightObject != right.end())
    {
        if (*rightObject < *leftObject)
        {
            *output++ = *rightObject++;
        }
        else
        {
            if (*leftObject == *rightObject)
            {
                ++rightObject;
            }
            *output++ = *leftObject++;
        }
    }
    output = stl::copy(leftObject, left.end(), output);
    return stl::copy(rightObject, right.end(), output);
}

const unsigned int kTemplateObjectFlag = 0x08000000;
typedef stl::deque<unsigned short> ObjectIds;

ObjectIds::iterator FindObjectId(ObjectIds& ids, unsigned short id)
{
    ObjectIds::iterator position = ids.begin();
    for (int remaining = ids.end() - position; remaining > 0; --remaining, ++position)
    {
        if (*position == id)
        {
            return position;
        }
    }
    return ids.end();
}

const unsigned int kObjectQueryRefreshInterval = 1000;
const unsigned int kPartyMemberFlag = 0x00080000;

CVXUnit* AsUnit(CVXMapObj* object)
{
    CObject* candidate = object;
    return candidate ? static_cast<CVXUnit*>(candidate->CastTo(g_unitClassName)) : nullptr;
}

void MarkIfHero(CVXUnit* unit)
{
    CObject* candidate = unit;
    if (candidate && candidate->CastTo(g_heroClassName))
    {
        unit->dwFlags |= kSpawnedHeroFlag;
        if (unit->spatialCell)
        {
            unit->spatialCell->objectFlags |= kSpawnedHeroFlag;
        }
    }
}

void AddToPartyIfMember(CVXUnit* unit)
{
    if (unit->dwFlags & kPartyMemberFlag)
    {
        g_game->AddPartyUnit(unit);
    }
}

void CopyObjectNames(CVXUnit* source, CVXUnit* spawned)
{
    for (auto entry = g_templateNamedObjectQueryRegistry->queries.begin();
         entry != g_templateNamedObjectQueryRegistry->queries.end(); ++entry)
    {
        unsigned short handle = source->Handle;
        if (entry->second->ContainsObject(&handle))
        {
            spawned->SetName(entry->first.c_str());
        }
    }
}

void JoinSourceGroups(CVXUnit* source, CVXUnit* spawned)
{
    for (auto entry = g_groupQueryNameRegistry->queries.begin();
         entry != g_groupQueryNameRegistry->queries.end(); ++entry)
    {
        CVXGroupQuery* group = entry->second;
        for (auto member = group->TemplatesList.objectIds.begin();
             member != group->TemplatesList.objectIds.end(); ++member)
        {
            if (*member == source->Handle)
            {
                group->AddObject(spawned);
                break;
            }
        }
    }
}

void CopyInventory(CVXUnit* source, CVXUnit* spawned)
{
    if (!spawned)
    {
        return;
    }
    for (unsigned int index = 0; index < spawned->GetItemCount(); ++index)
    {
        spawned->RemoveItemAt(index, 1);
    }
    for (unsigned int index = 0; index < source->GetItemCount(); ++index)
    {
        CVXItem* item = source->GetItem(index);
        if (!item)
        {
            continue;
        }
        CVXItem* copy = CreateItemById(item->definition->id.c_str());
        if (copy)
        {
            spawned->AddItem(copy);
        }
    }
}

void RegisterWithAI(CVXUnit* unit, unsigned int savedAIEnabled)
{
    CVXUnit* candidate = AsUnit(unit);
    if (candidate)
    {
        g_aiEnabled = savedAIEnabled;
        RegisterUnitWithAI(candidate);
        g_aiEnabled = 0;
    }
}

stl::deque<unsigned short>::const_iterator FindObjectIdReadOnly(const stl::deque<unsigned short>& objectIds,
                                                               const unsigned short& objectId)
{
    stl::deque<unsigned short>::const_iterator candidate = objectIds.begin();
    for (int remaining = objectIds.size(); remaining > 0; --remaining, ++candidate)
    {
        if (*candidate == objectId)
        {
            return candidate;
        }
    }
    return objectIds.end();
}

stl::multimap<stl::string, CVXGroupQuery*>& ActiveGroupQueries()
{
    GroupQueryNameRegistry& registry = *g_groupQueryNameRegistry;
    return registry.registryMode == 0 ? registry.secondaryQueries : registry.queries;
}

stl::multimap<stl::string, CVXGroupQuery*>::iterator FindGroupQuery(
    stl::multimap<stl::string, CVXGroupQuery*>& queries, const CVXGroupQuery* query)
{
    for (auto entry = queries.begin(); entry != queries.end(); ++entry)
    {
        if (entry->second == query)
            return entry;
    }
    return queries.end();
}

stl::multimap<stl::string, CVXGroupQuery*>& ActiveGroupQueriesForPersist()
{
    return g_groupQueryNameRegistry->registryMode
        ? g_groupQueryNameRegistry->queries : g_groupQueryNameRegistry->secondaryQueries;
}

stl::multimap<stl::string, CVXGroupQuery*>::iterator FindGroupQuery(
    stl::multimap<stl::string, CVXGroupQuery*>& queries, CVXGroupQuery* query)
{
    for (auto entry = queries.begin(); entry != queries.end(); ++entry)
    {
        if (entry->second == query)
        {
            return entry;
        }
    }
    return queries.end();
}
}

ScriptObjectList* CVXGroupQuery::GetResults()
{
    return &results;
}

void* CreateGroupQuery()
{
    return new CVXGroupQuery(0);
}

unsigned int CVXComplexQuery::GetRefreshInterval()
{
    return refreshInterval;
}

unsigned int CVXComplexQuery::GetNextRefresh()
{
    return nextRefresh;
}

void* CreateCVXSetOpQuery()
{
    return new CVXSetOpQuery;
}

void* CreateObjQuery()
{
    return new CVXObjQuery(InvalidPersistentObjectHandle);
}

unsigned int CVXAQuery::GetThreadCount()
{
    return QueryThreadCount;
}

void CVXAQuery::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == QueryRefreshThreadId)
    {
        OnRefreshTimer(thread);
        return;
    }
    if (thread->id == InvalidQueryThreadId && GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void InitializeQueryIteratorCleanup()
{
    if ((g_emptyUintDequeIteratorInitializationFlags & EmptyIteratorInitialized) == 0)
    {
        g_emptyUintDequeIteratorInitializationFlags |= EmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

const char* CVXComplexQuery::GetClassName()
{
    return g_complexQueryClassName;
}

void* CVXComplexQuery::CastTo(const char* className)
{
    if (className == g_complexQueryClassName)
    {
        return this;
    }
    return CVXAQuery::CastTo(className);
}

const char* CVXSetOpQuery::GetClassName()
{
    return g_setOpQueryClassName;
}

void* CVXSetOpQuery::CastTo(const char* className)
{
    if (className == g_setOpQueryClassName || className == g_complexQueryClassName)
    {
        return this;
    }
    return CVXAQuery::CastTo(className);
}

const char* CVXObjQuery::GetClassName()
{
    return g_objQueryClassName;
}

void* CVXObjQuery::CastTo(const char* className)
{
    if (className == g_objQueryClassName)
        return this;
    if (className == g_complexQueryClassName)
        return static_cast<CVXComplexQuery*>(this);
    return CVXAQuery::CastTo(className);
}

// Registry destruction must retain the shared cleanup entry points.
#pragma inline_depth(0)
void DestroyQueries()
{
    if (g_namedObjectQueryRegistry)
    {
        DestroyQueryRegistry(g_groupQueryNameRegistry, false);

        if (g_namedObjectQueryRegistry)
        {
            DestroyQueryRegistry(g_namedObjectQueryRegistry, false);
        }
    }

    if (g_templateNamedObjectQueryRegistry)
    {
        DestroyQueryRegistry(g_templateNamedObjectQueryRegistry, true);
    }

    DestroyCachedQueries(g_classPlayerAreaQueries);
    DestroyCachedQueries(g_setOpQueries);
    DestroyCachedQueries(g_buildingsInSettlementQueries);

    DestroyUnitsInSettlementQueries();
    DestroyCachedPlayerFlagsQueries();
    DestroyCachedCircleAreaQueries();
    DestroyCachedRectangleAreaQueries();
    DeleteAllObjsInSightQueries();
    DeleteAllAttachedUnitsQueries();
    if (g_partyQuery)
    {
        g_partyQuery->Release();
    }
    DestroyObjectQueries();
}
#pragma inline_depth()

void PersistQueryRegistries(CVXPersistStream* stream)
{
    {
        PersistTagScope registriesScope(stream, "NameRegistries");
        if (stream->loading == 1)
        {
            LoadNameRegistries(stream);
        }
        else
        {
            SaveNameRegistries(stream);
        }
    }

    PersistTagScope otherQueriesScope(stream, "OtherQueries");
    PersistObjectPointerVectorEntries(stream, &g_classPlayerAreaQueries, "CVXClassPlayerAreaQuery", "cpa-query");
    PersistSetOpQueryRegistry(stream);
    PersistObjectPointerVector(stream, &g_buildingsInSettlementQueries, "BuildingInSettlementQueries", "bis-query");
    PersistUnitsInSettlementQueries(stream);
    PersistObjectPointerSequence(stream, &g_playerFlagsQueries, "playerflagqueries", "pflagsquery");
    PersistTaggedObjectPointerSequence(stream, &g_circleAreaQueries, "CVXMapAreaQueries", "ma-query");
    PersistTaggedObjectPointerVector(stream, &g_rectangleAreaQueries, "CVXMapAreaQueries", "ma-query");

    CVXPersistent* loadedQuery = nullptr;
    PersistQueryReferences(stream, g_objsInSightQueries, "ObjsInSightQueries", "ois-query", loadedQuery);
    PersistQueryReferences(stream, g_attachedUnitsQueries, "AttachedUnitsQueries", "au-query", loadedQuery);
    PersistPartyQuery(stream);
    PersistObjectQueries(stream, loadedQuery);
}

void InitializeSetOpQueryRegistryAndRegisterCleanup()
{
    InitializeSetOpQueryRegistry();
    atexit(DestroySetOpQueryRegistry);
}

void InitializeSetOpQueryRegistry()
{
    new (&g_setOpQueries) stl::vector<CVXSetOpQuery*>();
}

void DestroySetOpQueryRegistry()
{
    if (g_setOpQueryRegistryCleanupFlags & kRegistryStorageReleased)
    {
        return;
    }
    g_setOpQueryRegistryCleanupFlags |= kRegistryStorageReleased;
    g_setOpQueries.~vector();
}

CVXSetOpQuery::CVXSetOpQuery(int operation, CVXAQuery* first, CVXAQuery* second)
    : CVXComplexQuery(kSetOperationRefreshInterval), operation(operation)
{
    queries[0] = first;
    queries[1] = second;
    if (first)
    {
        first->AddRef();
    }
    if (second)
    {
        second->AddRef();
    }
}

CVXSetOpQuery::~CVXSetOpQuery()
{
    UnregisterQuery(g_setOpQueries, this);
    if (queries[0])
    {
        queries[0]->Release();
    }
    if (queries[1])
    {
        queries[1]->Release();
    }
}

CVXSetOpQuery* GetOrCreateSetOpQuery(int operation, CVXAQuery* firstQuery, CVXAQuery* secondQuery)
{
    const unsigned int count = g_setOpQueries.size();
    for (unsigned int index = 0; index < count; ++index)
    {
        CVXSetOpQuery* query = g_setOpQueries[index];
        if (query && query->operation == operation && query->queries[0] == firstQuery && query->queries[1] == secondQuery)
        {
            return query;
        }
    }

    CVXSetOpQuery* query = new CVXSetOpQuery(operation, firstQuery, secondQuery);
    g_setOpQueries.push_back(query);
    query->Initialize();
    return query;
}

void PersistSetOpQueryRegistry(CVXPersistStream* archive)
{
    PersistTagScope scope(archive, "SetOpAreaQueries");
    int count;
    if (archive->loading == 1)
    {
        g_setOpQueries.clear();
        archive->SerializeInt(&count, "count");
        CVXPersistent* query = reinterpret_cast<CVXPersistent*>(archive);
        while (count--)
        {
            CVXPersistent* object = archive->SerializeObject(query, "setopquery", 0);
            query = object ? static_cast<CVXSetOpQuery*>(static_cast<CObject*>(object)->CastTo(g_setOpQueryClassName)) : nullptr;
            if (query)
            {
                g_setOpQueries.push_back(static_cast<CVXSetOpQuery*>(query));
            }
        }
        return;
    }

    count = g_setOpQueries.size();
    archive->SerializeInt(&count, "count");
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        archive->SerializeObject(g_setOpQueries[index], "setopquery", 0);
    }
}

void CVXSetOpQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXSetOpQuery");
    PersistComplexQuery(*this, stream);
    unsigned int serializedOperation = operation;
    stream->SerializeUnsignedInt(&serializedOperation, "operation");
    if (stream->loading != kLoadingMode)
    {
        stream->SerializeObject(queries[0], "query1", 0);
        stream->SerializeObject(queries[1], "query2", 0);
        return;
    }
    if (serializedOperation > kLastSetOperation)
    {
        const char* error = g_invalidCompressionArgumentError;
        throw error;
    }
    operation = serializedOperation;
    CVXPersistent* object = stream->SerializeObject(queries[0], "query1", 0);
    queries[0] = object ? static_cast<CVXAQuery*>(static_cast<CObject*>(object)->CastTo(g_aQueryClassName)) : nullptr;
    if (!queries[0])
    {
        const char* error = g_iniInvalidIntegerError;
        throw error;
    }
    object = stream->SerializeObject(queries[1], "query2", 0);
    queries[1] = object ? static_cast<CVXAQuery*>(static_cast<CObject*>(object)->CastTo(g_aQueryClassName)) : nullptr;
    if (!queries[1])
    {
        const char* error = g_iniInvalidIntegerError;
        throw error;
    }
}

int CVXSetOpQuery::WriteDebugInfo(void* output)
{
    CFile* stream = static_cast<CFile*>(output);
    char buffer[kDebugTextCapacity];
    int length = sprintf(buffer, "operation=%d\n", operation);
    stream->Write(buffer, length, nullptr);
    length = sprintf(buffer, "1st query handle=%d\n", static_cast<int>(queries[0]->Handle));
    stream->Write(buffer, length, nullptr);
    length = sprintf(buffer, "2nd query handle=%d\n", static_cast<int>(queries[1]->Handle));
    stream->Write(buffer, length, nullptr);
    return 0;
}

void CVXSetOpQuery::RefreshResults()
{
    nextRefresh = refreshInterval + g_game->commandTime;
    results.objectIds.clear();

    if (operation == SetQueryUnion)
    {
        queries[0]->Refresh();
        ScriptObjectList leftResults(*queries[0]->GetResults());
        queries[1]->Refresh();
        ScriptObjectList rightResults(*queries[1]->GetResults());

        stl::sort(leftResults.objectIds.begin(), leftResults.objectIds.end());
        stl::sort(rightResults.objectIds.begin(), rightResults.objectIds.end());

        results.objectIds.resize(
            leftResults.objectIds.size() + rightResults.objectIds.size(), InvalidQueryObjectId);
        auto mergedEnd = MergeQueryObjectIds(
            leftResults.objectIds, rightResults.objectIds, results.objectIds.begin());
        results.objectIds.resize(mergedEnd - results.objectIds.begin(), InvalidQueryObjectId);
        return;
    }

    if (operation == SetQueryDifference)
    {
        queries[0]->Refresh();
        ScriptObjectList leftResults(*queries[0]->GetResults());
        for (auto object = leftResults.objectIds.begin(); object != leftResults.objectIds.end(); ++object)
        {
            if (!queries[1]->ContainsObject(&*object))
            {
                results.objectIds.push_back(*object);
            }
        }
        return;
    }

    if (operation != SetQueryIntersection)
    {
        return;
    }

    unsigned int leftInterval = queries[0]->GetRefreshInterval();
    unsigned int rightInterval = queries[1]->GetRefreshInterval();
    CVXAQuery* sourceQuery = leftInterval < rightInterval ? queries[0] : queries[1];
    CVXAQuery* filterQuery = leftInterval < rightInterval ? queries[1] : queries[0];

    sourceQuery->Refresh();
    ScriptObjectList sourceResults(*sourceQuery->GetResults());
    for (auto object = sourceResults.objectIds.begin(); object != sourceResults.objectIds.end(); ++object)
    {
        if (filterQuery->ContainsObject(&*object))
        {
            results.objectIds.push_back(*object);
        }
    }
}

void CVXComplexQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXComplexQuery");
    CVXAQuery::Persist(stream);
    stream->SerializeInt(&nextRefresh, "next_refresh");
    stream->SerializeInt(&refreshInterval, "refresh_interval");
}

ScriptObjectList* CVXComplexQuery::GetResults()
{
    if (static_cast<unsigned int>(nextRefresh) <= g_game->commandTime)
    {
        RefreshResults();
        for (auto object = results.objectIds.begin(); object != results.objectIds.end(); ++object)
        {
            if (IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(*object))))
            {
                FormatSharedString("\nObject (%d) is dead!", static_cast<unsigned int>(*object));
            }
        }
    }
    return &results;
}

void CVXComplexQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
}

int CVXComplexQuery::ContainsObject(const unsigned short* objectId)
{
    if (g_game->commandTime >= static_cast<unsigned int>(nextRefresh))
    {
        return Contains(objectId);
    }
    return FindObjectId(results.objectIds, *objectId) != results.objectIds.end();
}

int CVXComplexQuery::Contains(const unsigned short* objectId)
{
    return CVXAQuery::ContainsObject(objectId);
}

int CVXComplexQuery::IsResultEmpty()
{
    if (g_game->commandTime >= static_cast<unsigned int>(nextRefresh))
    {
        return IsEmpty();
    }
    return results.objectIds.begin() == results.objectIds.end();
}

void InitializeObjectQueryRegistryAtStartup()
{
    InitializeObjectQueryRegistry();
    atexit(DestroyObjectQueryRegistry);
}

void InitializeObjectQueryRegistry()
{
    new (&g_objectQueries) stl::vector<CVXObjQuery*>();
}

void DestroyObjectQueryRegistry()
{
    if (g_objectQueryRegistryStorageReleased & kRegistryStorageReleased)
    {
        return;
    }
    g_objectQueryRegistryStorageReleased |= kRegistryStorageReleased;
    g_objectQueries.~vector();
}

CVXObjQuery::~CVXObjQuery()
{
    UnregisterQuery(g_objectQueries, this);
}

CVXObjQuery* GetOrCreateObjectQuery(unsigned short objectHandle)
{
    for (unsigned int index = 0; index < g_objectQueries.size(); ++index)
    {
        CVXObjQuery* query = g_objectQueries[index];
        if (query && query->object_handle == objectHandle)
            return query;
    }

    CVXObjQuery* query = new CVXObjQuery(objectHandle, kObjectQueryRefreshInterval);
    g_objectQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXObjQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXObjQuery");
    PersistComplexQuery(*this, stream);
    stream->SerializeUShort(&object_handle, "object_handle");
}

void DestroyObjectQueries()
{
    while (!g_objectQueries.empty())
    {
        CVXObjQuery* query = g_objectQueries.front();
        if (query)
            delete query;
    }
}

void CVXObjQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    if (IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(object_handle))))
    {
        object_handle = kInvalidObjectHandle;
        return;
    }
    results.objectIds.push_back(object_handle);
}

int CVXObjQuery::IsEmpty()
{
    return static_cast<bool>(IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(object_handle))));
}

int CVXObjQuery::Contains(const unsigned short* objectId)
{
    return *objectId == object_handle;
}

unsigned int __stdcall PreserveUnsignedValue(unsigned int value)
{
    return value;
}

const char* CVXAQuery::GetClassName()
{
    return g_aQueryClassName;
}

void* CVXAQuery::CastTo(const char* className)
{
    if (className == g_aQueryClassName)
        return this;
    return CVXThreadable::CastTo(className);
}

const char* CVXGroupQuery::GetClassName()
{
    return g_groupQueryClassName;
}

void* CVXGroupQuery::CastTo(const char* className)
{
    if (className == g_groupQueryClassName || className == g_aQueryClassName)
    {
        return this;
    }
    return CVXThreadable::CastTo(className);
}

void CVXAQuery::Initialize()
{
    InitializeThreads();
    ScheduleThread(RefreshThreadId, 0);
}

void CVXAQuery::AddRef()
{
    ++refcount;
}

CVXAQuery* CVXAQuery::Release()
{
    if (--refcount != 0)
    {
        return this;
    }
    delete this;
    return nullptr;
}

void CVXAQuery::OnRefreshTimer(ThreadRecord* thread)
{
    Refresh();
    RescheduleThread(thread, RefreshDelay);
}

void CVXAQuery::Persist(CVXPersistStream* stream)
{
    CVXThreadable::Persist(stream);
    stream->SerializeInt(&refcount, "refcount");
}

int CVXAQuery::ContainsObject(const unsigned short* objectId)
{
    const stl::deque<unsigned short>& objectIds = GetResults()->objectIds;
    return FindObjectIdReadOnly(objectIds, *objectId) != objectIds.end();
}

int CVXAQuery::IsResultEmpty()
{
    return GetResults()->objectIds.empty();
}

void CVXAQuery::Refresh()
{
    stl::deque<unsigned short>& objectIds = results.objectIds;
    auto retainedEnd = RemoveDeadObjectIdsFromDequeRange(objectIds.begin(), objectIds.end(), 0);
    objectIds.resize(retainedEnd - objectIds.begin(), InvalidObjectId);
}

void CVXGroupQuery::ModifyUnitLevels(int adjustment)
{
    for (auto object = results.objectIds.begin(); object != results.objectIds.end(); ++object)
    {
        CVXMapObj* resolved = static_cast<CVXMapObj*>(ResolveHandle(*object));
        if (resolved && (resolved->dwFlags & kUnitObjectFlag))
        {
            AdjustQueryUnitLevel(static_cast<CVXUnit*>(resolved), adjustment);
        }
    }

    for (auto object = TemplatesList.objectIds.begin(); object != TemplatesList.objectIds.end(); ++object)
    {
        CVXMapObj* resolved = static_cast<CVXMapObj*>(ResolveHandle(*object));
        CObject* objectBase = resolved;
        if (!objectBase)
        {
            continue;
        }
        CVXUnit* unit = static_cast<CVXUnit*>(objectBase->CastTo(g_unitClassName));
        if (unit)
        {
            AdjustQueryUnitLevel(unit, adjustment);
        }
    }
}

int CVXGroupQuery::ContainsResultObject(CVXMapObj* target)
{
    for (auto object = results.objectIds.begin(); object != results.objectIds.end(); ++object)
    {
        if (ResolveHandle(*object) == target)
        {
            return 1;
        }
    }
    return 0;
}

int CVXGroupQuery::IsRegistered() const
{
    auto& queries = ActiveGroupQueries();
    return FindGroupQuery(queries, this) != queries.end();
}

void CVXGroupQuery::AddObject(CVXMapObj* object)
{
    const bool isTemplate = !g_editorMode && (object->dwFlags & kTemplateObjectFlag);
    ObjectIds& ids = isTemplate ? TemplatesList.objectIds : results.objectIds;
    if (FindObjectId(ids, object->Handle) == ids.end())
    {
        ids.push_back(object->Handle);
    }
}

void CVXGroupQuery::RemoveObject(CVXMapObj* object)
{
    ObjectIds& ids = results.objectIds;
    const ObjectIds::iterator found = FindObjectId(ids, object->Handle);
    if (found != ids.end())
    {
        ids.erase(found);
    }
}

unsigned int CVXGroupQuery::GetNextRefresh()
{
    return g_game->commandTime;
}

void CVXGroupQuery::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "CVXGroupQuery");
    CVXThreadable::Persist(stream);
    stream->SerializeInt(&refcount, "refcount");

    stl::string name;
    if (stream->loading == 0)
    {
        auto& queries = ActiveGroupQueriesForPersist();
        auto entry = FindGroupQuery(queries, this);
        if (entry != queries.end())
        {
            name = entry->first;
        }
        else if (g_iniKeyNotFoundError)
        {
            throw g_iniKeyNotFoundError;
        }
        stream->SerializeString(&name, "name");
    }
    else
    {
        stream->SerializeString(&name, "name");
        auto& queries = ActiveGroupQueriesForPersist();
        if (FindGroupQuery(queries, this) != queries.end())
        {
            g_groupQueryNameRegistry->RenameGroupQuery(this, name);
        }
        else
        {
            g_groupQueryNameRegistry->RegisterName(this, name);
        }
    }
    PersistObjectHandleList(stream, &results, "QueryList", "data");
    PersistObjectHandleList(stream, &TemplatesList, "TemplatesList", "template_object");
    PersistObjectHandleList(stream, &JustSpawnedList, "JustSpawnedList", "template_object");
}

ScriptObjectList* CVXGroupQuery::SpawnInHolder(unsigned int holderHandle)
{
    JustSpawnedList.objectIds.clear();
    const unsigned int savedAIEnabled = g_aiEnabled;
    g_aiEnabled = 0;
    for (auto current = TemplatesList.objectIds.begin(); current != TemplatesList.objectIds.end(); ++current)
    {
        CVXUnit* source = static_cast<CVXUnit*>(ResolveHandle(*current));
        if (!source)
        {
            continue;
        }
        CVXMapObj* clone = nullptr;
        CVXUnit* spawned = AsUnit(source->Clone(&clone));
        if (!spawned)
        {
            continue;
        }
        PrepareSpawnedUnit(spawned);
        MarkIfHero(spawned);
        AddToPartyIfMember(spawned);
        spawned->EnterHolder(holderHandle, 1);
        CopyObjectNames(source, spawned);
        JoinSourceGroups(source, spawned);
        CopyInventory(source, spawned);
        JustSpawnedList.objectIds.push_back(spawned->Handle);
        RegisterWithAI(spawned, savedAIEnabled);
    }
    g_aiEnabled = savedAIEnabled;
    return &JustSpawnedList;
}

ScriptObjectList* CVXGroupQuery::Spawn()
{
    JustSpawnedList.objectIds.clear();
    const unsigned int savedAIEnabled = g_aiEnabled;
    g_aiEnabled = 0;
    for (auto current = TemplatesList.objectIds.begin(); current != TemplatesList.objectIds.end(); ++current)
    {
        CVXUnit* source = static_cast<CVXUnit*>(ResolveHandle(*current));
        if (!source)
        {
            continue;
        }
        CVXMapObj* clone = nullptr;
        CVXUnit* spawned = AsUnit(source->Clone(&clone));
        if (!spawned)
        {
            continue;
        }
        PrepareSpawnedUnit(spawned);
        AddToPartyIfMember(spawned);
        MarkIfHero(spawned);
        Point32 position;
        spawned->SetPosition(source->GetPosition(&position), 1, 1);
        spawned->SetDirection(source->direction.x, source->direction.y);
        CopyObjectNames(source, spawned);
        JoinSourceGroups(source, spawned);
        CopyInventory(source, spawned);
        JustSpawnedList.objectIds.push_back(spawned->Handle);
        RegisterWithAI(spawned, savedAIEnabled);
    }
    g_aiEnabled = savedAIEnabled;
    return &JustSpawnedList;
}

stl::deque<unsigned short>::iterator RemoveDeadObjectIdsFromDequeRange(
    stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last, int mode)
{
    first = FindFirstDeadObjectIdDispatch(first, last, mode);
    if (first == last)
        return first;
    auto remaining = first;
    ++remaining;
    return CopyLiveObjectIdsToDequeRange(remaining, last, first);
}

// Persistence scopes share their cleanup implementation.
#pragma inline_depth(0)
void PersistObjectHandleList(CVXPersistStream* archive, ScriptObjectList* objects,
    const char* context, const char* objectType)
{
    PersistTagScope listScope(archive, context);
    unsigned int count;
    {
        XmlTagScope propertiesScope(archive, "properties");
        if (!archive->loading)
        {
            count = objects->objectIds.size();
            archive->SerializeInt(&count, "count");
        }
        else
        {
            archive->SerializeInt(&count, "count");
            objects->objectIds.clear();
        }
    }

    auto handle = objects->objectIds.begin();
    for (unsigned int index = 0; index < count; ++index)
    {
        {
            XmlTagScope objectScope(archive, "object");
            if (!archive->loading)
            {
                archive->SerializeHandle(&*handle, objectType);
            }
            else
            {
                unsigned short objectHandle = kInvalidObjectHandle;
                DoNothing();
                archive->SerializeHandle(&objectHandle, objectType);
                objects->objectIds.push_back(objectHandle);
            }
        }
        if (!archive->loading)
        {
            ++handle;
        }
    }
}
#pragma inline_depth()

__declspec(noinline) stl::deque<unsigned short>::iterator FindFirstDeadObjectIdDispatch(
    stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last, int flags)
{
    return FindFirstNullOrDeadObjectId(first, last);
}

stl::deque<unsigned short>::iterator CopyLiveObjectIdsToDequeRange(
    stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last,
    stl::deque<unsigned short>::iterator output)
{
    for (; first != last; ++first)
    {
        if (!IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(*first))))
        {
            *output = *first;
            ++output;
        }
    }
    return output;
}

stl::deque<unsigned short>::iterator FindFirstNullOrDeadObjectId(
    stl::deque<unsigned short>::iterator first, stl::deque<unsigned short>::iterator last)
{
    for (auto remaining = last - first; remaining > 0; --remaining, ++first)
    {
        if (IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(*first))))
            return first;
    }
    return last;
}
