#include "game/NamedQuery.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/MapValidation.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/Gate.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
void SortAndDeduplicateNames(stl::vector<stl::string>& names)
{
    stl::sort(names.begin(), names.end());
    names.erase(stl::unique(names.begin(), names.end()), names.end());
}

constexpr unsigned int kQueryRefreshThreadId = 62;
constexpr unsigned int kTemplateObjectFlag = 0x08000000;
constexpr unsigned int kSpawnedObjectFlag = 0x00400000;
constexpr unsigned int kSpawnedHeroFlag = 0x01000000;
constexpr unsigned int kPartyUnitFlag = 0x00080000;

const stl::string* FindRegisteredQueryName(
    const GroupQueryNameRegistry& registry, const CVXNamedObjQuery* query)
{
    const auto& entries = registry.registryMode ? registry.queries : registry.secondaryQueries;
    for (const auto& entry : entries)
    {
        if (entry.second == query)
            return &entry.first;
    }
    return nullptr;
}

void InitializeNamedQueryThreads(CVXNamedObjQuery& query)
{
    query.InitializeThreads();
    query.ScheduleThread(kQueryRefreshThreadId, 0);
}

enum
{
    UniqueQueryNames = 0
};

template <typename Registry>
static const char* RenameRegisteredQuery(Registry& registry, CVXGroupQuery* query, const stl::string& name)
{
    for (auto entry = registry.begin(); entry != registry.end(); ++entry)
    {
        if (entry->second == query)
        {
            registry.insert(typename Registry::value_type(name, entry->second));
            registry.erase(entry);
            return nullptr;
        }
    }
    return g_iniKeyNotFoundError;
}

Logger* GetNamedQueryLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

void ReportMissingArea(const char* name)
{
    if (GetNamedQueryLogger()->reportInvalidThread)
    {
        LogFormatted(GetNamedQueryLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetNamedQueryLogger(), "GetAreaByName: Cannot find area named %s", name);
    }
}

enum QueryRegistryKind
{
    kUnregistered = -1,
    kQueryRegistry = 0,
    kTemplateQueryRegistry = 1
};

const stl::string* FindRegisteredName(GroupQueryNameRegistry* registry, const CVXNamedObjQuery* query)
{
    typedef stl::multimap<stl::string, CVXGroupQuery*> QueriesByName;

    QueriesByName& queries = registry->registryMode ? registry->queries : registry->secondaryQueries;
    for (QueriesByName::iterator entry = queries.begin(); entry != queries.end(); ++entry)
    {
        if (entry->second == query)
        {
            return &entry->first;
        }
    }
    return nullptr;
}

const unsigned int kObjectWithHolder = 0x400000;
const unsigned short kNoHolder = 0xffff;
}

void InitializeFallbackNameString()
{
    new (&g_fallbackNameStringBegin) QueryFallbackName(kEmptyTextLiteral);
    atexit(ReleaseFallbackNameStringStorage);
}

void ReleaseFallbackNameStringStorage()
{
    g_fallbackNameStringBegin.~QueryFallbackName();
}

void* CreateNamedObjQuery()
{
    return new CVXNamedObjQuery(0);
}

CVXNamedObjQuery::~CVXNamedObjQuery()
{
}

const char* GroupQueryNameRegistry::RegisterName(CVXGroupQuery* query, stl::string name)
{
    stl::multimap<stl::string, CVXGroupQuery*>::value_type entry(name, query);
    if (!registryMode)
    {
        if (secondaryQueries.find(name) != secondaryQueries.end())
            return g_duplicateQueryNameError;
        secondaryQueries.insert(entry);
        return nullptr;
    }

    queries.insert(entry);
    return nullptr;
}

const char* GroupQueryNameRegistry::RegisterNamedQuery(CVXNamedObjQuery* query, stl::string name)
{
    if (registryMode == UniqueQueryNames)
    {
        stl::multimap<stl::string, CVXGroupQuery*>::value_type entry(name, query);
        if (secondaryQueries.find(entry.first) != secondaryQueries.end())
        {
            return g_duplicateQueryNameError;
        }
        secondaryQueries.insert(entry);
        return nullptr;
    }
    queries.insert(stl::multimap<stl::string, CVXGroupQuery*>::value_type(name, query));
    return nullptr;
}

