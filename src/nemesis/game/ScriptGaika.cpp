#include "game/ScriptGaika.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "engine/Environment.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/GaikaState.h"
#include "game/GameSettings.h"
#include "game/Gate.h"
#include "game/GlobalAI.h"
#include "game/Item.h"
#include "game/Party.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/Teleport.h"
#include "game/Unit.h"
#include "game/Warehouse.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"
#include "world/SmartPathGraph.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    kSynchronizedHandleLimit = 50000,
    kDiagnosticHandleLimit = 65535,
    kScriptHistoryEntries = 100,
    kMessageCopyCapacity = 4096,
    kNoDisplayMode = 0xffff,
    kFileServiceCapacity = 32,
    kInitialCacheEntries = 100,
    kResourceCacheLimit = 512 * 1024,
    kSocketContext = 64,
    kScopeBufferCapacity = 65536,
    kEditorLaunch = 0,
    kDirectMultiplayerLaunch = 1,
    kMainMenuLaunch = 2,
    kDiscPromptControl = 0x29a,
    kCancelDiscPrompt = 0x1111,
    kHealthyHeap = -2,
    kDiagnosticPathCapacity = 2048,
    kSelectionControlEnabled = 0x200,
    kSelectionControlVisible = 2,
    kSelectionUpdateEvent = 0x17050001,
    kGaikaExplored = 1u << 1,
    kGaikaRevealed = 1u << 2
};

bool HasConfiguredExplorationOverride()
{
    if (HasEnabledGameSettingsFlag())
        return g_editableGameSettings->exploration == 0;
    return g_world->explorationMap->updatePhase != 0;
}

constexpr int kPlayerCount = 16;
constexpr int kUnownedPlayerIndex = 15;
constexpr unsigned int kDiplomacyApproachFlag = 1;
constexpr unsigned int kGateSearchDistance = 200000;
constexpr int kGateApproachDistance = 450;
constexpr int kOutpostApproachDistance = 1300;

bool IsWithinWorld(const Point32& point)
{
    const Rect32& bounds = g_world->bounds;
    return point.x >= bounds.left && point.x <= bounds.right &&
           point.y >= bounds.top && point.y <= bounds.bottom;
}

unsigned int SquaredDistance(const Point32& first, const Point32& second)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return dx * dx + dy * dy;
}

enum GaikaFlag
{
    GaikaPrioritized = 1,
    GaikaExplore = 2,
    GaikaNoRecruit = 8,
    GaikaNoAttack = 16
};

CVXAI* FindPlayerGaikaAI(unsigned short gaika, int playerIndex)
{
    if (!gaika || playerIndex >= kPlayerCount)
    {
        return nullptr;
    }
    PlayerState* player = &g_game->players[playerIndex];
    return player ? player->ai : nullptr;
}

LAIKA* FindGaikaRecord(unsigned short gaika, int playerIndex)
{
    CVXAI* ai = FindPlayerGaikaAI(gaika, playerIndex);
    if (!ai || gaika >= ai->gaikaMap.size())
    {
        return nullptr;
    }

    const unsigned short recordIndex = ai->gaikaMap[gaika];
    return recordIndex ? &ai->laikas[recordIndex] : nullptr;
}

void SetGaikaKnowledgeFlag(unsigned short gaika, int playerNumber,
    unsigned short flag, bool enabled)
{
    const int playerIndex = static_cast<int>(static_cast<unsigned int>(playerNumber) - 1u);
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    if (!record)
    {
        return;
    }

    if (enabled)
    {
        record->flags |= flag;
    }
    else
    {
        record->flags &= static_cast<unsigned short>(~flag);
    }
}

CVXSettlement* FindSettlementByName(const char* name)
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (settlement && settlement->name == name)
        {
            return settlement;
        }
    }
    return nullptr;
}

constexpr unsigned int kInvalidSquadList = static_cast<unsigned int>(-1);
constexpr unsigned int kDefaultSquadRelationMask = 1;

void CollectGaikaSquads(GaikaRegion* gaika, unsigned int* output, unsigned int selectionMask,
    int playerIndex, unsigned int relationMask, unsigned short status)
{
    const unsigned int handle = AllocateSquadList();
    *output = handle;
    ScriptSquadList* list = GetSquadList(handle);
    if (!list)
    {
        return;
    }

    delete list->squads;
    list->squads = nullptr;
    stl::deque<unsigned int>** destination = &list->squads;
    gaika->CollectMatchingSquads(&status, &destination, selectionMask, playerIndex, relationMask, 0);
    if (!list->squads)
    {
        ReleaseSquadList(*output);
        *output = kInvalidSquadList;
        return;
    }
    list->current = list->squads->begin();
}

enum
{
    PlayerCount = 16
};

const unsigned int InvalidSquadList = ~0u;

// Record 0 stands for "no record".
LAIKA* GetLaika(CVXAI& ai, unsigned short recordIndex)
{
    return recordIndex ? &ai.laikas[recordIndex] : nullptr;
}

// What the AI of a player knows about a region, or null when it keeps no record of it.
LAIKA* FindPlayerLaika(int playerIndex, unsigned short gaikaId)
{
    if (!gaikaId || playerIndex >= PlayerCount)
        return nullptr;

    CVXAI* ai = g_game->players[playerIndex].ai;
    if (!ai || gaikaId >= ai->gaikaMap.size())
        return nullptr;

    return GetLaika(*ai, ai->gaikaMap[gaikaId]);
}

unsigned short GetGaikaIdAt(const Point32& position)
{
    return g_globalAI ? static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(position.x, position.y)) : 0;
}

unsigned short GetSettlementGaikaId(CVXSettlement* settlement)
{
    Point32 position;
    return GetGaikaIdAt(*settlement->GetPosition(&position));
}

// The teleport at the centre of a settlement, or null when its central building is of another kind.
CVXTeleport* GetCentralTeleport(const CVXSettlement& settlement)
{
    CObject* building = static_cast<CVXBuilding*>(ResolveHandle(settlement.centralBuildingId));
    return building ? static_cast<CVXTeleport*>(building->CastTo(g_teleportClassName)) : nullptr;
}

CVXSettlement* GetDestinationSettlement(CVXTeleport* teleport)
{
    unsigned short destinationHandle;
    CVXBuilding* destination =
        static_cast<CVXBuilding*>(ResolveHandle(*teleport->GetDestinationHandle(&destinationHandle)));
    return static_cast<CVXSettlement*>(ResolveHandle(destination->settlementId));
}

bool HasExploredNeighbour(const GaikaRegion& region, int playerIndex)
{
    for (unsigned short i = 0; i < region.adjacentCount; ++i)
    {
        unsigned short neighbourId = region.adjacentRegions[i];
        if (!neighbourId)
            continue;

        PlayerState* player = g_game->GetPlayerByIndex(playerIndex);
        if (!player || !player->ai)
            continue;

        CVXAI& ai = *player->ai;
        LAIKA* laika = GetLaika(ai, ai.GetRecordIndex(neighbourId));
        if (laika && laika->IsExplored())
            return true;
    }
    return false;
}

bool HasTeleportToExploredRegion(unsigned int gaikaId, int playerIndex)
{
    for (unsigned int i = 0; i < g_world->settlements.size(); ++i)
    {
        CVXSettlement* settlement = g_world->settlements[i];
        if (!settlement || GetSettlementGaikaId(settlement) != gaikaId)
            continue;

        CVXTeleport* teleport = GetCentralTeleport(*settlement);
        if (!teleport)
            continue;

        unsigned short destinationId = GetSettlementGaikaId(GetDestinationSettlement(teleport));
        LAIKA* laika = FindPlayerLaika(playerIndex, destinationId);
        if (laika && laika->IsExplored())
            return true;
    }
    return false;
}

enum
{
    PackedSquadPlayerMask = 15
};

