#include "game/AISpatialEvaluation.h"

#include "base/Object.h"
#include "game/AI.h"
#include "game/PlayerState.h"
#include "game/Sacrifice.h"
#include "game/Unit.h"
#include "world/MapObject.h"

namespace
{
constexpr unsigned int kUnitObjectFlag = 0x00400000u;
constexpr unsigned int kAvailabilityExclusionFlag = 0x10000000u;
constexpr unsigned int kUnitStrengthMask = 0xffffu;

enum PlayerRelation
{
    OwnedRelation = 1,
    AlliedRelation = 2,
    EnemyRelation = 4
};

enum
{
    SamePlayer = 1,
    AlliedPlayer = 2,
    EnemyPlayer = 4
};
}

bool AreaEvaluationVisitor::AccumulateObjectEvaluation(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & kUnitObjectFlag))
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object);
    switch (GetPlayerRelationMask(playerIndex, unit->player->playerIndex))
    {
    case OwnedRelation:
        ownEvaluation += static_cast<unsigned int>(CalculateUnitStrength(unit)) & kUnitStrengthMask;
        break;
    case AlliedRelation:
        allyEvaluation += static_cast<unsigned int>(CalculateUnitStrength(unit)) & kUnitStrengthMask;
        break;
    case EnemyRelation:
        enemyEvaluation += static_cast<unsigned int>(CalculateUnitStrength(unit)) & kUnitStrengthMask;
        break;
    }
    return true;
}

bool AreaUnitRelationCounter::VisitObject(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & kUnitObjectFlag))
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object);
    switch (GetPlayerRelationMask(playerId, unit->player->playerIndex))
    {
    case OwnedRelation:
        ++ownedUnitCount;
        break;
    case AlliedRelation:
        ++alliedUnitCount;
        break;
    case EnemyRelation:
        ++enemyUnitCount;
        break;
    }
    return true;
}

bool ProtectionPositionVisitor::VisitObject(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & kUnitObjectFlag))
    {
        if (ownedSacrifice)
        {
            return true;
        }

        CObject* candidate = object;
        ownedSacrifice = candidate
            ? static_cast<CVXSacrifice*>(candidate->CastTo(g_cvxSacrificeClassName))
            : nullptr;
        if (ownedSacrifice && ownedSacrifice->player->playerIndex != playerId)
        {
            ownedSacrifice = nullptr;
        }
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object);
    switch (GetPlayerRelationMask(playerId, unit->player->playerIndex))
    {
    case SamePlayer:
        ++secondCount;
        sacrificeCandidate = unit->GetUnitFlags(kAvailabilityExclusionFlag) == 0;
        break;
    case AlliedPlayer:
        ++thirdCount;
        sacrificeCandidate += unit->GetUnitFlags(kAvailabilityExclusionFlag) == 0;
        break;
    case EnemyPlayer:
        ++enemyUnitCount;
        break;
    }
    return true;
}
