#include "game/Gaika.h"

#include "game/AI.h"
#include "game/ArmySquad.h"
#include "game/GaikaState.h"
#include "game/GlobalAI.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/Unit.h"
#include "game/UnitTargetSearch.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

#include "stl/deque.h"

namespace
{
constexpr unsigned int SquadPlayerMask = 0x0f;
constexpr unsigned int SquadIndexMask = 0x0fff;
constexpr unsigned int SquadIndexShift = 4;
constexpr unsigned int DefaultRelation = 1;
constexpr unsigned int SecondRelation = 2;
constexpr unsigned int RefinedRelation = 4;
constexpr unsigned int LowByteMask = 0xff;
constexpr unsigned short InvalidHolderId = 0xffff;

int RegionIndex(const GaikaRegion* region)
{
    return g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
}

ArmySquad* LookupSquad(unsigned int packedId)
{
    return GetPlayerSquad(packedId & SquadPlayerMask, (packedId >> SquadIndexShift) & SquadIndexMask);
}

enum
{
    PlayerCount = 16,
    PackedPlayerMask = 0xf,
    PackedSquadShift = 4,
    PackedSquadMask = 0xfff
};

enum DiplomacyFlag
{
    SharesVision = 0x10
};

enum LaikaFlag
{
    LaikaExplored = 2,
    LaikaVisible = 4
};

enum SquadRelation
{
    RelationEnemy = 4
};

// Players with a squad standing in the region, plus the owner of its settlement.
unsigned int CollectPresentPlayers(const GaikaRegion& region, unsigned short regionIndex)
{
    unsigned int presentPlayers = 0;
    const stl::deque<unsigned int>* squads = region.squads;
    if (squads)
    {
        for (unsigned int packedSquad : *squads)
        {
            unsigned int owner = packedSquad & PackedPlayerMask;
            ArmySquad* squad = GetPlayerSquad(owner, (packedSquad >> PackedSquadShift) & PackedSquadMask);
            if (squad && squad->gaikaIn == regionIndex)
            {
                presentPlayers |= 1u << owner;
            }
        }
    }
    if (region.settlement)
    {
        presentPlayers |= 1u << region.settlement->player->playerIndex;
    }
    return presentPlayers;
}

// The player and everyone the player's diplomacy shares vision with.
unsigned int CollectVisionPartners(int playerIndex)
{
    const PlayerState& player = g_game->players[playerIndex];
    unsigned int partners = 1u << playerIndex;
    for (int otherIndex = 0; otherIndex < PlayerCount; ++otherIndex)
    {
        const PlayerState& other = g_game->players[otherIndex];
        if (otherIndex != playerIndex && (player.diplomacyFlags[other.playerIndex] & SharesVision))
        {
            partners |= 1u << otherIndex;
        }
    }
    return partners;
}

LAIKA* FindPlayerLaika(int playerIndex, unsigned short regionIndex)
{
    PlayerState* player = g_game->GetPlayerByIndex(playerIndex);
    if (!player || !player->ai)
    {
        return nullptr;
    }

    CVXAI& ai = *player->ai;
    if (regionIndex >= ai.gaikaMap.size())
    {
        return nullptr;
    }

    unsigned short laikaIndex = ai.gaikaMap[regionIndex];
    return laikaIndex ? &ai.laikas[laikaIndex] : nullptr;
}

bool IsEnemySquadInRegion(unsigned int& packedSquad, int regionIndex, int playerIndex)
{
    ArmySquad* squad = ResolveGaikaGroup(packedSquad);
    unsigned int relation = GetPlayerRelationMask(playerIndex, packedSquad & PackedPlayerMask);
    if (!(relation & RelationEnemy))
    {
        return false;
    }

    unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, false);
    if (relation == RelationEnemy)
    {
        RefineSquadRegionClassification(&classification, squad, regionIndex, playerIndex);
    }
    return (classification & RelationEnemy) != 0;
}

int GetSquadEvaluation(unsigned int packedSquad)
{
    return ResolveGaikaGroup(packedSquad)->evaluation;
}

int SumEnemyEvaluation(GaikaRegion& region, int playerIndex)
{
    int total = 0;
    int regionIndex = region.GetIndex();
    for (auto squad = region.squadList.GetBegin(); squad != region.squadList.GetEnd(); ++squad)
    {
        if (IsEnemySquadInRegion(*squad, regionIndex, playerIndex))
        {
            total += GetSquadEvaluation(*squad);
        }
    }
    return total;
}
}

