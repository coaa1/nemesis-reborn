#include "game/SettlementQuery.h"

#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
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

enum
{
    StorageReleased = 1,
    ArchiveLoading = 1
};

enum
{
    BuildingQueryRefreshInterval = 1000,
    UnitQueryRefreshInterval = 2000,
    UnitsInsideSettlement = 0,
    UnitsAroundSettlement = 1,
    AllSettlementUnits = 2,
    LoadingArchive = 1
};

CVXSettlement* FindSettlementByName(const stl::string& name)
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (settlement && settlement->name.size() == name.size()
            && stl::equal(settlement->name.begin(), settlement->name.end(), name.begin(),
                          [](char left, char right) { return left == right; }))
        {
            return settlement;
        }
    }
    return nullptr;
}

const unsigned int BuildingsQueryRefreshInterval = 1000;
const unsigned int UnitsQueryRefreshInterval = 2000;
}

void* CreateCVXBuildingsInSettlementQuery()
{
    return new CVXBuildingsInSettlementQuery;
}

void* CreateCVXUnitsInSettlementQuery()
{
    return new CVXUnitsInSettlementQuery;
}

const char* CVXBuildingsInSettlementQuery::GetClassName()
{
    return g_buildingsInSettlementQueryClassName;
}

void* CVXBuildingsInSettlementQuery::CastTo(const char* className)
{
    if (className == g_buildingsInSettlementQueryClassName || className == g_complexQueryClassName)
    {
        return this;
    }
    return CVXAQuery::CastTo(className);
}

const char* CVXUnitsInSettlementQuery::GetClassName()
{
    return g_unitsInSettlementQueryClassName;
}

void* CVXUnitsInSettlementQuery::CastTo(const char* className)
{
    if (className == g_unitsInSettlementQueryClassName || className == g_complexQueryClassName)
        return this;
    return CVXAQuery::CastTo(className);
}

void InitializeUnitsInSettlementQueryStorage()
{
    InitializeUnitsInSettlementQueryVector();
    atexit(DestroyUnitsInSettlementQueryVector);
}

void InitializeUnitsInSettlementQueryVector()
{
    new (&g_unitsInSettlementQueries) stl::vector<CVXUnitsInSettlementQuery*>;
}

void DestroyUnitsInSettlementQueryVector()
{
    if (g_unitsInSettlementQueryStorageReleased & StorageReleased)
    {
        return;
    }
    g_unitsInSettlementQueryStorageReleased |= StorageReleased;
    g_unitsInSettlementQueries.~vector();
}

void CVXUnitsInSettlementQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    CVXSettlement* settlement = FindSettlementByName(settlement_name);
    if (!settlement)
    {
        ReportScriptError("Settlement %s not found", settlement_name.c_str());
        return;
    }
    ScriptClassDefinition* filter = g_objectClassRegistry->FindClass(class_.c_str());
    settlement->CollectObjects(whichUnits != UnitsAroundSettlement, whichUnits != UnitsInsideSettlement,
                               filter, &results);
}

CVXUnitsInSettlementQuery::CVXUnitsInSettlementQuery(
    stl::string settlementName, stl::string unitClass, int whichUnits)
    : CVXComplexQuery(UnitsQueryRefreshInterval), whichUnits(whichUnits),
      settlement_name(settlementName), class_(unitClass)
{
}

CVXUnitsInSettlementQuery::~CVXUnitsInSettlementQuery()
{
    const auto found = stl::find(g_unitsInSettlementQueries.begin(), g_unitsInSettlementQueries.end(), this);
    if (found != g_unitsInSettlementQueries.end())
        g_unitsInSettlementQueries.erase(found);
}

CVXUnitsInSettlementQuery* GetOrCreateUnitsInSettlementQuery(
    stl::string settlementName, stl::string unitClass, int whichUnits)
{
    const unsigned int queryCount = g_unitsInSettlementQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXUnitsInSettlementQuery* query = g_unitsInSettlementQueries[index];
        if (!query || !(query->settlement_name == settlementName))
        {
            continue;
        }
        if ((query->class_ == unitClass) && query->whichUnits == whichUnits)
        {
            return query;
        }
    }
    CVXUnitsInSettlementQuery* query = new CVXUnitsInSettlementQuery(settlementName, unitClass, whichUnits);
    g_unitsInSettlementQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXUnitsInSettlementQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope queryScope(stream, "CVXUnitsInSettlementQuery");
    {
        XmlTagScope complexScope(stream, "CVXComplexQuery");
        CVXAQuery::Persist(stream);
        stream->SerializeInt(&nextRefresh, "next_refresh");
        stream->SerializeInt(&refreshInterval, "refresh_interval");
    }
    stream->SerializeString(&class_, "class");
    stream->SerializeString(&settlement_name, "settlement_name");
    unsigned int selection;
    if (stream->loading == LoadingArchive)
    {
        stream->SerializeUnsignedInt(&selection, "which_units");
        if (selection <= AllSettlementUnits)
            whichUnits = selection;
    }
    else
    {
        selection = whichUnits;
        stream->SerializeUnsignedInt(&selection, "which_units");
    }
}

