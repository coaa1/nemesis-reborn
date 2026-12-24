#include "world/Pathfinder.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/SortRecords.h"
#include "game/Gate.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/BasicGame.h"
#include "world/Path.h"
#include "world/PathArea.h"
#include "world/SmartPathfinder.h"
#include "world/SmartPathfinderBuilder.h"
#include "world/SpatialCoverage.h"
#include "world/UnitPathDestination.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
constexpr int PathCellSize = 16;
constexpr unsigned int PathCellShift = 4;
constexpr int TileBlockSide = 8;
constexpr unsigned int SearchBlockReleaseInterval = 16;
constexpr int SearchNodeLimit = 8000;
constexpr unsigned int NeighborCost = 0x20000;
constexpr unsigned int UnreachedCost = 0xffffffff;
constexpr unsigned int ClosedEstimate = 0xffffffff;
constexpr unsigned int BitIndexMask = 31;

enum PathfinderMode
{
    PathfinderModeTile = 0,
    PathfinderModeSmart = 2
};

enum TileSearchStatus
{
    TileSearchReached = 0,
    TileSearchInterrupted = 1,
    TileSearchIncomplete = 2
};

struct CostsMoreInTotal
{
    bool operator()(const TileSearchNode* left, const TileSearchNode* right) const
    {
        return left->cost + left->estimate > right->cost + right->estimate;
    }
};

// The nodes still to be visited; the one with the lowest expected total cost comes first.
class OpenNodeQueue
{
public:
    bool IsEmpty() const
    {
        return nodes.empty();
    }

    void Push(TileSearchNode* node)
    {
        nodes.push_back(node);
        stl::push_heap(nodes.begin(), nodes.end(), CostsMoreInTotal());
    }

    TileSearchNode* Pop()
    {
        stl::pop_heap(nodes.begin(), nodes.end(), CostsMoreInTotal());
        TileSearchNode* cheapest = nodes.back();
        nodes.pop_back();
        return cheapest;
    }

private:
    stl::vector<TileSearchNode*> nodes;
};

void ResetNodes(TileSearchBlock& block)
{
    for (TileSearchNode& node : block.nodes)
    {
        node.estimate = 0;
        node.cost = UnreachedCost;
    }
}

// Blocks are normally kept for the next search; every few searches they are released to bound the memory in use.
void RecycleBlocks(CVXTilePathfinder& pathfinder, bool release)
{
    const unsigned int blocksPerSide = static_cast<unsigned int>(pathfinder.tilesPerSide) / TileBlockSide;
    const int blockCount = static_cast<int>(blocksPerSide * blocksPerSide);
    for (int index = 0; index < blockCount; ++index)
    {
        TileSearchBlock*& block = pathfinder.tileBlocks[index];
        if (!block)
            continue;

        if (release)
        {
            GetMemoryPool()->Free(block);
            block = nullptr;
        }
        else
        {
            ResetNodes(*block);
        }
    }
}

TileSearchNode* GetNode(const Point32& cell)
{
    const int blockRow = (cell.y / TileBlockSide) << g_activeTilePathfinder->blockRowShift;
    TileSearchBlock*& block = g_activeTilePathfinder->tileBlocks[blockRow + cell.x / TileBlockSide];
    if (!block)
    {
        block = static_cast<TileSearchBlock*>(GetMemoryPool()->Allocate(sizeof(TileSearchBlock)));
        ResetNodes(*block);
    }
    return &block->nodes[cell.y % TileBlockSide * TileBlockSide + cell.x % TileBlockSide];
}

unsigned int EstimateCostToTarget(const Point32& cell)
{
    Point32 cellBuffer;
    const Point32* targetCell = WorldToPathCell(&cellBuffer, &g_tilePathSearchTarget);
    const double distance = CalculateEuclideanDistance(cell.x, cell.y, targetCell->x, targetCell->y);
    return static_cast<unsigned int>(static_cast<__int64>(distance * kTilePathHeuristicDistanceScale));
}

