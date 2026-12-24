#include "game/ArmySquad.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/Command.h"
#include "game/GaikaManager.h"
#include "game/GlobalAI.h"
#include "game/Party.h"
#include "game/ScriptAI.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "world/CircleUnionRegion.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"

namespace
{
constexpr unsigned int PlayerIndexMask = 0x0f;
constexpr unsigned int SquadIndexMask = 0x0fff;
constexpr unsigned int SquadIndexShift = 4;
constexpr unsigned int RegionHighBitsMask = 0xffff0000u;
constexpr int PlayerCount = 16;
constexpr unsigned short SquadCommandBlocked = 0x0001;
constexpr unsigned short SquadCommandInProgress = 0x0008;
constexpr unsigned int SquadMemberCommandFlag = 0x00080000;
constexpr unsigned int StopSquadCommandIteration = 0x01000000;
constexpr unsigned int SightThreadId = 40;

unsigned int ReplaceRegionWord(unsigned int region, unsigned short replacement)
{
    return (region & RegionHighBitsMask) | replacement;
}

constexpr unsigned short InvalidSquadHandle = 0xffff;
constexpr unsigned int SquadPlayerMask = 0x0f;
constexpr unsigned int SquadReferenceUpperShift = 16;

unsigned int GetSquadReference(const ArmySquad& squad)
{
    return squad.id | (static_cast<unsigned int>(squad.referenceUpperBits) << SquadReferenceUpperShift);
}

void PersistSquadMembers(CVXPersistStream* stream, ScriptObjectList& members, const char* sectionName)
{
    PersistTagScope section(stream, sectionName);
    int count = 0;
    {
        XmlTagScope properties(stream, "properties");
        if (!stream->loading)
            count = static_cast<int>(members.objectIds.size());
        stream->SerializeInt(&count, "count");
        if (stream->loading)
            members.objectIds.clear();
    }

    auto member = members.objectIds.begin();
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        {
            XmlTagScope object(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeHandle(&*member, "Unit");
            }
            else
            {
                unsigned short handle = InvalidSquadHandle;
                DispatchWordRecordAfterIdentifierLookup(&handle, stream, "Unit");
                members.objectIds.push_back(handle);
            }
        }
        ++member;
    }
}

const unsigned short InvalidHandle = 0xffff;
const unsigned int SquadDebugTextCapacity = 512;
const int SpatialCellSize = 256;
const int SpatialRowCells = 128;
const int UnselectedSightRadius = -1;

enum SightRegionCoverage
{
    SightRegionOutside,
    SightRegionPartial,
    SightRegionFull
};

enum SquadListElement
{
    SquadListProperties,
    SquadListUnit
};

__declspec(noinline) static void PersistSquadListElement(CVXPersistStream* stream, stl::deque<unsigned short>& members,
    stl::deque<unsigned short>::iterator& member, unsigned int& count, SquadListElement element)
{
    XmlTagScope scope(stream, element == SquadListProperties ? "properties" : "object");
    if (element == SquadListProperties)
    {
        const bool loading = stream->loading != 0;
        if (!loading)
        {
            count = members.size();
        }
        stream->SerializeInt(&count, "count");
        if (loading)
        {
            members.clear();
        }
        return;
    }
    if (!stream->loading)
    {
        stream->SerializeHandle(&*member, "Unit");
        return;
    }
    unsigned short handle = InvalidHandle;
    DispatchWordRecordAfterIdentifierLookup(&handle, stream, "Unit");
    members.push_back(handle);
}

void PersistSquadMembers(CVXPersistStream* stream, const char* tag,
    stl::deque<unsigned short>& members, unsigned int& count)
{
    PersistTagScope section(stream, tag);
    stl::deque<unsigned short>::iterator member = members.begin();
    PersistSquadListElement(stream, members, member, count, SquadListProperties);
    member = members.begin();
    for (unsigned int index = 0; index < count; ++index)
    {
        PersistSquadListElement(stream, members, member, count, SquadListUnit);
        ++member;
    }
}

unsigned int SightCenterDistance(CVXUnit* object, CVXUnit* largest)
{
    Point32 objectPosition;
    Point32 largestPosition;
    const Point32 position = *object->GetTargetPosition(&objectPosition);
    const Point32 center = *largest->GetTargetPosition(&largestPosition);
    const unsigned int dx = static_cast<unsigned int>(position.x) - center.x;
    const unsigned int dy = static_cast<unsigned int>(position.y) - center.y;
    return IntegerSquareRoot(dx * dx + dy * dy);
}

