#pragma once
#include "stl/deque.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "game/ScriptClass.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/UnitTargetSearch.h"

class BestTargetSearchContext;
class CVXPersistStream;
class CVXSettlement;
class GaikaRegion;
class Point32;
class Rect16;
class ScriptClassDefinition;
class SquadList;

#pragma pack(push, 2)
// GAIKA region record containing a squad deque pointer at offset 0x16; array stride established by Eval.
class GaikaRegion
{
public:
    int GetIndex();
    int EvaluateGroups(unsigned int flagMask, int playerIndex, unsigned int relationMask);
    void CollectMatchingSquads(unsigned short* status, stl::deque<unsigned int>*** output, unsigned int selectionMask, int player, unsigned int relationMask, unsigned int options);
    void AccumulateMatchingRegionSquadAmounts(unsigned short* result, unsigned int* total, unsigned int requiredFlags, int filter, unsigned int allowedKinds, unsigned int option);
    void ConsiderMatchingSquadTargets(unsigned short* status, BestTargetSearchContext** context, unsigned int selectionMask, int player, unsigned int relationMask, unsigned int options);
    ~GaikaRegion();
    void UpdatePlayerVisibility();
    stl::deque<unsigned int>* GetSquads() const { return squadList.squads; }
    __declspec(property(get=GetSquads)) stl::deque<unsigned int>* squads;
    GaikaRegion() : bounds{0, 0, -1, -1}, seedPosition{-1, -1}, sourceRegion(0), settlement(nullptr), squadList(), coverage(0), adjacentCount(0), adjacentRegions(nullptr)
    {
        squadList.squads = nullptr;
    }

    Rect16 bounds;
    Point32 seedPosition;
    unsigned short sourceRegion;
    CVXSettlement* settlement;
    SquadList squadList;
    unsigned short coverage;
    unsigned short adjacentCount;
    unsigned short* adjacentRegions;
};

// Gaika record containing position, associated settlement, group collection, and neighbors.
class Gaika
{
public:

    Rect16 bounds;
    Point32 position;
    short regionId;
    CVXSettlement* settlement;
    stl::deque<unsigned int>* groups;
    unsigned short coverage;
    unsigned short neighborCount;
    unsigned short* neighborIds;
};

// Object count accumulator with a script class inheritance filter.
class GaikaClassCounter
{
public:
    int CountMatchingGroupObjects(unsigned int packedGroupId, int gaikaIndex, unsigned int flags, int playerIndex, int relation);

    unsigned int matchingObjectCount;
    ScriptClassDefinition* classFilter;
};

// Requested flag mask and three group evaluation totals partitioned by relation.
class GaikaEvaluation
{
public:
    int AccumulateGroupValue(unsigned int packedGroupId, int gaikaIndex, unsigned int flags, int playerIndex, int relation);

    unsigned int requestedFlags;
    unsigned int firstTotal;
    unsigned int secondTotal;
    unsigned int thirdTotal;
};

// Packed group reference containing player and group index.
class GaikaGroupReference
{
public:

    unsigned int packedGroupId;
};

// Owned region sequence with a pointer view for existing region readers.
struct GaikaRegionCollection
{
    unsigned int size() const { return values.size(); }
    GaikaRegion& operator[](unsigned int index) { return values[index]; }
    operator GaikaRegion*() { return values.data(); }
    GaikaRegion* end() { return values.data() + values.size(); }
    GaikaRegion* capacityEnd() { return values.data() + values.capacity(); }
    template<class Index> GaikaRegion& operator[](Index index) { return values[index]; }

    stl::vector<GaikaRegion> values;
};
#pragma pack(pop)

void PersistGaikaRegion(CVXPersistStream* archive, GaikaRegion* region);
