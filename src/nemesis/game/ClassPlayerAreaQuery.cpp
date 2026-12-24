#include "game/ClassPlayerAreaQuery.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Squad.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/Area.h"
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

const unsigned char kCacheGuard = 1;
const int kPlayerCount = 16;

enum CircleRelation
{
    CircleOverlaps = 1,
    CircleContains = 2
};

ScriptClassDefinition* FindAreaQueryClass(const stl::string& className)
{
    const auto found = g_objectClassRegistry->classes.find(stl::string(className.c_str()));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

void PersistComplexAreaQuery(CVXComplexQuery& query, CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXComplexQuery");
    query.CVXAQuery::Persist(stream);
    stream->SerializeInt(&query.nextRefresh, "next_refresh");
    stream->SerializeInt(&query.refreshInterval, "refresh_interval");
}

const unsigned char kRegistryStorageDestroyed = 1;

bool HaveEqualBounds(const Rect32& first, const Rect32& second)
{
    return first.left == second.left && first.top == second.top &&
        first.right == second.right && first.bottom == second.bottom;
}

const unsigned int kQueryRefreshInterval = 1000;

ScriptClassDefinition* FindQueryClass(const char* className)
{
    const auto found = g_objectClassRegistry->classes.find(stl::string(className));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

const int SpatialCellSize = 256;
const unsigned int SpatialGridColumns = 128;

enum
{
    SpatialColumns = 128,
    NoSpatialOverlap = 0,
    PartialSpatialOverlap = 1,
    FullSpatialOverlap = 2,
    StopAtFirstMatch = 0,
    CollectMatchingIds = 1
};

const unsigned int ExcludedFromAreaQuery = 0x08000000u;

int ClassifyCirclePoint(const Circle& circle, const Point32& point)
{
    const unsigned int dx = static_cast<unsigned int>(point.x) - static_cast<unsigned int>(circle.center.x);
    const unsigned int dy = static_cast<unsigned int>(point.y) - static_cast<unsigned int>(circle.center.y);
    const int distanceSquared = static_cast<int>(dx * dx + dy * dy);
    return distanceSquared <= circle.radiusSquared ? FullSpatialOverlap : NoSpatialOverlap;
}

bool IsRectangleQueryEmpty(World& world, RectangleArea& area, ClassListAreaQuery& visitor)
{
    Rect32 scanBounds;
    area.CopyViewBounds(&scanBounds);
    scanBounds.Intersect(&world.bounds);
    const unsigned int mask = visitor.objectMask;
    const int firstColumn = scanBounds.left / SpatialCellSize;
    const int lastColumn = scanBounds.right / SpatialCellSize;
    const unsigned int firstRow = scanBounds.top / SpatialCellSize;
    const unsigned int lastRow = scanBounds.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = row * SpatialCellSize;
        Rect32 tile(firstColumn * SpatialCellSize, top,
                    (firstColumn + 1) * SpatialCellSize, top + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialColumns + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&tile);
                if (overlap == PartialSpatialOverlap || overlap == FullSpatialOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialSpatialOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & mask) && !visitor.VisitObject(object))
                            return visitor.found == 0;
                    }
                }
            }
            tile.left += SpatialCellSize;
            tile.right += SpatialCellSize;
        }
    }
    return visitor.found == 0;
}

const unsigned int ExcludedFromAreaQueries = 0x08000000u;
const unsigned int OptionallyExcludedFromPlayerQueries = 0x04000000u;

enum SpatialOverlap
{
    NoQueryAreaOverlap = 0,
    PartialQueryAreaOverlap = 1,
    EmptyCheckFullSpatialOverlap = 2
};

const int kQueryCellSize = 256;
const int kQueryColumnCount = 128;