bool PruneSightCandidates(ScriptObjectList& candidates)
{
    CVXUnit* largest = nullptr;
    int largestSight = UnselectedSightRadius;
    stl::deque<unsigned short>& members = candidates.objectIds;
    for (stl::deque<unsigned short>::iterator member = members.begin(); member != members.end();)
    {
        const unsigned short handle = *member;
        ResolveHandle(handle);
        CVXUnit* object = static_cast<CVXUnit*>(ResolveHandle(handle));
        bool erase = IsNullOrDead(object) != 0;
        if (!erase)
        {
            if (largestSight < object->sight)
            {
                largestSight = object->sight;
                largest = object;
            }
            else
            {
                if (!largest)
                {
                    return false;
                }
                const unsigned int distance = SightCenterDistance(object, largest);
                erase = static_cast<int>(static_cast<unsigned int>(distance) + object->sight) <= largestSight;
            }
        }
        if (erase)
        {
            member = members.erase(member);
        }
        else
        {
            ++member;
        }
    }

    for (stl::deque<unsigned short>::iterator member = members.begin(); member != members.end();)
    {
        CVXUnit* object = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (object == largest)
        {
            break;
        }
        const unsigned int distance = SightCenterDistance(object, largest);
        if (static_cast<int>(static_cast<unsigned int>(object->sight) + distance) > largestSight)
        {
            ++member;
        }
        else
        {
            member = members.erase(member);
        }
    }
    return true;
}

void CollectSquadSight(World* world, CircleUnionRegion& region, SquadSightCollector& collector)
{
    Rect32 bounds;
    region.GetBounds(&bounds);
    bounds.Intersect(&world->bounds);
    const unsigned int scanMask = collector.masks.spatialMask;
    const int left = bounds.left / SpatialCellSize;
    const int right = bounds.right / SpatialCellSize;
    const unsigned int bottom = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= bottom; ++row)
    {
        const unsigned int cellLeft = static_cast<unsigned int>(left) * SpatialCellSize;
        const unsigned int cellTop = row * SpatialCellSize;
        Rect32 cellBounds(static_cast<int>(cellLeft), static_cast<int>(cellTop),
            static_cast<int>(cellLeft + SpatialCellSize), static_cast<int>(cellTop + SpatialCellSize));
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowCells + column];
            if (cell.objectFlags & scanMask)
            {
                const int relation = region.IntersectsBounds(&cellBounds);
                if (relation == SightRegionPartial || relation == SightRegionFull)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == SightRegionPartial && region.ClassifyPoint(&object->position) != SightRegionFull)
                        {
                            continue;
                        }
                        if ((object->dwFlags & scanMask) && collector.masks.MatchesPlayerMask(object) &&
                            !collector.CollectObject(object))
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

unsigned int PackSquadReference(const ArmySquad& squad)
{
    return static_cast<unsigned int>(squad.id) |
           (static_cast<unsigned int>(squad.referenceUpperBits) << 16);
}

void AppendSquadReference(stl::deque<unsigned int>* references, unsigned int reference)
{
    if (references)
    {
        references->push_back(reference);
    }
}

const unsigned int kSquadPlayerMask = 0xf;
const unsigned int kSquadIndexMask = 0xfff;
const unsigned short kNoAttacker = 0xffff;
const unsigned short kNoSquadOrder = 0xffff;
const unsigned int squadSightEligibleFlags = 0x00c00000;
constexpr unsigned int kSightThreadId = 40;
constexpr unsigned int kEvaluationBonusFlag = 0x400;
constexpr unsigned int kBonusFlagLevelWeight = 3;
constexpr unsigned int kEvaluationLevelBias = 12;
constexpr int kEvaluationScale = 1000;
constexpr int kMaxHealthWeightDivisor = 4;

CVXUnit* ResolveFirstSquadUnit(const ScriptObjectList& members)
{
    if (members.objectIds.empty())
        return nullptr;
    return static_cast<CVXUnit*>(ResolveHandle(members.objectIds.front()));
}

