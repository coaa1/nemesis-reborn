#include "game/Party.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "base/Strings.h"
#include "engine/ScriptObjectList.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/Druid.h"
#include "game/GaikaManager.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/NamedQuery.h"
#include "game/PlayerState.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptGame.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/SpatialCoverage.h"

#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    ArmyRegistrationExcludedFlag = 0x800000,
    StrengthValueMask = 0xffff,
    SquadPlayerMask = 0xf,
    SquadIndexShift = 4,
    SquadIndexMask = 0xfff
};

void PersistPartyProperty(CVXPersistStream* archive, const char*& key, int& value, const char* valueTag)
{
    {
        XmlTagScope keyScope(archive, "key");
        DoNothing();
        archive->SerializeText(&key, valueTag);
    }
    {
        XmlTagScope valueScope(archive, "value");
        DoNothing();
        archive->SerializeInt(&value, valueTag);
    }
}

template<typename MembershipContainer>
static void CollectQueryMemberships(
    MembershipContainer& memberships,
    const GroupQueryNameRegistry& registry,
    CVXUnit* unit,
    bool isGroup)
{
    for (const auto& entry : registry.queries)
    {
        if (entry.second->ContainsResultObject(unit))
        {
            QueryMembership membership;
            membership.name = entry.first;
            membership.isGroup = isGroup;
            memberships.push_back(membership);
        }
    }
}

enum PartyTransferFlags
{
    SavedSelectionUnit = 0x80000,
    PartyUnit = 0x400000,
    HeroUnit = 0x1000000
};

const unsigned short InvalidUnitHandle = 0xffff;

CVXUnit* CastPartyUnit(void* object)
{
    CVXUnit* handledObject = static_cast<CVXUnit*>(object);
    CObject* base = handledObject ? static_cast<CObject*>(handledObject) : nullptr;
    return base ? static_cast<CVXUnit*>(base->CastTo(g_unitClassName)) : nullptr;
}

struct ScopedPartyPlacementArea
{
    CVXArea* area;

    __declspec(noinline) ~ScopedPartyPlacementArea()
    {
        delete area;
    }
};

constexpr int kAnchorAttempts = 30;
constexpr int kAnchorRandomRange = 100;
constexpr int kAnchorOffsetX = -50;
constexpr int kAnchorOffsetY = 250;
constexpr int kPlacementAttempts = 1000;
constexpr int kAreaPointAttempts = 1000;
constexpr int kPartyClusterRadius = 500;
constexpr int kHandleArgumentType = 2;
constexpr unsigned int kSelectionShortcutCount = 10;

bool IsPositionSet(const Point32& position)
{
    return position.x != g_invalidPosition.x || position.y != g_invalidPosition.y;
}

int GetDistance(const Point32& from, const Point32& to)
{
    const unsigned int deltaX = from.x - to.x;
    const unsigned int deltaY = from.y - to.y;
    return static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY));
}

int GetDistanceFromCenter(CVXArea* area, const Point32& position)
{
    Point32 center;
    return GetDistance(*area->GetCenter(&center), position);
}

bool IsCellCovered(const Point32& position)
{
    SpatialBitReference cell;
    g_world->coverageGrid.GetBitReference(&cell, position.x, position.y);
    return ((*cell.word >> (cell.bitIndex & 31)) & 1) != 0;
}

// Looks for a free spot just below the area's center that the whole party can gather around.
Point32 FindPartyAnchor(CVXArea* area, int minimumDistance)
{
    for (int attempt = 0; attempt < kAnchorAttempts; ++attempt)
    {
        Point32 center;
        Point32 candidate;
        const int randomY = g_game->randomGenerators[0].NextInt(0, kAnchorRandomRange);
        candidate.y = area->GetCenter(&center)->y + randomY + kAnchorOffsetY;
        const int randomX = g_game->randomGenerators[0].NextInt(0, kAnchorRandomRange);
        candidate.x = area->GetCenter(&center)->x + randomX + kAnchorOffsetX;

        if (!IsCellCovered(candidate) && GetDistanceFromCenter(area, candidate) >= minimumDistance)
        {
            return candidate;
        }
    }
    return g_invalidPosition;
}

// Leaves the last sampled point in `position` even when no point satisfies the distances.
bool SamplePosition(CVXArea* area, int minimumDistance, const Point32* clusterCenter, Point32& position)
{
    for (int attempt = 0; attempt < kPlacementAttempts; ++attempt)
    {
        Point32 randomPoint;
        position = *GetRandomPointInArea(&randomPoint, area, kAreaPointAttempts);
        if (GetDistanceFromCenter(area, position) >= minimumDistance &&
            (!clusterCenter || GetDistance(*clusterCenter, position) <= kPartyClusterRadius))
        {
            return true;
        }
    }
    return false;
}

Point32 ChooseUnitPosition(CVXArea* area, int minimumDistance, Point32& anchor)
{
    if (!IsPositionSet(anchor))
    {
        anchor = FindPartyAnchor(area, minimumDistance);
    }

    const bool hasAnchor = IsPositionSet(anchor);
    Point32 position;
    const bool found = SamplePosition(area, minimumDistance, hasAnchor ? &anchor : nullptr, position) ||
                       SamplePosition(area, minimumDistance, nullptr, position);
    if (found && !hasAnchor)
    {
        anchor = position;
    }
    return position;
}