// How the owner of a squad relates to the player who asks.
enum PlayerRelation
{
    OwnRelation = 1,
    EnemyRelation = 4
};

// The classification of squads whose strength a player remembers for regions out of sight.
const unsigned int kRememberedSquads = 4;

const unsigned int kInvalidEvaluatedSquadList = 0xffffffff;

GaikaRegion* FindGaika(unsigned int gaikaId)
{
    return g_globalAI ? g_globalAI->GetGaika(gaikaId) : nullptr;
}

int GetGaikaIndex(GaikaRegion* gaika)
{
    return g_globalAI ? gaika - g_globalAI->regions : 0;
}

// Without a player every squad counts as its owner's.
unsigned int GetSquadRelation(int player, const unsigned int& packedSquad)
{
    return player < 0 ? OwnRelation : GetPlayerRelationMask(player, packedSquad & PackedSquadPlayerMask);
}

unsigned int ClassifySquad(ArmySquad* squad, int gaikaIndex, int player, unsigned int relation)
{
    unsigned int classification = EvaluateSquadAffiliationMatch(squad, gaikaIndex, 0);
    if (player >= 0 && relation == EnemyRelation)
    {
        RefineSquadRegionClassification(&classification, squad, gaikaIndex, player);
    }
    return classification;
}

int SumSquadEvaluations(const SquadList& squads, int gaikaIndex, int player, unsigned int classificationMask,
    unsigned int relationMask)
{
    int total = 0;
    for (auto current = squads.GetBegin(); current != squads.GetEnd(); current++)
    {
        ArmySquad* squad = ResolveGaikaGroup(*current);
        unsigned int relation = GetSquadRelation(player, *current);
        if (!(relation & relationMask))
        {
            continue;
        }
        if (ClassifySquad(squad, gaikaIndex, player, relation) & classificationMask)
        {
            unsigned int packedSquad = *current;
            total += ResolveGaikaGroup(packedSquad)->evaluation;
        }
    }
    return total;
}

// What the player remembers of a region, or null when the region is in plain view or unknown to the player's AI.
LAIKA* FindRememberedGaika(const PlayerState& player, unsigned short gaikaId)
{
    CVXAI* ai = player.ai;
    if (!ai || gaikaId >= ai->gaikaMap.size())
    {
        return nullptr;
    }
    unsigned short laikaIndex = ai->gaikaMap[gaikaId];
    if (!laikaIndex)
    {
        return nullptr;
    }
    LAIKA* laika = &ai->laikas[laikaIndex];
    return IsGaikaKnowledgeRevealed(laika) ? nullptr : laika;
}

// Replaces the list's squads with the matching ones of the region; the list stays null when there are none.
void CollectOwnSquads(GaikaRegion* gaika, SquadList& squads, unsigned int classificationMask, int player)
{
    if (squads)
    {
        delete squads.squads;
        squads = nullptr;
    }

    unsigned short status = 0;
    stl::deque<unsigned int>** output = &squads;
    gaika->CollectMatchingSquads(&status, &output, classificationMask, player, OwnRelation, 0);
}

enum
{
    PackedSquadIndexMask = 4095,
    PackedSquadIndexShift = 4,
    DefaultRelation = 1,
    KnowledgeRelation = 4
};

int RegionIndex(const GaikaRegion* region)
{
    return g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
}

stl::deque<unsigned int>::iterator GroupBegin(SquadList& groups)
{
    return groups.squads ? groups.squads->begin() : g_emptyUintDequeIterator;
}

stl::deque<unsigned int>::iterator GroupEnd(SquadList& groups)
{
    return groups.squads ? groups.squads->end() : g_emptyUintDequeIterator;
}

constexpr unsigned int SquadPlayerMask = 0x0f;
constexpr unsigned int SquadIndexMask = 0x0fff;
constexpr unsigned int SquadIndexShift = 4;
constexpr unsigned short InvalidHolderId = 0xffff;

ArmySquad* LookupSquad(unsigned int packedId)
{
    return GetPlayerSquad(packedId & SquadPlayerMask, (packedId >> SquadIndexShift) & SquadIndexMask);
}

enum SquadPacking
{
    PackedNeighborSquadPlayerMask = 15
};

enum
{
    RelationBits = 0xffff
};

// Classification bit of the squads whose last known strength replaces the real one while a region is unrevealed.
const unsigned int RememberedSquads = 4;

int GetRegionIndex(const GaikaRegion* region)
{
    return g_globalAI ? region - g_globalAI->regions : 0;
}

LAIKA* FindRegionKnowledge(int player, unsigned int regionId)
{
    if (!regionId)
        return 0;
    PlayerState* owner = g_game->GetPlayerByIndex(player);
    CVXAI* ai = owner ? owner->ai : 0;
    if (!ai || regionId >= ai->gaikaMap.size())
        return 0;
    unsigned short recordIndex = ai->gaikaMap[regionId];
    return recordIndex ? &ai->laikas[recordIndex] : 0;
}

bool IsTentOrStronghold(CVXSettlement* settlement)
{
    CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    return centralBuilding->GetSelectionClass()->IsDerivedFromName("TTent") || IsSettlementStronghold(settlement);
}

void AccumulateSquads(GaikaEvaluation& evaluation, const SquadList& squads, int regionIndex, int player)
{
    for (stl::deque<unsigned int>::iterator squadId = squads.GetBegin(); squadId != squads.GetEnd(); ++squadId)
    {
        ArmySquad* squad = ResolveGaikaGroup(*squadId);
        int squadPlayer = *squadId & PackedNeighborSquadPlayerMask;
        unsigned int relation = player < 0 ? OwnRelation : GetPlayerRelationMask(player, squadPlayer);
        if (!(relation & RelationBits))
            continue;

        unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, 0);
        if (player >= 0 && relation == EnemyRelation)
            RefineSquadRegionClassification(&classification, squad, regionIndex, player);
        if (!(evaluation.requestedFlags & classification))
            continue;

        int evaluatingPlayer = player < 0 ? squadPlayer : player;
        if (evaluation.AccumulateGroupValue(*squadId, regionIndex, classification, evaluatingPlayer, relation))
            break;
    }
}

// A player who cannot see the region counts the enemies remembered there instead of the ones really present.
void SubstituteRememberedEnemies(GaikaEvaluation& evaluation, GaikaRegion* region, int regionIndex, int player)
{
    if (!static_cast<unsigned short>(regionIndex))
        return;
    CVXAI* ai = GetPlayerGaikaKnowledgeTable(player);
    if (!ai)
        return;
    unsigned short recordIndex = ai->GetRecordIndex(regionIndex);
    if (!recordIndex)
        return;
    LAIKA* knowledge = &ai->laikas[recordIndex];
    if (IsGaikaKnowledgeRevealed(knowledge))
        return;
    evaluation.thirdTotal -= region->EvaluateGroups(RememberedSquads, player, EnemyRelation);
    evaluation.thirdTotal += knowledge->strategyData;
}

enum
{
    AlliedRelation = 2,
    CountableSquadClassification = 4,
    MinimumArmyEvaluation = 4000,
    InitialArmyDistance = 32000
};

int PreviousPlayerIndex(unsigned int scriptPlayer)
{
    return static_cast<int>(scriptPlayer - 1u);
}

stl::deque<unsigned int>::iterator SquadBegin(const GaikaRegion& region)
{
    return region.squads ? region.squads->begin() : g_emptyUintDequeIterator;
}

stl::deque<unsigned int>::iterator SquadEnd(const GaikaRegion& region)
{
    return region.squads ? region.squads->end() : g_emptyUintDequeIterator;
}

const int ArmyDistancePlayerCount = 16;
const unsigned int EnemyArmyOwnerRelation = 4;
const int FarthestArmyDistance = 32000;
const unsigned int NegligibleArmyEvaluation = 4000;