bool IsCircleQueryEmpty(World& world, Circle& circle, ClassListAreaQuery& visitor)
{
    Rect32 scanBounds;
    circle.GetBoundingRectangle(&scanBounds);
    scanBounds.Intersect(&world.bounds);
    const unsigned int mask = visitor.objectMask;
    const int firstColumn = scanBounds.left / kQueryCellSize;
    const int lastColumn = scanBounds.right / kQueryCellSize;
    const unsigned int firstRow = scanBounds.top / kQueryCellSize;
    const unsigned int lastRow = scanBounds.bottom / kQueryCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = row * kQueryCellSize;
        Rect32 tile(firstColumn * kQueryCellSize, top,
                    (firstColumn + 1) * kQueryCellSize, top + kQueryCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kQueryColumnCount + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = circle.ClassifyRectangle(&tile);
                if (overlap == PartialQueryAreaOverlap || overlap == EmptyCheckFullSpatialOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialQueryAreaOverlap && !ClassifyCirclePoint(circle, object->position))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visitor.VisitObject(object))
                        {
                            return visitor.found == 0;
                        }
                    }
                }
            }
            tile.left += kQueryCellSize;
            tile.right += kQueryCellSize;
        }
    }
    return visitor.found == 0;
}
}

void* CreateClassPlayerAreaQuery()
{
    return new CVXClassPlayerAreaQuery(0);
}

void* CreateThreadableWithNestedVirtualBaseAndText()
{
    return new FilteredRectangleQuery(0);
}

void* CreateThreadableWithObjectListAndText()
{
    return new CVXMapAreaQuery(0);
}

FilteredRectangleQuery::~FilteredRectangleQuery()
{
    const auto found = stl::find(g_rectangleAreaQueries.begin(), g_rectangleAreaQueries.end(), static_cast<CVXPersistent*>(this));
    if (found != g_rectangleAreaQueries.end())
        g_rectangleAreaQueries.erase(found);
}

CVXMapAreaQuery::~CVXMapAreaQuery()
{
    const auto found = stl::find(g_circleAreaQueries.begin(), g_circleAreaQueries.end(), this);
    if (found != g_circleAreaQueries.end())
        g_circleAreaQueries.erase(found);
}

const char* CVXClassPlayerAreaQuery::GetClassName()
{
    return g_classPlayerAreaQueryClassName;
}

void* CVXClassPlayerAreaQuery::CastTo(const char* className)
{
    if (className == g_classPlayerAreaQueryClassName || className == g_complexQueryClassName)
        return this;

    return CVXAQuery::CastTo(className);
}

const char* FilteredRectangleQuery::GetClassName()
{
    return kRectangleFilteredQueryTypeName;
}

void* FilteredRectangleQuery::CastTo(const char* typeName)
{
    if (typeName == kRectangleFilteredQueryTypeName || typeName == g_complexQueryClassName)
        return this;

    return CVXAQuery::CastTo(typeName);
}

const char* CVXMapAreaQuery::GetClassName()
{
    return kAlternateComplexQueryTypeName;
}

void* CVXMapAreaQuery::CastTo(const char* typeName)
{
    if (typeName == kAlternateComplexQueryTypeName || typeName == g_complexQueryClassName)
        return this;

    return CVXAQuery::CastTo(typeName);
}

void InitializeClassPlayerAreaQueryRegistryAndRegisterCleanup()
{
    InitializeClassPlayerAreaQueryRegistry();
    atexit(DestroyClassPlayerAreaQueryRegistry);
}

void InitializeClassPlayerAreaQueryRegistry()
{
    new (&g_classPlayerAreaQueries) stl::vector<CVXPersistent*>();
}

void DestroyClassPlayerAreaQueryRegistry()
{
    if (g_classPlayerAreaQueryRegistryCleanupFlags & kRegistryStorageDestroyed)
        return;

    g_classPlayerAreaQueryRegistryCleanupFlags |= kRegistryStorageDestroyed;
    g_classPlayerAreaQueries.~vector();
}