bool IsCellBlocked(const Point32& cell)
{
    Point32 centerBuffer;
    const Point32* center = PathCellToWorldCenter(&centerBuffer, &cell);
    SpatialBitReference bitBuffer;
    const SpatialBitReference* bit = g_world->coverageGrid.GetBitReference(&bitBuffer, center->x, center->y);
    return (*bit->word >> (bit->bitIndex & BitIndexMask)) & 1;
}

// On equal cost every other cell takes the newer parent, so that routes alternate between both axes.
bool IsBetterRoute(unsigned int cost, const TileSearchNode& node, const Point32& cell)
{
    return cost < node.cost || (cost == node.cost && ((cell.x ^ cell.y) & 1));
}

void VisitNeighbor(OpenNodeQueue& openNodes, TileSearchNode* current, const Point32& cell)
{
    if (IsCellBlocked(cell))
        return;

    TileSearchNode* neighbor = GetNode(cell);
    const unsigned int cost = current->cost + NeighborCost;
    if (!IsBetterRoute(cost, *neighbor, cell))
        return;

    const bool isQueued = neighbor->estimate != 0 && neighbor->estimate != ClosedEstimate;
    neighbor->position = cell;
    neighbor->cost = cost;
    neighbor->parent = current;
    if (!isQueued)
    {
        neighbor->estimate = EstimateCostToTarget(cell);
        openNodes.Push(neighbor);
    }
}

void VisitNeighbors(OpenNodeQueue& openNodes, TileSearchNode* current)
{
    // From the lower right corner to the cells below, left, above and right of the current one.
    const Point32 steps[] = {Point32(-1, 0), Point32(-1, -1), Point32(1, -1), Point32(1, 1)};

    const Point32 diagonal(1, 1);
    Point32 cornerBuffer;
    Point32 cell = *current->position.Add(&cornerBuffer, &diagonal);
    for (const Point32& step : steps)
    {
        cell.x += step.x;
        cell.y += step.y;
        VisitNeighbor(openNodes, current, cell);
    }
}

Point32 GetNodeCenter(TileSearchNode& node)
{
    const Point32 halfCell(PathCellSize / 2, PathCellSize / 2);
    Point32 corner;
    Point32 center;
    node.position.ShiftLeft(&corner, PathCellShift)->Add(&center, &halfCell);
    return center;
}

// Walks back from the node to the first one where the unit has room to stand, or else to the start.
TileSearchNode* FindStandableNode(TileSearchNode* node, CVXUnit* unit, const Point32& start)
{
    for (;; node = node->parent)
    {
        const Point32 center = GetNodeCenter(*node);
        if (IsDestinationClear(unit, center.x, center.y, unit->definition->stepLength))
        {
            g_tilePathEndpoint = center;
            return node;
        }
        if (!node->parent)
        {
            g_tilePathEndpoint = start;
            return node;
        }
    }
}

bool AreDiagonalNeighbors(const Point32& first, const Point32& second)
{
    return abs(first.x - second.x) == 1 && abs(first.y - second.y) == 1;
}

void ReversePoints(stl::vector<Point32>& points)
{
    Point32* front = points.begin();
    Point32* back = points.end();
    while (front < back)
    {
        --back;
        stl::swap(*front, *back);
        ++front;
    }
}

// The parent links lead back to the start, so the collected cells are reversed; corners are cut diagonally.
void AppendRoute(stl::vector<Point32>& path, const TileSearchNode* endpoint)
{
    const TileSearchNode* node = endpoint;
    while (node)
    {
        path.push_back(node->position);
        const TileSearchNode* next = node->parent;
        if (next && next->parent && AreDiagonalNeighbors(node->position, next->parent->position))
            next = next->parent;
        node = next;
    }
    ReversePoints(path);
}

