#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/SortRecords.h"
#include "game/ScriptMap.h"
#include "resource/PersistStream.h"
#include "world/PathArea.h"
#include "world/SmartPathfinder.h"
#include "world/World.h"

class CVXPersistStream;
class CVXSmartPathfinder;
struct IntPair;
class PathAreaGrid;
class Point32;
class Rect32;
struct SmartPathfinderInit;

#pragma pack(push, 2)
// Owned square grid containing a data pointer and dimension, with four bytes per cell.
class SmartPathGrid
{
public:
    ~SmartPathGrid()
    {
    }

    unsigned int* data;
    int size;
};

// Initialization workspace containing open tiles, area metadata, a square grid, and area centers.
struct SmartPathfinderInit
{
    int FindNextRegionSeed(Point32* result);
    void GrowRegion(int startX, int startY, unsigned int region, int distanceLimit);
    int AdvanceRegionBuild();
    SmartPathfinderInit()
    {
        const int pathCellSize = 16;
        const int initialScanCoordinate = 3;
        const unsigned int unassignedRegionCell = 0xffffffffu;
        grid.size = static_cast<int>(static_cast<unsigned int>(g_world->bounds.right)
            - static_cast<unsigned int>(g_world->bounds.left) + 1u) / pathCellSize;
        const unsigned int cellCount = static_cast<unsigned int>(grid.size) * static_cast<unsigned int>(grid.size);
        grid.cells = new unsigned int[cellCount];
        for (int cellIndex = 0; cellIndex < static_cast<int>(cellCount); ++cellIndex)
        {
            grid.cells[cellIndex] = unassignedRegionCell;
        }
        scanY = initialScanCoordinate;
        scanX = initialScanCoordinate;
        areaCount = 0;
    }

    stl::vector<IntPair> openTiles;
    int scanX;
    int scanY;
    int areaCount;
    PathAreaGrid grid;
    stl::vector<IntPair> areaCenters;
};

// Temporary pathfinder build context owning initialization data, processing bounds, pending connections, and progress.
class SmartPathfinderBuildState
{
public:
    void Serialize(CVXPersistStream* archive);

    CVXSmartPathfinder* pathfinder;
    SmartPathfinderInit* init;
    Rect32 left;
    int currentRow;
    stl::vector<IntPair> newLinks;
    int nextConnection;
};

// A view of a grid used to inspect upper tile flags.
struct PathTileFlagView
{
    unsigned int ReadUpperFlagsWithMismatchBit(int x, int y);

    PathAreaGrid* grid;
};

// A tile queued by the region flood fill with the distance it was reached at.
struct RegionBuildTile
{

    int x;
    int y;
    unsigned int distance;
};
#pragma pack(pop)

void BeginSmartPathfinderBuild();
void DestroySmartPathfinderBuildState();
void SerializeSmartPathfinderBuildState(CVXPersistStream* stream);

extern const char g_scriptVoidTypeName[5];
extern const char* g_smartPathfinderClassName;