stl::string GetStoredObjectName(const stl::list<QueryMembership>& memberships)
{
    stl::string name;
    for (const QueryMembership& membership : memberships)
    {
        if (!membership.isGroup)
        {
            name = membership.name;
        }
    }
    return name;
}

// A unit waiting in the store bin hands its handle over, so references to it keep working.
void RestoreUnitHandle(CVXUnit* unit, const stl::string& storedName)
{
    CVXMapObj* storedObject = FindStoreBinObject(unit, storedName);
    CVXUnit* storedUnit = storedObject ? static_cast<CVXUnit*>(storedObject->CastTo(g_unitClassName)) : nullptr;
    if (!storedUnit)
    {
        unsigned short newHandle;
        unit->Handle = *AllocateSyncHandle(&newHandle, unit);
        return;
    }

    storedUnit->RemoveFromStoreBin();
    CVXUnit::UnregisterFromAI(storedUnit);
    unit->SwapHandles(storedUnit);
    FormatSharedString("--- unit found in storebin, object is %08x, stored handle is %d\n", storedUnit, unit->Handle);
    delete storedUnit;
}

CVXGroupQuery* GetOrCreateGroupQuery(const stl::string& name)
{
    CVXGroupQuery* query;
    const char* error = g_groupQueryNameRegistry->ResolveActiveName(&query, name);
    if (error)
    {
        query = new CVXGroupQuery;
        query->Initialize();
        g_groupQueryNameRegistry->RegisterName(query, name);
    }
    return query;
}

bool IsFirstResultNullOrDead(CVXNamedObjQuery* query)
{
    const unsigned short handle = query->GetResults()->objectIds.front();
    return IsNullOrDead(static_cast<CVXScriptObj*>(ResolveHandle(handle))) != 0;
}

// A name still held by a living object is registered again with a query of its own.
CVXNamedObjQuery* GetOrCreateNamedQuery(const stl::string& name)
{
    CVXNamedObjQuery* query = g_groupQueryNameRegistry->FindNamedQuery(name);
    if (query && IsFirstResultNullOrDead(query))
    {
        return query;
    }

    query = new CVXNamedObjQuery;
    query->Initialize();
    g_groupQueryNameRegistry->RegisterNamedQuery(query, name);
    return query;
}

void RestoreQueryMemberships(CVXUnit* unit, stl::list<QueryMembership>& memberships)
{
    while (!memberships.empty())
    {
        const QueryMembership& membership = memberships.front();
        CVXGroupQuery* query = membership.isGroup ? GetOrCreateGroupQuery(membership.name)
                                                  : GetOrCreateNamedQuery(membership.name);
        if (query)
        {
            query->AddObject(unit);
        }
        memberships.pop_front();
    }
}

void AttachUnitToHero(CVXUnit* unit, CVXUnit* hero)
{
    FormatSharedString("attaching unit %d to hero %d\n", unit->Handle, hero->Handle);
    CVXCmd* command = DispatchCommandBySignatureType(unit, "attach", kHandleArgumentType, hero->Handle);
    unit->GiveCommand(command, true);
}

void RestoreSelection(PlayerSelection& selection, const stl::list<CVXUnit*>& units)
{
    selection.Clear();
    for (const CVXUnit* unit : units)
    {
        const unsigned short handle = unit->Handle;
        selection.AddObject(&handle);
    }
}

enum
{
    InvalidSquadState = 0xffff,
    SquadUnitFlag = 0x0001,
    SquadPeacefulFlag = 0x0004,
    SquadTransientFlag = 0x0008,
    UnitSquadFlagMask = 0x40000,
    RestoredOrderType = 1
};

unsigned int GetPackedSquadReference(const ArmySquad& squad)
{
    return squad.id | (static_cast<unsigned int>(squad.referenceUpperBits) << 16);
}

unsigned int GetPackedSquadReference(const CVXUnit& unit)
{
    return unit.squadId | (static_cast<unsigned int>(unit.squadReferenceUpperBits) << 16);
}

const unsigned int kSquadPlayerMask = 0xf;
const unsigned int kSquadIndexShift = 4;
const unsigned int kSquadIndexMask = 0xfff;

PlayerState* FindArmyOwner(const CVXArmy* army)
{
    for (PlayerState& player : g_game->players)
    {
        if (player.army == army)
        {
            return &player;
        }
    }
    return nullptr;
}

unsigned int MakeSquadId(unsigned int playerIndex, unsigned int squadIndex)
{
    return (playerIndex & kSquadPlayerMask) | (squadIndex & kSquadIndexMask) << kSquadIndexShift;
}

enum UnitFlagMask
{
    UnitMatchedWithinSquad = 0x1000,
    UnitMarksSquad = 0x40000,
    UnitExcludedFromSquads = 0x800000
};

enum SquadFlag
{
    SquadMarkedByUnit = 1,
    SquadPeaceful = 4,
    SquadKeptTogether = 8
};

const unsigned int HeroObjectFlag = 0x1000000;
const unsigned int AssignedSquadPlayerMask = 0xf;
const unsigned int AssignedSquadIndexShift = 4;
const unsigned int AssignedSquadIndexMask = 0xfff;
const unsigned int MaxSquadUnits = 10;
const int MaxLeaderDistance = 256;
const unsigned int SquadExecutionOrder = 1;

// What a squad and a unit must have in common for the unit to join.
struct SquadProfile
{
    unsigned short state;
    unsigned short flags;
    unsigned short orderType;
    bool hasDruids;
    unsigned int matchedUnitFlags;
};

