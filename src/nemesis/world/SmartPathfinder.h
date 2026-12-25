#pragma once
#include "stl/map.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/SortRecords.h"
#include "game/Gate.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/PersistentUintVector.h"
#include "world/PackedTwoBitGrid.h"
#include "world/PackedWordGrid.h"
#include "world/Path.h"
#include "world/PathArea.h"
#include "world/Pathfinder.h"
#include "world/SmartPathGraph.h"
#include "world/UnitPathDestination.h"

struct AreaTileBlock;
class CVXGate;
class CVXPath;
class CVXPathfinder;
class CVXPersistStream;
class CVXTilePathfinder;
class CVXUnit;
struct IntPair;
class PackedGrid1x2;
class PackedGrid4x16;
class PathAreaGrid;
class PathAreaRoute;
class PathDestinationCandidates;
class PersistentUintVector;
class Point32;
class Rect32;
struct SmartPathNode;
class SmartPathfinderData;

#pragma pack(push, 2)
// A four by four block of area identifiers stored by column.
struct AreaTileBlock
{

    unsigned short cells[4][4];
};

// Owned smart-pathfinding state containing grids, areas, connecting routes, and gate data.
class SmartPathfinderData
{
public:
    void Persist(CVXPersistStream* archive);
    SmartPathfinderData(int areaCount, const PathAreaGrid* sourceGrid, const stl::vector<IntPair>* areaCenters, unsigned char initialize);
    SmartPathfinderData(int forLoading);
    void BuildDirectionData(int unused, const PathAreaGrid* sourceGrid);
    void BuildPointToAreaData(int unused, const PathAreaGrid* sourceGrid);
    void ConnectAreas(int firstArea, int secondArea);
    void ConnectGridRow(const Rect32* bounds, int row, const PathAreaGrid* grid);
    void FindShortcutConnections(int nodeCount, stl::vector<IntPair>* nodePairs, char apply);
    void BuildConnections(int nodeCount, const PathAreaGrid* grid);
    unsigned int GetAreaIndexAtPosition(int x, int y);

    CVXTilePathfinder* tilePathfinder;
    int linkPointCount;
    PackedGrid1x2 directionGrid;
    PackedGrid4x16 areaGrid;
    stl::vector<AreaTileBlock> mixedAreaBlocks;
    stl::vector<SmartPathNode> nodes;
    stl::vector<PathAreaRoute> routes;
    stl::map<unsigned short, PersistentUintVector> gateData;
};

class CVXSmartPathfinder : public CVXPathfinder, virtual public CObject
{
public:
    virtual ~CVXSmartPathfinder();
    virtual void Persist(CVXPersistStream* stream);
    virtual unsigned int FindPath(int x, int y, unsigned int primaryClearance, unsigned int secondaryClearance, CVXUnit* unit, CVXPath* resultPath);
    virtual void RemoveObstacle(void* obstacle);
    virtual void AddObstacle(void* obstacle);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXSmartPathfinder(bool buildPathfinder);
    void AppendConnectionPath(stl::vector<IntPair>* output, int fromNode, int toNode);
    int AppendPathToNode(stl::vector<IntPair>* output, Point32 start, unsigned int destinationNode, int reverse);
    void RerouteBlockedPathSegments(stl::vector<IntPair>* input, stl::vector<IntPair>* output);
    unsigned int GetRegionAt(int x, int y);
    void CollectIntersectingPassages(CVXGate* gate, PersistentUintVector* output);
    explicit CVXSmartPathfinder(int forLoading) : CVXPathfinder(forLoading)
    {
    }

    SmartPathfinderData* data;
};
#pragma pack(pop)

void* CreateSmartPathfinder();
void RegisterExitFlagSetter();
void SetExitCallbackFlag();
Point32* WorldToPathCell(Point32* destination, const Point32* source);
unsigned int IsPathCellPassable(int x, int y);

extern double g_pathShortcutDistanceFactor;
extern unsigned char g_exitCallbackFlags;
extern Point32 g_regionSearchHeuristicTarget;
extern SmartPathfinderData* g_activeRegionSearchGraph;
extern PathDestinationCandidates g_pathDestinationCandidates;
