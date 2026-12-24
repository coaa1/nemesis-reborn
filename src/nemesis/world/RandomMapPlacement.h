#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/NoiseGenerator.h"

class Point32;
struct RandomMapRaceClass;

#pragma pack(push, 2)
// Packed player record containing stronghold and village template indices and positions.
struct PlayerStartingBuildings
{

    short player;
    int strongholdTemplateIndex;
    int villageTemplateIndex;
    Point32 strongholdPosition;
    Point32 villagePosition;
};

// Placement definition containing class selection, quotas, grouping constraints, positions, and overrides.
class RandomMapObjectDefinition
{
public:
    RandomMapObjectDefinition();
    ~RandomMapObjectDefinition();

    stl::string settlementType;
    stl::string objectClassName;
    int minimumCount;
    int maximumCount;
    int minimumGroupSize;
    int maximumGroupSize;
    int heightLimit;
    int placementInfluenceStrength;
    unsigned int placementInfluenceDecay;
    int placementAttemptCount;
    int placedCount;
    int placementInfluenceWeight;
    unsigned int minimumDistance;
    int usesSecondIndependentPlayer;
    int requiredRegion;
    unsigned int groupObjectSpacing;
    stl::vector<Point32> placementPositions;
    stl::vector<RandomMapRaceClass> raceClasses;
};

// Paired sixteen-bit land and water region identifiers used as keys.
struct LandWaterRegionPair
{

    unsigned short landRegionId;
    unsigned short waterRegionId;
};
#pragma pack(pop)