const char* GroupQueryNameRegistry::EraseMatchingEntries(CVXGroupQuery* query)
{
    auto& activeQueries = registryMode == 0 ? secondaryQueries : queries;
    bool removed = false;
    for (auto entry = activeQueries.begin(); entry != activeQueries.end();)
    {
        if (entry->second == query)
        {
            auto matchedEntry = entry++;
            activeQueries.erase(matchedEntry);
            removed = true;
        }
        else
        {
            ++entry;
        }
    }
    return removed ? nullptr : g_iniKeyNotFoundError;
}

const char* CVXNamedObjQuery::GetClassName()
{
    return g_namedObjQueryClassName;
}

void* CVXNamedObjQuery::CastTo(const char* className)
{
    if (className == g_namedObjQueryClassName)
    {
        return this;
    }
    if (className == g_groupQueryClassName)
    {
        return static_cast<CVXGroupQuery*>(this);
    }
    if (className == g_aQueryClassName)
    {
        return static_cast<CVXAQuery*>(this);
    }
    return CVXThreadable::CastTo(className);
}

stl::string CVXNamedObjQuery::GetName()
{
    const auto& names = g_namedObjectQueryRegistry->registryMode == 0
        ? g_namedObjectQueryRegistry->secondaryQueries
        : g_namedObjectQueryRegistry->queries;
    for (const auto& entry : names)
    {
        if (entry.second == this)
        {
            return entry.first;
        }
    }
    return g_fallbackNameStringBegin.text;
}

void CVXNamedObjQuery::AddObject(CVXMapObj* object)
{
    Refresh();
    if (GetResults()->objectIds.size() == 0)
    {
        results.objectIds.push_back(object->Handle);
        static_cast<CVXScriptObj*>(object)->name = Handle;
        return;
    }

    CVXNamedObjQuery* query = new CVXNamedObjQuery();
    InitializeNamedQueryThreads(*query);

    GroupQueryNameRegistry* registry = nullptr;
    if (FindRegisteredQueryName(*g_namedObjectQueryRegistry, this))
        registry = g_namedObjectQueryRegistry;
    else if (FindRegisteredQueryName(*g_templateNamedObjectQueryRegistry, this))
        registry = g_templateNamedObjectQueryRegistry;

    CVXScriptObj* firstObject = static_cast<CVXScriptObj*>(ResolveHandle(results.objectIds[0]));
    registry->RegisterNamedQuery(query, stl::string(firstObject->GetName()));
    query->AddObject(object);
}

void CVXNamedObjQuery::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "CVXNamedObjQuery");
    CVXThreadable::Persist(stream);
    stream->SerializeInt(&refcount, "refcount");

    stl::string name;
    char whichRegistry = kUnregistered;
    if (!stream->loading)
    {
        const char* error = g_iniKeyNotFoundError;
        if (const stl::string* registeredName = FindRegisteredName(g_namedObjectQueryRegistry, this))
        {
            whichRegistry = kQueryRegistry;
            name = *registeredName;
            error = nullptr;
        }
        else if (FindRegisteredName(g_templateNamedObjectQueryRegistry, this))
        {
            whichRegistry = kTemplateQueryRegistry;
            error = g_templateNamedObjectQueryRegistry->GetName(this, &name);
        }
        if (error)
        {
            throw error;
        }
        stream->SerializeUChar(&whichRegistry, "whichregistry");
        stream->SerializeString(&name, "name");
    }
    else
    {
        stream->SerializeUChar(&whichRegistry, "whichregistry");
        GroupQueryNameRegistry* registry =
            whichRegistry == kQueryRegistry ? g_namedObjectQueryRegistry : g_templateNamedObjectQueryRegistry;
        stream->SerializeString(&name, "name");
        if (registry->ContainsId(this))
        {
            registry->RenameNamedQuery(this, name);
        }
        else
        {
            registry->RegisterNamedQuery(this, name);
        }
    }
    PersistObjectHandleList(stream, &results, "QueryList", "data");
}

int CVXNamedObjQuery::IsRegistered() const
{
    return FindRegisteredQueryName(*g_namedObjectQueryRegistry, this) != nullptr;
}