constexpr unsigned int kNoCandidateDistance = ~0u;
constexpr unsigned int kPathCellShift = 4;
constexpr int kPathCellSize = 1 << kPathCellShift;
constexpr int kPathCellCenter = kPathCellSize / 2;
constexpr int kUnsetTraceCoordinate = -100;
constexpr unsigned int kInitialSmoothingThreshold = 50;
constexpr unsigned int kSmoothingThresholdIncrement = 250;
constexpr unsigned int kMaximumSmoothingThreshold = 500;
constexpr unsigned int kSmoothingSkipDivisor = 7;
constexpr int kObstructionMargin = 2;
constexpr unsigned char kPrimaryCleanupBit = 1;
constexpr unsigned char kSecondaryCleanupBit = 2;

enum DirectPathState
{
    DirectPathFound = 0,
    DirectPathUnavailable = 1,
    DirectPathObstructed = 2
};

unsigned int SquaredPathDistance(Point32 first, Point32 second)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return dx * dx + dy * dy;
}

Point32 ReadPathPoint(const IntPair& point)
{
    return {point.x, point.y};
}

void AppendPathPoint(stl::vector<IntPair>& output, Point32 point)
{
    output.push_back({point.x, point.y});
}

Point32 ConvertPathCellCenter(Point32 cell)
{
    Point32 scaled;
    Point32 center;
    const Point32 offset = {kPathCellCenter, kPathCellCenter};
    cell.ShiftLeft(&scaled, kPathCellShift)->Add(&center, &offset);
    return center;
}

void TraceSmoothingGrid(Point32 current, Point32 target, PathTraceState& trace)
{
    const int dx = target.x - current.x;
    const int dy = target.y - current.y;
    const int width = dx < 0 ? -dx : dx;
    const int height = dy < 0 ? -dy : dy;
    int x = current.x;
    int y = current.y;
    int stepX = dx > 0 ? 1 : -1;
    int stepY = dy > 0 ? 1 : -1;

    if (width > height)
    {
        stepY = dx > 0 ? (dy < 0 ? -1 : 1) : (dy > 0 ? 1 : -1);
        int error = width - 2 * height;
        for (; stepX > 0 ? x <= target.x : x >= target.x; x += stepX)
        {
            if (!trace.TestCell(x, y))
                break;
            if (error <= 0)
            {
                y += stepY;
                error += 2 * width;
            }
            error -= 2 * height;
        }
        return;
    }

    stepX = dx < 0 ? -1 : 1;
    int error = height - 2 * width;
    for (; stepY > 0 ? y <= target.y : y >= target.y; y += stepY)
    {
        if (!trace.TestCell(x, y))
            break;
        if (error <= 0)
        {
            x += stepX;
            error += 2 * height;
        }
        error -= 2 * width;
    }
}

enum
{
    PathCellCenterOffset = 8,
    MinimumPassableCell = 2,
    UnsetTraceCoordinate = -100,
    DirectPathReady = 0,
    DirectPathRepeatsStart = 1,
    DirectPathUnchecked = 2,
    SmartPathfinderMode = 2
};

template<class Visitor>
static void VisitPathLine(int x, int y, int endX, int endY, Visitor visit)
{
    const int dx = endX - x;
    const int dy = endY - y;
    const int width = dx < 0 ? -dx : dx;
    const int height = dy < 0 ? -dy : dy;
    const int xStep = dx < 0 ? -1 : 1;
    const int yStep = dy < 0 ? -1 : 1;
    if (width > height)
    {
        int error = width - 2 * height;
        const int majorStep = dx > 0 ? 1 : -1;
        for (; majorStep > 0 ? x <= endX : x >= endX; x += majorStep)
        {
            if (visit(x, y))
                return;
            if (error <= 0)
            {
                y += yStep;
                error += 2 * (width - height);
            }
            else
                error -= 2 * height;
        }
        return;
    }
    int error = height - 2 * width;
    const int majorStep = dy > 0 ? 1 : -1;
    for (; majorStep > 0 ? y <= endY : y >= endY; y += majorStep)
    {
        if (visit(x, y))
            return;
        if (error <= 0)
        {
            x += xStep;
            error += 2 * (height - width);
        }
        else
            error -= 2 * width;
    }
}

