#pragma once
#include "game/Unit.h"
#include "world/MapObject.h"

class CVXScriptObj;
class CVXUnit;

#pragma pack(push, 2)
// Unsigned payload, unidentified object pointer, and signed same-object ordering key.
struct SortRecord12
{

    CVXUnit* builder;
    CVXScriptObj* target;
    int distanceSquared;
};

// Unsigned payload paired with a signed sorting key.
struct SortRecord8
{

    unsigned short squadId;
    unsigned short reserveRegion;
    int score;
};
#pragma pack(pop)
