#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/GridStorage.h"
#include "world/Path.h"

class CVXPath;
class CVXPathfinder;
class CVXPersistStream;
class CVXPersistent;
class CVXSPath;
class CVXTilePathfinder;
class CVXUnit;
struct GridValueSearch;
class PathTraceState;
class Point32;
class SmartPathfinderData;
class SpatialWordGrid8;
struct TileSearchBlock;
struct TileSearchNode;

#pragma pack(push, 2)
class CVXPathfinder : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXPathfinder();
    virtual unsigned int FindPath(int x, int y, unsigned int primaryClearance, unsigned int secondaryClearance, CVXUnit* unit, CVXPath* resultPath) = 0;
    virtual void RemoveObstacle(void* obstacle) = 0;
    virtual void AddObstacle(void* obstacle) = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    explicit CVXPathfinder(int forLoading) : CVXPersistent(forLoading)
    {
    }
    CVXPathfinder() : CVXPersistent()
    {
    }
};

// A pathfinding cell with its heuristic, travel cost, and parent link.
struct TileSearchNode
{

    Point32 position;
    unsigned int estimate;
    unsigned int cost;
    TileSearchNode* parent;
};

// An eight-by-eight block of pathfinding search cells.
struct TileSearchBlock
{

    TileSearchNode nodes[64];
};

class CVXTilePathfinder : public CVXPathfinder, virtual public CObject
{
public:
    virtual ~CVXTilePathfinder();
    virtual void Persist(CVXPersistStream* stream);
    virtual unsigned int FindPath(int x, int y, unsigned int primaryClearance, unsigned int secondaryClearance, CVXUnit* unit, CVXPath* resultPath);
    virtual void RemoveObstacle(void* obstacle);
    virtual void AddObstacle(void* obstacle);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTilePathfinder();
    void SearchPath(int startX, int startY, unsigned int primaryClearance, unsigned int secondaryClearance, CVXUnit* unit, stl::vector<Point32>* path);
    CVXTilePathfinder(unsigned int sideLength)
    {
        constexpr unsigned int BlockSideShift = 3;
        constexpr unsigned int BitCount = 32;
        tilesPerSide = static_cast<int>(sideLength);
        const unsigned int blocksPerSide = sideLength >> BlockSideShift;
        const unsigned int blockCount = blocksPerSide * blocksPerSide;
        tileBlocks = static_cast<TileSearchBlock**>(GetMemoryPool()->Allocate(blockCount * sizeof(TileSearchBlock*)));
        FillMemory(tileBlocks, 0, blockCount * sizeof(TileSearchBlock*));
        blockRowShift = 0;
        for (unsigned int shift = 1; shift < BitCount; ++shift)
        {
            if (blocksPerSide == (1u << shift))
            {
                blockRowShift = shift;
                break;
            }
        }
    }
    __forceinline explicit CVXTilePathfinder(int sideLength) : CVXPathfinder(0)
    {
        SpatialWordGrid8 grid(static_cast<unsigned int>(sideLength));
        tileBlocks = reinterpret_cast<TileSearchBlock**>(grid.cells);
        tilesPerSide = static_cast<int>(grid.size);
        blockRowShift = grid.rowShift;
    }

    TileSearchBlock** tileBlocks;
    int tilesPerSide;
    unsigned int blockRowShift;
    unsigned int searchCount;
    unsigned int SafeLinearize;
};

// Line occupancy trace result containing clearance, obstruction cell, and last clear cell.
class PathTraceState
{
public:
    int TestCell(int x, int y);

    int clear;
    Point32 hitCell;
    Point32 lastClearCell;
};

// Tile search node containing position, heuristic estimate, accumulated cost, and predecessor.
struct TilePathSearchNode
{

    Point32 position;
    unsigned int estimatedRemainingCost;
    unsigned int costFromStart;
    TilePathSearchNode* parent;
};

// Requested area value, its source grid, and the first matching world position.
struct GridValueSearch
{

    unsigned int target;
    SmartPathfinderData* data;
    Point32 position;
    int found;
};
#pragma pack(pop)

void* CreateTilePathfinder();
void FindMatchingGridValueAlongLine(int x, int y, int endX, int endY, GridValueSearch* context);
int BuildDirectPathToNearestCandidate(Point32 start, int unused3, int unused4, CVXUnit* unit, CVXSPath* path);
void InitializeReferencePathfinder();
void DestroyReferencePathfinder();
void SerializeReferencePathfinder(CVXPersistStream* archive);
void TracePathObstacles(int x, int y, int endX, int endY, PathTraceState* result);
void SmoothAndConvertPath(stl::vector<Point32>* path, stl::vector<Point32>* output, int gridMode);
void RegisterPrimaryPathfinderExitFlag();
void MarkPrimaryPathfinderCleanup();
void RegisterSecondaryPathfinderExitFlag();
void MarkSecondaryPathfinderCleanup();

extern const double kTilePathHeuristicDistanceScale;
extern const char* g_pathfinderClassName;
extern const char* const kTilePathfinderTypeName;
extern Point32 g_pathTargetPoint;
extern int g_pathFallbackPointY;
extern int g_tilePathSearchContinuationGate;
extern Point32* g_pathTargetPointsBegin;
extern Point32* g_pathTargetPointsEnd;
extern CVXPathfinder* g_referencePathfinder;
extern unsigned char g_tilePathfinderCleanupBits;
extern unsigned int g_pathfindingMovementMask;
extern int g_tilePathSearchStatus;
extern Point32 g_tilePathEndpoint;
extern unsigned int g_tilePathEndpointY;
extern CVXTilePathfinder* g_activeTilePathfinder;
extern Point32 g_tilePathSearchTarget;
extern int g_pathfinderMode;
