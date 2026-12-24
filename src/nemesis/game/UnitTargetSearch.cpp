#include "game/UnitTargetSearch.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
constexpr unsigned int kEnemySelectionExcludedFlag = 0x08000000u;
constexpr unsigned int kUnitObjectFlag = 0x00400000u;
constexpr unsigned int kTrainingTargetFlag = 0x10000000u;
constexpr unsigned int kTrainingDistancePenaltyFlag = 0x01000000u;
constexpr unsigned int kAdditionalTrainingPenaltyFlag = 0x00020000u;
constexpr unsigned int kExcludedPlayerIndex = 14u;
constexpr unsigned int kPenaltyDecayInterval = 1024u;
constexpr unsigned int kSelectionPenaltyWeight = 40u;
constexpr unsigned int kMinimumRangePenalty = 40u;
constexpr unsigned int kAdditionalTrainingPenalty = 80u;
constexpr unsigned int kTrainingDistancePenalty = 100u;
constexpr int kImmediateSelectionScore = 50;
constexpr unsigned int kInRangeScoreReduction = 100u;

constexpr unsigned int UnitObjectFlag = 0x400000;
constexpr unsigned int TargetScorePenaltyFlag = 0x20000;
constexpr unsigned short InvalidObjectHandle = 0xffff;
constexpr unsigned short SquadSharedSightFlag = 2;
constexpr unsigned int PenaltyDecayInterval = 1024;
constexpr int PenaltyDecayShift = 10;
constexpr int MaximumTargetSelectionPenalty = 6;
constexpr int TargetSelectionPenaltyScore = 40;
constexpr int FlaggedTargetScorePenalty = 80;
constexpr int PreferenceMismatchPenalty = 200;
constexpr int PreferredTargetScoreBonus = 100;
constexpr int ImmediateSelectionScore = 50;
constexpr int MaximumSearchScore = 0x7fffffff;
constexpr int AttackPointCapacity = 64;
constexpr int AttackerPointKind = 3;
constexpr int TargetPointKind = 4;

void DecayTargetSelectionPenalty(CVXUnit* unit)
{
    unsigned int elapsed = unit->threadManager->currentTime - unit->targetSelectionPenaltyUpdateTime;
    if (elapsed > PenaltyDecayInterval)
    {
        int remaining = static_cast<int>(static_cast<unsigned int>(unit->targetSelectionPenalty)
            - (elapsed >> PenaltyDecayShift));
        unit->targetSelectionPenalty = remaining < 0 ? 0 : remaining;
        unit->targetSelectionPenaltyUpdateTime += elapsed;
    }
}

void IncrementTargetSelectionPenalty(CVXUnit* unit)
{
    DecayTargetSelectionPenalty(unit);
    int penalty = static_cast<int>(static_cast<unsigned int>(unit->targetSelectionPenalty) + 1);
    unit->targetSelectionPenalty = stl::max(0, stl::min(penalty, MaximumTargetSelectionPenalty));
}

EntityResource* AttackPointResource(CVXMapObj* object)
{
    return reinterpret_cast<EntityResource*>(object->GetDefinitionData());
}

ScriptClassDefinition* ScriptDefinitionOf(CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

int AttackPointDistance(const Point32& first, const Point32& second)
{
    unsigned int dx = static_cast<unsigned int>(second.x) - static_cast<unsigned int>(first.x);
    unsigned int dy = static_cast<unsigned int>(second.y) - static_cast<unsigned int>(first.y);
    return static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
}

void ConvertAttackPoints(CVXMapObj* object, Point32* points, int count)
{
    int x = object->position.x;
    int y = object->position.y;
    for (int index = 0; index < count; ++index)
    {
        Point32 projectedOrigin;
        Point32 adjusted;
        Point32 worldPoint;
        points[index].Add(&adjusted, ProjectWorldPosition(&projectedOrigin, x, y));
        adjusted.ClampToRect(&g_mapView->projectedMapBounds);
        points[index] = *UnprojectTerrainPoint(&worldPoint, adjusted.x, adjusted.y);
    }
}

constexpr unsigned int PlayerMaskBits = 0xffff;
constexpr unsigned int VisibilityRestrictedObject = 0x200000;
constexpr unsigned int UnitObject = 0x400000;
constexpr unsigned int BuildingObject = 0x800000;
constexpr unsigned int UntargetableObject = 0x4000000;
constexpr int RangedAttackersOnly = 0x400000;

enum AttackMode
{
    PrimaryProjectileAttack,
    SecondaryProjectileAttack,
    DirectAttack
};

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}
}