unsigned int GetSquadReference(const CVXUnit* unit)
{
    return unit->squadId | unit->squadReferenceUpperBits << 16;
}

unsigned int GetSquadReference(const ArmySquad* squad)
{
    return squad->id | squad->referenceUpperBits << 16;
}

unsigned int GetSquadPlayer(unsigned int squadReference)
{
    return squadReference & AssignedSquadPlayerMask;
}

unsigned int GetSquadIndex(unsigned int squadReference)
{
    return (squadReference >> AssignedSquadIndexShift) & AssignedSquadIndexMask;
}

ArmySquad* FindSquad(unsigned int squadReference)
{
    return GetPlayerSquad(GetSquadPlayer(squadReference), GetSquadIndex(squadReference));
}

ArmySquad* FindUnitSquad(const CVXUnit* unit)
{
    return unit->squadId ? FindSquad(GetSquadReference(unit)) : nullptr;
}

ArmySquad* GetArmySquad(unsigned int squadReference)
{
    return g_game->players[GetSquadPlayer(squadReference)].army->squads[GetSquadIndex(squadReference)];
}

CVXUnit* ResolveUnit(unsigned short handle)
{
    return static_cast<CVXUnit*>(ResolveHandle(handle));
}

bool IsPresent(const CVXUnit* unit)
{
    // Volatile, because the compiler drops a plain null test once the unit has been used.
    const CVXUnit* volatile checkedUnit = unit;
    return checkedUnit != nullptr;
}

bool IsInstanceOf(CVXUnit* unit, const char* className)
{
    return IsPresent(unit) && unit->CastTo(className);
}

bool IsHero(const CVXUnit* unit)
{
    return IsPresent(unit) && (unit->dwFlags & HeroObjectFlag);
}

bool IsKeptTogether(const ArmySquad* squad)
{
    return squad && (squad->flags & SquadKeptTogether);
}

bool IsPeacefulUnit(const CVXUnit* unit)
{
    ScriptClassDefinition* unitClass = IsPresent(unit) ? unit->GetSelectionClass() : nullptr;
    if (!unitClass)
        return false;

    if (!g_peacefulClassDefinition)
        g_peacefulClassDefinition = g_objectClassRegistry->FindClass("Peaceful");
    if (!g_peacefulClassDefinition)
        return false;

    if (!g_animalClassDefinition)
        g_animalClassDefinition = g_objectClassRegistry->FindClass("Animal");
    if (!g_animalClassDefinition)
        return false;

    return unitClass->IsDerivedFrom(g_peacefulClassDefinition) || unitClass->IsDerivedFrom(g_animalClassDefinition);
}

bool IsNearLeader(CVXUnit* unit, CVXUnit* leader)
{
    Point32 unitBuffer;
    Point32 leaderBuffer;
    const Point32 unitPosition = *unit->GetTargetPosition(&unitBuffer);
    const Point32 leaderPosition = *leader->GetTargetPosition(&leaderBuffer);
    const unsigned int deltaX = unitPosition.x - leaderPosition.x;
    const unsigned int deltaY = unitPosition.y - leaderPosition.y;
    return static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY)) <= MaxLeaderDistance;
}

unsigned short GetSquadOrderType(const ArmySquad* squad)
{
    if (squad->order < 0)
        return 0;

    PlayerState* player = g_game->GetPlayerByIndex(GetSquadPlayer(squad->id));
    if (!player || !player->ai)
        return 0;
    return player->ai->executionAI->todo[squad->order].type;
}

void SetSquadDestination(ArmySquad* squad, unsigned int squadReference, unsigned int destinationGaika)
{
    if (!squad || squad->destinationGaika == static_cast<unsigned short>(destinationGaika))
        return;

    UpdateUnassignedSquadRegionRegistration(squadReference, squad->destinationGaika, destinationGaika);
    squad->destinationGaika = static_cast<unsigned short>(destinationGaika);
}

void AddToSquad(ArmySquad* squad, const CVXUnit* unit)
{
    if (IsPresent(unit))
        squad->AddUnit(unit->Handle);
}

ArmySquad* CreateHeroSquad(CVXHero* hero, unsigned int destinationGaika)
{
    ArmySquad* squad = hero->player->army->AcquireSquad();
    squad->state = 0;
    squad->flags = hero->GetUnitFlags(UnitMarksSquad) ? SquadMarkedByUnit : 0;
    squad->lastFight = 0;
    squad->destinationGaika = 0;
    squad->gaikaIn = 0;
    squad->sourceGaika = 0;

    const unsigned int squadReference = GetSquadReference(squad);
    SetSquadDestination(FindSquad(squadReference), squadReference, destinationGaika);
    squad->AddUnit(hero->Handle);
    squad->stateSetTime = g_game->gameTime.gameTime;

    const stl::deque<unsigned short>& followers = hero->army.objectIds;
    for (stl::deque<unsigned short>::const_iterator handle = followers.begin(); handle != followers.end(); ++handle)
        AddToSquad(squad, ResolveUnit(*handle));
    return squad;
}

ArmySquad* JoinHeroSquad(CVXUnit* unit, const CVXUnit* hero)
{
    ArmySquad* squad = FindUnitSquad(hero);
    if (squad && unit->squadId != hero->squadId)
        AddToSquad(squad, unit);
    return squad;
}