constexpr unsigned int kTileBlockRowShift = 3;
constexpr unsigned int kWordBitIndexMask = 31;
constexpr unsigned int kWordBitCount = 32;
constexpr int kPersistLoadingMode = 1;
constexpr unsigned int CoverageCellShift = 4;
constexpr unsigned int CoverageWordShift = 9;
constexpr unsigned int WordBitIndexMask = 31;
constexpr unsigned int NoPathTargetsState = 1;

void RestoreStartCellOccupancy(SpatialBitGrid& grid, const Point32& start, bool wasClear)
{
    const unsigned int x = static_cast<unsigned int>(start.x);
    const unsigned int y = static_cast<unsigned int>(start.y);
    unsigned int& word = grid.words[(y >> CoverageCellShift) * grid.wordsPerRow + (x >> CoverageWordShift)];
    const unsigned int bit = (x >> CoverageCellShift) & WordBitIndexMask;
    word = (word & ~(1u << bit)) | (static_cast<unsigned int>(!wasClear) << bit);
}
}

void* CreateTilePathfinder()
{
    const int worldSide = g_world->bounds.right - g_world->bounds.left + 1;
    return new CVXTilePathfinder(static_cast<unsigned int>(worldSide / PathCellSize));
}

CVXPathfinder::~CVXPathfinder()
{
}

CVXTilePathfinder::~CVXTilePathfinder()
{
    const unsigned int blocksPerSide = static_cast<unsigned int>(tilesPerSide) >> 3;
    const int blockCount = static_cast<int>(blocksPerSide * blocksPerSide);
    for (int index = 0; index < blockCount; ++index)
    {
        if (tileBlocks[index])
        {
            GetMemoryPool()->Free(tileBlocks[index]);
            tileBlocks[index] = nullptr;
        }
    }
    GetMemoryPool()->Free(tileBlocks);
}

void FindMatchingGridValueAlongLine(int x, int y, int endX, int endY, GridValueSearch* context)
{
    const int dx = endX - x;
    const int dy = endY - y;
    const int width = dx < 0 ? -dx : dx;
    const int height = dy < 0 ? -dy : dy;
    Point32 sample;
    if (width > height || dy > 0 || dx < 0)
        sample.x = dx;
    VisitPathLine(x, y, endX, endY, [context, &sample](int cellX, int cellY)
    {
        Point32 position = {cellX, cellY};
        Point32 offset = {PathCellCenterOffset, PathCellCenterOffset};
        Point32 shifted;
        position.ShiftLeft(&shifted, PathCellShift)->Add(&sample, &offset);
        Point32 boundsPosition = sample;
        Point32 cell;
        WorldToPathCell(&cell, &boundsPosition);
        if (cell.x < MinimumPassableCell || cell.y < MinimumPassableCell ||
            boundsPosition.x > g_world->bounds.right || boundsPosition.y > g_world->bounds.bottom)
            return false;
        if (!IsPathCellPassable(cell.x, cell.y) ||
            context->data->GetAreaIndexAtPosition(sample.x, sample.y) != context->target)
            return false;
        context->position = sample;
        context->found = 1;
        return true;
    });
}

const char* CVXPathfinder::GetClassName()
{
    return g_pathfinderClassName;
}