bool EnemyUnitSearchContext::SelectEnemyUnit(CVXMapObj* candidate)
{
    if (candidate == source)
    {
        return true;
    }

    CObject* object = candidate;
    if (!object)
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
    if (!unit || unit->IsDead() || (unit->dwFlags & kEnemySelectionExcludedFlag) ||
        unit->player == source->player || unit->player->playerIndex == kExcludedPlayerIndex ||
        unit->definition->IsDerivedFromName("Animal"))
    {
        return true;
    }

    selectedUnit = unit;
    return false;
}

void FindClosestAttackPoints(CVXMapObj* attacker, CVXMapObj* target, Point32* attackerPoint, Point32* targetPoint)
{
    Point32 attackerPoints[AttackPointCapacity];
    Point32 targetPoints[AttackPointCapacity];
    int attackerCount = 0;
    int targetCount = 0;
    if (attacker && attacker->GetDefinitionData())
    {
        attackerCount = AttackPointResource(attacker)->GetPointsByKind(
            AttackerPointKind, attackerPoints, AttackPointCapacity);
    }
    if (target && target->GetDefinitionData())
    {
        targetCount = AttackPointResource(target)->GetPointsByKind(
            TargetPointKind, targetPoints, AttackPointCapacity);
    }
    if (attackerCount == 0)
    {
        attackerPoints[0] = attacker->position;
        attackerCount = 1;
    }
    else
    {
        ConvertAttackPoints(attacker, attackerPoints, attackerCount);
    }
    if (targetCount == 0)
    {
        targetPoints[0] = target->position;
        targetCount = 1;
    }
    else
    {
        ConvertAttackPoints(target, targetPoints, targetCount);
    }
    int bestDistance = AttackPointDistance(attackerPoints[0], targetPoints[0]);
    *attackerPoint = attackerPoints[0];
    *targetPoint = targetPoints[0];
    for (int attackerIndex = 0; attackerIndex < attackerCount; ++attackerIndex)
    {
        for (int targetIndex = 0; targetIndex < targetCount; ++targetIndex)
        {
            int distance = AttackPointDistance(attackerPoints[attackerIndex], targetPoints[targetIndex]);
            if (distance < bestDistance)
            {
                bestDistance = distance;
                *attackerPoint = attackerPoints[attackerIndex];
                *targetPoint = targetPoints[targetIndex];
            }
        }
    }
}

unsigned int CanAttackEveryoneTarget(CVXScriptObj* source, CVXScriptObj* target)
{
    if (IsNullOrDead(source) || IsNullOrDead(target))
        return 0;

    CObject* targetObject = target;
    if ((target->dwFlags & VisibilityRestrictedObject) &&
        !(source->player->visibilityMask & target->dwFlags & PlayerMaskBits))
        return 0;

    const CVXUnit* targetUnit = static_cast<CVXUnit*>(CastObject(targetObject, g_unitClassName));
    if (targetUnit && (targetUnit->unitFlags & RangedAttackersOnly) &&
        !source->GetSelectionClass()->IsDerivedFromName("Ranged"))
        return 0;

    if (!source->definition->usesWaterApproach && target->definition->usesWaterApproach &&
        !source->GetSelectionClass()->IsDerivedFromName("Ranged"))
        return 0;

    if ((source->dwFlags & UntargetableObject) || (target->dwFlags & UntargetableObject))
        return 0;

    if (target->dwFlags & BuildingObject)
    {
        if (target->GetSelectionClass()->IsDerivedFromName("FakeTower"))
            return 0;

        const CVXBuilding* building = static_cast<CVXBuilding*>(target);
        const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (!settlement->canbeattacked)
            return 0;
    }

    switch (source->definition->attackMode)
    {
    case PrimaryProjectileAttack:
    case SecondaryProjectileAttack:
        if (source->definition->projectileAnimationName == "**Invalid**")
            return (target->dwFlags & UnitObject) || CastObject(targetObject, g_cvxCatapultClassName);
        return target->dwFlags & (UnitObject | BuildingObject);

    case DirectAttack:
        return target->dwFlags & (UnitObject | BuildingObject);

    default:
        return 0;
    }
}