bool CanJoinSquad(CVXUnit* unit, ArmySquad* squad, unsigned int destinationGaika, const SquadProfile& profile)
{
    if (squad->destinationGaika != static_cast<unsigned short>(destinationGaika) || squad->state != profile.state
        || squad->flags != profile.flags)
        return false;

    const stl::deque<unsigned short>& members = squad->units.objectIds;
    if (members.size() >= MaxSquadUnits || GetSquadOrderType(squad) != profile.orderType || members.empty())
        return false;

    CVXUnit* leader = ResolveUnit(members.front());
    if (!leader || IsHero(leader) || leader == unit || IsInstanceOf(leader, g_cvxShipClassName))
        return false;

    return IsInstanceOf(leader, g_cvxDruidClassName) == profile.hasDruids
        && leader->GetUnitFlags(UnitMatchedWithinSquad) == profile.matchedUnitFlags && IsNearLeader(unit, leader);
}

ArmySquad* FindSquadToJoin(CVXUnit* unit, unsigned int destinationGaika, const SquadProfile& profile)
{
    // Index zero means "no squad", so the search starts behind it.
    const stl::vector<ArmySquad*>& squads = unit->player->army->squads;
    for (unsigned int index = 1; index < squads.size(); ++index)
    {
        if (CanJoinSquad(unit, squads[index], destinationGaika, profile))
            return squads[index];
    }
    return nullptr;
}

void ReassignMembers(const ArmySquad* squad, const CVXUnit* excludedUnit, unsigned int destinationGaika)
{
    // Reassigning removes units from the squad, so walk a copy.
    const ScriptObjectList members(squad->units);
    for (unsigned short handle : members.objectIds)
    {
        CVXUnit* member = ResolveUnit(handle);
        if (member && member != excludedUnit)
            AssignUnitToSquad(member, destinationGaika);
    }
}

ArmySquad* JoinSquad(CVXUnit* unit, ArmySquad* squad, const ArmySquad* ledSquad, unsigned int lastFight)
{
    if (squad->id != unit->squadId)
    {
        const unsigned int ledSquadDestination = ledSquad ? ledSquad->destinationGaika : 0;
        AddToSquad(squad, unit);
        if (squad->lastFight < lastFight)
            squad->lastFight = lastFight;
        if (ledSquad)
            ReassignMembers(ledSquad, nullptr, ledSquadDestination);
    }

    if (!unit->squadId)
        return nullptr;
    const unsigned int squadReference = GetSquadReference(unit);
    PlayerState* player = g_game->GetPlayerByIndex(GetSquadPlayer(squadReference));
    return player ? player->army->squads[GetSquadIndex(squadReference)] : nullptr;
}

ArmySquad* RedirectLedSquad(CVXUnit* leader, ArmySquad* squad, unsigned int destinationGaika)
{
    const unsigned int squadReference = GetSquadReference(leader);
    const unsigned int previousDestination = squad->destinationGaika;
    PlayerState* player = g_game->GetPlayerByIndex(GetSquadPlayer(squadReference));
    if (player)
        SetSquadDestination(player->army->squads[GetSquadIndex(squadReference)], squadReference, destinationGaika);
    if (IsKeptTogether(squad))
        return squad;

    ReassignMembers(squad, leader, previousDestination);
    return leader->squadId ? GetArmySquad(GetSquadReference(leader)) : nullptr;
}

ArmySquad* SplitIntoNewSquad(CVXUnit* unit, const ArmySquad* previousSquad, unsigned int destinationGaika,
    const SquadProfile& profile)
{
    const unsigned int lastFight = previousSquad ? previousSquad->lastFight : 0;
    const unsigned short sourceGaika = previousSquad ? previousSquad->sourceGaika : 0;
    const bool inheritsOrder = profile.orderType && unit->player->playerIndex == GetSquadPlayer(previousSquad->id);
    // Leaving the previous squad may change its order, so read the priority first.
    const unsigned short orderPriority =
        inheritsOrder ? unit->player->ai->executionAI->todo[previousSquad->order].priority : 0;

    ArmySquad* squad = unit->player->army->AcquireSquad();
    squad->state = profile.state;
    squad->sourceGaika = sourceGaika;
    squad->lastFight = lastFight;
    squad->flags = profile.flags;

    const unsigned int squadReference = GetSquadReference(squad);
    SetSquadDestination(GetArmySquad(squadReference), squadReference, destinationGaika);
    AddToSquad(squad, unit);
    squad->stateSetTime = g_game->gameTime.gameTime;

    if (inheritsOrder)
    {
        AddAIExecutionOrder(unit->player->ai->executionAI, orderPriority, SquadExecutionOrder,
            GetSquadIndex(squad->id), profile.orderType, 0);
    }
    return squad;
}

bool IsPeacefulArmyUnit(CVXUnit* unit)
{
    if (!unit || !unit->GetSelectionClass())
    {
        return false;
    }
    if (!g_peacefulClassDefinition)
    {
        g_peacefulClassDefinition = g_objectClassRegistry->FindClass("Peaceful");
    }
    if (!g_peacefulClassDefinition)
    {
        return false;
    }
    if (!g_animalClassDefinition)
    {
        g_animalClassDefinition = g_objectClassRegistry->FindClass("Animal");
    }
    if (!g_animalClassDefinition)
    {
        return false;
    }
    ScriptClassDefinition* definition = unit->GetSelectionClass();
    return definition->IsDerivedFrom(g_peacefulClassDefinition) != 0 ||
           definition->IsDerivedFrom(g_animalClassDefinition) != 0;
}

