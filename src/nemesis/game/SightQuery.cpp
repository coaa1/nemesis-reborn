#include "game/SightQuery.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned short InvalidSightQueryObject = 0xffffu;
const int DefaultSightRangeReduction = 100;
const unsigned char SightQueryStorageReleased = 1;

void PersistSightQueryBase(CVXComplexQuery& query, CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXComplexQuery");
    query.CVXAQuery::Persist(stream);
    stream->SerializeInt(&query.nextRefresh, "next_refresh");
    stream->SerializeInt(&query.refreshInterval, "refresh_interval");
}

void* CastSightQueryBase(CVXComplexQuery& query, const char* className)
{
    if (className == g_complexQueryClassName)
        return &query;

    return query.CVXAQuery::CastTo(className);
}

const unsigned int SightQueryRefreshInterval = 1000;

enum SpatialOverlap
{
    NoSpatialOverlap = 0,
    PartialSpatialOverlap = 1,
    FullSpatialOverlap = 2
};

const int kQueryCellSize = 256;
const int kQueryColumnCount = 128;

void SearchSightCircle(Circle& circle, SightQuerySearchContext& search)
{
    World* world = g_world;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    const unsigned int mask = search.masks.spatialMask;
    const int left = bounds.left / kQueryCellSize;
    const unsigned int top = bounds.top / kQueryCellSize;
    const unsigned int bottom = bounds.bottom / kQueryCellSize;
    const unsigned int width = bounds.right / kQueryCellSize - left + 1;
    for (unsigned int row = top; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * kQueryCellSize, row * kQueryCellSize,
                          (left + 1) * kQueryCellSize, (row + 1) * kQueryCellSize);
        const unsigned int firstCell = row * kQueryColumnCount + left;
        const unsigned int endCell = firstCell + width;
        for (unsigned int index = firstCell; index < endCell; ++index)
        {
            SpatialObjectCell& cell = world->cells[index];
            if (cell.objectFlags & mask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == PartialSpatialOverlap || relation == FullSpatialOverlap)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (relation == PartialSpatialOverlap &&
                            circle.ClassifyPoint(&candidate->position) != FullSpatialOverlap)
                        {
                            continue;
                        }
                        if ((candidate->dwFlags & mask) && search.masks.MatchesPlayerMask(candidate) &&
                            !search.VisitObject(candidate))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kQueryCellSize, 0);
        }
    }
}

const unsigned int SightExcludedObjectFlag = 0x08000000u;

stl::string GetSightClassToken(const stl::string& names, unsigned int offset, unsigned int count)
{
    const stl::string full(names.c_str());
    return full.substr(offset, count);
}

enum CircleOverlap
{
    CIRCLE_PARTIAL = 1,
    CIRCLE_INSIDE = 2
};

const int kSpatialCellSize = 256;
const int kSpatialCellsPerRow = 128;

// Returns false when the search asks to stop.
bool VisitSightCell(const SpatialObjectCell& cell, const Rect32& cellBounds, Circle& circle,
                           SightQuerySearchContext& search, unsigned int objectMask)
{
    if (!(cell.objectFlags & objectMask))
        return true;

    const int overlap = circle.ClassifyRectangle(&cellBounds);
    if (overlap != CIRCLE_PARTIAL && overlap != CIRCLE_INSIDE)
        return true;

    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
    {
        if (overlap == CIRCLE_PARTIAL && circle.ClassifyPoint(&candidate->position) != CIRCLE_INSIDE)
            continue;
        if ((candidate->dwFlags & objectMask) && search.masks.MatchesPlayerMask(candidate) &&
            !search.VisitObject(candidate))
            return false;
    }
    return true;
}