int GaikaRegion::GetIndex()
{
    return RegionIndex(this);
}

int GaikaEvaluation::AccumulateGroupValue(
    unsigned int packedGroupId, int gaikaIndex, unsigned int flags, int playerIndex, int relation)
{
    switch (relation)
    {
    case DefaultRelation:
        firstTotal += LookupSquad(packedGroupId)->evaluation;
        break;
    case SecondRelation:
        secondTotal += LookupSquad(packedGroupId)->evaluation;
        break;
    case RefinedRelation:
        thirdTotal += LookupSquad(packedGroupId)->evaluation;
        break;
    }
    return 0;
}

int GaikaRegion::EvaluateGroups(unsigned int flagMask, int playerIndex, unsigned int relationMask)
{
    unsigned int total = 0;
    const int regionIndex = RegionIndex(this);
    if (!squads)
        return 0;

    for (auto squadId = squads->begin(); squadId != squads->end(); ++squadId)
    {
        ArmySquad* squad = LookupSquad(*squadId);
        unsigned int relation = playerIndex < 0
            ? DefaultRelation : GetPlayerRelationMask(playerIndex, *squadId & SquadPlayerMask);
        if (!(relationMask & relation))
            continue;

        unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, 0);
        if (playerIndex >= 0 && relation == RefinedRelation)
            RefineSquadRegionClassification(&classification, squad, regionIndex, playerIndex);
        if (classification & flagMask)
            total += LookupSquad(*squadId)->evaluation;
    }
    return static_cast<int>(total);
}

int GaikaClassCounter::CountMatchingGroupObjects(
    unsigned int packedGroupId, int gaikaIndex, unsigned int flags, int playerIndex, int relation)
{
    auto member = LookupSquad(packedGroupId)->units.objectIds.begin();
    while (member != LookupSquad(packedGroupId)->units.objectIds.end())
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*member));
        if (static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition))->IsDerivedFrom(classFilter))
            ++matchingObjectCount;
        ++member;
    }
    return 0;
}

void GaikaRegion::CollectMatchingSquads(
    unsigned short* status, stl::deque<unsigned int>*** output, unsigned int selectionMask,
    int player, unsigned int relationMask, unsigned int options)
{
    const int regionIndex = RegionIndex(this);
    if (squads)
    {
        for (auto squadId = squads->begin(); squadId != squads->end(); ++squadId)
        {
            ArmySquad* squad = LookupSquad(*squadId);
            unsigned int relation = player < 0
                ? DefaultRelation : GetPlayerRelationMask(player, *squadId & SquadPlayerMask);
            if (!(relationMask & relation))
                continue;

            unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, options & LowByteMask);
            if (player >= 0 && relation == RefinedRelation)
                RefineSquadRegionClassification(&classification, squad, regionIndex, player);
            if (!(classification & selectionMask))
                continue;

            unsigned int packedId = *squadId;
            stl::deque<unsigned int>*& matches = **output;
            if (!matches)
                matches = new stl::deque<unsigned int>();
            if (matches)
                matches->push_back(packedId);
        }
    }
    *status = 0;
}

void GaikaRegion::AccumulateMatchingRegionSquadAmounts(
    unsigned short* result, unsigned int* total, unsigned int requiredFlags,
    int filter, unsigned int allowedKinds, unsigned int option)
{
    const int regionIndex = RegionIndex(this);
    if (squads)
    {
        for (auto squadId = squads->begin(); squadId != squads->end(); ++squadId)
        {
            ArmySquad* squad = LookupSquad(*squadId);
            unsigned int relation = filter < 0
                ? DefaultRelation : GetPlayerRelationMask(filter, *squadId & SquadPlayerMask);
            if (!(allowedKinds & relation))
                continue;

            unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, option & LowByteMask);
            if (filter >= 0 && relation == RefinedRelation)
                RefineSquadRegionClassification(&classification, squad, regionIndex, filter);
            if (classification & requiredFlags)
                *total += LookupSquad(*squadId)->evaluation;
        }
    }
    *result = 0;
}