bool TrainingTargetSearch::VisitCandidate(CVXScriptObj* candidate)
{
    if (source->IsEnemy(candidate) && candidate->maxattack != 0)
    {
        selectedTarget = candidate;
        hasSelectedTarget = 1;
        return false;
    }

    if (!candidate || !(candidate->dwFlags & kUnitObjectFlag))
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(candidate);
    if (unit == source || !(unit->dwFlags & kTrainingTargetFlag))
    {
        return true;
    }

    int distance = source->GetSeparationDistance(unit);
    unsigned int elapsed = static_cast<unsigned int>(unit->threadManager->currentTime) -
                           static_cast<unsigned int>(unit->targetSelectionPenaltyUpdateTime);
    if (elapsed > kPenaltyDecayInterval)
    {
        unsigned int remaining = static_cast<unsigned int>(unit->targetSelectionPenalty) -
                                 elapsed / kPenaltyDecayInterval;
        unit->targetSelectionPenalty = static_cast<int>(remaining) < 0 ? 0 : static_cast<int>(remaining);
        unit->targetSelectionPenaltyUpdateTime = static_cast<int>(
            static_cast<unsigned int>(unit->targetSelectionPenaltyUpdateTime) + elapsed);
    }

    unsigned int score = static_cast<unsigned int>(distance) +
                         ((unit->dwFlags & kTrainingDistancePenaltyFlag) ? kTrainingDistancePenalty : 0u) +
                         static_cast<unsigned int>(unit->targetSelectionPenalty) * kSelectionPenaltyWeight;
    if (distance < source->minrange)
    {
        score += kMinimumRangePenalty;
    }
    if (unit->dwFlags & kAdditionalTrainingPenaltyFlag)
    {
        score += kAdditionalTrainingPenalty;
    }

    if (distance <= source->range)
    {
        if (static_cast<int>(score) < kImmediateSelectionScore)
        {
            selectedTarget = unit;
            hasSelectedTarget = 1;
            bestScore = static_cast<int>(score);
            return false;
        }
        score -= kInRangeScoreReduction;
    }

    if (!selectedTarget || !hasSelectedTarget || static_cast<int>(score) <= bestScore)
    {
        selectedTarget = unit;
        hasSelectedTarget = 1;
        bestScore = static_cast<int>(score);
    }
    return true;
}

BestTargetSearchContext::BestTargetSearchContext(
    CVXUnit* owner, unsigned int selectionOption, stl::string preference)
{
    queryMasks.Initialize(owner->player->playerIndex, owner->player->enemyMask);
    filterByLimits = selectionOption;
    source = owner;
    sourcePosition = owner->position;
    bestTarget = nullptr;
    distanceScoreLimit = MaximumSearchScore;
    bestScore = MaximumSearchScore;
    hasUnitTarget = false;
    secondaryScore = 0;
    preferredTargetType = preference;
}

bool BestTargetSearchContext::ConsiderUnit(CVXUnit* candidate)
{
    if (!source->CanAttackTarget(candidate))
    {
        return true;
    }
    if (candidate->holderId != InvalidObjectHandle)
    {
        return true;
    }
    if (candidate->IsDead())
    {
        return true;
    }
    if (candidate->definition->targetEligibility < 0)
    {
        return true;
    }
    CVXUnit* owner = source;
    CVXMapObj* related = static_cast<CVXMapObj*>(ResolveHandle(owner->attachedHeroId));
    int distance;
    if (related)
    {
        int relatedDistance = related->GetSeparationDistance(candidate);
        int ownerDistance = owner->GetSeparationDistance(candidate);
        distance = static_cast<int>(
            static_cast<unsigned int>(relatedDistance) + static_cast<unsigned int>(ownerDistance)) / 2;
    }
    else
    {
        distance = owner->GetSeparationDistance(candidate);
    }
    DecayTargetSelectionPenalty(candidate);
    ScriptClassDefinition* definition = ScriptDefinitionOf(candidate);
    int score = static_cast<int>(static_cast<unsigned int>(definition->targetEligibility)
        + static_cast<unsigned int>(candidate->targetSelectionPenalty) * TargetSelectionPenaltyScore
        + static_cast<unsigned int>(distance));
    if (distance < owner->minrange)
    {
        score = static_cast<int>(static_cast<unsigned int>(score) + TargetSelectionPenaltyScore);
    }
    if (candidate->dwFlags & TargetScorePenaltyFlag)
    {
        score = static_cast<int>(static_cast<unsigned int>(score) + FlaggedTargetScorePenalty);
    }
    bool withinRange = distance <= owner->range;
    bool preferenceMismatch = false;
    if (!preferredTargetType.empty())
    {
        stl::string candidateType = definition->className;
        preferenceMismatch = preferredTargetType != candidateType;
        if (preferenceMismatch)
        {
            score = static_cast<int>(static_cast<unsigned int>(score) + PreferenceMismatchPenalty);
        }
    }
    if (!preferenceMismatch && withinRange)
    {
        if (score < ImmediateSelectionScore)
        {
            bestTarget = candidate;
            hasUnitTarget = true;
            bestScore = score;
            return false;
        }
        score = static_cast<int>(static_cast<unsigned int>(score) - PreferredTargetScoreBonus);
    }
    if (!bestTarget || !hasUnitTarget || score <= bestScore)
    {
        bestTarget = candidate;
        hasUnitTarget = true;
        bestScore = score;
    }
    return true;
}

