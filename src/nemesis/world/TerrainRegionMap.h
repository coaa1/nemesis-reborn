#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "world/SpatialCoverage.h"

class Point32;
class SpatialBitGrid;
struct TerrainRegion;
struct TerrainRegionCellState;
class TerrainRegionMap;

#pragma pack(push, 2)
// Flood-filled region with representative coordinates, identifier, and cell statistics.
struct TerrainRegion
{
    explicit TerrainRegion(unsigned short identifier)
        : representativeX(-1), representativeY(-1), regionId(identifier), assignedCellCount(0),
          repeatedCoarseCellVisits(0), deepWaterCellCount(0), sampledCellCount(0), reservedStatistic(0)
    {
    }

    int representativeX;
    int representativeY;
    unsigned short regionId;
    unsigned short assignedCellCount;
    unsigned int repeatedCoarseCellVisits;
    unsigned int deepWaterCellCount;
    unsigned int sampledCellCount;
    unsigned int reservedStatistic;
};

// Committed and pending assignment state for one coarse cell.
struct TerrainRegionCellState
{

    unsigned short committed;
    unsigned short pending;
};

// Provisional polymorphic region builder owning labels, region records, and workspace.
class TerrainRegionMap
{
public:
    virtual ~TerrainRegionMap();
    unsigned int GetCell(unsigned int x, unsigned int y);
    TerrainRegionMap();
    void CollectRegionsByTerrain(int collectDeepWater, SpatialBitGrid* mask, unsigned int argument);
    void AllocateCellGrids(const SpatialBitGrid* dimensions);
    void BuildRegions(const char* slotFilename, const char* detailFilename);
    void BuildRegionGraph();
    void ReleaseRegionBuildBuffers();

    unsigned short* regionIds;
    unsigned short columns;
    unsigned short rows;
    stl::vector<TerrainRegion*> regions;
    unsigned int regionsReady;
    unsigned int* buildBuffer;
    TerrainRegionCellState* cellStates;
    int workspaceIndices[7];
};
#pragma pack(pop)

void RenderRegionDebugBitmap(const char* unused, const unsigned short* cells, int size, stl::vector<Point32> markers);
TerrainRegion* FloodFillTerrainRegion(unsigned short startX, unsigned short startY, unsigned short regionId, SpatialBitGrid* mask, TerrainRegionMap* map, unsigned int argument);

extern const Point32 kRegionGraphNeighborOffsets[8];
extern const int kRegionNeighborOffsetYStart;