void PersistUnitsInSettlementQueries(CVXPersistStream* archive)
{
    PersistTagScope scope(archive, "UnitsInSettlementQueries");
    unsigned int count = 0;
    if (archive->loading == ArchiveLoading)
    {
        g_unitsInSettlementQueries.clear();
        archive->SerializeInt(&count, "count");
        CVXPersistent* previousQuery = static_cast<CVXPersistent*>(static_cast<void*>(archive));
        while (count--)
        {
            CVXPersistent* object = archive->SerializeObject(previousQuery, "uis-query", 0);
            CObject* castable = object;
            CVXUnitsInSettlementQuery* query = castable
                ? static_cast<CVXUnitsInSettlementQuery*>(castable->CastTo(g_unitsInSettlementQueryClassName))
                : nullptr;
            previousQuery = query;
            if (query)
            {
                g_unitsInSettlementQueries.push_back(query);
            }
        }
        return;
    }
    count = g_unitsInSettlementQueries.size();
    archive->SerializeInt(&count, "count");
    for (unsigned int index = 0; index < count; ++index)
    {
        archive->SerializeObject(g_unitsInSettlementQueries[index], "uis-query", 0);
    }
}

void DestroyUnitsInSettlementQueries()
{
    auto current = g_unitsInSettlementQueries.begin();
    while (current != g_unitsInSettlementQueries.end())
    {
        CVXUnitsInSettlementQuery* query = *current;
        if (query)
        {
            delete query;
            current = g_unitsInSettlementQueries.begin();
        }
    }
}

void InitializeBuildingsInSettlementQueryCacheLifetime()
{
    InitializeBuildingsInSettlementQueryCache();
    atexit(DestroyBuildingsInSettlementQueryCacheStorage);
}

void InitializeBuildingsInSettlementQueryCache()
{
    new (&g_buildingsInSettlementQueries) stl::vector<CVXBuildingsInSettlementQuery*>;
}

void DestroyBuildingsInSettlementQueryCacheStorage()
{
    if (g_buildingsInSettlementQueryCacheCleanupFlags & StorageReleased)
    {
        return;
    }
    g_buildingsInSettlementQueryCacheCleanupFlags |= StorageReleased;
    g_buildingsInSettlementQueries.~vector();
}

CVXBuildingsInSettlementQuery::CVXBuildingsInSettlementQuery(
    stl::string settlementName, stl::string buildingClass)
    : CVXComplexQuery(BuildingsQueryRefreshInterval), settlement_name(settlementName), class_(buildingClass)
{
}

CVXBuildingsInSettlementQuery::~CVXBuildingsInSettlementQuery()
{
    auto found = stl::find(g_buildingsInSettlementQueries.begin(), g_buildingsInSettlementQueries.end(), this);
    if (found != g_buildingsInSettlementQueries.end())
        g_buildingsInSettlementQueries.erase(found);
}

CVXBuildingsInSettlementQuery* GetOrCreateBuildingsInSettlementQuery(
    stl::string settlementName, stl::string buildingClass)
{
    const unsigned int queryCount = g_buildingsInSettlementQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXBuildingsInSettlementQuery* query = g_buildingsInSettlementQueries[index];
        if (!query || !(query->settlement_name == settlementName))
        {
            continue;
        }
        if ((query->class_ == buildingClass))
        {
            return query;
        }
    }
    CVXBuildingsInSettlementQuery* query = new CVXBuildingsInSettlementQuery(settlementName, buildingClass);
    g_buildingsInSettlementQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXBuildingsInSettlementQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope queryScope(stream, "CVXBuildingsInSettlementQuery");
    {
        XmlTagScope complexScope(stream, "CVXComplexQuery");
        CVXAQuery::Persist(stream);
        stream->SerializeInt(&nextRefresh, "next_refresh");
        stream->SerializeInt(&refreshInterval, "refresh_interval");
    }
    stream->SerializeString(&class_, "class");
    stream->SerializeString(&settlement_name, "settlement_name");
}

void CVXBuildingsInSettlementQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    CVXSettlement* settlement = FindSettlementByName(settlement_name);
    if (!settlement)
    {
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Settlement %s not found", settlement_name.c_str());
        }
        return;
    }
    for (unsigned short handle : settlement->buildings.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (object && object->GetSelectionClass()->IsDerivedFromName(class_.c_str()))
        {
            results.objectIds.push_back(object->Handle);
        }
    }
}