void SearchSightCircle(World& world, Circle& circle, SightQuerySearchContext& search)
{
    Rect32 area;
    circle.GetBoundingRectangle(&area);
    area.Intersect(&world.bounds);

    const unsigned int objectMask = search.masks.spatialMask;
    const int firstColumn = area.left / kSpatialCellSize;
    const int lastColumn = area.right / kSpatialCellSize;
    const unsigned int firstRow = area.top / kSpatialCellSize;
    const unsigned int lastRow = area.bottom / kSpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const SpatialObjectCell* rowCells = world.cells + row * kSpatialCellsPerRow;
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);

        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            if (!VisitSightCell(rowCells[column], cellBounds, circle, search, objectMask))
                return;
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
}

void* CreateCVXObjsInSightQuery()
{
    return new CVXObjsInSightQuery;
}

const char* CVXObjsInSightQuery::GetClassName()
{
    return g_objsInSightQueryClassName;
}

void* CVXObjsInSightQuery::CastTo(const char* className)
{
    if (className == g_objsInSightQueryClassName)
        return this;

    return CastSightQueryBase(*this, className);
}

void InitializeSightQueryCacheLifetime()
{
    ResetSightQueryCacheStorage();
    atexit(ReleaseSightQueryCacheOnce);
}

void ResetSightQueryCacheStorage()
{
    new (&g_objsInSightQueries) stl::vector<CVXObjsInSightQuery*>();
}

void ReleaseSightQueryCacheOnce()
{
    if (g_sightQueryStorageReleased & SightQueryStorageReleased)
        return;

    g_sightQueryStorageReleased |= SightQueryStorageReleased;
    g_objsInSightQueries.~vector();
}

CVXObjsInSightQuery::CVXObjsInSightQuery(
    unsigned int objectHandle, stl::string classNames, int range, int visibleOnly)
    : CVXComplexQuery(SightQueryRefreshInterval),
      object(static_cast<unsigned short>(objectHandle)),
      classNames(classNames),
      range(range),
      visible_only(visibleOnly)
{
}

CVXObjsInSightQuery::~CVXObjsInSightQuery()
{
    const auto position = stl::find(g_objsInSightQueries.begin(), g_objsInSightQueries.end(), this);
    if (position != g_objsInSightQueries.end())
        g_objsInSightQueries.erase(position);
}

CVXObjsInSightQuery* GetOrCreateObjsInSightQuery(
    CVXScriptObj* object, stl::string classNames, int range, int visibleOnly)
{
    if (range < 0)
        range = object->sight - DefaultSightRangeReduction;

    const unsigned int queryCount = g_objsInSightQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXObjsInSightQuery* query = g_objsInSightQueries[index];
        if (!query || query->object != object->Handle)
            continue;
        if (query->classNames.size() != classNames.size())
            continue;
        if (stl::equal(query->classNames.begin(), query->classNames.end(), classNames.begin()) &&
            query->range == range && query->visible_only == visibleOnly)
        {
            return query;
        }
    }

    unsigned short objectHandle;
    CVXObjsInSightQuery* query = new CVXObjsInSightQuery(
        *object->GetHandle(&objectHandle), classNames, range, visibleOnly);
    g_objsInSightQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXObjsInSightQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope queryScope(stream, "CVXObjsInSightQuery");
    PersistSightQueryBase(*this, stream);
    stream->SerializeString(&classNames, "class");
    stream->SerializeLong(&range, "range");
    stream->SerializeHandle(&object, "object");
    stream->SerializeUnsignedInt(&visible_only, "visible_only");
}

int CVXObjsInSightQuery::WriteDebugInfo(void* output)
{
    CFile* stream = static_cast<CFile*>(output);
    char buffer[1024];
    int length = sprintf(buffer, "object handle=%d\n", static_cast<int>(object));
    stream->Write(buffer, length, nullptr);
    length = sprintf(buffer, "class=%s\n", classNames.c_str());
    stream->Write(buffer, length, nullptr);
    return 0;
}

void DeleteAllObjsInSightQueries()
{
    while (!g_objsInSightQueries.empty())
    {
        CVXObjsInSightQuery* query = g_objsInSightQueries.front();
        if (query)
            delete query;
    }
}