__declspec(noinline) void* CVXPathfinder::CastTo(const char* className)
{
    if (className == g_pathfinderClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

int BuildDirectPathToNearestCandidate(Point32 start, int unusedFirstOption, int unusedSecondOption, CVXUnit* unit, CVXSPath* path)
{
    unsigned int nearestDistance = kNoCandidateDistance;
    Point32 nearest;
    const Point32* candidate = g_pathTargetPointsBegin;
    for (int remaining = static_cast<int>(g_pathTargetPointsEnd - g_pathTargetPointsBegin);
         remaining != 0; --remaining, ++candidate)
    {
        const unsigned int distance = SquaredPathDistance(start, *candidate);
        if (distance < nearestDistance)
        {
            nearest = *candidate;
            nearestDistance = distance;
        }
    }
    if (nearestDistance == kNoCandidateDistance)
    {
        nearest.x = g_pathTargetPoint.x;
        nearest.y = g_pathFallbackPointY;
    }

    Point32 scaledStart;
    Point32 scaledNearest;
    start.ShiftRight(&scaledStart, kPathCellShift);
    nearest.ShiftRight(&scaledNearest, kPathCellShift);
    PathTraceState trace;
    trace.lastClearCell = {kUnsetTraceCoordinate, kUnsetTraceCoordinate};
    trace.clear = 1;
    TracePathObstacles(scaledStart.x, scaledStart.y, scaledNearest.x, scaledNearest.y, &trace);
    path->destinationState = DirectPathObstructed;
    if (!trace.clear)
        return 0;

    bool duplicateStart = false;
    if (unit && nearestDistance == kNoCandidateDistance)
    {
        const int dx = static_cast<int>(static_cast<unsigned int>(start.x) - static_cast<unsigned int>(nearest.x));
        const int dy = static_cast<int>(static_cast<unsigned int>(start.y) - static_cast<unsigned int>(nearest.y));
        const int steps = static_cast<int>(IntegerSquareRoot(SquaredPathDistance(start, nearest))) /
                          unit->definition->stepLength;
        duplicateStart = true;
        if (steps != 0)
        {
            const int stepX = dx / steps;
            const int stepY = dy / steps;
            for (int step = 0; step < steps; ++step)
            {
                nearest.x = static_cast<int>(static_cast<unsigned int>(nearest.x) + static_cast<unsigned int>(stepX));
                nearest.y = static_cast<int>(static_cast<unsigned int>(nearest.y) + static_cast<unsigned int>(stepY));
                if (IsDestinationClear(unit, nearest.x, nearest.y, unit->definition->stepLength))
                {
                    duplicateStart = false;
                    break;
                }
            }
        }
    }
    path->points.push_back(start);
    path->points.push_back(duplicateStart ? start : nearest);
    path->destinationState = duplicateStart ? DirectPathUnavailable : DirectPathFound;
    path->RecalculateLength();
    return 1;
}

void InitializeReferencePathfinder()
{
    if (g_editorMode)
        return;

    if (g_pathfinderMode == PathfinderModeSmart)
    {
        g_referencePathfinder = new CVXSmartPathfinder(true);
        return;
    }

    g_referencePathfinder = new CVXTilePathfinder();
    if (g_pathfinderMode != PathfinderModeTile)
        BeginSmartPathfinderBuild();
}

void DestroyReferencePathfinder()
{
    DestroySmartPathfinderBuildState();
    if (g_referencePathfinder)
    {
        delete g_referencePathfinder;
        g_referencePathfinder = nullptr;
    }
}

void SerializeReferencePathfinder(CVXPersistStream* archive)
{
    g_referencePathfinder = static_cast<CVXPathfinder*>(
        archive->SerializeObject(g_referencePathfinder, "pathfinder", 0));
    SerializeSmartPathfinderBuildState(archive);
}

void TracePathObstacles(int x, int y, int endX, int endY, PathTraceState* result)
{
    VisitPathLine(x, y, endX, endY, [result](int cellX, int cellY)
    {
        Point32 cell = {cellX, cellY};
        Point32 mappedStorage;
        Point32* mapped = PathCellToWorldCenter(&mappedStorage, &cell);
        SpatialBitReference bitStorage;
        SpatialBitReference* bit = g_world->coverageGrid.GetBitReference(&bitStorage, mapped->x, mapped->y);
        if ((*bit->word >> (bit->bitIndex & 31)) & 1u)
        {
            result->hitCell = cell;
            result->clear = 0;
            return true;
        }
        result->lastClearCell = cell;
        return false;
    });
}

void SmoothAndConvertPath(stl::vector<IntPair>* path, stl::vector<IntPair>* output, int gridMode)
{
    if (path->front().x == path->back().x && path->front().y == path->back().y)
    {
        AppendPathPoint(*output, ConvertPathCellCenter(ReadPathPoint(path->front())));
        return;
    }

    Point32 current = ReadPathPoint(path->front());
    int lower = 0;
    unsigned int threshold = kInitialSmoothingThreshold;
    Point32 converted;
    for (;;)
    {
        int candidate = static_cast<int>(path->size()) - 1;
        while (candidate >= lower)
        {
            const Point32 target = ReadPathPoint((*path)[candidate]);
            if (candidate == static_cast<int>(path->size()) - 1 ||
                current.x != target.x || current.y != target.y)
            {
                PathTraceState trace;
                trace.clear = 1;
                trace.lastClearCell = {kUnsetTraceCoordinate, kUnsetTraceCoordinate};
                if (gridMode)
                    TraceSmoothingGrid(current, target, trace);
                if (!gridMode || trace.clear)
                    TracePathObstacles(target.x, target.y, current.x, current.y, &trace);
                if (trace.clear)
                    break;
            }
            const unsigned int distance =
                IntegerSquareRoot(SquaredPathDistance(current, ReadPathPoint((*path)[candidate])));
            const unsigned int skip = distance < threshold ? 0 : distance / kSmoothingSkipDivisor;
            candidate -= 1 + skip;
        }

        if (candidate == static_cast<int>(path->size()) - 1)
        {
            AppendPathPoint(*output, *PathCellToWorldCenter(&converted, &current));
            return;
        }
        if (candidate < lower)
        {
            threshold += kSmoothingThresholdIncrement;
            if (threshold > kMaximumSmoothingThreshold)
            {
                output->pop_back();
                AppendPathPoint(*output, ConvertPathCellCenter(ReadPathPoint((*path)[lower])));
                current = ReadPathPoint((*path)[lower]);
                threshold = kInitialSmoothingThreshold;
            }
            continue;
        }
        if (gridMode)
        {
            AppendPathPoint(*output, *PathCellToWorldCenter(&converted, &current));
            current = ReadPathPoint((*path)[candidate]);
            continue;
        }

        PathTraceState trace;
        trace.clear = 1;
        trace.lastClearCell = {kUnsetTraceCoordinate, kUnsetTraceCoordinate};
        int next = candidate;
        do
        {
            const Point32 target = ReadPathPoint((*path)[++next]);
            TracePathObstacles(target.x, target.y, current.x, current.y, &trace);
        } while (trace.clear);

        LineRectangleHit intersection(trace.hitCell.x - kObstructionMargin, trace.hitCell.y - kObstructionMargin,
                                      trace.hitCell.x + kObstructionMargin, trace.hitCell.y + kObstructionMargin);
        const Point32 previous = ReadPathPoint((*path)[next - 1]);
        FindFirstLineRectangleHit(previous.x, previous.y, current.x, current.y, &intersection);
        Point32 hitPoint;
        const Point32 selected = intersection.found ? *intersection.GetHitPoint(&hitPoint) :
                                                     ReadPathPoint((*path)[candidate]);
        Point32 convertedCorner;
        AppendPathPoint(*output, *PathCellToWorldCenter(&convertedCorner, &current));
        current = selected;
        threshold = kInitialSmoothingThreshold;
        lower = candidate;
        g_game->CVXBasicGame::VisitDirtyRegionMask();
        g_game->CVXBasicGame::VisitDirtyRegionMask();
    }
}

int PathTraceState::TestCell(int x, int y)
{
    const Point32 offset = {kPathCellCenter, kPathCellCenter};
    Point32 position = {x, y};
    Point32 scaled;
    Point32 cell;
    position.ShiftLeft(&scaled, kPathCellShift)->Add(&cell, &offset);
    SpatialBitReference reference;
    g_world->coverageGrid.GetBitReference(&reference, cell.x, cell.y);
    if (((*reference.word >> (reference.bitIndex & kWordBitIndexMask)) & 1u) != 0)
    {
        hitCell = position;
        clear = 0;
        return 0;
    }
    lastClearCell = position;
    return 1;
}

const char* CVXTilePathfinder::GetClassName()
{
    return kTilePathfinderTypeName;
}

void* CVXTilePathfinder::CastTo(const char* className)
{
    if (className == kTilePathfinderTypeName)
        return this;
    return CVXPathfinder::CastTo(className);
}

void RegisterPrimaryPathfinderExitFlag()
{
    atexit(MarkPrimaryPathfinderCleanup);
}

void MarkPrimaryPathfinderCleanup()
{
    if (!(g_tilePathfinderCleanupBits & kPrimaryCleanupBit))
        g_tilePathfinderCleanupBits |= kPrimaryCleanupBit;
}

void RegisterSecondaryPathfinderExitFlag()
{
    atexit(MarkSecondaryPathfinderCleanup);
}

void MarkSecondaryPathfinderCleanup()
{
    if (!(g_tilePathfinderCleanupBits & kSecondaryCleanupBit))
        g_tilePathfinderCleanupBits |= kSecondaryCleanupBit;
}

CVXTilePathfinder::CVXTilePathfinder()
{
    const int worldWidth = static_cast<int>(
        static_cast<unsigned int>(g_world->bounds.right) -
        static_cast<unsigned int>(g_world->bounds.left) + 1u);
    tilesPerSide = worldWidth / kPathCellSize;
    const unsigned int blocksPerSide = static_cast<unsigned int>(tilesPerSide) >> kTileBlockRowShift;
    const unsigned int blockCount = blocksPerSide * blocksPerSide;
    tileBlocks = static_cast<TileSearchBlock**>(GetMemoryPool()->Allocate(blockCount * sizeof(TileSearchBlock*)));
    FillMemory(tileBlocks, 0, blockCount * sizeof(TileSearchBlock*));
    blockRowShift = 0;
    for (unsigned int shift = 1; shift < kWordBitCount; ++shift)
    {
        if (blocksPerSide == (1u << shift))
        {
            blockRowShift = shift;
            break;
        }
    }
    searchCount = 0;
    SafeLinearize = 0;
}

void CVXTilePathfinder::SearchPath(int startX, int startY, unsigned int unusedPrimaryClearance, unsigned int unusedSecondaryClearance,
                                   CVXUnit* unit, stl::vector<Point32>* path)
{
    g_pathDestinationCandidates.PrepareForPathfinding();

    ++searchCount;
    RecycleBlocks(*this, searchCount % SearchBlockReleaseInterval == 0);

    g_pathfindingUnit = unit;
    g_pathfindingMovementMask = unit ? unit->definition->stepLength : 0;
    g_tilePathSearchTarget = g_pathTargetPoint;
    g_tilePathSearchStatus = TileSearchIncomplete;
    g_activeTilePathfinder = this;

    Point32 start(startX, startY);
    Point32 startCell;
    start.ShiftRight(&startCell, PathCellShift);

    TileSearchNode* startNode = GetNode(startCell);
    startNode->position = startCell;
    startNode->cost = 0;
    startNode->estimate = EstimateCostToTarget(startCell);
    startNode->parent = nullptr;

    OpenNodeQueue openNodes;
    openNodes.Push(startNode);

    TileSearchNode* closest = startNode;
    unsigned int closestEstimate = startNode->estimate;
    TileSearchNode* reached = nullptr;
    for (int visited = 0; !openNodes.IsEmpty() && visited < SearchNodeLimit; ++visited)
    {
        TileSearchNode* current = openNodes.Pop();

        const Point32* destination = static_cast<const Point32*>(
            g_pathDestinationCandidates.GetCell(current->position.x, current->position.y));
        if (destination && destination->x >= 0)
        {
            g_tilePathEndpoint = *destination;
            g_tilePathSearchStatus = TileSearchReached;
            reached = current;
            break;
        }
        if (!g_tilePathSearchContinuationGate)
        {
            g_tilePathSearchStatus = TileSearchInterrupted;
            break;
        }

        VisitNeighbors(openNodes, current);

        if (current->estimate < closestEstimate)
        {
            closest = current;
            closestEstimate = current->estimate;
        }
        current->estimate = ClosedEstimate;
    }

    TileSearchNode* endpoint = reached;
    if (!reached && unit)
    {
        endpoint = FindStandableNode(closest, unit, start);
    }
    else if (!reached)
    {
        endpoint = closest;
        g_tilePathEndpoint = GetNodeCenter(*closest);
    }
    AppendRoute(*path, endpoint);
}

// Compiler gap: not proven equal to the original (different: 198 of 200 trials agree. First difference: memory at 0x200144: original leaves 0x10020301, rebuilt leaves 0x10020300). The game runs the original machine code for this function.
unsigned int CVXTilePathfinder::FindPath(int x, int y, unsigned int directPathOption3,
    unsigned int directPathOption4, CVXUnit* unit, CVXPath* resultPath)
{
    CVXSPath* path = static_cast<CVXSPath*>(resultPath);
    path->points.erase(path->points.begin(), path->points.end());
    g_pathDestinationCandidates.PrepareForPathfinding();
    const Point32 start(x, y);
    if (BuildDirectPathToNearestCandidate(start, directPathOption3, directPathOption4, unit, path))
    {
        return path->pathleft != 0;
    }

    SpatialBitReference reference;
    g_world->coverageGrid.GetBitReference(&reference, start.x, start.y);
    const bool wasClear = ((*reference.word >> (reference.bitIndex & WordBitIndexMask)) & 1u) == 0;
    g_world->coverageGrid.GetBitReference(&reference, start.x, start.y);
    *reference.word &= ~(1u << (reference.bitIndex & WordBitIndexMask));

    stl::vector<Point32> tilePath;
    SearchPath(start.x, start.y, directPathOption3, directPathOption4, unit, &tilePath);
    SmoothAndConvertPath(&tilePath, &path->points, SafeLinearize);
    path->points.push_back(Point32(g_tilePathEndpoint.x, static_cast<int>(g_tilePathEndpointY)));
    path->points.front() = start;
    path->destinationState = g_tilePathSearchStatus;
    const unsigned int targetCount = static_cast<unsigned int>(
        g_pathTargetPointsEnd - g_pathTargetPointsBegin);
    if (targetCount == 0)
    {
        path->destinationState = NoPathTargetsState;
    }

    RestoreStartCellOccupancy(g_world->coverageGrid, start, wasClear);
    path->RecalculateLength();
    return path->pathleft != 0;
}

void CVXTilePathfinder::RemoveObstacle(void* obstacle)
{
    static_cast<CVXGate*>(obstacle)->RestoreSavedPassageBits();
}

void CVXTilePathfinder::AddObstacle(void* obstacle)
{
    static_cast<CVXGate*>(obstacle)->SaveAndBlockPassage();
}

void CVXTilePathfinder::Persist(CVXPersistStream* stream)
{
    stream->SerializeUnsignedInt(&SafeLinearize, "SafeLinearize");
    if (stream->loading == kPersistLoadingMode)
    {
        searchCount = 0;
    }
}
