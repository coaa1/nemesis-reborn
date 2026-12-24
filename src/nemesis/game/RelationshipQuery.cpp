#include "game/RelationshipQuery.h"

#include "base/Geometry.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Hero.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kPlayerFlagsRefreshInterval = 4000;
const int kPlayerCount = 16;
const int kLoadingMode = 1;
const unsigned short kInvalidObjectId = 0xffffu;
const unsigned int kPlayerMask = 0xffffu;

enum PlayerFlagsQueryMode
{
    UnprotectedPlayers = 1,
    ProtectedPlayers = 2,
    ControlledPlayers = 3
};

ScriptClassDefinition* FindRelationshipQueryClass(const stl::string& className)
{
    const auto entry = g_objectClassRegistry->classes.find(stl::string(className.c_str()));
    return entry == g_objectClassRegistry->classes.end() ? nullptr : entry->second;
}

void PersistComplexQueryFields(CVXComplexQuery& query, CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXComplexQuery");
    query.CVXAQuery::Persist(stream);
    stream->SerializeInt(&query.nextRefresh, "next_refresh");
    stream->SerializeInt(&query.refreshInterval, "refresh_interval");
}

enum
{
    QueryStorageReleased = 1,
    InvalidHeroHandle = -1
};

const unsigned int QueryRefreshInterval = 1000;
typedef stl::deque<unsigned short> HandleQueue;

enum PlayerRelation
{
    RELATION_ENEMY = 1,
    RELATION_ALLY = 2,
    RELATION_CONTROLLED = 3
};

const int PLAYER_COUNT = 16;
const unsigned int ALL_PLAYERS_MASK = 0xffff;
const unsigned int HIDDEN_FROM_ALLIES_FLAG = 0x04000000;

const PlayerState* FindPlayer(int player)
{
    return player < PLAYER_COUNT ? &g_game->players[player] : nullptr;
}

HandleQueue::iterator FindHandle(HandleQueue::iterator first, HandleQueue::iterator last, unsigned short handle)
{
    for (int remaining = last - first; remaining > 0; --remaining, ++first)
    {
        if (*first == handle)
        {
            return first;
        }
    }
    return last;
}

bool HoldsHandle(HandleQueue& handles, unsigned short handle)
{
    return FindHandle(handles.begin(), handles.end(), handle) != handles.end();
}

enum SpatialOverlap
{
    NoSpatialOverlap = 0,
    PartialSpatialOverlap = 1,
    FullSpatialOverlap = 2
};

const int kQueryCellSize = 256;
const int kQueryColumnCount = 128;
const unsigned int kComplementProtectionMask = 1;
const unsigned int kProtectionMask = 2;
const unsigned int kControlMask = 3;
const unsigned int kAllPlayerBits = 0xffff;
const int kQueryPlayerCount = 16;

bool VisitObjectsInCell(SpatialObjectCell& cell, PlayerClassQueryVisitor& visitor,
                               RectangleArea& area, int overlap, unsigned int playerMask)
{
    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (overlap == PartialSpatialOverlap && !object->position.IsInside(&area.bounds))
        {
            continue;
        }
        if ((object->dwFlags & playerMask) && visitor.MatchesObject(object) && !visitor.VisitObject(object))
        {
            return false;
        }
    }
    return true;
}
}

void* CreateCVXPlayerFlagsQuery()
{
    return new CVXPlayerFlagsQuery(0);
}

void* CreateCVXAttachedUnitsQuery()
{
    return new CVXAttachedUnitsQuery(0);
}

void* CreatePartyQuery()
{
    return new CVXPartyQuery(0);
}

const char* CVXPlayerFlagsQuery::GetClassName()
{
    return g_playerFlagsQueryClassName;
}

void* CVXPlayerFlagsQuery::CastTo(const char* className)
{
    if (className == g_playerFlagsQueryClassName || className == g_complexQueryClassName)
    {
        return this;
    }
    return CVXAQuery::CastTo(className);
}

const char* CVXAttachedUnitsQuery::GetClassName()
{
    return g_attachedUnitsQueryClassName;
}