enum
{
    SquadOwnerMask = 15,
    RelevantRegionClassifications = 6,
    RecruitmentExclusionFlags = 5,
    CandidateRejectedByBudget = -1,
    CandidateRejectedByRegion = -2,
    CandidateAlreadySent = -4,
    RecruitmentHistoryBypassSize = 21,
    SettlementFriendlyFlag = 1
};

struct RecruitmentCandidate
{
    unsigned short squadId;
    unsigned short reserveRegion;
    int score;
};

struct RecruitmentBudget
{
    int total;
    int used;
    int freeCount;
};

bool PreferRecruitmentCandidate(const RecruitmentCandidate& left, const RecruitmentCandidate& right)
{
    return left.score > right.score;
}

Logger* EnsureScriptLogger()
{
    if (!g_logger)
        g_logger = new Logger();
    return g_logger;
}

const unsigned int kSquadPlayerMask = 15;
const unsigned int kSquadIndexMask = 4095;
const unsigned int kSquadIndexShift = 4;
const unsigned int kPresenceRelationMask = 1;
const unsigned int kRefinedRelation = 4;
const unsigned int kMilitaryClassificationMask = 6;
const unsigned short kExcludedSquadFlag = 4;
const unsigned int kHospitalSquadFlags = 4;
const unsigned int kHospitalAllowedKinds = 4;
const int kMinimumHospitalFood = 300;
}

unsigned int __fastcall IsGaikaKnowledgeRevealed(GaikaKnowledgeRecord* record)
{
    if (g_editableGameSettings->fogOfWar != 0)
        return (record->flags & kGaikaRevealed) != 0;
    if (HasConfiguredExplorationOverride())
        return 1;
    return (record->flags & kGaikaExplored) != 0;
}

int Script_GAIKACount(ScriptStack& stack)
{
    const int count = g_globalAI ? static_cast<int>(g_globalAI->regionsEnd - g_globalAI->regions) : 0;
    stack.Push<int>(count);
    return 0;
}

int Script_GAIKA_ID(ScriptStack& stack)
{
    return 0;
}

int Script_GetGAIKA(ScriptStack& stack)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    stack.Push<unsigned int>(static_cast<unsigned short>(GetObjectGaika(object)));
    return 0;
}

int Script_GetGAIKA_2(ScriptStack& stack)
{
    const Point32 position = stack.Pop<Point32>();
    const unsigned int region = g_globalAI
        ? static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(position.x, position.y)) : 0;
    stack.Push<unsigned int>(region);
    return 0;
}

int Script_GetGAIKA_3(ScriptStack& stack)
{
    const int y = stack.Pop<int>();
    const int x = stack.Pop<int>();
    const unsigned int region = g_globalAI
        ? static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(x, y)) : 0;
    stack.Push<unsigned int>(region);
    return 0;
}

int Script_LAIKA(ScriptStack& stack)
{
    const unsigned short entryIndex = static_cast<unsigned short>(stack.Pop<unsigned int>());
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned int region = 0;
    if (playerIndex < kPlayerCount)
    {
        CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && entryIndex < ai->laikas.size())
        {
            region = ai->laikas[entryIndex].gaikaId;
        }
    }

    stack.Push(region);
    return 0;
}

int Script_GAIKA_Empty(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    stack.Push<bool>(!region || !region->squads);
    return 0;
}

int Script_GAIKA_Type(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    stack.Push<int>(region && region->settlement ? 1 : 0);
    return 0;
}

int Script_GAIKA_Center(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    stack.Push<Point32>(region ? region->seedPosition : Point32(0, 0));
    return 0;
}

int Script_GAIKA_GetDestPoint(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    const unsigned int regionId = stack.Pop<unsigned int>();
    Point32 result(0, 0);
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    if (!region)
    {
        stack.Push<Point32>(result);
        return 0;
    }

    result = region->seedPosition;
    CVXSettlement* settlement = region->settlement;
    if (!settlement)
    {
        stack.Push<Point32>(result);
        return 0;
    }

    const Point32 unitPosition = unit->position;
    Point32 position;
    const Point32 origin = *settlement->GetPosition(&position);
    result = origin;
    if (IsSettlementStronghold(settlement))
    {
        unsigned int bestDistance = kGateSearchDistance;
        for (auto object = settlement->areaObjectIds.begin(); object != settlement->areaObjectIds.end(); ++object)
        {
            CHandleObject* handleObject = static_cast<CHandleObject*>(ResolveHandle(*object));
            CObject* candidate = handleObject;
            if (!candidate)
            {
                continue;
            }

            CVXGate* gate = static_cast<CVXGate*>(candidate->CastTo(kGateRuntimeClassName));
            if (!gate)
            {
                continue;
            }

            const Point32 gatePosition = gate->position;
            const unsigned int distance = IntegerSquareRoot(SquaredDistance(unitPosition, gatePosition));
            if (distance < bestDistance)
            {
                result = gatePosition;
                bestDistance = distance;
            }
        }

        if (result.x != origin.x || result.y != origin.y)
        {
            Point32 destination = origin;
            OffsetPointAwayFromPoint(&destination, result.x, result.y, origin.x, origin.y, kGateApproachDistance);
            if (IsWithinWorld(destination))
            {
                result = destination;
            }
        }
    }
    else if (IsSettlementOutpost(settlement) &&
             settlement->player->playerIndex != kUnownedPlayerIndex &&
             !(settlement->player->diplomacyFlags[unit->player->playerIndex] & kDiplomacyApproachFlag))
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        if (holder->containedUnits.objectIds.size() != 0)
        {
            OffsetPointAwayFromPoint(
                &position, origin.x, origin.y,
                static_cast<int>(static_cast<unsigned int>(unitPosition.x) + static_cast<unsigned int>(origin.x)),
                static_cast<int>(static_cast<unsigned int>(unitPosition.y) + static_cast<unsigned int>(origin.y)),
                kOutpostApproachDistance);
            Point32 destination = position;
            if (!IsWithinWorld(destination))
            {
                const unsigned int dx = static_cast<unsigned int>(destination.x) - static_cast<unsigned int>(origin.x);
                const unsigned int dy = static_cast<unsigned int>(destination.y) - static_cast<unsigned int>(origin.y);
                destination.x = static_cast<int>(static_cast<unsigned int>(origin.x) - dy);
                destination.y = static_cast<int>(static_cast<unsigned int>(origin.y) + dx);
                if (!IsWithinWorld(destination))
                {
                    destination.x = static_cast<int>(static_cast<unsigned int>(origin.x) + dy);
                    destination.y = static_cast<int>(static_cast<unsigned int>(origin.y) - dx);
                }
            }
            if (IsWithinWorld(destination))
            {
                result = destination;
            }
        }
    }
    stack.Push<Point32>(result);
    return 0;
}

