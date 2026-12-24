#pragma once
#include "game/Sacrifice.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXSacrifice;

#pragma pack(push, 2)
// Spatial visitor accumulating object evaluations by ownership and diplomatic relationship.
class AreaEvaluationVisitor
{
public:
    bool AccumulateObjectEvaluation(CVXMapObj* object);

    unsigned int objectMask;
    int playerIndex;
    unsigned int ownEvaluation;
    unsigned int allyEvaluation;
    unsigned int enemyEvaluation;
};

// Spatial visitor containing an object mask, player identifier, and three relationship counters.
class AreaUnitRelationCounter
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    int playerId;
    unsigned int ownedUnitCount;
    unsigned int alliedUnitCount;
    unsigned int enemyUnitCount;
};

// Spatial visitor counting unit relationships and retaining an owned sacrifice candidate.
class ProtectionPositionVisitor
{
public:
    bool VisitObject(CVXMapObj* object);
    explicit ProtectionPositionVisitor(int player)
        : queryPlayer(-1), playerId(player), secondCount(0), thirdCount(0), enemyUnitCount(0), sacrificeCandidate(0),
          ownedSacrifice(nullptr)
    {
    }
    unsigned int GetObjectMask() const
    {
        return queryPlayer;
    }
    int GetFriendlyUnitCount() const
    {
        return secondCount + thirdCount;
    }
    int GetAvailableUnitCount() const
    {
        return sacrificeCandidate;
    }

    int queryPlayer;
    int playerId;
    int secondCount;
    int thirdCount;
    unsigned int enemyUnitCount;
    unsigned int sacrificeCandidate;
    CVXSacrifice* ownedSacrifice;
};
#pragma pack(pop)