void* CVXAttachedUnitsQuery::CastTo(const char* className)
{
    if (className == g_attachedUnitsQueryClassName || className == g_complexQueryClassName)
        return this;
    return CVXAQuery::CastTo(className);
}

const char* CVXPartyQuery::GetClassName()
{
    return g_partyQueryClassName;
}

void* CVXPartyQuery::CastTo(const char* className)
{
    if (className == g_partyQueryClassName || className == g_complexQueryClassName)
        return this;
    return CVXAQuery::CastTo(className);
}

void InitializePlayerFlagsQueryCacheLifetime()
{
    ResetPlayerFlagsQueryCacheStorage();
    atexit(ReleasePlayerFlagsQueryCacheOnce);
}

void ResetPlayerFlagsQueryCacheStorage()
{
    new (&g_playerFlagsQueries) stl::vector<CVXPersistent*>();
}

void ReleasePlayerFlagsQueryCacheOnce()
{
    if (g_playerFlagsQueryStorageReleased & QueryStorageReleased)
    {
        return;
    }

    g_playerFlagsQueryStorageReleased |= QueryStorageReleased;
    g_playerFlagsQueries.~vector();
}

CVXPlayerFlagsQuery::CVXPlayerFlagsQuery(int playerIndex, unsigned int queryFlags, stl::string filterClassName)
    : CVXComplexQuery(kPlayerFlagsRefreshInterval), player(playerIndex), flags(queryFlags), className(filterClassName)
{
    isObjectClass = className == "Object";
    classInfo = FindRelationshipQueryClass(className);
}

CVXPlayerFlagsQuery::~CVXPlayerFlagsQuery()
{
    const auto registration = stl::find(g_playerFlagsQueries.begin(), g_playerFlagsQueries.end(), this);
    if (registration != g_playerFlagsQueries.end())
    {
        g_playerFlagsQueries.erase(registration);
    }
}

CVXPlayerFlagsQuery* GetOrCreatePlayerFlagsQuery(int player, unsigned int flags, stl::string className)
{
    const unsigned int queryCount = g_playerFlagsQueries.size();
    for (unsigned int index = 0; index < queryCount; ++index)
    {
        CVXPlayerFlagsQuery* query = g_playerFlagsQueries[index];
        if (query && query->player == player && query->flags == flags && query->className == className)
        {
            return query;
        }
    }

    CVXPlayerFlagsQuery* query = new CVXPlayerFlagsQuery(player, flags, className);
    g_playerFlagsQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXPlayerFlagsQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope queryScope(stream, "CVXPlayerFlagsQuery");
    {
        XmlTagScope complexScope(stream, "CVXComplexQuery");
        CVXAQuery::Persist(stream);
        stream->SerializeInt(&nextRefresh, "next_refresh");
        stream->SerializeInt(&refreshInterval, "refresh_interval");
    }
    stream->SerializeString(&className, "class");
    stream->SerializeInt(&player, "player");
    int serializedFlags = static_cast<int>(flags);
    stream->SerializeInt(&serializedFlags, "flags");
    flags = static_cast<unsigned int>(serializedFlags);
    if (stream->loading == kLoadingMode)
    {
        isObjectClass = className == "Object";
        classInfo = FindRelationshipQueryClass(className);
    }
}

int CVXPlayerFlagsQuery::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    char buffer[1024];
    int length = sprintf(buffer, "type=%d\n", static_cast<int>(flags));
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "player=%d\n", player);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "class=%s\n", className.c_str());
    file->Write(buffer, length, nullptr);
    return 0;
}

void DestroyCachedPlayerFlagsQueries()
{
    while (!g_playerFlagsQueries.empty())
    {
        CVXPersistent* query = g_playerFlagsQueries.front();
        if (query)
        {
            delete query;
        }
    }
}

void CVXPlayerFlagsQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();

    unsigned int mask;
    switch (flags)
    {
    case UnprotectedPlayers:
        mask = ~(player < kPlayerCount ? &g_game->players[player] : nullptr)->enemyMask & kPlayerMask;
        break;
    case ProtectedPlayers:
        mask = (player < kPlayerCount ? &g_game->players[player] : nullptr)->enemyMask;
        break;
    case ControlledPlayers:
        mask = (player < kPlayerCount ? &g_game->players[player] : nullptr)->controlMask;
        break;
    default:
        return;
    }

    PlayerClassQueryVisitor visitor(1, &results, mask, className, flags != ProtectedPlayers);
    FlaggedClassAreaQuery query = {
        visitor.playerMask,
        visitor.resultCollection,
        visitor.classInfo,
        static_cast<int>(visitor.collectResults),
        visitor.foundMatch,
        static_cast<int>(visitor.skipFlaggedObjects)
    };
    RectangleArea area(g_world->bounds);
    g_world->FindOrCollectFlaggedClassObjectsInArea(&area, &query);
}

int CVXPlayerFlagsQuery::Contains(const unsigned short* objectId)
{
    const CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));

    unsigned int ownerMask;
    switch (flags)
    {
    case RELATION_ENEMY:
        ownerMask = ~FindPlayer(player)->enemyMask & ALL_PLAYERS_MASK;
        break;
    case RELATION_ALLY:
        if (object->dwFlags & HIDDEN_FROM_ALLIES_FLAG)
        {
            return false;
        }
        ownerMask = FindPlayer(player)->enemyMask;
        break;
    case RELATION_CONTROLLED:
        ownerMask = FindPlayer(player)->controlMask;
        break;
    default:
        return false;
    }

    if (!object || !(object->dwFlags & ownerMask))
    {
        return false;
    }
    return isObjectClass || object->GetSelectionClass()->IsDerivedFrom(classInfo);
}

int CVXPlayerFlagsQuery::IsEmpty()
{
    if (flags != kComplementProtectionMask && flags != kProtectionMask && flags != kControlMask)
    {
        return true;
    }
    PlayerState* selectedPlayer = player < kQueryPlayerCount ? &g_game->players[player] : nullptr;
    unsigned int playerMask;
    if (flags == kComplementProtectionMask)
    {
        playerMask = ~selectedPlayer->enemyMask & kAllPlayerBits;
    }
    else if (flags == kProtectionMask)
    {
        playerMask = selectedPlayer->enemyMask;
    }
    else
    {
        playerMask = selectedPlayer->controlMask;
    }
    PlayerClassQueryVisitor visitor(0, &results, playerMask, className, 1);
    World* world = g_world;
    RectangleArea area(world->bounds);
    Rect32 bounds;
    area.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);
    const int left = bounds.left / kQueryCellSize;
    const int right = bounds.right / kQueryCellSize;
    const unsigned int top = bounds.top / kQueryCellSize;
    const unsigned int bottom = bounds.bottom / kQueryCellSize;
    const unsigned int selectedMask = visitor.playerMask;
    for (unsigned int row = top; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * kQueryCellSize, row * kQueryCellSize,
                          (left + 1) * kQueryCellSize, row * kQueryCellSize + kQueryCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kQueryColumnCount + column];
            if (cell.objectFlags & selectedMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if ((overlap == PartialSpatialOverlap || overlap == FullSpatialOverlap) &&
                    !VisitObjectsInCell(cell, visitor, area, overlap, selectedMask))
                {
                    return visitor.foundMatch == 0;
                }
            }
            cellBounds.left += kQueryCellSize;
            cellBounds.right += kQueryCellSize;
        }
    }
    return visitor.foundMatch == 0;
}

void InitializeAttachedUnitsQueryRegistry()
{
    ConstructAttachedUnitsQueryRegistry();
    atexit(DestroyAttachedUnitsQueryRegistry);
}

void ConstructAttachedUnitsQueryRegistry()
{
    new (&g_attachedUnitsQueries) stl::vector<CVXAttachedUnitsQuery*>();
}

void DestroyAttachedUnitsQueryRegistry()
{
    if (g_attachedUnitsQueryRegistryDestroyed & QueryStorageReleased)
    {
        return;
    }

    g_attachedUnitsQueryRegistryDestroyed |= QueryStorageReleased;
    g_attachedUnitsQueries.~vector();
}

CVXAttachedUnitsQuery::CVXAttachedUnitsQuery(CVXHero* hero, stl::string unitClass)
    : CVXComplexQuery(QueryRefreshInterval), hero(hero->Handle), unitClass(unitClass)
{
}