unsigned int GetSquadEvaluationContribution(CVXUnit* unit)
{
    if (!unit)
        return 0;

    int healthWeight = unit->health + unit->maxhealth / kMaxHealthWeightDivisor;
    unsigned int levelWeight = unit->GetLevel() + 1;
    if (unit->GetUnitFlags(kEvaluationBonusFlag))
        levelWeight += kBonusFlagLevelWeight;

    unsigned int combatWeight = static_cast<unsigned int>(unit->defenseByAttackMode[0])
        + unit->defenseByAttackMode[1] + unit->maxattack + unit->minattack;
    unsigned int weightedCombat = combatWeight * (levelWeight + kEvaluationLevelBias);
    int product = static_cast<int>(weightedCombat * static_cast<unsigned int>(healthWeight));
    return static_cast<unsigned short>(static_cast<unsigned int>(product / kEvaluationScale) + 1);
}

enum
{
    SquadReferenceShift = 16,
    SquadEvaluationMask = 0xffff,
    EvaluationBonusUnitFlag = 0x400,
    EvaluationLevelBonus = 3,
    EvaluationBaseLevel = 13,
    EvaluationScale = 1000,
    UnitNotFound = -1
};

CVXUnit* ResolveFirstUnit(const stl::deque<unsigned short>& unitIds)
{
    return unitIds.empty() ? nullptr : static_cast<CVXUnit*>(ResolveHandle(unitIds.front()));
}

int FindUnitIndex(const stl::deque<unsigned short>& unitIds, unsigned short unitHandle)
{
    const int unitCount = static_cast<int>(unitIds.size());
    for (int index = 0; index < unitCount; ++index)
    {
        if (unitIds[index] == unitHandle)
        {
            return index;
        }
    }
    return UnitNotFound;
}

unsigned int EvaluateUnit(unsigned short unitHandle)
{
    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(unitHandle));
    if (!unit)
    {
        return 0;
    }
    const int durability = unit->health + unit->maxhealth / 4;
    unsigned int level = unit->GetLevel() + EvaluationBaseLevel;
    if (unit->GetUnitFlags(EvaluationBonusUnitFlag))
    {
        level += EvaluationLevelBonus;
    }
    const int strength = unit->minattack + unit->maxattack + unit->GetMeleeDefense() + unit->GetRangedDefense();
    return static_cast<int>(strength * level * durability) / EvaluationScale + 1;
}

void ClearSquadDestination(unsigned int packedSquadId)
{
    CVXArmy* army = g_game->players[packedSquadId & SquadPlayerMask].army;
    ArmySquad* squad = army->squads[(packedSquadId >> SquadIndexShift) & SquadIndexMask];
    if (squad && squad->destinationGaika)
    {
        UpdateUnassignedSquadRegionRegistration(packedSquadId, squad->destinationGaika, 0);
        squad->destinationGaika = 0;
    }
}
}

