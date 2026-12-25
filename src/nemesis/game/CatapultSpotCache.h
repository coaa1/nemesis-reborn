#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "game/Building.h"
#include "game/Settlement.h"

class CVXBuilding;
class CVXSettlement;
struct CatapultSpot;
class CatapultSpotCache;
class Point32;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Candidate world coordinates paired with their gate or leader owner.
struct CatapultSpot
{

    int x;
    int y;
    CVXBuilding* owner;
};

// Vector of owned catapult candidate vectors indexed by settlement.
class CatapultSpotCache
{
public:
    void BuildSettlementSpots(CVXSettlement* settlement);
    CatapultSpotCache()
    {
    }
    ~CatapultSpotCache()
    {
        for (int index = 0; index < static_cast<int>(begin.size()); ++index)
            delete begin[index];
        begin.clear();
    }

    stl::vector<stl::vector<CatapultSpot>*> begin;
};
#pragma pack(pop)

int InitializeCatapultSpotCache();
void DestroyCatapultSpotCache();
int AppendCatapultSpot(stl::vector<CatapultSpot>* spots, int x, int y, CVXBuilding* owner);
int CanPlaceCatapultSpot(int x, int y, ScriptClassDefinition* definition);
Point32 FindSettlementCatapultSpot(CVXSettlement* settlement, int targetX, int targetY, CVXBuilding* ownerFilter, ScriptClassDefinition* definition);
void ResetCatapultSpotCache(unsigned int count);

extern const double kCatapultSpotAngularStepRadians;
extern const char g_catapultClassName[9];
extern CatapultSpotCache g_catapultSpotCache;
extern void** g_catapultSpotCacheEnd;
extern void** g_catapultSpotCacheCapacityEnd;
