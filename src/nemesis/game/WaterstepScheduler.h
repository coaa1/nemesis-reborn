#pragma once
#include "stl/vector.h"
#include "engine/ThreadManager.h"
#include "game/Unit.h"

class CVXUnit;
struct ThreadRecord;

#pragma pack(push, 2)
class WaterstepScheduler : public CVXThreadable
{
public:
    virtual ~WaterstepScheduler();
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void SpawnWaterstepEffects(ThreadRecord* thread);
    virtual void StartWaterstepEffects();
    WaterstepScheduler();
};

// Unit-pointer vector storage used as this by the waterstep collection callback.
class WaterstepUnitCollector
{
public:
    void AppendEligibleUnit(void* input);

    stl::vector<CVXUnit*> units;
};
#pragma pack(pop)

int IsWaterstepTerrainInterior(int x, int y);