bool BestTargetSearchContext::ConsiderTarget(CVXMapObj* candidate)
{
    if (filterByLimits)
    {
        CObject* candidateObject = candidate;
        if (candidateObject)
        {
            CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(candidateObject->CastTo(g_scriptObjClassName));
            if (scriptObject)
            {
                int distance = source->GetSeparationDistance(scriptObject);
                if (distance > source->range || distance < source->minrange)
                {
                    return true;
                }
            }
        }
    }
    if (candidate && (candidate->dwFlags & UnitObjectFlag))
    {
        return ConsiderUnit(static_cast<CVXUnit*>(candidate));
    }
    if (!hasUnitTarget)
    {
        CObject* candidateObject = candidate;
        if (candidateObject)
        {
            CVXCatapult* catapult = static_cast<CVXCatapult*>(candidateObject->CastTo(g_cvxCatapultClassName));
            if (catapult && source->CanAttackTarget(catapult))
            {
                int distance = source->GetSeparationDistance(catapult);
                if (!hasUnitTarget && (!bestTarget || distance <= bestScore))
                {
                    bestTarget = catapult;
                    bestScore = distance;
                }
            }
        }
    }
    return true;
}

CVXMapObj* FindBestTargetInSquadSight(CVXUnit* unit, stl::string preferredTargetType)
{
    if (unit->squadId != 0
        && (unit->holderId == InvalidObjectHandle || (GetUnitSquad(unit)->flags & SquadSharedSightFlag)))
    {
        BestTargetSearchContext search(unit, 0, preferredTargetType);
        ArmySquad* squad = GetUnitSquad(unit);
        for (auto enemy = squad->enemies.objectIds.begin(); enemy != squad->enemies.objectIds.end(); ++enemy)
        {
            search.ConsiderTarget(static_cast<CVXMapObj*>(ResolveHandle(*enemy)));
        }
        CVXMapObj* target = search.bestTarget;
        if (target && (target->dwFlags & UnitObjectFlag))
        {
            IncrementTargetSelectionPenalty(static_cast<CVXUnit*>(target));
        }
        return target;
    }
    if (unit->holderId != InvalidObjectHandle)
    {
        return nullptr;
    }
    CVXUnit* center = static_cast<CVXUnit*>(ResolveHandle(unit->attachedHeroId));
    if (!center)
    {
        center = unit;
    }
    BestTargetSearchContext search(unit, 0, preferredTargetType);
    Circle circle;
    circle.center.x = center->position.x;
    circle.center.y = center->position.y;
    circle.radius = center->sight;
    circle.radiusSquared = static_cast<unsigned int>(center->sight) * static_cast<unsigned int>(center->sight);
    g_world->EnumerateBestTargetCandidatesInCircle(&circle, &search);
    CVXMapObj* target = search.bestTarget;
    if (!target)
    {
        return nullptr;
    }
    CObject* targetObject = target;
    if (targetObject && targetObject->CastTo(g_unitClassName))
    {
        CVXUnit* targetUnit = target->dwFlags & UnitObjectFlag ? static_cast<CVXUnit*>(target) : nullptr;
        targetUnit->AdjustDanger(1);
    }
    return target;
}

bool EnemySightSearchContext::Visit(CVXMapObj* object)
{
    CVXUnit* unit = object && (object->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(object) : nullptr;
    if (!IsNullOrDead(unit) && unit->maxattack > 1 && source->CanAttackTarget(unit))
    {
        foundEnemy = true;
        return false;
    }
    return true;
}

BestTargetSearchOwner::~BestTargetSearchOwner()
{
    delete search;
}
