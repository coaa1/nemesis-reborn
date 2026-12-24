#pragma once
#include "stl/deque.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/SortRecords.h"
#include "game/Unit.h"
#include "world/Area.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXUnit;
struct IntPair;
class PathDestinationCandidates;
struct PathDestinationDirection;
class Point32;
class Rect32;
class RectangleArea;

#pragma pack(push, 2)
// Gate pointer paired with a serialized distance used during path traversal.
class PathGateEntry
{
public:
    bool CompareDescendingDistance(const PathGateEntry* other);

    CVXMapObj* gate;
    int distance;
};

// Destination candidate grid, tracked point pointers, querying unit, and selected-point vector; minimum observed size.
class PathDestinationCandidates
{
public:
    void ResetAroundPoint(int x, int y, int radius, CVXUnit* unit);
    void Reset(const Rect32* bounds, CVXUnit* unit);
    void PrepareForPathfinding();
    unsigned int AddPoint(int x, int y);
    void* GetCell(int x, int y);
    PathDestinationCandidates() : trackedPointCount(0)
    {
        FillMemory(candidateBuckets, 0xff, sizeof(candidateBuckets));
    }

    Rect32 tileBounds;
    Point32 tileOrigin;
    Point32 candidateBuckets[132][132][4];
    Point32 referencePoint;
    Point32 nearestPoint;
    unsigned char candidateCounts[132][135];
    Point32* trackedPoints[1000];
    unsigned int trackedPointCount;
    CVXUnit* unit;
    stl::deque<unsigned int> pendingPoints;
    int prepared;
    unsigned int totalPointCount;
    stl::vector<IntPair> selectedPoints;
};

// Pair of double-coordinate offsets used to sample a destination circle.
struct PathDestinationDirection
{

    double x;
    double y;
};

// Object flag mask and destination candidate workspace for spatial obstacle queries.
class PathDestinationQueryContext
{
public:
    int CullOverlappingPoints(CVXMapObj* object);

    unsigned int objectFlagsMask;
    PathDestinationCandidates* candidates;
};

// Provisional obstacle collection context with source unit, object deque, and adjustable target position.
class PathObstacleCollector
{
public:
    bool CollectObstacle(CVXMapObj* object);
    void AdjustTargetPosition();
    PathObstacleCollector(CVXUnit* unit, const Point32& target) : objectFlags(~0u), source(unit), targetReady(1), hasBlockingOverlap(0), obstacles(), targetPosition(target)
    {
    }
    ~PathObstacleCollector()
    {
    }

    unsigned int objectFlags;
    CVXUnit* source;
    int targetReady;
    int hasBlockingOverlap;
    stl::deque<CVXMapObj*> obstacles;
    Point32 targetPosition;
};

// Spatial visitor retaining rectangle coordinates and marking intersecting attached paths.
class RectanglePathMarkVisitor
{
public:
    bool MarkIntersectingAttachedPath(CVXMapObj* target);
    RectanglePathMarkVisitor(const Rect32& rectangle, const Rect32& bounds) : objectFlagsMask(0x400000), rectangle(rectangle), area(bounds) {}

    unsigned int objectFlagsMask;
    Rect32 rectangle;
    RectangleArea area;
};

// Destination candidates together with the directions sampled around a destination circle.
struct PathDestinationWorkspace
{
    PathDestinationWorkspace();

    PathDestinationCandidates candidates;
    PathDestinationDirection directions[16];
};
#pragma pack(pop)

void InitializePathfindingGlobals();
void DestroyPathfindingGlobals();
void AddPathDestinationCircle(PathDestinationCandidates* candidates, int x, int y, int radius);
int IsPathDestinationObstacle(CVXMapObj* object, unsigned int context);
int IsPointClearOfObjects(const stl::deque<CVXMapObj*>* objects, int x, int y, int extraRadius);
unsigned int IsDestinationClear(CVXUnit* unit, unsigned int x, unsigned int y, int clearance);
void MarkAttachedPathsCrossingRectangle(Rect32 rectangle);
void FindClearPointAlongRandomRay(Point32* result, CVXUnit* unit, unsigned int x, unsigned int y);

extern double g_directionAngleStep;
extern char g_largestShipClassName[8];
extern stl::deque<unsigned int>::iterator g_pathfindingPendingBeginCursor;
extern stl::deque<unsigned int>::iterator g_pathfindingPendingEndCursor;
extern PathDestinationDirection g_pathDestinationDirections[16];
extern CVXUnit* g_pathfindingUnit;