CVXUnit* CVXNamedObjQuery::Spawn()
{
    CVXUnit* source = static_cast<CVXUnit*>(ResolveHandle(results.objectIds[0]));
    if (!source || !(source->dwFlags & kTemplateObjectFlag))
        return nullptr;

    const unsigned int savedAIEnabled = g_aiEnabled;
    g_aiEnabled = 0;

    CVXMapObj* cloneOutput;
    CVXMapObj* clonedObject = source->Clone(&cloneOutput);
    CObject* clonedInterface = clonedObject;
    if (!clonedInterface)
        return nullptr;

    CVXUnit* unit = static_cast<CVXUnit*>(clonedInterface->CastTo(g_unitClassName));
    if (!unit)
        return nullptr;

    unit->dwFlags &= ~kTemplateObjectFlag;
    if (unit->spatialCell)
        RecalculateSpatialCellFlags(unit->spatialCell);

    unit->dwFlags |= kSpawnedObjectFlag;
    if (unit->spatialCell)
        unit->spatialCell->objectFlags |= kSpawnedObjectFlag;

    if (static_cast<CObject*>(unit)->CastTo(g_heroClassName))
    {
        unit->dwFlags |= kSpawnedHeroFlag;
        if (unit->spatialCell)
            unit->spatialCell->objectFlags |= kSpawnedHeroFlag;
    }

    if (unit->dwFlags & kPartyUnitFlag)
        g_game->AddPartyUnit(unit);

    Point32 position;
    unit->SetPosition(source->GetPosition(&position), 1, 1);
    unit->SetDirection(source->direction.x, source->direction.y);

    for (const auto& entry : g_templateNamedObjectQueryRegistry->queries)
    {
        unsigned short sourceHandle = source->Handle;
        if (entry.second->ContainsObject(&sourceHandle))
            unit->SetName(entry.first.c_str());
    }

    for (const auto& entry : g_groupQueryNameRegistry->queries)
    {
        CVXGroupQuery* group = entry.second;
        for (auto object = group->TemplatesList.objectIds.begin();
             object != group->TemplatesList.objectIds.end(); ++object)
        {
            if (*object == source->Handle)
            {
                group->AddObject(unit);
                break;
            }
        }
    }

    for (unsigned int index = 0; index < unit->GetItemCount(); ++index)
        unit->RemoveItemAt(index, 1);

    for (unsigned int index = 0; index < source->GetItemCount(); ++index)
    {
        CVXItem* item = source->GetItem(index);
        if (!item)
            continue;
        CVXItem* copy = CreateItemById(item->definition->id.c_str());
        if (copy)
            unit->AddItem(copy);
    }

    g_aiEnabled = savedAIEnabled;
    RegisterUnitWithAI(unit);
    return unit;
}

int GroupQueryNameRegistry::ContainsId(CVXNamedObjQuery* query)
{
    return FindRegisteredQueryName(*this, query) != nullptr;
}

const char* GroupQueryNameRegistry::GetName(CVXNamedObjQuery* query, stl::string* output)
{
    const stl::string* name = FindRegisteredQueryName(*this, query);
    if (!name)
        return g_iniKeyNotFoundError;
    *output = *name;
    return nullptr;
}

const char* GroupQueryNameRegistry::RenameNamedQuery(CVXNamedObjQuery* query, stl::string name)
{
    if (registryMode == UniqueQueryNames)
    {
        if (secondaryQueries.find(name) != secondaryQueries.end())
        {
            return g_duplicateQueryNameError;
        }
        return RenameRegisteredQuery(secondaryQueries, query, name);
    }
    return RenameRegisteredQuery(queries, query, name);
}

const char* GroupQueryNameRegistry::RenameGroupQuery(CVXGroupQuery* query, stl::string name)
{
    if (registryMode == UniqueQueryNames)
    {
        if (secondaryQueries.find(name) != secondaryQueries.end())
        {
            return g_duplicateQueryNameError;
        }
        return RenameRegisteredQuery(secondaryQueries, query, name);
    }
    return RenameRegisteredQuery(queries, query, name);
}

const char* GroupQueryNameRegistry::ResolveActiveName(CVXGroupQuery** group, stl::string name)
{
    auto& activeQueries = registryMode == 0 ? secondaryQueries : queries;
    auto entry = activeQueries.find(name);
    if (entry == activeQueries.end())
    {
        return g_iniKeyNotFoundError;
    }
    *group = entry->second;
    return nullptr;
}