CVXClassPlayerAreaQuery* GetOrCreateClassPlayerAreaQuery(
    PlayerState* player, stl::string className, CVXArea* area)
{
    const unsigned int queryCount = g_classPlayerAreaQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXPersistent* entry = g_classPlayerAreaQueries[index];
        CVXClassPlayerAreaQuery* query = static_cast<CVXClassPlayerAreaQuery*>(entry);
        if (query && query->player == player && query->Class == className && query->Area == area)
            return query;
    }

    CVXClassPlayerAreaQuery* query = new CVXClassPlayerAreaQuery(player, className, area);
    g_classPlayerAreaQueries.push_back(query);
    query->Initialize();
    return query;
}

CVXClassPlayerAreaQuery::~CVXClassPlayerAreaQuery()
{
    const auto found = stl::find(g_classPlayerAreaQueries.begin(), g_classPlayerAreaQueries.end(), this);
    if (found != g_classPlayerAreaQueries.end())
        g_classPlayerAreaQueries.erase(found);
}

CVXClassPlayerAreaQuery::CVXClassPlayerAreaQuery(
    PlayerState* player, stl::string className, CVXArea* area)
    : CVXComplexQuery(kQueryRefreshInterval), player(player), Class(className), Area(area)
{
    classInfo = FindQueryClass(Class.c_str());
}

void CVXClassPlayerAreaQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXClassPlayerAreaQuery");
    PersistComplexAreaQuery(*this, stream);
    stream->SerializeString(&Class, "Class");
    classInfo = FindAreaQueryClass(Class);

    if (stream->loading == 1)
    {
        int playerId;
        stream->SerializeInt(&playerId, "PlayerID");
        player = playerId < kPlayerCount ? &g_game->players[playerId] : nullptr;
        CVXPersistent* storedArea = stream->SerializeObject(Area, "Area", 0);
        Area = storedArea ? static_cast<CVXArea*>(storedArea->CastTo(g_areaClassName)) : nullptr;
        return;
    }

    int playerId = player->playerIndex;
    stream->SerializeInt(&playerId, "PlayerID");
    stream->SerializeObject(Area, "Area", 0);
}

void CVXClassPlayerAreaQuery::RefreshResults()
{
    nextRefresh = refreshInterval + g_game->commandTime;
    results.objectIds.clear();

    ClassPlayerAreaQueryCollector collector;
    collector.player = player;
    collector.playerMask = 1u << (player->playerIndex & 31);
    collector.classInfo = classInfo;
    collector.results = &results;

    if (!Area)
    {
        RectangleArea region(&g_world->bounds);
        g_world->CollectLiveClassObjectIdsInArea(&region, &collector);
        return;
    }
    if (!Area->isCircular)
    {
        g_world->CollectLiveClassObjectIdsInArea(&Area->rectangle, &collector);
        return;
    }

    World* world = g_world;
    Circle& circle = Area->circle;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);

    const unsigned int playerMask = collector.playerMask;
    const int firstColumn = bounds.left / SpatialCellSize;
    const unsigned int firstRow = bounds.top / SpatialCellSize;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    const int lastColumn = bounds.right / SpatialCellSize;
    if (firstRow > lastRow)
    {
        return;
    }

    int top = firstRow * SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row, top += SpatialCellSize)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, top,
                          (firstColumn + 1) * SpatialCellSize, top + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialGridColumns + column];
            if (cell.objectFlags & playerMask)
            {
                const int classification = circle.ClassifyRectangle(&cellBounds);
                if (classification == CircleOverlaps)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (circle.ClassifyPoint(&object->position) == CircleContains &&
                            (object->dwFlags & playerMask) && !collector.CollectObject(object))
                        {
                            return;
                        }
                    }
                }
                else if (classification == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if ((object->dwFlags & playerMask) && !collector.CollectObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

bool ClassPlayerAreaQueryCollector::CollectObject(CVXMapObj* object)
{
    CObject* baseObject = object;
    CVXScriptObj* scriptObject = baseObject
        ? static_cast<CVXScriptObj*>(baseObject->CastTo(g_scriptObjClassName))
        : nullptr;
    if (!IsNullOrDead(scriptObject) &&
        static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition))->IsDerivedFrom(classInfo) &&
        !(object->dwFlags & ExcludedFromAreaQuery))
    {
        const unsigned short objectId = object->Handle;
        results->objectIds.push_back(objectId);
    }
    return true;
}