int Script_GAIKA_settlement(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    if (region && region->settlement)
    {
        stack.PushHandle(region->settlement->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_GAIKA_GetPriority(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short regionId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    int priority = 0;
    if (regionId && playerIndex < kPlayerCount)
    {
        CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && regionId < ai->gaikaMap.size())
        {
            const unsigned short recordIndex = ai->gaikaMap[regionId];
            if (recordIndex)
            {
                priority = ai->laikas[recordIndex].priority;
            }
        }
    }

    stack.Push(priority);
    return 0;
}

int Script_GAIKA_GetLAIKA(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short regionId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    unsigned int recordIndex = 0;
    if (playerIndex < kPlayerCount)
    {
        CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && regionId < ai->gaikaMap.size())
        {
            recordIndex = ai->gaikaMap[regionId];
        }
    }

    stack.Push(recordIndex);
    return 0;
}

int Script_GAIKA_CalcPriority(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short regionId = static_cast<unsigned short>(stack.Pop<int>());
    const int priority = CalculateGAIKAPriority(playerIndex, regionId);
    stack.Push<int>(priority);
    return 0;
}

int Script_GAIKA_SetPriority(ScriptStack& stack)
{
    const int priority = stack.Pop<int>();
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    CVXAI* ai = FindPlayerGaikaAI(gaika, playerIndex);
    if (ai)
    {
        const unsigned short recordIndex = gaika < ai->gaikaMap.size() ? ai->gaikaMap[gaika] : 0;
        ai->SetGaikaPriority(recordIndex, priority);
    }
    return 0;
}

int Script_GAIKA_Prioritized(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    stack.Push<bool>(record && (record->flags & GaikaPrioritized) != 0);
    return 0;
}

int Script_GAIKA_Explored(ScriptStack& stack)
{
    int playerIndex = stack.Pop<int>() - 1;
    unsigned short gaikaId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* laika = FindPlayerLaika(playerIndex, gaikaId);
    stack.Push<bool>(laika && laika->IsExplored());
    return 0;
}

int Script_GAIKA_Explore(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    if (record)
    {
        if (enabled)
        {
            record->flags |= GaikaExplore;
        }
        else
        {
            record->flags &= ~GaikaExplore;
        }
    }
    return 0;
}

int Script_GAIKA_CanExplore(ScriptStack& stack)
{
    int playerIndex = stack.Pop<int>() - 1;
    unsigned int gaikaId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(gaikaId) : nullptr;
    stack.Push<bool>(region && (HasExploredNeighbour(*region, playerIndex)
                                || HasTeleportToExploredRegion(gaikaId, playerIndex)));
    return 0;
}

int Script_GAIKA_Revealed(ScriptStack& stack)
{
    int playerIndex = stack.Pop<int>() - 1;
    unsigned short gaikaId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* laika = FindPlayerLaika(playerIndex, gaikaId);
    stack.Push<bool>(laika && IsGaikaKnowledgeRevealed(laika));
    return 0;
}

int Script_GAIKA_LastSeen(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    stack.Push<unsigned int>(record ? record->lastSeen : 0);
    return 0;
}

int Script_GAIKA_NoAttack(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    stack.Push<bool>(record && (record->flags & GaikaNoAttack) != 0);
    return 0;
}

int Script_GAIKA_SetNoAttack(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    if (record)
    {
        if (enabled)
        {
            record->flags |= GaikaNoAttack;
        }
        else
        {
            record->flags &= ~GaikaNoAttack;
        }
    }
    return 0;
}

int Script_GAIKA_NoRecruit(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    LAIKA* record = FindGaikaRecord(gaika, playerIndex);
    stack.Push<bool>(record && (record->flags & GaikaNoRecruit) != 0);
    return 0;
}

int Script_GAIKA_SetNoRecruit(ScriptStack& stack)
{
    const bool noRecruit = stack.Pop<unsigned char>() != 0;
    const int playerNumber = stack.Pop<int>();
    const unsigned short gaika = static_cast<unsigned short>(stack.Pop<unsigned int>());
    SetGaikaKnowledgeFlag(gaika, playerNumber, GaikaNoRecruit, noRecruit);
    return 0;
}

int Script_SetNoAttack(ScriptStack& stack)
{
    const bool noAttack = stack.Pop<unsigned char>() != 0;
    const int playerNumber = stack.Pop<int>();
    ScriptString* name = stack.PopString();
    CVXSettlement* settlement = FindSettlementByName(name->text);
    ReleaseScriptString(name);
    if (settlement)
    {
        SetGaikaKnowledgeFlag(static_cast<unsigned short>(settlement->settlementNumber + 1),
            playerNumber, GaikaNoAttack, noAttack);
    }
    return 0;
}

int Script_SetNoRecruit(ScriptStack& stack)
{
    const bool noRecruit = stack.Pop<unsigned char>() != 0;
    const int playerNumber = stack.Pop<int>();
    ScriptString* name = stack.PopString();
    CVXSettlement* settlement = FindSettlementByName(name->text);
    ReleaseScriptString(name);
    if (settlement)
    {
        SetGaikaKnowledgeFlag(static_cast<unsigned short>(settlement->settlementNumber + 1),
            playerNumber, GaikaNoRecruit, noRecruit);
    }
    return 0;
}

int Script_GAIKA_GetSquads(ScriptStack& stack)
{
    unsigned int* output = stack.PopObject<unsigned int>();
    unsigned int gaikaId = stack.Pop<unsigned int>();
    ReleaseSquadList(*output);

    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(gaikaId) : nullptr;
    if (!region || !region->squads)
    {
        *output = InvalidSquadList;
        return 0;
    }

    unsigned int listIndex = AllocateSquadList();
    ScriptSquadList* list = GetSquadList(listIndex);
    if (list)
    {
        for (unsigned int squad : *region->squads)
        {
            if (!list->squads)
                list->squads = new stl::deque<unsigned int>;
            list->squads->push_back(squad);
        }
        list->current = list->squads ? list->squads->begin() : g_emptyUintDequeIterator;
    }
    *output = listIndex;
    return 0;
}

int Script_GAIKA_GetSquads_2(ScriptStack& stack)
{
    const unsigned int selectionMask = stack.Pop<unsigned int>();
    unsigned int* output = stack.PopObject<unsigned int>();
    const unsigned int gaikaHandle = stack.Pop<unsigned int>();
    ReleaseSquadList(*output);
    GaikaRegion* gaika = g_globalAI ? g_globalAI->GetGaika(gaikaHandle) : nullptr;
    CollectGaikaSquads(gaika, output, selectionMask, -1, kDefaultSquadRelationMask,
        static_cast<unsigned short>(selectionMask));
    return 0;
}

int Script_GAIKA_GetSquads_3(ScriptStack& stack)
{
    int player = stack.Pop<int>() - 1;
    unsigned int classificationMask = stack.Pop<unsigned int>();
    unsigned int* listHandle = stack.PopObject<unsigned int>();
    unsigned int gaikaId = stack.Pop<unsigned int>();

    ReleaseSquadList(*listHandle);
    GaikaRegion* gaika = FindGaika(gaikaId);
    unsigned int newHandle = AllocateSquadList();
    *listHandle = newHandle;
    ScriptSquadList* list = GetSquadList(newHandle);
    if (!list)
    {
        return 0;
    }

    CollectOwnSquads(gaika, list->squads, classificationMask, player);
    if (!list->squads)
    {
        ReleaseSquadList(*listHandle);
        *listHandle = kInvalidEvaluatedSquadList;
        return 0;
    }
    list->current = list->squads->begin();
    return 0;
}

int Script_GAIKA_GetSquads_4(ScriptStack& stack)
{
    const unsigned int relationMask = stack.Pop<unsigned int>();
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const unsigned int selectionMask = stack.Pop<unsigned int>();
    unsigned int* output = stack.PopObject<unsigned int>();
    const unsigned int gaikaHandle = stack.Pop<unsigned int>();
    ReleaseSquadList(*output);
    GaikaRegion* gaika = g_globalAI ? g_globalAI->GetGaika(gaikaHandle) : nullptr;
    CollectGaikaSquads(gaika, output, selectionMask, playerIndex, relationMask,
        static_cast<unsigned short>(selectionMask));
    return 0;
}

int Script_GAIKA_Eval(ScriptStack& stack)
{
    unsigned int mask = stack.Pop<unsigned int>();
    unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    unsigned int total = 0;
    if (region)
    {
        int index = RegionIndex(region);
        for (auto group = GroupBegin(region->squadList); group != GroupEnd(region->squadList); ++group)
        {
            unsigned int packed = *group;
            ArmySquad* squad = GetPlayerSquad(packed & PackedSquadPlayerMask,
                (packed >> PackedSquadIndexShift) & PackedSquadIndexMask);
            unsigned int flags = EvaluateSquadAffiliationMatch(squad, index, 0);
            if (mask & flags)
            {
                packed = *group;
                squad = GetPlayerSquad(packed & PackedSquadPlayerMask,
                    (packed >> PackedSquadIndexShift) & PackedSquadIndexMask);
                total += squad->evaluation;
            }
        }
    }
    stack.Push(total);
    return 0;
}

int Script_GAIKA_Eval_2(ScriptStack& stack)
{
    int player = stack.Pop<int>();
    unsigned int mask = stack.Pop<unsigned int>();
    unsigned int regionId = stack.Pop<unsigned int>();
    unsigned int total = 0;
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    if (region)
    {
        player = static_cast<int>(static_cast<unsigned int>(player) - 1);
        int index = RegionIndex(region);
        for (auto group = GroupBegin(region->squadList); group != GroupEnd(region->squadList); ++group)
        {
            ArmySquad* squad = GetPlayerSquad(*group & PackedSquadPlayerMask,
                (*group >> PackedSquadIndexShift) & PackedSquadIndexMask);
            unsigned int relation = player < 0 ? DefaultRelation :
                GetPlayerRelationMask(player, *group & PackedSquadPlayerMask);
            if (!(relation & DefaultRelation))
                continue;
            unsigned int flags = EvaluateSquadAffiliationMatch(squad, index, 0);
            if (player >= 0 && relation == KnowledgeRelation)
                RefineSquadRegionClassification(&flags, squad, index, player);
            if (flags & mask)
            {
                squad = GetPlayerSquad(*group & PackedSquadPlayerMask,
                    (*group >> PackedSquadIndexShift) & PackedSquadIndexMask);
                total += squad->evaluation;
            }
        }
    }
    stack.Push(total);
    return 0;
}

int Script_GAIKA_Eval_3(ScriptStack& stack)
{
    unsigned int relationMask = stack.Pop<unsigned int>();
    int player = stack.Pop<int>() - 1;
    unsigned int classificationMask = stack.Pop<unsigned int>();
    unsigned int gaikaId = stack.Pop<unsigned int>();

    GaikaRegion* gaika = FindGaika(gaikaId);
    int total = 0;
    if (gaika)
    {
        total = SumSquadEvaluations(gaika->squadList, gaika->GetIndex(), player, classificationMask, relationMask);
    }

    unsigned short shortGaikaId = static_cast<unsigned short>(gaikaId);
    if ((relationMask & EnemyRelation) && (classificationMask & kRememberedSquads) && shortGaikaId &&
        player < PlayerCount)
    {
        if (LAIKA* remembered = FindRememberedGaika(g_game->players[player], shortGaikaId))
        {
            // The remembered strength replaces that of the enemies who are really there.
            total += remembered->strategyData - SumSquadEvaluations(gaika->squadList, GetGaikaIndex(gaika), player,
                kRememberedSquads, EnemyRelation);
        }
    }
    stack.Push(total);
    return 0;
}

ArmySquad* __fastcall ResolveGaikaGroup(unsigned int& packedGroupId)
{
    return LookupSquad(packedGroupId);
}

int Script_GAIKA_Eval_4(ScriptStack& stack)
{
    unsigned int* enemyTotal = stack.PopObject<unsigned int>();
    unsigned int* allyTotal = stack.PopObject<unsigned int>();
    unsigned int* ownTotal = stack.PopObject<unsigned int>();
    int player = stack.Pop<int>() - 1;
    unsigned int classificationMask = stack.Pop<unsigned int>();
    unsigned int gaikaId = stack.Pop<unsigned int>();

    GaikaRegion* gaika = FindGaika(gaikaId);
    if (!gaika)
    {
        *ownTotal = 0;
        *allyTotal = 0;
        *enemyTotal = 0;
        return 0;
    }

    GaikaEvaluation evaluation = {classificationMask, 0, 0, 0};
    int gaikaIndex = GetGaikaIndex(gaika);
    const SquadList& squads = gaika->squadList;
    for (auto current = squads ? squads->begin() : g_emptyUintDequeIterator; current != squads.GetEnd(); ++current)
    {
        ArmySquad* squad = ResolveGaikaGroup(*current);
        unsigned int relation = GetSquadRelation(player, *current);
        if (!static_cast<unsigned short>(relation))
        {
            continue;
        }
        unsigned int classification = ClassifySquad(squad, gaikaIndex, player, relation);
        if (!(classification & classificationMask))
        {
            continue;
        }
        int viewer = player < 0 ? *current & PackedSquadPlayerMask : player;
        if (evaluation.AccumulateGroupValue(*current, gaikaIndex, classification, viewer, relation))
        {
            break;
        }
    }

    unsigned short shortGaikaId = static_cast<unsigned short>(gaikaId);
    if ((classificationMask & kRememberedSquads) && shortGaikaId)
    {
        PlayerState* playerState = g_game->GetPlayerByIndex(player);
        LAIKA* remembered = playerState ? FindRememberedGaika(*playerState, shortGaikaId) : nullptr;
        if (remembered)
        {
            // The remembered strength replaces that of the enemies who are really there.
            unsigned short status = 0;
            unsigned int presentTotal = 0;
            gaika->AccumulateMatchingRegionSquadAmounts(&status, &presentTotal, kRememberedSquads, player,
                EnemyRelation, 0);
            evaluation.thirdTotal += remembered->strategyData - presentTotal;
        }
    }

    *ownTotal = evaluation.firstTotal;
    *allyTotal = evaluation.secondTotal;
    *enemyTotal = evaluation.thirdTotal;
    return 0;
}

int Script_GAIKA_EvalNeighbors(ScriptStack& stack)
{
    bool revealedOnly = stack.Pop<bool>();
    int* enemyTotal = stack.PopObject<int>();
    int* allyTotal = stack.PopObject<int>();
    int* ownTotal = stack.PopObject<int>();
    int player = stack.Pop<int>() - 1;
    unsigned int requestedFlags = stack.Pop<unsigned int>();
    GaikaRegion* region = FindGaika(stack.Pop<unsigned int>());
    if (!region)
    {
        *ownTotal = 0;
        *allyTotal = 0;
        *enemyTotal = 0;
        return 0;
    }

    GaikaEvaluation evaluation = { requestedFlags, 0, 0, 0 };
    for (unsigned short i = 0; i < region->adjacentCount; ++i)
    {
        unsigned int neighborId = region->adjacentRegions[i];
        if (revealedOnly && !IsGaikaKnowledgeRevealed(FindRegionKnowledge(player, neighborId)))
            continue;
        CVXSettlement* settlement = FindGaika(neighborId)->settlement;
        if (settlement && IsTentOrStronghold(settlement))
            continue;

        GaikaRegion* neighbor = FindGaika(neighborId);
        int neighborIndex = GetRegionIndex(neighbor);
        AccumulateSquads(evaluation, neighbor->squadList, neighborIndex, player);
        if (requestedFlags & RememberedSquads)
            SubstituteRememberedEnemies(evaluation, neighbor, neighborIndex, player);
    }

    *ownTotal = evaluation.firstTotal;
    *allyTotal = evaluation.secondTotal;
    *enemyTotal = evaluation.thirdTotal;
    return 0;
}

int Script_GAIKA_Count(ScriptStack& stack)
{
    int* enemyOutput = stack.PopObject<int>();
    int* alliedOutput = stack.PopObject<int>();
    int* ownOutput = stack.PopObject<int>();
    int player = PreviousPlayerIndex(stack.Pop<unsigned int>());
    unsigned int mask = stack.Pop<unsigned int>();
    unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    if (!region)
    {
        *ownOutput = 0;
        *alliedOutput = 0;
        *enemyOutput = 0;
        return 0;
    }

    int ownCount = 0;
    int alliedCount = 0;
    int enemyCount = 0;
    int regionIndex = g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
    for (auto squad = SquadBegin(*region); squad != SquadEnd(*region); ++squad)
    {
        unsigned int packedId = *squad;
        ArmySquad* army = GetPlayerSquad(packedId & SquadPlayerMask,
                                        (packedId >> SquadIndexShift) & SquadIndexMask);
        unsigned int relation = player < 0 ? OwnRelation : GetPlayerRelationMask(player, *squad & SquadPlayerMask);
        if (!(relation & 0xffffu))
            continue;

        unsigned int classification = EvaluateSquadAffiliationMatch(army, regionIndex, 0);
        if (player >= 0 && relation == EnemyRelation)
            RefineSquadRegionClassification(&classification, army, regionIndex, player);
        if (!(classification & mask))
            continue;

        unsigned int resolvedId = *squad;
        switch (relation)
        {
        case OwnRelation:
            ownCount += ResolveGaikaGroup(resolvedId)->units.objectIds.size();
            break;
        case AlliedRelation:
            alliedCount += ResolveGaikaGroup(resolvedId)->units.objectIds.size();
            break;
        case EnemyRelation:
            enemyCount += ResolveGaikaGroup(resolvedId)->units.objectIds.size();
            break;
        }
    }
    *ownOutput = ownCount;
    *alliedOutput = alliedCount;
    *enemyOutput = enemyCount;
    return 0;
}

int Script_GAIKA_Count_2(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    int player = PreviousPlayerIndex(stack.Pop<unsigned int>());
    unsigned int relationMask = stack.Pop<unsigned int>();
    unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    if (!region)
    {
        ReleaseScriptString(className);
        stack.Push(0u);
        return 0;
    }

    GaikaClassCounter counter;
    counter.matchingObjectCount = 0;
    CVXSCRegistry* registry = g_objectClassRegistry;
    auto found = registry->classes.find(stl::string(className->text));
    counter.classFilter = found == registry->classes.end() ? 0 : found->second;
    int regionIndex = g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
    for (auto squad = SquadBegin(*region); squad != SquadEnd(*region); ++squad)
    {
        ArmySquad* army = GetPlayerSquad(*squad & SquadPlayerMask,
                                        (*squad >> SquadIndexShift) & SquadIndexMask);
        unsigned int relation = player < 0 ? OwnRelation : GetPlayerRelationMask(player, *squad & SquadPlayerMask);
        if (!(relationMask & relation))
            continue;

        unsigned int classification = EvaluateSquadAffiliationMatch(army, regionIndex, 1);
        if (player >= 0 && relation == EnemyRelation)
            RefineSquadRegionClassification(&classification, army, regionIndex, player);
        if (!(classification & CountableSquadClassification))
            continue;

        int selectedPlayer = player >= 0 ? player : static_cast<int>(*squad & SquadPlayerMask);
        if (counter.CountMatchingGroupObjects(*squad, regionIndex, classification, selectedPlayer, relation))
            break;
    }
    ReleaseScriptString(className);
    stack.Push(counter.matchingObjectCount);
    return 0;
}

int Script_GAIKA_GetDistToPlayers(ScriptStack& stack)
{
    int* outputs[3];
    for (int index = 2; index >= 0; --index)
        outputs[index] = stack.PopObject<int>();
    unsigned int scriptPlayer = stack.Pop<unsigned int>();
    unsigned int regionId = stack.Pop<unsigned int>();
    *outputs[0] = -1;
    *outputs[1] = -1;
    *outputs[2] = -1;
    int player = PreviousPlayerIndex(scriptPlayer);
    if (!g_globalAI)
        return 0;
    GaikaRegion* origin = g_globalAI->GetGaika(regionId);
    if (!origin)
        return 0;

    World* world = g_world;
    for (int index = 0; index < world->settlements.end() - world->settlements.begin(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;
        if (IsSettlementStronghold(settlement))
        {
            Point32 position;
            Point32* target = settlement->GetPosition(&position);
            unsigned int dx = static_cast<unsigned int>(target->x) - static_cast<unsigned int>(origin->seedPosition.x);
            unsigned int dy = static_cast<unsigned int>(target->y) - static_cast<unsigned int>(origin->seedPosition.y);
            int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            unsigned int settlementRegionId = GetSettlementGaika(settlement);
            GaikaRegion* settlementRegion = g_globalAI ? g_globalAI->GetGaika(settlementRegionId) : 0;
            if (!settlementRegion || settlementRegion->sourceRegion != origin->sourceRegion)
                distance = static_cast<int>(static_cast<unsigned int>(distance) * 2u);
            unsigned int relation = GetPlayerRelationMask(player, settlement->player->playerIndex);
            int* output = 0;
            switch (relation)
            {
            case OwnRelation:
                output = outputs[0];
                break;
            case AlliedRelation:
                output = outputs[1];
                break;
            case EnemyRelation:
                output = outputs[2];
                break;
            }
            if (output && (*output == -1 || distance < *output))
                *output = distance;
        }
        world = g_world;
    }
    return 0;
}

int Script_GAIKA_GetDistToArmies(ScriptStack& stack)
{
    const int playerIndex = stack.Pop<int>() - 1;
    const unsigned int regionId = stack.Pop<unsigned int>();
    int minimumDistance = FarthestArmyDistance;
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : nullptr;
    const Point32 origin = region->seedPosition;

    for (int otherPlayer = 0; otherPlayer < ArmyDistancePlayerCount; ++otherPlayer)
    {
        if (GetPlayerRelationMask(playerIndex, otherPlayer) == EnemyArmyOwnerRelation)
            continue;

        CVXArmy* army = g_game->players[otherPlayer].army;
        for (unsigned int i = 0; i < army->squads.size(); ++i)
        {
            ArmySquad* squad = army->squads[i];
            if (static_cast<unsigned int>(squad->evaluation) <= NegligibleArmyEvaluation)
                continue;

            Point32 targetPosition;
            const Point32* target = squad->GetLeader()->GetTargetPosition(&targetPosition);
            const int dx = origin.x - target->x;
            const int dy = origin.y - target->y;
            const int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            if (distance < minimumDistance)
                minimumDistance = distance;
        }
    }

    stack.Push(minimumDistance);
    return 0;
}

int Script_GAIKA_MinNeed(ScriptStack& stack)
{
    unsigned int enemy = stack.Pop<unsigned int>();
    unsigned int ally = stack.Pop<unsigned int>();
    unsigned int own = stack.Pop<unsigned int>();
    int player = PreviousPlayerIndex(stack.Pop<unsigned int>());
    unsigned int regionId = stack.Pop<unsigned int>();
    unsigned int need = EvaluateArmyNeedScript(static_cast<unsigned short>(regionId), player, 1, own, ally, enemy);
    stack.Push(need);
    return 0;
}

int Script_GAIKA_MaxNeed(ScriptStack& stack)
{
    unsigned int enemy = stack.Pop<unsigned int>();
    unsigned int ally = stack.Pop<unsigned int>();
    unsigned int own = stack.Pop<unsigned int>();
    int player = PreviousPlayerIndex(stack.Pop<unsigned int>());
    unsigned int regionId = stack.Pop<unsigned int>();
    unsigned int need = EvaluateArmyNeedScript(static_cast<unsigned short>(regionId), player, 0, own, ally, enemy);
    stack.Push(need);
    return 0;
}

int Script_GAIKA_Recruit(ScriptStack& stack)
{
    int* available = stack.PopObject<int>();
    int maximum = stack.Pop<int>();
    int minimum = stack.Pop<int>();
    int playerId = stack.Pop<int>();
    int regionId = stack.Pop<int>();

    char path[256];
    sprintf(path, "/%s/Player%d/%s", g_game->name, playerId, "AssUnderFireGaika");
    bool underFire = g_environment->GetInt(path) == regionId;
    int playerIndex = playerId - 1;
    int recruited = 0;
    if (*available < minimum || playerIndex >= 16)
    {
        stack.Push(recruited);
        return 0;
    }

    PlayerState& player = g_game->players[playerIndex];
    if (!player.ai)
    {
        stack.Push(recruited);
        return 0;
    }
    int squadCount = static_cast<int>(player.army->squads.size());
    if (squadCount < 2)
    {
        stack.Push(recruited);
        return 0;
    }

    int regionCount = static_cast<int>(g_globalAI->regionsEnd - g_globalAI->regions);
    stl::vector<RecruitmentCandidate> candidates(squadCount);
    RecruitmentBudget initialBudget = {-1, 0, 0};
    stl::vector<RecruitmentBudget> budgets(regionCount, initialBudget);
    int shortage = 0;
    int total = 0;
    for (int index = 1; index < squadCount; ++index)
    {
        RecruitmentCandidate& candidate = candidates[index];
        candidate.squadId = static_cast<unsigned short>(index);
        candidate.reserveRegion = 0;
        candidate.score = 0;
        ArmySquad* squad = GetPlayerSquad(playerIndex, index);
        if (squad->flags & RecruitmentExclusionFlags)
            continue;
        candidate.score = EvaluateRecruitScript(playerIndex, index, regionId, &candidate.reserveRegion);
        if (candidate.score < 1)
        {
            candidate.score = 0;
            continue;
        }

        int strength = static_cast<int>(squad->evaluation);
        if (candidate.reserveRegion)
        {
            RecruitmentBudget& budget = budgets[candidate.reserveRegion];
            if (budget.total < 0)
            {
                int freeCount = 0;
                budget.total = EvaluateMaxTakeScript(playerIndex, candidate.reserveRegion, &freeCount);
                budget.freeCount = freeCount;
            }
            if (budget.total < strength)
            {
                candidate.score = 0;
                continue;
            }

            int remaining = stl::max(budget.total - budget.used, 0);
            if (remaining < strength)
                shortage += strength - remaining;
            budget.used += strength;
        }
        total += strength;
    }
    total = stl::max(total - shortage, 0);
    bool proceed = total >= minimum;
    if (proceed)
    {
        stl::sort(candidates.begin() + 1, candidates.end(), PreferRecruitmentCandidate);
        if (shortage > 0)
        {
            total = 0;
            for (int index = 0; index < regionCount; ++index)
                budgets[index].used = 0;
            for (int index = 1; index < squadCount; ++index)
            {
                RecruitmentCandidate& candidate = candidates[index];
                if (candidate.score <= 0)
                    break;
                int strength = static_cast<int>(GetPlayerSquad(playerIndex, candidate.squadId)->evaluation);
                if (candidate.reserveRegion)
                {
                    RecruitmentBudget& budget = budgets[candidate.reserveRegion];
                    if (budget.used + strength > budget.total)
                    {
                        candidate.score = CandidateRejectedByBudget;
                        continue;
                    }
                    if (budget.used + strength <= budget.freeCount)
                        candidate.reserveRegion = 0;
                    budget.used += strength;
                }
                total += strength;
            }
            proceed = total >= minimum;
        }
    }

    if (proceed && !underFire && g_globalAI->maikaHistory.size() != RecruitmentHistoryBypassSize)
    {
        stl::vector<int> permittedRegions(regionCount, -1);
        int excluded = 0;
        for (int index = 1; index < squadCount; ++index)
        {
            RecruitmentCandidate& candidate = candidates[index];
            if (candidate.score == 0)
                break;
            if (candidate.score < 0)
                continue;
            ArmySquad* squad = GetPlayerSquad(playerIndex, candidate.squadId);
            if (!squad || !squad->gaikaIn || squad->gaikaIn == static_cast<unsigned short>(regionId))
                continue;
            int& permitted = permittedRegions[squad->gaikaIn];
            if (permitted < 0)
                permitted = FindEligibleRecruitmentCandidate(playerIndex, squad->gaikaIn, regionId) == 0;
            if (!permitted)
            {
                excluded += static_cast<int>(squad->evaluation);
                candidate.score = CandidateRejectedByRegion;
            }
        }
        proceed = total - excluded >= minimum;
    }

    if (proceed)
    {
        for (int index = 1; index < squadCount; ++index)
        {
            RecruitmentCandidate& candidate = candidates[index];
            if (candidate.score == 0)
                break;
            if (candidate.score >= 0 && candidate.reserveRegion == 0 &&
                ExecuteSendSquadScript(playerIndex, candidate.squadId, regionId))
            {
                recruited += static_cast<int>(GetPlayerSquad(playerIndex, candidate.squadId)->evaluation);
                candidate.score = CandidateAlreadySent;
                if (recruited >= maximum)
                    break;
            }
        }

        for (int index = 1; index < squadCount && recruited < minimum; ++index)
        {
            RecruitmentCandidate& candidate = candidates[index];
            if (candidate.score == 0)
                break;
            if (candidate.score >= 0 && ExecuteSendSquadScript(playerIndex, candidate.squadId, regionId))
                recruited += static_cast<int>(GetPlayerSquad(playerIndex, candidate.squadId)->evaluation);
        }
        *available = stl::max(*available - recruited, 0);
    }
    stack.Push(recruited);
    return 0;
}

int Script_GAIKA_GetStrat(ScriptStack& stack)
{
    unsigned int playerId = stack.Pop<unsigned int>();
    unsigned int region = stack.Pop<unsigned int>();
    unsigned int strategy = EvaluateGAIKAStrategyScript(region, playerId - 1);
    stack.Push(strategy & 0xffffu);
    return 0;
}

int Script_GAIKA_StratRunning(ScriptStack& stack)
{
    const unsigned int playerIndex = stack.Pop<unsigned int>() - 1;
    const unsigned int regionId = stack.Pop<unsigned int>();
    CVXAI* playerAI = static_cast<CVXAI*>(static_cast<void*>(g_game->players[playerIndex].ai));
    const unsigned int strategy = playerAI ? playerAI->GetGaikaStrategy(regionId) : 0;
    stack.Push<unsigned int>(static_cast<unsigned short>(strategy));
    return 0;
}

int Script_GAIKA_RunStrat(ScriptStack& stack)
{
    unsigned int strategy = stack.Pop<unsigned int>();
    unsigned int playerId = stack.Pop<unsigned int>();
    unsigned int region = stack.Pop<unsigned int>();
    CVXAI* ai = static_cast<CVXAI*>(static_cast<void*>(g_game->players[playerId - 1].ai));
    ai->RunGaikaStrategy(static_cast<unsigned short>(region), strategy);
    return 0;
}

int Script_GAIKA_AllEnemiesInHolder(ScriptStack& stack)
{
    int playerIndex = stack.Pop<int>() - 1;
    unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    if (!region->settlement ||
        (region->settlement->player->diplomacyFlags[g_game->players[playerIndex].playerIndex] &
            SettlementFriendlyFlag))
    {
        stack.Push(false);
        return 0;
    }

    int regionIndex = g_globalAI ? static_cast<int>(region - g_globalAI->regions) : 0;
    bool foundOutside = false;
    if (region->squads)
    {
        for (auto iterator = region->squads->begin(); iterator != region->squads->end(); ++iterator)
        {
            unsigned int identifier = *iterator;
            ArmySquad* squad = GetPlayerSquad(identifier & SquadOwnerMask,
                (identifier >> SquadIndexShift) & SquadIndexMask);
            unsigned int relation = playerIndex < 0
                ? SettlementFriendlyFlag
                : GetPlayerRelationMask(playerIndex, *iterator & SquadOwnerMask);
            if (!(relation & EnemyRelation))
                continue;

            unsigned int classification = EvaluateSquadAffiliationMatch(squad, regionIndex, 0);
            if (playerIndex >= 0 && relation == EnemyRelation)
                RefineSquadRegionClassification(&classification, squad, regionIndex, playerIndex);
            if (!(classification & RelevantRegionClassifications))
                continue;

            identifier = *iterator;
            unsigned int owner = identifier & SquadOwnerMask;
            unsigned int squadIndex = (identifier >> SquadIndexShift) & SquadIndexMask;
            ArmySquad* candidate = GetPlayerSquad(owner, squadIndex);
            if (!candidate->units.objectIds.empty())
            {
                candidate = GetPlayerSquad(owner, squadIndex);
                if (candidate->GetLeader()->holderId == InvalidHolderId)
                    foundOutside = true;
            }
        }
    }
    stack.Push(!foundOutside);
    return 0;
}

int Script_SetMAIKA(ScriptStack& stack)
{
    int maika = stack.Pop<int>();
    int destination = stack.Pop<int>();
    int source = stack.Pop<int>();
    if (g_globalAI && source && maika && destination &&
        source != maika && source != destination && maika != destination)
    {
        g_globalAI->RecordMaika(source, destination, maika);
    }
    return 0;
}

int Script_DumpMAIKA(ScriptStack& stack)
{
    int maika = stack.Pop<int>();
    int destination = stack.Pop<int>();
    int source = stack.Pop<int>();
    g_maikaDumpCount = 0;
    g_maikaDumpDestinationFilter = static_cast<unsigned short>(destination);
    if (EnsureScriptLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureScriptLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureScriptLogger(), "MAIKA(%d,%d,%d):", source, destination, maika);
    }
    for (auto iterator = g_globalAI->maikaHistory.begin(); iterator != g_globalAI->maikaHistory.end(); ++iterator)
    {
        if ((static_cast<unsigned short>(source) == 0 || static_cast<unsigned short>(source) == iterator->source) &&
            (static_cast<unsigned short>(maika) == 0 || static_cast<unsigned short>(maika) == iterator->destination))
        {
            unsigned short entryDestination = iterator->maika;
            unsigned short entryMaika = iterator->destination;
            unsigned short entrySource = iterator->source;
            if (g_maikaDumpDestinationFilter == 0 || entryDestination == g_maikaDumpDestinationFilter)
            {
                if (GetLogger()->reportInvalidThread)
                {
                    LogFormatted(GetLogger(), "\r\n ");
                    LogFormattedWithContinuationPrefix(GetLogger(), "  %d -> %d -> %d",
                        static_cast<int>(entrySource), static_cast<int>(entryDestination), static_cast<int>(entryMaika));
                }
                ++g_maikaDumpCount;
            }
        }
    }
    if (EnsureScriptLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureScriptLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureScriptLogger(), "Count: %d", g_maikaDumpCount);
    }
    return 0;
}