void GaikaRegion::ConsiderMatchingSquadTargets(
    unsigned short* status, BestTargetSearchContext** context, unsigned int selectionMask,
    int player, unsigned int relationMask, unsigned int options)
{
    const int regionIndex = RegionIndex(this);
    if (squads)
    {
        for (auto squadId = squads->begin(); squadId != squads->end(); ++squadId)
        {
            ArmySquad* squad = LookupSquad(*squadId);
            unsigned int relation = player < 0
                ? DefaultRelation : GetPlayerRelationMask(player, *squadId & SquadPlayerMask);
            if (!(relationMask & relation))
                continue;

            unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, options & LowByteMask);
            if (player >= 0 && relation == RefinedRelation)
                RefineSquadRegionClassification(&classification, squad, regionIndex, player);
            if (!(classification & selectionMask))
                continue;

            squad = LookupSquad(*squadId);
            if (!squad)
                continue;

            for (auto member = squad->units.objectIds.begin(); member != squad->units.objectIds.end(); ++member)
            {
                CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
                if (!unit || unit->IsDead() || unit->holderId != InvalidHolderId)
                    break;
                if (!(*context)->ConsiderTarget(unit))
                    break;
            }
        }
    }
    *status = 0;
}

GaikaRegion::~GaikaRegion()
{
    delete[] adjacentRegions;
    delete squadList.squads;
}

void GaikaRegion::UpdatePlayerVisibility()
{
    if (!g_globalAI)
    {
        return;
    }

    unsigned short regionIndex = static_cast<unsigned short>(this - g_globalAI->regions);
    if (!regionIndex)
    {
        return;
    }

    unsigned int presentPlayers = CollectPresentPlayers(*this, regionIndex);
    for (int playerIndex = 0; playerIndex < PlayerCount; ++playerIndex)
    {
        if (!g_game->players[playerIndex].ai)
        {
            continue;
        }

        bool visible = (CollectVisionPartners(playerIndex) & presentPlayers) != 0;
        LAIKA* laika = FindPlayerLaika(playerIndex, regionIndex);
        if (!laika)
        {
            continue;
        }

        if (visible)
        {
            laika->flags |= LaikaExplored | LaikaVisible;
        }
        else if (laika->flags & LaikaVisible)
        {
            // The AI keeps planning with the enemy strength it saw last.
            laika->flags &= ~LaikaVisible;
            laika->lastSeen = g_game->commandTime;
            laika->strategyData = SumEnemyEvaluation(*this, playerIndex);
        }
    }
}

void PersistGaikaRegion(CVXPersistStream* archive, GaikaRegion* region)
{
    int squadCount = 0;
    archive->SerializeUShort(&region->bounds.left, "left");
    archive->SerializeUShort(&region->bounds.top, "top");
    archive->SerializeUShort(&region->bounds.right, "right");
    archive->SerializeUShort(&region->bounds.bottom, "bottom");
    archive->SerializeIntPair(&region->seedPosition.x, "ptm");
    archive->SerializeUShort(&region->sourceRegion, "LSA");

    // One scratch value carries the settlement number and, when loading, each squad id.
    int value = region->settlement ? region->settlement->settlementNumber : -1;
    archive->SerializeLong(&value, "settlement");
    if (archive->loading)
        region->settlement = value < 0 ? nullptr : g_world->settlements[value];

    archive->SerializeUShort(&region->coverage, "coverage");
    archive->SerializeUShort(&region->adjacentCount, "adjcount");
    if (archive->loading == 1)
    {
        if (region->adjacentRegions)
            delete[] region->adjacentRegions;
        region->adjacentRegions = region->adjacentCount ? new unsigned short[region->adjacentCount] : nullptr;
    }
    for (int index = 0; index < region->adjacentCount; ++index)
        archive->SerializeUShort(&region->adjacentRegions[index], "adj");

    if (!archive->loading)
    {
        squadCount = region->squads ? region->squads->size() : 0;
        archive->SerializeInt(&squadCount, "squads");
        if (!region->squads)
            return;
        for (unsigned int& squad : *region->squads)
            archive->SerializeUShort(&squad, "squad");
        return;
    }

    delete region->squadList.squads;
    region->squadList.squads = nullptr;

    archive->SerializeInt(&squadCount, "squads");
    while (squadCount--)
    {
        // The squad id is read into the low 16 bits of value, cleared first; the high half keeps
        // what the settlement number left there and is stored along with the id.
        value &= ~0xFFFF;
        archive->SerializeUShort(&value, "squad");
        if (!region->squads)
            region->squadList.squads = new stl::deque<unsigned int>();
        if (region->squads)
            region->squads->push_back(static_cast<unsigned int>(value));
    }
}