PlayerClassQueryVisitor::PlayerClassQueryVisitor(
    unsigned int collectResults, ScriptObjectList* resultCollection, unsigned int playerMask,
    stl::string className, unsigned int skipFlaggedObjects)
    : playerMask(playerMask), resultCollection(resultCollection), collectResults(collectResults),
      foundMatch(0), skipFlaggedObjects(skipFlaggedObjects & 0xff)
{
    classInfo = FindQueryClass(className.c_str());
}

int PlayerClassQueryVisitor::MatchesObject(CVXMapObj* object)
{
    return (playerMask & object->dwFlags) && object->GetSelectionClass()->IsDerivedFrom(classInfo);
}

bool PlayerClassQueryVisitor::VisitObject(CVXMapObj* object)
{
    CObject* baseObject = object;
    CVXScriptObj* scriptObject = baseObject
        ? static_cast<CVXScriptObj*>(baseObject->CastTo(g_scriptObjClassName))
        : nullptr;
    if (IsNullOrDead(scriptObject))
    {
        return true;
    }

    const unsigned int flags = object->dwFlags;
    if (flags & ExcludedFromAreaQueries)
    {
        return true;
    }
    if (skipFlaggedObjects && (flags & OptionallyExcludedFromPlayerQueries))
    {
        return true;
    }
    if (!collectResults)
    {
        foundMatch = 1;
        return false;
    }

    const unsigned short objectId = object->Handle;
    resultCollection->objectIds.push_back(objectId);
    return true;
}

FilteredRectangleQuery::FilteredRectangleQuery(RectangleArea bounds, stl::string filter)
    : CVXComplexQuery(kQueryRefreshInterval), bounds(bounds.bounds), filter(filter)
{
}

int FilteredRectangleQuery::Contains(const unsigned short* objectId)
{
    const CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
    if (!object)
    {
        return false;
    }
    const Point32& position = object->position;
    const Rect32& area = bounds.bounds;
    return position.x >= area.left && position.x <= area.right && position.y >= area.top && position.y <= area.bottom;
}

int FilteredRectangleQuery::IsEmpty()
{
    ClassListAreaQuery visitor(false, &results, filter);
    return IsRectangleQueryEmpty(*g_world, bounds, visitor);
}

CVXAQuery* FindOrCreateCachedRectangleQuery(RectangleArea bounds, stl::string filter)
{
    const unsigned int queryCount = g_rectangleAreaQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXPersistent* entry = g_rectangleAreaQueries[index];
        FilteredRectangleQuery* query = static_cast<FilteredRectangleQuery*>(entry);
        if (query && HaveEqualBounds(query->bounds.bounds, bounds.bounds) && query->filter == filter)
            return query;
    }

    FilteredRectangleQuery* query = new FilteredRectangleQuery(bounds, filter);
    g_rectangleAreaQueries.push_back(query);
    query->Initialize();
    return query;
}

void DestroyCachedRectangleAreaQueries()
{
    while (!g_rectangleAreaQueries.empty())
        delete g_rectangleAreaQueries.front();
}

void FilteredRectangleQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope areaScope(stream, "CVXMapAreaQuery");
    {
        XmlTagScope complexScope(stream, "CVXComplexQuery");
        CVXAQuery::Persist(stream);
        stream->SerializeInt(&nextRefresh, "next_refresh");
        stream->SerializeInt(&refreshInterval, "refresh_interval");
    }
    stream->SerializeString(&filter, "class");
    bounds.Persist(stream);
}

void FilteredRectangleQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    ClassListAreaQuery visitor(CollectMatchingIds, &results, filter);
    g_world->QueryObjectsInRectangle(&bounds, &visitor);
}

CVXMapAreaQuery::CVXMapAreaQuery(
    int centerX, int centerY, int radius, int radiusSquared, stl::string classNames)
    : CVXComplexQuery(kQueryRefreshInterval), circle{{centerX, centerY}, radius, radiusSquared},
      classNames(classNames)
{
}