int Script_GetGaikaCenter(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI->GetGaika(regionId);
    stack.Push(region->seedPosition);
    return 0;
}

int Script_GAIKA_MilitaryPresence(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1);
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    const int regionIndex = g_globalAI ? static_cast<int>(stl::distance(g_globalAI->regions, region)) : 0;
    bool found = false;
    if (region->squads)
    {
        for (unsigned int squadHandle : *region->squads)
        {
            const unsigned int owner = squadHandle & kSquadPlayerMask;
            const unsigned int squadIndex = (squadHandle >> kSquadIndexShift) & kSquadIndexMask;
            ArmySquad* squad = GetPlayerSquad(owner, squadIndex);
            const unsigned int relation = playerIndex < 0 ? kPresenceRelationMask :
                GetPlayerRelationMask(playerIndex, owner);
            if (!(relation & kPresenceRelationMask))
                continue;

            unsigned int classification = EvaluateSquadAffiliationMatch(squad, static_cast<short>(regionIndex), 0);
            if (playerIndex >= 0 && relation == kRefinedRelation)
                RefineSquadRegionClassification(&classification, squad,
                    static_cast<unsigned short>(regionIndex), playerIndex);
            if (!(classification & kMilitaryClassificationMask))
                continue;

            ArmySquad* candidate = GetPlayerSquad(owner, squadIndex);
            if (!(candidate->flags & kExcludedSquadFlag))
            {
                found = true;
                break;
            }
        }
    }
    stack.Push(found);
    return 0;
}

