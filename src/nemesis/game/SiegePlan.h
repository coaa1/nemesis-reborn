#pragma once
#include "stl/vector.h"
#include "engine/ScriptObjectList.h"
#include "game/Unit.h"
#include "world/MapObject.h"

struct BuilderAssignment;
class CVXMapObj;
class CVXScriptObj;
class CVXUnit;
class ScriptObjectList;

#pragma pack(push, 2)
// A siege builder paired with a target and their squared distance, sorted by target then distance.
struct BuilderAssignment
{

    CVXUnit* builder;
    CVXScriptObj* target;
    int distanceSquared;
};

// Builder assignment plan; size inferred by matching assignment and execution routines.
class CSiegePlan
{
public:
    bool AssignNearestBuilders(CVXScriptObj* target, unsigned int count);
    int Execute(unsigned int squadParameter, ScriptObjectList* unusedBuilders);
    explicit CSiegePlan(unsigned int count)
        : assignments(count + 1), assignmentCount(0), builderCapacity(count), remainingBuilderCount(0)
    {
    }

    stl::vector<BuilderAssignment> assignments;
    unsigned int assignmentCount;
    unsigned int builderCapacity;
    unsigned int remainingBuilderCount;
};
#pragma pack(pop)

void InitializeSiegeBuilderIteratorAndRegisterCleanup();
int IsTower(CVXScriptObj* object);
void SiegeObjectList(ScriptObjectList* units, CVXMapObj* target, unsigned int maxCatapults, int siegeState);