enum
{
    RetainedGaikaBits = 0xffff0000u
};

struct PartySquadState
{
    unsigned short orderPayload;
    unsigned short priority;
    unsigned short flags;
    unsigned short sourceGaika;
    int stateTime;
    int lastFight;
};

ScriptClassDefinition* FindPartyClass(const char* name)
{
    auto found = g_objectClassRegistry->classes.find(stl::string(name));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}
}

void* CreateArmy()
{
    return new CVXArmy;
}

const char* CVXPartyList::GetClassName()
{
    return kPartyListRuntimeClassName;
}

void* CVXPartyList::CastTo(const char* className)
{
    if (className == kPartyListRuntimeClassName)
        return this;
    return CObject::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 18 of 20 trials agree. First difference: memory at 0xc: original leaves 0x73b3ec00, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
CVXPartyList::CVXPartyList()
    : queryMemberships(stl::less<CVXUnit*>()), heroAttachments(stl::less<CVXUnit*>())
{
}

void CVXPartyList::StoreQueryMemberships(CVXUnit* unit)
{
    stl::list<QueryMembership> memberships;
    CollectQueryMemberships(memberships, *g_groupQueryNameRegistry, unit, true);
    CollectQueryMemberships(memberships, *g_namedObjectQueryRegistry, unit, false);
    auto position = queryMemberships.lower_bound(unit);
    if (position == queryMemberships.end() || queryMemberships.key_comp()(unit, position->first))
    {
        position = queryMemberships.insert(position, {unit, stl::list<QueryMembership>()});
    }
    position->second = memberships;
}

void CVXPartyList::StorePartyBeforeMapChange()
{
    queryMemberships.clear();
    if (g_game)
    {
        g_game->CastTo(g_cvxGameAdvClassName);
    }
    stl::deque<unsigned short>& party = g_game->party.objectIds;

    for (unsigned int index = 0; index < 10; ++index)
    {
        savedSelections.Get(index).clear();
        for (unsigned short handle : g_game->currentPlayer->selectionShortcuts[index].unitHandles)
        {
            CVXUnit* unit = CastPartyUnit(ResolveHandle(handle));
            if (!IsNullOrDead(unit) && (unit->dwFlags & SavedSelectionUnit))
            {
                savedSelections.Get(index).push_back(unit);
            }
        }
    }

    FormatSharedString("\nStoring party before moving to another map:\n");
    for (auto member = party.begin(); member != party.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit || !(unit->dwFlags & PartyUnit))
        {
            unit = nullptr;
        }

        FormatSharedString("Party unit of class %s, this ptr is 0x%08x, handle is %d\n",
            unit->definition->className.c_str(), unit, static_cast<unsigned int>(static_cast<unsigned short>(unit->Handle)));
        if (unit && unit->attachedHeroId != InvalidUnitHandle)
        {
            CVXUnit* hero = static_cast<CVXUnit*>(ResolveHandle(unit->attachedHeroId));
            if (hero->dwFlags & SavedSelectionUnit)
            {
                FormatSharedString("-- AIP unit %d -> hero %d\n",
                    static_cast<unsigned int>(static_cast<unsigned short>(unit->Handle)),
                    static_cast<unsigned int>(static_cast<unsigned short>(hero->Handle)));
                heroAttachments[unit] = hero;
            }
            unit->DetachHero();
        }
    }

    for (auto member = party.begin(); member != party.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit)
        {
            continue;
        }

        Point32 position;
        if (unit->holderId == InvalidUnitHandle)
        {
            position = unit->position;
        }
        else
        {
            Point32 target;
            position = *unit->GetTargetPosition(&target);
        }

        int savedAiEnabled = g_aiEnabled;
        g_aiEnabled = 0;
        CVXMapObj* clonedObject;
        unit->Clone(&clonedObject);
        CVXUnit* copy = CastPartyUnit(clonedObject);
        g_aiEnabled = savedAiEnabled;

        copy->SetName(unit->GetName());
        CVXUnit::UnregisterFromAI(unit);
        CVXUnit::UnregisterFromAI(copy);

        if (unit->dwFlags & HeroUnit)
        {
            CVXHero* hero = static_cast<CVXHero*>(unit);
            for (unsigned int index = 0; index < hero->army.objectIds.size(); ++index)
            {
                CVXUnit* follower = static_cast<CVXUnit*>(ResolveHandle(hero->army.objectIds[index]));
                follower->attachedHeroId = copy->Handle;
            }
        }

        if (unit->holderId != InvalidUnitHandle)
        {
            CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
            stl::deque<unsigned short>::iterator removed;
            holder->RemoveUnit(&removed, static_cast<unsigned short>(unit->Handle));
            unit->holderId = InvalidUnitHandle;
            copy->holderId = InvalidUnitHandle;
        }

        unit->SwapHandles(copy);
        copy->ClearCommands(false);
        copy->RemoveCommand(0);
        storedUnits.push_back(StoredPartyUnit{position, unit});
        StoreQueryMemberships(unit);

        Point32 nowhere = {-1, -1};
        copy->SetPosition(&nowhere, 0, 0);
        copy->AddToStoreBin();
        unit->RemoveFromGame();
    }
}