int Script_NearestHospital(ScriptStack& stack)
{
    const unsigned short squadHandle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    const unsigned int playerIndex = squadHandle & kSquadPlayerMask;
    const unsigned int squadIndex = squadHandle >> kSquadIndexShift;
    if (!GetPlayerSquad(playerIndex, squadIndex)->GetLeader())
    {
        stack.Push(0u);
        return 0;
    }

    CVXUnit* leader = GetPlayerSquad(playerIndex, squadIndex)->GetLeader();
    Point32 position;
    Point32* leaderPosition = leader->GetTargetPosition(&position);
    Point16 squadPosition;
    squadPosition.x = static_cast<short>(leaderPosition->x);
    squadPosition.y = static_cast<short>(leaderPosition->y);
    const int squadEvaluation = static_cast<int>(GetPlayerSquad(playerIndex, squadIndex)->evaluation);
    unsigned int bestRegion = 0;
    int bestScore = 0;

    for (unsigned int index = 1; (index & 0xffff) <
        static_cast<unsigned int>(stl::distance(g_globalAI->regions, g_globalAI->regionsEnd)); ++index)
    {
        if (!g_globalAI)
            continue;
        GaikaRegion* region = g_globalAI->GetGaika(index);
        if (!region || !region->settlement || region->settlement->player->playerIndex != playerIndex)
            continue;

        CVXSettlement* settlement = region->settlement;
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        if (!holder || holder->units >= holder->maxunits)
            continue;

        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (!warehouse || warehouse->cur_food < kMinimumHospitalFood)
            continue;

        unsigned short amounts[4];
        unsigned int total = 0;
        region->AccumulateMatchingRegionSquadAmounts(amounts, &total, kHospitalSquadFlags,
            playerIndex, kHospitalAllowedKinds, 0);
        const int regionalEvaluation = static_cast<int>(total);
        if (regionalEvaluation > static_cast<int>(static_cast<unsigned int>(squadEvaluation) * 3) / 4)
            continue;

        Point32 settlementPosition;
        Point32* hospitalPosition = settlement->GetPosition(&settlementPosition);
        Point16 target;
        target.x = static_cast<short>(hospitalPosition->x);
        target.y = static_cast<short>(hospitalPosition->y);
        int distance = static_cast<int>(squadPosition.DistanceTo(target));
        if (IsSettlementVillage(settlement))
            distance = static_cast<int>(static_cast<unsigned int>(distance) * 3) / 2;
        if (regionalEvaluation > squadEvaluation / 2)
            distance = static_cast<int>(static_cast<unsigned int>(distance) * 2);

        ArmySquad* squad = GetPlayerSquad(playerIndex, squadIndex);
        const unsigned int targetId = region->sourceRegion;
        const unsigned int route = ReadGaikaRegionCodeById(squad->gaikaIn);
        const int weight = FindFilteredGraphPathWithoutOutput(route, targetId, playerIndex,
            kEmptyTextLiteral, -1, -1);
        if (!weight)
            continue;

        const int score = static_cast<int>(static_cast<unsigned int>(weight) *
            static_cast<unsigned int>(distance));
        if (static_cast<unsigned short>(bestRegion) == 0 || score < bestScore)
        {
            bestRegion = index;
            bestScore = score;
        }
    }
    stack.Push(bestRegion & 0xffff);
    return 0;
}

int Script_GAIKA_Neighbors(ScriptStack& stack)
{
    const unsigned int regionId = stack.Pop<unsigned int>();
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionId) : 0;
    stack.Push(region ? static_cast<int>(region->adjacentCount) : 0);
    return 0;
}

int Script_GAIKA_Neighbor(ScriptStack& stack)
{
    const int index = stack.Pop<int>();
    const unsigned int regionId = stack.Pop<unsigned int>();
    if (g_globalAI)
    {
        GaikaRegion* region = g_globalAI->GetGaika(regionId);
        if (region && index >= 0 && index <= region->adjacentCount)
        {
            stack.Push(static_cast<unsigned int>(region->adjacentRegions[index]));
            return 0;
        }
    }
    stack.Push(0u);
    return 0;
}