CVXAttachedUnitsQuery::~CVXAttachedUnitsQuery()
{
    const auto position = stl::find(g_attachedUnitsQueries.begin(), g_attachedUnitsQueries.end(), this);
    if (position != g_attachedUnitsQueries.end())
        g_attachedUnitsQueries.erase(position);
}

CVXAttachedUnitsQuery* GetAttachedUnitsQuery(CVXHero* hero, stl::string unitClass)
{
    const unsigned int count = g_attachedUnitsQueries.size();
    for (unsigned int index = 0; index < count; ++index)
    {
        CVXAttachedUnitsQuery* query = g_attachedUnitsQueries[index];
        if (query && query->hero == static_cast<short>(hero->Handle) && query->unitClass == unitClass)
        {
            return query;
        }
    }

    CVXAttachedUnitsQuery* query = new CVXAttachedUnitsQuery(hero, unitClass);
    g_attachedUnitsQueries.push_back(query);
    query->Initialize();
    return query;
}

void CVXAttachedUnitsQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXAttachedUnitsQuery");
    PersistComplexQueryFields(*this, stream);
    stream->SerializeString(&unitClass, "class");
    stream->SerializeUShort(&hero, "hero");
}

void DeleteAllAttachedUnitsQueries()
{
    while (!g_attachedUnitsQueries.empty())
    {
        CVXAttachedUnitsQuery* query = g_attachedUnitsQueries.front();
        if (query)
        {
            delete query;
        }
    }
}

void InvalidateAttachedUnitsQueriesForHero(CVXHero* hero)
{
    for (unsigned int index = 0; index < g_attachedUnitsQueries.size(); ++index)
    {
        CVXAttachedUnitsQuery* query = g_attachedUnitsQueries[index];
        if (query->hero == static_cast<short>(hero->Handle))
        {
            query->hero = InvalidHeroHandle;
        }
    }
}

int CVXAttachedUnitsQuery::Contains(const unsigned short* objectId)
{
    CVXScriptObj* candidate = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
    CVXHero* owner = static_cast<CVXHero*>(ResolveHandle(hero));
    if (IsNullOrDead(owner) || !candidate)
    {
        return false;
    }
    if (!HoldsHandle(owner->army.objectIds, candidate->Handle))
    {
        return false;
    }
    return candidate->GetSelectionClass()->IsDerivedFromName(unitClass.c_str()) != 0;
}

void CVXAttachedUnitsQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();

    CVXHero* owner = static_cast<CVXHero*>(ResolveHandle(hero));
    if (IsNullOrDead(owner))
    {
        return;
    }

    results.objectIds.resize(owner->army.objectIds.size(), kInvalidObjectId);
    stl::copy(owner->army.objectIds.begin(), owner->army.objectIds.end(), results.objectIds.begin());
}

int CVXAttachedUnitsQuery::IsEmpty()
{
    CVXHero* owner = static_cast<CVXHero*>(ResolveHandle(hero));
    if (IsNullOrDead(owner))
    {
        return true;
    }
    return owner->army.objectIds.size() == 0;
}

CVXPartyQuery::~CVXPartyQuery()
{
    g_partyQuery = nullptr;
}

CVXPartyQuery* GetPartyQuery()
{
    if (!g_partyQuery)
    {
        g_partyQuery = new CVXPartyQuery();
        g_partyQuery->Initialize();
        g_partyQuery->AddRef();
    }
    return g_partyQuery;
}

void CVXPartyQuery::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CVXPartyQuery");
    PersistComplexQueryFields(*this, stream);
}

int CVXPartyQuery::Contains(const unsigned short* objectId)
{
    return HoldsHandle(g_game->party.objectIds, *objectId);
}

void CVXPartyQuery::RefreshResults()
{
    nextRefresh = g_game->commandTime + refreshInterval;
    results.objectIds.clear();
    results.objectIds.resize(g_game->party.objectIds.size(), kInvalidObjectId);
    stl::copy(g_game->party.objectIds.begin(), g_game->party.objectIds.end(), results.objectIds.begin());
}

int CVXPartyQuery::IsEmpty()
{
    return g_game->party.objectIds.size() == 0;
}