void CVXPartyList::PlacePartyAroundObject(CVXMapObj* object)
{
    if (!object)
    {
        return;
    }

    CVXSCRegistry* registry = g_objectClassRegistry;
    stl::map<stl::string, ScriptClassDefinition*>::iterator found;
    {
        stl::string className(kAreaClassName);
        found = registry->classes.find(className);
    }
    ScriptClassDefinition* definition = found == registry->classes.end() ? nullptr : found->second;
    ScopedPartyPlacementArea placement = {new CVXArea(definition)};
    placement.area->Initialize();
    placement.area->SetCircle(object->position.x, object->position.y, object->definition->sightRadius);
    PlacePartyOnMap(placement.area, object->definition->stepLength);
}

void CVXPartyList::PlacePartyOnMap(CVXArea* area, int minimumDistance)
{
    FormatSharedString("Entering new map...");
    DumpStoreBinContents();
    // Never filled; kept because creating and releasing it changes the state of the shared memory pool.
    stl::list<unsigned int> unusedValues;
    FormatSharedString("\nPlacing party on new map:\n");

    Point32 anchor = g_invalidPosition;
    for (const StoredPartyUnit& stored : storedUnits)
    {
        Point32 position = ChooseUnitPosition(area, minimumDistance, anchor);

        CVXUnit* unit = stored.unit;
        stl::list<QueryMembership>& memberships = queryMemberships[unit];
        FormatSharedString("Party unit of class %s, this ptr is 0x%08x, old handle is %d\n",
                           unit->definition->className.c_str(), unit, unit->Handle);
        RestoreUnitHandle(unit, GetStoredObjectName(memberships));

        unit->AddToGame();
        unit->SetPosition(&position, true, true);
        unit->RecalculateStats();

        RestoreQueryMemberships(unit, memberships);
        g_game->AddPartyUnit(unit);
    }

    for (const auto& attachment : heroAttachments)
    {
        AttachUnitToHero(attachment.first, attachment.second);
    }

    for (unsigned int shortcut = 0; shortcut < kSelectionShortcutCount; ++shortcut)
    {
        stl::list<CVXUnit*>& savedUnits = savedSelections.shortcuts[shortcut];
        RestoreSelection(g_game->currentPlayer->selectionShortcuts[shortcut], savedUnits);
        savedUnits.clear();
    }

    storedUnits.clear();
    queryMemberships.clear();
    heroAttachments.clear();
}

const char* CVXArmy::GetClassName()
{
    return g_cvxArmyClassName;
}

void* CVXArmy::CastTo(const char* className)
{
    if (className == g_cvxArmyClassName)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

CVXArmy::CVXArmy(unsigned int playerIndex)
    : squads(1, nullptr), classCounts(ClassNameLess())
{
    squads[0] = new ArmySquad(MakeSquadId(playerIndex, 0));
    squads[0]->InitializeThreads();
    CivUnits = 0;
    militaryUnitCount = 0;
    CivEval = 0;
    MilEval = 0;
}

CVXArmy::~CVXArmy()
{
    for (unsigned int index = 0; index < squads.size(); ++index)
    {
        delete squads[index];
        squads[index] = nullptr;
    }
}

void CVXArmy::Persist(CVXPersistStream* stream)
{
    XmlTagScope armyScope(stream, "army");
    stream->SerializeInt(&MilEval, "MilEval");
    stream->SerializeInt(&militaryUnitCount, "MilUnits");
    stream->SerializeInt(&CivEval, "CivEval");
    stream->SerializeInt(&CivUnits, "CivUnits");
    {
        PersistTagScope squadsScope(stream, "Squads");
        unsigned int count = 0;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                count = squads.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                squads.clear();
            }
        }

        ArmySquad* loadedSquad = nullptr;
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeObject(squads[index], "Squad", 0);
            }
            else
            {
                loadedSquad = static_cast<ArmySquad*>(stream->SerializeObject(loadedSquad, "Squad", 0));
                squads.push_back(loadedSquad);
            }
        }
    }
    PersistStringIntegerProperties(stream, &classCounts, "ClassCount", "UC");
}

ArmySquad* AssignUnitToSquad(CVXUnit* unit, unsigned int destinationGaika)
{
    if (unit->GetUnitFlags(UnitExcludedFromSquads))
        return nullptr;

    ArmySquad* currentSquad = FindUnitSquad(unit);
    if (IsHero(unit))
    {
        if (!currentSquad)
            return CreateHeroSquad(static_cast<CVXHero*>(unit), destinationGaika);

        const unsigned int squadReference = GetSquadReference(unit);
        SetSquadDestination(FindSquad(squadReference), squadReference, destinationGaika);
        return currentSquad;
    }

    if (const CVXUnit* hero = ResolveUnit(unit->attachedHeroId))
        return JoinHeroSquad(unit, hero);

    CVXUnit* leader = nullptr;
    if (currentSquad && !currentSquad->units.objectIds.empty())
        leader = ResolveUnit(currentSquad->units.objectIds.front());
    const bool isLeader = leader == unit;
    if (!isLeader && IsKeptTogether(currentSquad))
        return currentSquad;

    SquadProfile profile = {};
    if (currentSquad)
    {
        profile.orderType = GetSquadOrderType(currentSquad);
        profile.state = currentSquad->state;
        profile.flags = currentSquad->flags;
    }
    else if (IsPeacefulUnit(unit))
    {
        profile.flags = SquadPeaceful;
    }
    if (unit->GetUnitFlags(UnitMarksSquad))
        profile.flags |= SquadMarkedByUnit;

    const bool isShip = IsInstanceOf(unit, g_cvxShipClassName);
    profile.hasDruids = IsInstanceOf(unit, g_cvxDruidClassName);
    profile.matchedUnitFlags = unit->GetUnitFlags(UnitMatchedWithinSquad);

    if (currentSquad && currentSquad->destinationGaika == static_cast<unsigned short>(destinationGaika) && !isLeader
        && !IsHero(leader) && IsNearLeader(unit, leader))
        return currentSquad;

    if (!isShip && !IsKeptTogether(currentSquad))
    {
        if (ArmySquad* squad = FindSquadToJoin(unit, destinationGaika, profile))
        {
            const unsigned int lastFight = currentSquad ? currentSquad->lastFight : 0;
            return JoinSquad(unit, squad, isLeader ? currentSquad : nullptr, lastFight);
        }
    }

    if (isLeader)
        return RedirectLedSquad(unit, currentSquad, destinationGaika);
    return SplitIntoNewSquad(unit, currentSquad, destinationGaika, profile);
}

