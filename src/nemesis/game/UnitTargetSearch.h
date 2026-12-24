#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "game/Unit.h"
#include "world/MapObject.h"
#include "world/World.h"

class BestTargetSearchContext;
class CVXMapObj;
class CVXScriptObj;
class CVXUnit;
struct ObjectPlayerQueryMasks;
class Point32;

#pragma pack(push, 2)
// Spatial target selector retaining source, best candidate, score, preference string, and distance filtering.
class BestTargetSearchContext
{
public:
    BestTargetSearchContext(CVXUnit* owner, unsigned int selectionOption, stl::string preference);
    bool ConsiderUnit(CVXUnit* candidate);
    bool ConsiderTarget(CVXMapObj* candidate);
    ~BestTargetSearchContext() {}

    ObjectPlayerQueryMasks queryMasks;
    Point32 sourcePosition;
    CVXUnit* source;
    CVXMapObj* bestTarget;
    int distanceScoreLimit;
    int secondaryScore;
    int bestScore;
    int hasUnitTarget;
    stl::string preferredTargetType;
    int filterByLimits;
};

// Provisional owning wrapper for a BestTargetSearchContext pointer.
class BestTargetSearchOwner
{
public:
    ~BestTargetSearchOwner();

    BestTargetSearchContext* search;
};

// Packed spatial search context containing filtering state, enemy-found flag, and source unit.
class EnemySightSearchContext
{
public:
    bool Visit(CVXMapObj* object);

    ObjectPlayerQueryMasks masks;
    bool foundEnemy;
    CVXUnit* source;
};

// Spatial unit-selection context containing masks, source object, and selected unit.
class EnemyUnitSearchContext
{
public:
    bool SelectEnemyUnit(CVXMapObj* candidate);

    unsigned int objectMask;
    unsigned int playerMask;
    CVXScriptObj* source;
    CVXUnit* selectedUnit;
};

// Spatial search context selecting enemies or scoring nearby training partners.
class TrainingTargetSearch
{
public:
    bool VisitCandidate(CVXScriptObj* candidate);

    ObjectPlayerQueryMasks masks;
    Point32 sourcePosition;
    CVXScriptObj* source;
    CVXScriptObj* selectedTarget;
    int nearestDistance;
    int selectedDistance;
    int bestScore;
    unsigned int hasSelectedTarget;
};
#pragma pack(pop)

void FindClosestAttackPoints(CVXMapObj* attacker, CVXMapObj* target, Point32* attackerPoint, Point32* targetPoint);
unsigned int CanAttackEveryoneTarget(CVXScriptObj* source, CVXScriptObj* target);
CVXMapObj* FindBestTargetInSquadSight(CVXUnit* unit, stl::string preferredTargetType);