void ArmySquad::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == SightThreadId)
    {
        UpdateSight(thread);
        return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

ArmySquad::~ArmySquad() = default;

void UpdateUnassignedSquadRegionRegistration(unsigned int packedSquadId, unsigned int from, unsigned int to)
{
    ArmySquad* squad = GetPlayerSquad(packedSquadId & PlayerIndexMask,
                                      (packedSquadId >> SquadIndexShift) & SquadIndexMask);
    if (squad && squad->GetAssignmentType() == 0)
    {
        g_globalAI->UpdateSquadRegionRegistration(packedSquadId, from, to);
    }
}

void UpdateSquadRegionRegistrationWithDefaults(unsigned int packedSquadId, unsigned int from, unsigned int to)
{
    ArmySquad* squad = GetPlayerSquad(packedSquadId & PlayerIndexMask,
                                      (packedSquadId >> SquadIndexShift) & SquadIndexMask);
    if (!squad)
    {
        return;
    }
    if (static_cast<unsigned short>(from) == 0)
    {
        from = ReplaceRegionWord(from, squad->destinationGaika);
    }
    if (static_cast<unsigned short>(to) == 0)
    {
        to = ReplaceRegionWord(to, squad->destinationGaika);
    }
    if (static_cast<unsigned short>(from) != static_cast<unsigned short>(to))
    {
        g_globalAI->UpdateSquadRegionRegistration(packedSquadId, from, to);
    }
}

void UpdateSquadGaikaAndInitializeRegionWord(unsigned int packedSquadId, unsigned int oldGaika,
                                            unsigned int newGaika)
{
    if (!g_globalAI)
    {
        return;
    }
    ArmySquad* squad = GetPlayerSquad(packedSquadId & PlayerIndexMask,
                                      (packedSquadId >> SquadIndexShift) & SquadIndexMask);
    if (!squad)
    {
        return;
    }
    g_globalAI->UpdateObjectGaika(packedSquadId, oldGaika, newGaika);
    if (squad->sourceGaika == 0)
    {
        squad->sourceGaika = squad->gaikaIn;
    }
}

// Compiler gap: not proven equal to the original (different: 204 of 269 trials agree. First difference: call #2 to 006b30e0: stack argument 1 is 0x1001a500 in the original, 0xa500 in the rebuilt). The game runs the original machine code for this function.
void DumpSquad(PackedSquadId squadId)
{
    const unsigned int playerIndex = squadId.id & SquadPlayerMask;
    const unsigned int squadIndex = (squadId.id >> SquadIndexShift) & SquadIndexMask;
    const char* strategyName = "<none>";
    CVXAI* ai = g_game->players[playerIndex].ai;
    if (ai)
    {
        ArmySquad* squad = GetPlayerSquad(playerIndex, squadIndex);
        unsigned int assignment = squad->GetAssignmentType();
        if (!static_cast<unsigned short>(assignment))
        {
            assignment = squad->destinationGaika;
        }
        const unsigned int strategy = ai->GetGaikaStrategy(assignment);
        if (static_cast<unsigned short>(strategy))
        {
            strategyName = GetAIStateConstantName(strategy);
        }
    }

    ArmySquad* initialSquad = GetPlayerSquad(playerIndex, squadIndex);
    const volatile unsigned int initialAssignment = initialSquad->GetAssignmentType();
    ArmySquad* flagsSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* stateSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* assignmentSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* destinationSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* locationSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* sourceSquad = GetPlayerSquad(playerIndex, squadIndex);
    ArmySquad* membershipSquad = GetPlayerSquad(playerIndex, squadIndex);
    const unsigned int memberCount = membershipSquad->units.objectIds.size();
    ArmySquad* evaluationSquad = GetPlayerSquad(playerIndex, squadIndex);

    const unsigned int squadFlags = flagsSquad->flags;
    const char* stateName = GetAIStateConstantName(stateSquad->state);
    const unsigned int assignment = static_cast<unsigned short>(assignmentSquad->GetAssignmentType());
    char text[SquadDebugTextCapacity];
    sprintf(text,
        "Squad %d(%d)[%d/%d], SrcGAIKA: %d, GAIKAIn %d, DestGAIKA %d, "
        "AIOrderDest %d, State %s, Flags: %04x, Strat: %s",
        squadIndex, playerIndex + 1, evaluationSquad->evaluation, memberCount,
        static_cast<unsigned int>(sourceSquad->sourceGaika),
        static_cast<unsigned int>(locationSquad->gaikaIn),
        static_cast<unsigned int>(destinationSquad->destinationGaika),
        assignment, stateName, squadFlags, strategyName);
    PrintConsoleFormatted(g_game->console, text);
    FormatSharedString("%s\n", text);
}

void RebuildUniqueSquadReferencesFromUnits(ScriptObjectList* units,
                                          stl::deque<unsigned int>** squadReferences)
{
    delete *squadReferences;
    *squadReferences = nullptr;
    for (unsigned short unitId : units->objectIds)
    {
        CObject* object = static_cast<CHandleObject*>(ResolveHandle(unitId));
        if (!object)
        {
            continue;
        }
        CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
        if (!unit)
        {
            continue;
        }
        ArmySquad* squad = GetUnitSquad(unit);
        unsigned int squadReference = PackSquadReference(*squad);
        if (*squadReferences &&
            stl::find_if((*squadReferences)->begin(), (*squadReferences)->end(),
                         [squadReference](unsigned int reference)
                         {
                             return static_cast<unsigned short>(reference) ==
                                    static_cast<unsigned short>(squadReference);
                         }) != (*squadReferences)->end())
        {
            continue;
        }
        squadReference = PackSquadReference(*squad);
        if (!*squadReferences)
        {
            *squadReferences = new stl::deque<unsigned int>();
        }
        AppendSquadReference(*squadReferences, squadReference);
    }
}

void SetSquadCommand(ArmySquad* squad, unsigned short state, unsigned int setFlags, unsigned int clearFlags,
                     const char* command, unsigned int x, unsigned int y)
{
    if (!squad || (squad->flags & SquadCommandBlocked))
    {
        return;
    }

    const unsigned short finalFlags = static_cast<unsigned short>((squad->flags | setFlags) & ~clearFlags);
    squad->state = state;
    squad->stateSetTime = g_game->commandTime;
    squad->flags = finalFlags | SquadCommandInProgress;

    stl::deque<unsigned short>& unitIds = squad->units.objectIds;
    for (auto unitId = unitIds.begin(); unitId != unitIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (!unit)
        {
            continue;
        }
        unit->ClearCommands(false);
        unit->SetUnitFlags(SquadMemberCommandFlag, true);
        CVXCmd* issuedCommand = DispatchCommandBySignatureType(unit, command, 1, x, y);
        if (issuedCommand)
        {
            unit->AddCommand(issuedCommand, false);
            unit->RemoveCommand(0);
        }
        if (unit->dwFlags & StopSquadCommandIteration)
        {
            break;
        }
    }
    squad->flags = finalFlags;
}

const char* GetSquadClassName()
{
    return g_squadClassName;
}

void* ArmySquad::CastTo(const char* typeName)
{
    if (typeName == g_squadClassName)
    {
        return this;
    }
    return CVXThreadable::CastTo(typeName);
}

ArmySquad::ArmySquad(const unsigned int& squadId)
    : CVXThreadable(g_game->threadManagers[0], 0, 1),
      id(static_cast<unsigned short>(squadId)),
      referenceUpperBits(static_cast<unsigned short>(squadId >> 16)),
      units(), enemies(), sightObjects(), lastAttackerId(kNoAttacker)
{
    evaluation = 0;
    destinationGaika = 0;
    gaikaIn = 0;
    sourceGaika = 0;
    order = kNoSquadOrder;
    state = 0;
    flags = 0;
    lastFight = 0;
    stateSetTime = 0;
    int lookInterval;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SquadLookIvl", &lookInterval);
    g_squadLookInterval = lookInterval;
}

// Compiler gap: not proven equal to the original (different: 161 of 178 trials agree. First difference: call #17: the local passed by address starts with 0x700ffff in the original, 0xffff in the rebuilt). The game runs the original machine code for this function.
void ArmySquad::Persist(CVXPersistStream* stream)
{
    PersistTagScope squad(stream, "squad");
    CVXThreadable::Persist(stream);
    stream->SerializeInt(&evaluation, "eval");
    stream->SerializeUShort(&sourceGaika, "SrcGAIKA");
    stream->SerializeUShort(&gaikaIn, "GAIKAIn");
    stream->SerializeUShort(&destinationGaika, "DestGAIKA");
    stream->SerializeUShort(&order, "order");
    stream->SerializeUShort(&state, "state");
    stream->SerializeUShort(&flags, "flags");
    stream->SerializeUShort(&id, "id");
    stream->SerializeInt(&lastFight, "LastFight");
    stream->SerializeInt(&stateSetTime, "StateSetTime");
    unsigned int count;
    PersistSquadMembers(stream, "Units", units.objectIds, count);
    PersistSquadMembers(stream, "Enemies", enemies.objectIds, count);
    if (stream->loading == 1)
    {
        lastAttackerId = InvalidHandle;
    }
}

// Compiler gap: not proven equal to the original (different: 5 of 7 trials agree. First difference: call #1: the local passed by address starts with a stack address in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void ArmySquad::UpdateSight(ThreadRecord* thread)
{
    ScriptObjectList candidates(units);
    if (!PruneSightCandidates(candidates))
    {
        return;
    }

    enemies.objectIds.clear();
    PlayerState& player = g_game->players[id & SquadPlayerMask];
    ObjectPlayerQueryMasks queryMasks;
    queryMasks.Initialize(player.playerIndex, ~player.visibilityMask | player.enemyMask);
    SquadSightCollector collector(queryMasks);
    collector.classificationMask = player.enemyMask;
    CircleUnionRegion region(candidates);
    CollectSquadSight(g_world, region, collector);
    enemies.objectIds = collector.matchingObjects.objectIds;
    sightObjects.objectIds = collector.otherObjects.objectIds;
    RescheduleThread(thread, g_squadLookInterval);
}

bool SquadSightCollector::CollectObject(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & squadSightEligibleFlags))
    {
        return true;
    }

    if (static_cast<CVXScriptObj*>(object)->IsDead())
    {
        return true;
    }

    const unsigned short objectId = object->Handle;
    ScriptObjectList& objects = (object->dwFlags & classificationMask) ? matchingObjects : otherObjects;
    objects.objectIds.push_back(objectId);
    return true;
}