// Compiler gap: not proven equal to the original (different: 269 of 270 trials agree. First difference: memory at 0x1000a108: original leaves 0x00000001, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
void CVXArmy::RegisterUnit(CVXUnit* unit)
{
    if (unit->GetUnitFlags(ArmyRegistrationExcludedFlag))
    {
        return;
    }
    CVXUnit* resolvedUnit = static_cast<CVXUnit*>(ResolveHandle(unit->Handle));
    const unsigned int strength = resolvedUnit ? CalculateUnitStrength(resolvedUnit) : 0;
    if (IsPeacefulArmyUnit(unit))
    {
        ++CivUnits;
        CivEval += strength & StrengthValueMask;
    }
    else
    {
        ++militaryUnitCount;
        MilEval += strength & StrengthValueMask;
    }
    const char* className = unit->definition->className.c_str();
    const auto entry = classCounts.find(className);
    if (entry != classCounts.end())
    {
        ++entry->second;
    }
    else
    {
        auto position = classCounts.lower_bound(className);
        if (position == classCounts.end() || ClassNameLess()(className, position->first))
        {
            position = classCounts.insert(position, stl::make_pair(className, 0u));
        }
        position->second = 1;
    }
    const unsigned int category = GetObjectGaika(unit);
    AssignUnitToSquad(unit, category);
}

// Compiler gap: not proven equal to the original (different: 141 of 202 trials agree. First difference: call #1 to 006da750: stack argument 1 is 0x10010008 in the original, 0x8 in the rebuilt). The game runs the original machine code for this function.
void CVXArmy::UnregisterUnit(CVXUnit* unit)
{
    if (unit->GetUnitFlags(ArmyRegistrationExcludedFlag))
    {
        return;
    }
    if (unit && unit->squadId)
    {
        ArmySquad* squad = GetPlayerSquad(unit->squadId & SquadPlayerMask,
            (unit->squadId >> SquadIndexShift) & SquadIndexMask);
        if (squad)
        {
            unit->squadId = 0;
            squad->RemoveUnit(unit->Handle);
        }
    }
    CVXUnit* resolvedUnit = static_cast<CVXUnit*>(ResolveHandle(unit->Handle));
    const unsigned int strength = resolvedUnit ? CalculateUnitStrength(resolvedUnit) : 0;
    if (IsPeacefulArmyUnit(unit))
    {
        --CivUnits;
        CivEval -= strength & StrengthValueMask;
    }
    else
    {
        --militaryUnitCount;
        MilEval -= strength & StrengthValueMask;
    }
    const auto found = classCounts.find(unit->definition->className.c_str());
    if (found != classCounts.end())
    {
        --found->second;
    }
}

int CVXArmy::GetProperty(const char* key)
{
    auto found = classCounts.find(key);
    return found == classCounts.end() ? 0 : found->second;
}

ArmySquad* CVXArmy::AcquireSquad()
{
    // Squad index 0 is created together with the army and never handed out here.
    unsigned short squadIndex = 1;
    for (; squadIndex < squads.size(); ++squadIndex)
    {
        if (squads[squadIndex]->evaluation == 0)
        {
            return squads[squadIndex];
        }
    }

    squads.resize(squadIndex + 1u, nullptr);
    squads[squadIndex] = new ArmySquad(MakeSquadId(FindArmyOwner(this)->playerIndex, squadIndex));
    squads[squadIndex]->InitializeThreads();
    return squads[squadIndex];
}

int CVXArmy::GetMilitaryEvaluation()
{
    unsigned int total = 0;
    int squadCount = static_cast<int>(squads.size());
    for (int index = 0; index < squadCount; ++index)
        total += squads[index]->evaluation;
    return static_cast<int>(total);
}