void InvalidateObjsInSightQueriesForObject(const CHandleObject* object)
{
    const unsigned short objectHandle = object->Handle;
    for (unsigned int index = 0; index < g_objsInSightQueries.size(); ++index)
    {
        CVXObjsInSightQuery* query = g_objsInSightQueries[index];
        if (query->object == objectHandle)
            query->object = InvalidSightQueryObject;
    }
}

int CVXObjsInSightQuery::Contains(const unsigned short* objectId)
{
    CVXMapObj* candidate = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
    CVXScriptObj* observer = static_cast<CVXScriptObj*>(ResolveHandle(object));
    if (!candidate || !observer || !observer->IsInSight(candidate))
    {
        return false;
    }
    if (!candidate->GetSelectionClass()->IsDerivedFromName(classNames.c_str()))
    {
        return false;
    }
    return !visible_only || candidate->IsVisibleTo(observer->player);
}

int CVXObjsInSightQuery::IsEmpty()
{
    CVXScriptObj* source = static_cast<CVXScriptObj*>(ResolveHandle(object));
    if (IsNullOrDead(source))
    {
        return false;
    }
    SightQuerySearchContext search(0, &results, source, source->GetPlayerMask(), classNames, visible_only);
    Point32 position;
    const Point32* center = source->GetPosition(&position);
    Circle circle;
    circle.Initialize(center, range);
    SearchSightCircle(circle, search);
    return search.matchCount == 0;
}

__declspec(noinline) SightQuerySearchContext::SightQuerySearchContext(
    int option, void* output, CVXScriptObj* source, unsigned int playerMask,
    stl::string classNames, int visibleOnly)
    : collectResults(option), matchCount(0), results(static_cast<ScriptObjectList*>(output)),
      classFilters(), referenceObject(source), visibleOnly(visibleOnly)
{
    masks.Initialize(playerMask, ~0u);
    unsigned int offset = 0;
    while (offset < classNames.size())
    {
        const stl::string::size_type comma = classNames.find(',', offset);
        const unsigned int delimiter = comma == stl::string::npos ? classNames.size() : comma;
        const stl::string token = GetSightClassToken(classNames, offset, delimiter - offset);
        offset = delimiter + 1;

        const stl::string key(token.c_str());
        const auto entry = g_objectClassRegistry->classes.find(key);
        if (entry != g_objectClassRegistry->classes.end() && entry->second)
            classFilters.push_back(entry->second);
    }
}

__declspec(noinline) bool SightQuerySearchContext::VisitObject(CVXMapObj* object)
{
    CObject* base = object;
    CVXScriptObj* script = base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
    if (IsNullOrDead(script))
        return true;
    if (object == referenceObject || (object->dwFlags & SightExcludedObjectFlag))
        return true;
    if (visibleOnly && !script->IsVisibleTo(referenceObject->player))
        return true;

    for (ScriptClassDefinition* filter : classFilters)
    {
        if (!object->definition->IsDerivedFrom(filter))
            continue;
        if (!collectResults)
        {
            matchCount = 1;
            return false;
        }
        results->objectIds.push_back(object->Handle);
        return true;
    }
    return true;
}

void CVXObjsInSightQuery::RefreshResults()
{
    nextRefresh = refreshInterval + g_game->commandTime;
    results.objectIds.clear();

    CVXScriptObj* observer = static_cast<CVXScriptObj*>(ResolveHandle(object));
    if (IsNullOrDead(observer))
        return;

    SightQuerySearchContext search(1, &results, observer, observer->GetPlayerMask(), classNames, visible_only);

    Point32 position;
    const Point32* center = observer->GetPosition(&position);
    Circle circle;
    circle.center.x = center->x;
    circle.center.y = center->y;
    circle.radius = range;
    circle.radiusSquared = range * range;
    SearchSightCircle(*g_world, circle, search);
}