int CVXMapAreaQuery::Contains(const unsigned short* objectId)
{
    const CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
    if (!object)
    {
        return false;
    }
    const int dx = object->position.x - circle.center.x;
    const int dy = object->position.y - circle.center.y;
    return dx * dx + dy * dy <= circle.radiusSquared;
}

// Compiler gap: not proven equal to the original (different: 16 of 69 trials agree. First difference: call #0 to 004beaa0: stack argument 2 is 0x1004001a in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
int CVXMapAreaQuery::IsEmpty()
{
    ClassListAreaQuery visitor(false, nullptr, classNames);
    return IsCircleQueryEmpty(*g_world, circle, visitor);
}

CVXMapAreaQuery* GetOrCreateCircleAreaQuery(
    int centerX, int centerY, int radius, int radiusSquared, stl::string classNames)
{
    const unsigned int queryCount = g_circleAreaQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXPersistent* entry = g_circleAreaQueries[index];
        CVXMapAreaQuery* query = static_cast<CVXMapAreaQuery*>(entry);
        if (query && query->circle.center.x == centerX && query->circle.center.y == centerY &&
            query->circle.radius == radius && query->classNames == classNames)
            return query;
    }

    CVXMapAreaQuery* query = new CVXMapAreaQuery(centerX, centerY, radius, radiusSquared, classNames);
    g_circleAreaQueries.push_back(query);
    query->Initialize();
    return query;
}

void DestroyCachedCircleAreaQueries()
{
    while (!g_circleAreaQueries.empty())
    {
        if (g_circleAreaQueries.front())
            delete g_circleAreaQueries.front();
    }
}

void CVXMapAreaQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope areaScope(stream, "CVXMapAreaQuery");
    {
        XmlTagScope complexScope(stream, "CVXComplexQuery");
        CVXAQuery::Persist(stream);
        stream->SerializeInt(&nextRefresh, "next_refresh");
        stream->SerializeInt(&refreshInterval, "refresh_interval");
    }
    stream->SerializeString(&classNames, "class");
    circle.Persist(stream);
}

void CVXMapAreaQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    ClassListAreaQuery visitor(CollectMatchingIds, &results, classNames);
    g_world->VisitObjectsInCircle(&circle, &visitor);
}

void InitializeAreaQueryCachesAndRegisterCleanup()
{
    InitializeRectangleAreaQueryCacheOnce();
    atexit(ReleaseRectangleAreaQueryCacheStorageOnce);
    InitializeCircleAreaQueryCacheOnce();
    atexit(ReleaseCircleAreaQueryCacheStorageOnce);
}

void InitializeRectangleAreaQueryCacheOnce()
{
    if (g_rectangleAreaQueryCacheInitializationFlags & kCacheGuard)
        return;

    g_rectangleAreaQueryCacheInitializationFlags |= kCacheGuard;
    new (&g_rectangleAreaQueries) stl::vector<CVXPersistent*>();
}

void InitializeCircleAreaQueryCacheOnce()
{
    if (g_circleAreaQueryCacheInitializationFlags & kCacheGuard)
        return;

    g_circleAreaQueryCacheInitializationFlags |= kCacheGuard;
    new (&g_circleAreaQueries) stl::vector<CVXPersistent*>();
}

void ReleaseCircleAreaQueryCacheStorageOnce()
{
    if (g_circleAreaQueryCacheCleanupFlags & kCacheGuard)
        return;

    g_circleAreaQueryCacheCleanupFlags |= kCacheGuard;
    g_circleAreaQueries.~vector();
}

void ReleaseRectangleAreaQueryCacheStorageOnce()
{
    if (g_rectangleAreaQueryCacheCleanupFlags & kCacheGuard)
        return;

    g_rectangleAreaQueryCacheCleanupFlags |= kCacheGuard;
    g_rectangleAreaQueries.~vector();
}