void CreateSingleUnitSquads(ScriptObjectList* input, stl::deque<unsigned int>** output,
    unsigned short squadState)
{
    delete *output;
    *output = nullptr;

    unsigned int destinationGaika = 0;
    for (unsigned short unitId : input->objectIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(unitId));
        if (!unit || !unit->player)
        {
            continue;
        }

        CVXArmy* army = unit->player->army;
        ArmySquad* previousSquad = nullptr;
        PartySquadState saved = {};

        if (unit->squadId)
        {
            const unsigned int reference = GetPackedSquadReference(*unit);
            previousSquad = GetPlayerSquad(reference & SquadPlayerMask,
                (reference >> SquadIndexShift) & SquadIndexMask);
        }

        if (previousSquad)
        {
            if (static_cast<short>(previousSquad->order) >= 0)
            {
                PlayerState* player = g_game->GetPlayerByIndex(
                    GetPackedSquadReference(*previousSquad) & SquadPlayerMask);
                if (player && player->ai)
                {
                    saved.orderPayload = static_cast<unsigned short>(
                        player->ai->executionAI->todo[previousSquad->order].payload);
                }
            }

            saved.stateTime = previousSquad->stateSetTime;
            saved.flags = previousSquad->flags;
        }
        else
        {
            saved.stateTime = g_game->gameTime.gameTime;
            if (unit->definition)
            {
                if (!g_peacefulClassDefinition)
                {
                    g_peacefulClassDefinition = FindPartyClass("Peaceful");
                }
                if (g_peacefulClassDefinition)
                {
                    if (!g_animalClassDefinition)
                    {
                        g_animalClassDefinition = FindPartyClass("Animal");
                    }
                    if (g_animalClassDefinition &&
                        (unit->GetSelectionClass()->IsDerivedFrom(g_peacefulClassDefinition) ||
                         unit->GetSelectionClass()->IsDerivedFrom(g_animalClassDefinition)))
                    {
                        saved.flags = SquadPeacefulFlag;
                    }
                }
            }
        }

        if (unit->GetUnitFlags(UnitSquadFlagMask))
        {
            saved.flags |= SquadUnitFlag;
        }
        else
        {
            saved.flags &= ~SquadUnitFlag;
        }

        if (previousSquad)
        {
            destinationGaika = (destinationGaika & RetainedGaikaBits) | previousSquad->destinationGaika;
            saved.lastFight = previousSquad->lastFight;
            saved.sourceGaika = previousSquad->sourceGaika;
        }
        else
        {
            destinationGaika = GetObjectGaika(unit);
        }

        if (saved.orderPayload)
        {
            CVXAI* ai = unit->player ? unit->player->ai : nullptr;
            saved.priority = static_cast<unsigned short>(ai->executionAI->todo[previousSquad->order].priority);
        }

        ArmySquad* createdSquad = army->AcquireSquad();
        createdSquad->flags = saved.flags & ~SquadTransientFlag;
        const unsigned int createdReference = GetPackedSquadReference(*createdSquad);
        createdSquad->state = InvalidSquadState;
        createdSquad->stateSetTime = saved.stateTime;
        createdSquad->lastFight = saved.lastFight;
        createdSquad->sourceGaika = saved.sourceGaika;

        ArmySquad* registeredSquad = GetPlayerSquad(createdReference & SquadPlayerMask,
            (createdReference >> SquadIndexShift) & SquadIndexMask);
        if (registeredSquad && registeredSquad->destinationGaika != static_cast<unsigned short>(destinationGaika))
        {
            UpdateUnassignedSquadRegionRegistration(createdReference, registeredSquad->destinationGaika,
                destinationGaika);
            registeredSquad->destinationGaika = static_cast<unsigned short>(destinationGaika);
        }

        createdSquad->AddUnit(unit->Handle);
        if (saved.orderPayload)
        {
            CVXAI* ai = unit->player ? unit->player->ai : nullptr;
            AddAIExecutionOrder(ai->executionAI, saved.priority, RestoredOrderType,
                (GetPackedSquadReference(*createdSquad) >> SquadIndexShift) & SquadIndexMask, saved.orderPayload, 0);
        }

        ArmySquad* assignedSquad = AssignUnitToSquad(unit, destinationGaika);
        if (assignedSquad->units.objectIds.size() == 1)
        {
            const unsigned int reference = GetPackedSquadReference(*assignedSquad);
            if (!*output)
            {
                *output = new stl::deque<unsigned int>();
            }
            (*output)->push_back(reference);
        }
    }

    if (!*output)
    {
        return;
    }

    for (unsigned int reference : **output)
    {
        ArmySquad* squad = GetPlayerSquad(reference & SquadPlayerMask,
            (reference >> SquadIndexShift) & SquadIndexMask);
        squad->state = squadState;

        const unsigned int stateTime = g_game->gameTime.gameTime;
        PlayerState& player = g_game->players[reference & SquadPlayerMask];
        ArmySquad* storedSquad = player.army->squads[(reference >> SquadIndexShift) & SquadIndexMask];
        storedSquad->stateSetTime = stateTime;
    }
}

// Compiler gap: not proven equal to the original (different: 57 of 58 trials agree. First difference: call #3: original calls 0070ab57, rebuilt calls 00487c60). The game runs the original machine code for this function.
void PersistStringIntegerProperties(CVXPersistStream* archive,
    stl::map<const char*, unsigned int, ClassNameLess>* properties, const char* name, const char* valueTag)
{
    PersistTagScope context(archive, name);
    XmlTagScope propertyScope(archive, "properties");
    const bool loading = archive->loading != 0;
    unsigned int count;
    if (!loading)
    {
        count = properties->size();
    }
    archive->SerializeInt(&count, "count");
    if (!loading)
    {
        for (const auto& property : *properties)
        {
            const char* key = property.first;
            int value = property.second;
            PersistPartyProperty(archive, key, value, valueTag);
        }
        return;
    }
    properties->clear();
    const char* key;
    int value;
    for (unsigned int index = 0; index != count; ++index)
    {
        PersistPartyProperty(archive, key, value, valueTag);
        properties->insert(stl::make_pair(key, 0u)).first->second = value;
    }
}

void InitializePartyEmptySquadIterator()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & 1))
    {
        g_emptyUintDequeIteratorInitializationFlags |= 1;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}
