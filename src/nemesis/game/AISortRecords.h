#pragma once
#include "game/Unit.h"
#include "world/MapObject.h"

class CVXScriptObj;
class CVXUnit;

#pragma pack(push, 2)
// A siege builder paired with a target and their squared distance, sorted by target then distance.
struct BuilderAssignment
{

    CVXUnit* builder;
    CVXScriptObj* target;
    int distanceSquared;
};

// A squad considered for recruitment with its reserve region and score, sorted by descending score.
struct RecruitCandidate
{

    unsigned short squadId;
    unsigned short reserveRegion;
    int score;
};
#pragma pack(pop)