int ArmySquad::AddUnit(unsigned int unitId)
{
    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(unitId));
    if (!unit)
        return 0;

    if (unit->squadId)
    {
        unsigned int previousReference = unit->squadId
            | (static_cast<unsigned int>(unit->squadReferenceUpperBits) << 16);
        ArmySquad* previous = GetPlayerSquad(previousReference & kSquadPlayerMask,
            (previousReference >> 4) & kSquadIndexMask);
        if (previous)
        {
            unit->squadId = 0;
            previous->RemoveUnit(unit->Handle);
        }
    }

    unit->squadId = id;
    unit->squadReferenceUpperBits = referenceUpperBits;
    unsigned short memberId = static_cast<unsigned short>(unitId);
    if (stl::find(units.objectIds.begin(), units.objectIds.end(), memberId) != units.objectIds.end())
        return 0;

    CVXUnit* evaluatedUnit = static_cast<CVXUnit*>(ResolveHandle(unitId));
    evaluation += GetSquadEvaluationContribution(evaluatedUnit);
    units.objectIds.push_back(memberId);
    if (!g_globalAI || units.objectIds.size() != 1)
        return 1;

    ScheduleThread(kSightThreadId, 0);
    unsigned int gaika = GetObjectGaika(unit);
    if (static_cast<unsigned short>(gaika))
        UpdateSquadGaikaAndInitializeRegionWord(GetSquadReference(*this), 0, gaika);
    return 1;
}