CVXNamedObjQuery* GroupQueryNameRegistry::FindNamedQuery(stl::string name)
{
    auto& activeQueries = registryMode == 0 ? secondaryQueries : queries;
    auto entry = activeQueries.find(name);
    return entry == activeQueries.end() ? nullptr : static_cast<CVXNamedObjQuery*>(entry->second);
}

CVXArea* GetAreaByName(stl::string name)
{
    CVXGroupQuery* query;
    if (g_namedObjectQueryRegistry->ResolveActiveName(&query, name))
    {
        ReportMissingArea(name.c_str());
        return nullptr;
    }
    ScriptObjectList* objects = query->GetResults();
    CVXArea* area = static_cast<CVXArea*>(ResolveHandle(objects->objectIds.front()));
    if (!area)
    {
        ReportMissingArea(name.c_str());
    }
    return area;
}

const stl::string* GroupQueryNameRegistry::FindNameEntryByIdentifier(void* object)
{
    const auto& activeQueries = registryMode == 0 ? secondaryQueries : queries;
    for (const auto& entry : activeQueries)
    {
        if (entry.second == object)
        {
            return &entry.first;
        }
    }
    return &g_fallbackNameStringBegin.text;
}

stl::vector<CVXMapObj*>* __fastcall GetCachedGroupObjectCasts(World* owner)
{
    if (owner->settlementObjectCacheValid)
        return &owner->spatialScratch;

    owner->spatialScratch.clear();
    for (CVXSettlement* settlement : owner->settlements)
    {
        if (!settlement)
            continue;

        for (unsigned short buildingId : settlement->buildings.objectIds)
        {
            CObject* building = static_cast<CVXMapObj*>(ResolveHandle(buildingId));
            if (!building)
                continue;

            CVXGate* gate = static_cast<CVXGate*>(building->CastTo(kGateRuntimeClassName));
            if (gate)
                owner->spatialScratch.push_back(gate);
        }
    }

    owner->settlementObjectCacheValid = true;
    return &owner->spatialScratch;
}

unsigned int ContainsResolvedObjectLookupTarget(const void* iteratorRange, const CVXMapObj* object)
{
    const ResolvedObjectRange* range = static_cast<const ResolvedObjectRange*>(iteratorRange);
    if (!object || !(object->dwFlags & kObjectWithHolder))
    {
        return false;
    }

    const unsigned short holderId = static_cast<const CVXUnit*>(object)->holderId;
    if (holderId == kNoHolder)
    {
        return false;
    }

    CVXMapObj* holder = static_cast<CVXMapObj*>(ResolveHandle(holderId));
    return stl::find(range->begin, range->end, holder) != range->end;
}

stl::string BuildQueryScriptDeclarations()
{
    stl::vector<stl::string> namedObjects;
    stl::vector<stl::string> groupQueries;

    for (const auto& entry : g_namedObjectQueryRegistry->queries)
    {
        namedObjects.push_back(entry.first);
    }
    for (const auto& entry : g_templateNamedObjectQueryRegistry->queries)
    {
        namedObjects.push_back(entry.first);
    }
    SortAndDeduplicateNames(namedObjects);

    for (const auto& entry : g_groupQueryNameRegistry->queries)
    {
        if (stl::find(namedObjects.begin(), namedObjects.end(), entry.first) == namedObjects.end())
        {
            groupQueries.push_back(entry.first);
        }
    }
    SortAndDeduplicateNames(groupQueries);

    stl::string declarations;
    for (const auto& name : namedObjects)
    {
        if (IsValidAsciiScriptIdentifier(name.c_str()))
        {
            declarations = declarations + "NamedObj " + name + kSemicolonToken;
        }
    }
    for (const auto& name : groupQueries)
    {
        if (IsValidAsciiScriptIdentifier(name.c_str()))
        {
            declarations = declarations + "Query " + name + kSemicolonToken;
        }
    }
    for (const auto& name : namedObjects)
    {
        if (IsValidAsciiScriptIdentifier(name.c_str()))
        {
            declarations = declarations + name + "=GetNamedObj(\"" + name + "\");";
        }
    }
    for (const auto& name : groupQueries)
    {
        if (IsValidAsciiScriptIdentifier(name.c_str()))
        {
            declarations = declarations + name + "=Group(\"" + name + "\");";
        }
    }
    declarations += kOpeningBraceToken;
    return stl::string(declarations);
}
