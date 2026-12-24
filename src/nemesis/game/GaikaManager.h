#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "game/AIRegionGrid.h"
#include "game/Gaika.h"
#include "game/Settlement.h"
#include "resource/Persistent.h"
#include "world/TerrainRegionMap.h"

class CVXBuilding;
class CVXMapObj;
class CVXPersistent;
class CVXSettlement;
class GaikaManager;
class GaikaRegion;
struct IntPair;
class LsaRegion;
class Point16;
class Point32;
struct RegionBuildContext;
class RegionLabelGrid;
struct RegionSeed;
class RegionWorkspaceGrid;
class ScriptObjectList;
class TerrainRegionMap;

#pragma pack(push, 2)
// LSA region of the global AI: category, neighbours and distances, ship needs, unit counters and the units in it.
class LsaRegion
{
public:
    LsaRegion();
    LsaRegion(const LsaRegion& source);
    LsaRegion* AssignFrom(const LsaRegion* source);
    ~LsaRegion()
    {
        delete[] firstValue;
        delete[] secondValue;
    }
    int& GetCategory() { return position.x; }
    void SetCategory(int value) { position.x = value; }
    __declspec(property(get=GetCategory, put=SetCategory)) int category;
    unsigned int GetRepeatedCoarseCellVisits() const { return static_cast<unsigned int>(position.y); }
    void SetRepeatedCoarseCellVisits(unsigned int value) { position.y = static_cast<int>(value); }
    __declspec(property(get=GetRepeatedCoarseCellVisits, put=SetRepeatedCoarseCellVisits)) unsigned int repeatedCoarseCellVisits;
    unsigned short& GetNeighborCount() { return terrain; }
    void SetNeighborCount(unsigned short value) { terrain = value; }
    __declspec(property(get=GetNeighborCount, put=SetNeighborCount)) unsigned short neighborCount;
    unsigned short* GetNeighbors() const { return firstValue; }
    void SetNeighbors(unsigned short* value) { firstValue = value; }
    __declspec(property(get=GetNeighbors, put=SetNeighbors)) unsigned short* neighbors;
    unsigned short* GetDistances() const { return secondValue; }
    void SetDistances(unsigned short* value) { secondValue = value; }
    __declspec(property(get=GetDistances, put=SetDistances)) unsigned short* distances;
    unsigned int* GetShipNeed() { return categoryValues; }
    __declspec(property(get=GetShipNeed)) unsigned int* shipNeed;
    void Destroy()
    {
        delete firstValue;
        delete secondValue;
        units.CVXPersistent::~CVXPersistent();
        units.objectIds.~deque();
    }

    Point32 position;
    unsigned short terrain;
    unsigned short* firstValue;
    unsigned short* secondValue;
    unsigned int categoryValues[16];
    unsigned int unitCounters[16];
    ScriptObjectList units;
};

// Provisional region manager holding object mappings, region records, and a label grid.
class GaikaManager
{
public:
    void BuildRegions();
    GaikaManager() : regionLabels(nullptr)
    {
    }
    ~GaikaManager()
    {
        for (LsaRegion& record : regionRecords)
        {
            record.Destroy();
        }
    }
    unsigned int size() const
    {
        return objectRegionIndices.size();
    }
    unsigned int& operator[](unsigned int index)
    {
        return objectRegionIndices[index];
    }
    void resize(unsigned int count)
    {
        objectRegionIndices.resize(count);
    }
    void resize(unsigned int count, unsigned int value)
    {
        objectRegionIndices.resize(count, value);
    }
    void clear()
    {
        objectRegionIndices.clear();
    }
    operator stl::vector<unsigned int>&()
    {
        return objectRegionIndices;
    }

    stl::vector<unsigned int> objectRegionIndices;
    stl::vector<GaikaRegion> regions;
    stl::vector<LsaRegion> regionRecords;
    unsigned short* regionLabels;
    unsigned short width;
    unsigned short height;
};

// Seed position, radius, clipped extent, initial state, and source terrain.
struct RegionSeed
{

    Point16 center;
    short radius;
    Point16 minimum;
    Point16 maximum;
    unsigned int firstState;
    CVXSettlement* secondState;
    unsigned int stateFlags;
    unsigned short terrain;
};

// Temporary region-building workspace with records, source image, label grids, and manager pointer.
struct RegionBuildContext
{

    stl::vector<GaikaRegion>* regions;
    stl::vector<RegionSeed> seeds;
    TerrainRegionMap sourceImage;
    RegionLabelGrid sourceLabels;
    RegionLabelGrid outputLabels;
    GaikaManager* owner;
};
#pragma pack(pop)

unsigned int GetGaikaRegionAtPoint(unsigned int x, unsigned int y);
void BuildSeededRegions(RegionBuildContext* context);
void BuildConnectedRegions(RegionBuildContext* context);
unsigned int FindMostContactedCompatibleRegion(RegionBuildContext* context, unsigned int regionId, stl::vector<IntPair>* contacts);
void ReplaceRegionLabels(RegionBuildContext* context, int regionIndex, unsigned short replacement);
void MergeSmallUnassociatedRegions(RegionBuildContext* context);
void InitializeShipyardRegionLinks();
unsigned short FindNearbyRegionByCategory(int x, int y, int categoryFlag, short excludedOwner);
void VisitSettlementGaikas();
void SeedSettlementRegions(RegionBuildContext* context);
void FloodFillRegionWithinRadius(RegionBuildContext* map, Point16 center, int radius, int regionIndex);
Point16* FindNearbyLargestRegionCell(Point16* result, RegionBuildContext* map, Point16 origin);
Point32* FindRegionCellAlongBuildingPath(Point32* result, RegionBuildContext* context, CVXBuilding* building, Point32 target);
void SeedUnassignedRegions(RegionBuildContext* map);
void SmoothRegionBoundaries(RegionBuildContext* map);
void CountCardinalNeighborRegions(RegionBuildContext* map, Point16 position, unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues);
bool TrySmoothRegionCellFromCardinalNeighbors(RegionBuildContext* map, Point16 position, unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues);
void CountEightNeighborRegions(RegionBuildContext* map, Point16 position, unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues);
bool TrySmoothRegionCellFromEightNeighbors(RegionBuildContext* map, Point16 position, unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues);
void BuildRegionAdjacency(RegionBuildContext* map);
void FindRegionPlacementPosition(RegionBuildContext* map, int regionIndex);
void FloodFillRegionOwnership(Point16 seed, RegionWorkspaceGrid* context);
int ComputeWeightedPositionScore(const RegionSeed* position, Point16 target);
unsigned int GetObjectGaika(CVXMapObj* object);
unsigned short GetSettlementGaika(const CVXSettlement* settlement);

extern const Point32 kCardinalRegionNeighborOffsets[4];
extern const int kCardinalRegionFirstYOffset;
extern const Point32 kEightWayRegionNeighborOffsets[8];
extern const Point32 kConnectedRegionNeighborOffsets[8];
extern const int kConnectedRegionFirstYOffset;