int ArmySquad::RemoveUnit(unsigned int unitId)
{
    stl::deque<unsigned short>& unitIds = units.objectIds;
    const unsigned short unitHandle = static_cast<unsigned short>(unitId);
    const CVXUnit* leader = ResolveFirstUnit(unitIds);
    const unsigned short oldGaika = gaikaIn;
    const bool removingLeader = leader && leader->Handle == unitHandle;
    const unsigned int unitEvaluation = EvaluateUnit(unitHandle);

    const int unitIndex = FindUnitIndex(unitIds, unitHandle);
    if (unitIndex == UnitNotFound)
    {
        return 0;
    }
    unitIds.erase(unitIds.begin() + unitIndex);

    if (unitIds.empty())
    {
        evaluation = 0;
    }
    else
    {
        evaluation -= unitEvaluation & SquadEvaluationMask;
    }

    const bool depleted = evaluation == 0;
    if (depleted)
    {
        ClearThreads();
    }
    else
    {
        if (!g_globalAI || !removingLeader)
        {
            return 1;
        }
        if (CVXUnit* newLeader = ResolveFirstUnit(unitIds))
        {
            const unsigned int newGaika = GetObjectGaika(newLeader);
            if (oldGaika != static_cast<unsigned short>(newGaika))
            {
                UpdateSquadGaikaAndInitializeRegionWord(GetSquadReference(*this), oldGaika, newGaika);
            }
            return 1;
        }
    }

    RemoveExecutionOrderForPackedSquad(GetSquadReference(*this));
    UpdateSquadGaikaAndInitializeRegionWord(GetSquadReference(*this), oldGaika, 0);
    ClearSquadDestination(GetSquadReference(*this));
    return depleted;
}

CVXUnit* ArmySquad::GetLeader()
{
    return ResolveFirstSquadUnit(units);
}

unsigned short ArmySquad::GetAssignmentType()
{
    short executionOrderIndex = static_cast<short>(order);
    if (executionOrderIndex < 0)
        return 0;

    PlayerState& player = g_game->players[id & kSquadPlayerMask];
    if (!player.ai)
        return 0;
    const AIExecutionOrder& assignment = player.ai->executionAI->todo[executionOrderIndex];
    return static_cast<unsigned short>(assignment.payload);
}

__declspec(noinline) ArmySquad* GetPlayerSquad(int playerIndex, unsigned int squadIndex)
{
    if (playerIndex >= PlayerCount)
    {
        return nullptr;
    }
    PlayerState* player = &g_game->players[playerIndex];
    if (!player)
    {
        return nullptr;
    }
    return player->army->squads[static_cast<unsigned short>(squadIndex)];
}

__declspec(noinline) ArmySquad* GetUnitSquad(const CVXUnit* unit)
{
    if (unit->squadId == 0)
    {
        return nullptr;
    }
    unsigned int playerIndex = unit->squadId & PlayerIndexMask;
    unsigned int squadIndex = (unit->squadId >> SquadIndexShift) & SquadIndexMask;
    PlayerState* player = &g_game->players[playerIndex];
    if (!player)
    {
        return nullptr;
    }
    return player->army->squads[squadIndex];
}
