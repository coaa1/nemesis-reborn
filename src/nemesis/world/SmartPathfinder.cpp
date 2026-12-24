#include "world/SmartPathfinder.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/SortRecords.h"
#include "base/StandardContainers.h"
#include "base/Strings.h"
#include "game/Gate.h"
#include "game/ScriptMap.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/PersistentUintVector.h"
#include "resource/XmlParser.h"
#include "world/GridStorage.h"
#include "world/PackedTwoBitGrid.h"
#include "world/PackedWordGrid.h"
#include "world/Path.h"
#include "world/PathArea.h"
#include "world/Pathfinder.h"
#include "world/SmartPathGraph.h"
#include "world/SmartPathfinderBuilder.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainPassability.h"
#include "world/UnitPathDestination.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/vector.h"

namespace
{
enum
{
    TilesPerPathCell = 16,
    BitsPerByte = 8,
    DirectionBitsPerCell = 2,
    AreaBlockSide = 4,
    AreaBitsPerBlock = 16,
    // A route is reported with an estimate for its heap-allocated points, not just its own size.
    EstimatedBytesPerRoute = 24
};

unsigned int SmartPathfinderMemoryUsage(const SmartPathfinderData& state)
{
    constexpr unsigned int BitsPerByte = 8;
    constexpr unsigned int BitsPerWord = 32;
    constexpr unsigned int BitsPerArea = 16;
    constexpr unsigned int AreaBlockSide = 4;
    constexpr unsigned int BitsPerDirection = 2;
    constexpr unsigned int EstimatedBytesPerRoute = 24;

    unsigned int memoryUsed =
        ((state.areaGrid.height * BitsPerArea / AreaBlockSide) * state.areaGrid.width) / BitsPerWord;
    memoryUsed += static_cast<unsigned int>(state.routes.size()) * EstimatedBytesPerRoute;
    memoryUsed += static_cast<unsigned int>(state.nodes.size()) * sizeof(SmartPathNode);
    memoryUsed += static_cast<unsigned int>(state.mixedAreaBlocks.size()) * sizeof(AreaTileBlock);
    memoryUsed += static_cast<unsigned int>(state.linkPointCount) * sizeof(IntPair);
    memoryUsed += (state.directionGrid.height * state.directionGrid.width * BitsPerDirection) / BitsPerByte;
    return memoryUsed;
}

const unsigned int PathCellShift = 4;
const int PathCellCenterOffset = 8;
const unsigned char ExitCallbackRegistered = 1;
const int PersistLoadingMode = 1;
const unsigned int PathRepeatCheckThreshold = 100;
const unsigned int SpatialWordShift = 5;
const unsigned int SpatialOccupancyMask = 1u;
const unsigned int SpatialBitMask = (1u << SpatialWordShift) - 1;
const unsigned int DirectionCellIndexShift = 4;
const unsigned int DirectionCellIndexMask = (1u << DirectionCellIndexShift) - 1;
const unsigned int DirectionMask = (1u << DirectionBitsPerCell) - 1;

enum PathDirection
{
    PathWest,
    PathEast,
    PathNorth,
    PathSouth
};

Point32 GetPathCellCenter(Point32 cell)
{
    Point32 scaled;
    Point32 center;
    const Point32 offset(PathCellCenterOffset, PathCellCenterOffset);
    cell.ShiftLeft(&scaled, PathCellShift)->Add(&center, &offset);
    return center;
}

bool IsSmartPathCellBlocked(const IntPair& cell)
{
    const Point32 position(cell.x, cell.y);
    Point32 center;
    Point32* coordinates = PathCellToWorldCenter(&center, &position);
    SpatialBitReference reference;
    SpatialBitReference* bit = g_world->coverageGrid.GetBitReference(
        &reference, coordinates->x, coordinates->y);
    return ((*bit->word >> (bit->bitIndex & SpatialBitMask)) & SpatialOccupancyMask) != 0;
}

constexpr unsigned int AreaIdentifierMask = 0xffffu;
constexpr unsigned int InvalidAreaIdentifier = AreaIdentifierMask;
constexpr unsigned int AreaCenterShift = 4;
constexpr int AreaCenterOffset = 8;
constexpr unsigned int GridAllocationAlignment = 32;

unsigned int* AlignGridStorage(void* allocation)
{
    const size_t address = reinterpret_cast<size_t>(allocation);
    const size_t alignedAddress = (address + GridAllocationAlignment)
        & ~static_cast<size_t>(GridAllocationAlignment - 1);
    return reinterpret_cast<unsigned int*>(alignedAddress);
}

PackedGridStorage MakeDirectionGrid(unsigned int sideLength)
{
    PackedGridStorage grid;
    grid.width = sideLength;
    grid.height = 0;
    GridLayout1x2 layout;
    layout.InitializeDimensions(sideLength, sideLength);
    grid.rowWordStride = layout.wordStride;
    grid.maxCellX = layout.maxCellX;
    grid.maxCellY = layout.maxCellY;
    if (grid.height == 0)
    {
        grid.height = grid.width;
    }
    const unsigned int bytes = ((grid.height * grid.width << 1) >> 3) + GridAllocationAlignment;
    grid.allocation = GetMemoryPool()->Allocate(bytes);
    grid.data = AlignGridStorage(grid.allocation);
    FillMemory(grid.allocation, 0, bytes);
    return grid;
}

PackedGridStorage MakeAreaGrid(unsigned int sideLength)
{
    PackedGridStorage grid;
    grid.width = sideLength;
    grid.height = 0;
    GridLayout4x16 layout;
    layout.InitializeDimensions(sideLength, sideLength);
    grid.rowWordStride = layout.rowStrideWords;
    grid.maxCellX = layout.maxCellX;
    grid.maxCellY = layout.maxCellY;
    if (grid.height == 0)
    {
        grid.height = grid.width;
    }
    const unsigned int bytes = ((((grid.height << 4) >> 2) * grid.width) >> 5) + GridAllocationAlignment;
    grid.allocation = GetMemoryPool()->Allocate(bytes);
    grid.data = AlignGridStorage(grid.allocation);
    FillMemory(grid.allocation, 0, bytes);
    return grid;
}

const unsigned int NoArea = 0xffffu;
const unsigned int MixedAreaTag = 0x8000u;
const int GridBorder = 2;
const int RouteEndpointCount = 2;
const int WorldTileShift = 4;
const unsigned int AreaBits = 16;
const unsigned int PathLengthFractionBits = 16;
const unsigned int DirectionBits = 2;
const unsigned int DirectionsPerWord = 16;
const unsigned int PredecessorDistance = 0x10000u;

enum PredecessorDirection
{
    PredecessorLeft,
    PredecessorRight,
    PredecessorUp,
    PredecessorDown
};

const int PathCellSize = 16;
const int AreaGridBorder = 2;
const unsigned int MixedAreaBase = 0x8000;
const unsigned int AreaIdMask = 0xffff;
const int MixedAreaSide = 4;
const unsigned int UnreachedPathCost = ~0u;
const unsigned int ClosedSearchHeuristic = ~0u;
const unsigned int RegionSearchLimit = 65536;

enum PathDestinationState
{
    DestinationReached = 0,
    NoDestinationCandidates = 1,
    DestinationUnreachable = 2
};

unsigned int DecodeRegionAtPoint(
    SmartPathfinderData* graph, Point32 position, Point32* convertedCell = nullptr)
{
    Point32 cell;
    WorldToPathCell(&cell, &position);
    if (convertedCell)
    {
        *convertedCell = cell;
    }
    const int tileX = cell.x - AreaGridBorder;
    const int tileY = cell.y - AreaGridBorder;
    PackedGridCellReference storage;
    const PackedGridCellReference* reference = graph->areaGrid.GetCellReference(&storage, tileX, tileY);
    unsigned int area = (*reference->word >> (reference->bitOffset & 31)) & AreaIdMask;
    if (area >= MixedAreaBase)
    {
        area = graph->mixedAreaBlocks[area - MixedAreaBase].cells[
            tileX % MixedAreaSide][tileY % MixedAreaSide];
    }
    return area;
}

void SetStationaryPath(CVXSPath& path, Point32 position, unsigned int destinationState)
{
    path.points.clear();
    path.points.push_back(position);
    path.points.push_back(position);
    path.destinationState = destinationState;
}

struct RegionSearchPriority
{
    bool operator()(const SmartPathSearchRecord* left, const SmartPathSearchRecord* right) const
    {
        return left->cost + left->heuristic > right->cost + right->heuristic;
    }
};

unsigned int RegionSearchHeuristic(const SmartPathNode& node)
{
    return static_cast<unsigned int>(static_cast<long long>(CalculateEuclideanDistance(
        node.position.x, node.position.y, g_regionSearchHeuristicTarget.x, g_regionSearchHeuristicTarget.y)));
}

Point32 ToPathPoint(const IntPair& point)
{
    return Point32(point.x, point.y);
}

unsigned int CandidateDistance(Point32 candidate, Point32 reference)
{
    const unsigned int deltaX = static_cast<unsigned int>(candidate.x) - static_cast<unsigned int>(reference.x);
    const unsigned int deltaY = static_cast<unsigned int>(candidate.y) - static_cast<unsigned int>(reference.y);
    return IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
}
}

void* CreateSmartPathfinder()
{
    return new CVXSmartPathfinder(false);
}

void SmartPathfinderData::Persist(CVXPersistStream* archive)
{
    constexpr int WorldUnitsPerTile = 16;

    directionGrid.Persist(archive);
    areaGrid.Persist(archive);
    archive->SerializeLong(&linkPointCount, "linkpoints");
    if (archive->loading == 1)
    {
        delete tilePathfinder;
        const int worldWidth = g_world->bounds.right - g_world->bounds.left + 1;
        tilePathfinder = new CVXTilePathfinder(worldWidth / WorldUnitsPerTile);
    }
    tilePathfinder->Persist(archive);

    {
        PersistTagScope vectorScope(archive, "vector");
        unsigned int count;
        {
            XmlTagScope propertiesScope(archive, "properties");
            if (archive->loading == 0)
            {
                count = static_cast<unsigned int>(mixedAreaBlocks.size());
                archive->SerializeInt(&count, "count");
            }
            else
            {
                archive->SerializeInt(&count, "count");
                mixedAreaBlocks.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(archive, "object");
            if (archive->loading == 0)
            {
                archive->SerializeBytes(&mixedAreaBlocks[index], sizeof(AreaTileBlock), "complexarea");
            }
            else
            {
                AreaTileBlock area;
                archive->SerializeBytes(&area, sizeof(AreaTileBlock), "complexarea");
                mixedAreaBlocks.push_back(area);
            }
        }
    }

    {
        PersistTagScope vectorScope(archive, "vector");
        unsigned int count;
        {
            XmlTagScope propertiesScope(archive, "properties");
            if (archive->loading == 0)
            {
                count = static_cast<unsigned int>(nodes.size());
                archive->SerializeInt(&count, "count");
            }
            else
            {
                archive->SerializeInt(&count, "count");
                nodes.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(archive, "object");
            if (archive->loading == 0)
            {
                nodes[index].Persist(archive);
            }
            else
            {
                SmartPathNode node;
                node.Persist(archive);
                nodes.push_back(node);
            }
        }
    }
    PersistPathAreaRouteVector(&routes, archive);
    PersistUshortPersistentVectorMap(archive, &gateData, "gatedata", "gatedataitem");
}

void CVXSmartPathfinder::Persist(CVXPersistStream* stream)
{
    unsigned char hasData = data != nullptr;
    stream->SerializeUChar(&hasData, "pdataisnull");
    if (!hasData)
    {
        return;
    }
    if (stream->loading == PersistLoadingMode)
    {
        data = new SmartPathfinderData(0);
    }
    data->Persist(stream);
}

SmartPathfinderData::SmartPathfinderData(
    int areaCount, const PathAreaGrid* sourceGrid, const stl::vector<IntPair>* areaCenters, unsigned char initialize)
    : directionGrid(MakeDirectionGrid(sourceGrid->size)), areaGrid(MakeAreaGrid(sourceGrid->size))
{
    nodes.resize(areaCount, SmartPathNode());
    for (int area = 0; area < areaCount; ++area)
    {
        Point32 scaledCenter;
        const IntPair& center = (*areaCenters)[area];
        Point32 centerPosition(center.x, center.y);
        centerPosition.ShiftLeft(&scaledCenter, AreaCenterShift);
        const Point32 centerOffset(AreaCenterOffset, AreaCenterOffset);
        Point32 position;
        scaledCenter.Add(&position, &centerOffset);
        nodes[area].position = position;
        nodes[area].id = static_cast<unsigned short>(area);
    }

    tilePathfinder = new CVXTilePathfinder();
    tilePathfinder->SafeLinearize = 1;
    linkPointCount = 0;
    if (initialize)
    {
        BuildDirectionData(areaCount, sourceGrid);
        BuildPointToAreaData(areaCount, sourceGrid);
        BuildConnections(areaCount, sourceGrid);
    }
}

SmartPathfinderData::SmartPathfinderData(int forLoading)
    : tilePathfinder(nullptr), directionGrid(), areaGrid(), mixedAreaBlocks(), nodes(), routes(),
      gateData(stl::less<unsigned short>())
{
}

void SmartPathfinderData::BuildDirectionData(int unused, const PathAreaGrid* sourceGrid)
{
    for (int y = GridBorder; y < sourceGrid->size - GridBorder; ++y)
    {
        for (unsigned int x = GridBorder; static_cast<int>(x) < sourceGrid->size - GridBorder; ++x)
        {
            const unsigned int index = sourceGrid->size * y + x;
            const unsigned int predecessor = sourceGrid->cells[index] - PredecessorDistance;
            unsigned int direction;
            if (sourceGrid->cells[index - 1] == predecessor)
                direction = PredecessorLeft;
            else if (sourceGrid->cells[index + 1] == predecessor)
                direction = PredecessorRight;
            else if (sourceGrid->cells[(y - 1) * sourceGrid->size + x] == predecessor)
                direction = PredecessorUp;
            else
                direction = PredecessorDown;

            unsigned int& word = directionGrid.data[directionGrid.rowWordStride * y + (x >> 4)];
            const unsigned int shift = (x & (DirectionsPerWord - 1)) * DirectionBits;
            word = (word & ~(((1u << DirectionBits) - 1) << shift)) | (direction << shift);
        }
    }
}

void SmartPathfinderData::BuildPointToAreaData(int unused, const PathAreaGrid* sourceGrid)
{
    for (int y = GridBorder; y < sourceGrid->size - GridBorder; y += AreaBlockSide)
    {
        for (int x = GridBorder; x < sourceGrid->size - GridBorder; x += AreaBlockSide)
        {
            const unsigned int index = areaGrid.rowWordStride * (static_cast<unsigned int>(y - GridBorder) >> 2)
                + (static_cast<unsigned int>(x - GridBorder) >> 3);
            const unsigned int shift = ((static_cast<unsigned int>(x - GridBorder) >> 2) & 1u) * AreaBits;
            areaGrid.data[index] |= NoArea << shift;
        }
    }

    int blockCount = 0;
    for (int y = GridBorder; y < sourceGrid->size - GridBorder; ++y)
    {
        const unsigned int blockRow = static_cast<unsigned int>(y - GridBorder) >> 2;
        unsigned int nextTag = blockCount + MixedAreaTag;
        for (int x = GridBorder; x < sourceGrid->size - GridBorder; ++x)
        {
            const unsigned int offset = x - GridBorder;
            const unsigned int index = areaGrid.rowWordStride * blockRow + (offset >> 3);
            const unsigned int shift = ((offset >> 2) & 1u) * AreaBits;
            const unsigned int previous = (areaGrid.data[index] >> shift) & NoArea;
            const unsigned int value = sourceGrid->cells[sourceGrid->size * y + x] & NoArea;
            if (previous == NoArea)
            {
                areaGrid.data[index] = (areaGrid.data[index] & ~(NoArea << shift)) | (value << shift);
            }
            else if (value != NoArea && previous != value && previous < MixedAreaTag)
            {
                AreaTileBlock block;
                const int left = x - (x - GridBorder) % AreaBlockSide;
                const int top = y - (y - GridBorder) % AreaBlockSide;
                for (int row = 0; row < AreaBlockSide; ++row)
                {
                    for (int column = 0; column < AreaBlockSide; ++column)
                    {
                        block.cells[column][row] =
                            static_cast<unsigned short>(
                                sourceGrid->cells[sourceGrid->size * (top + row) + left + column]);
                    }
                }
                mixedAreaBlocks.push_back(block);
                const unsigned int packedIndex = areaGrid.rowWordStride * blockRow + (offset >> 3);
                areaGrid.data[packedIndex] =
                    (areaGrid.data[packedIndex] & ~(NoArea << shift)) | (nextTag << shift);
                ++blockCount;
                ++nextTag;
            }
        }
    }
}

void SmartPathfinderData::ConnectAreas(int firstArea, int secondArea)
{
    if (firstArea == secondArea || secondArea == NoArea || secondArea >= static_cast<int>(MixedAreaTag))
        return;

    if (firstArea > secondArea)
        stl::swap(firstArea, secondArea);

    SmartPathNode& lower = nodes[firstArea];
    SmartPathNode& upper = nodes[secondArea];
    for (unsigned int index = 0; index < lower.links.size(); ++index)
    {
        if (lower.links[index].destinationNode == static_cast<unsigned short>(secondArea))
            return;
    }

    const unsigned short routeIndex = static_cast<unsigned short>(routes.size());
    lower.links.push_back(SmartPathLink{static_cast<unsigned short>(secondArea), routeIndex});
    upper.links.push_back(SmartPathLink{static_cast<unsigned short>(firstArea), routeIndex});

    CVXSPath search;
    g_pathDestinationCandidates.ResetAroundPoint(upper.position.x, upper.position.y, 0, 0);
    g_pathDestinationCandidates.AddPoint(upper.position.x, upper.position.y);
    tilePathfinder->FindPath(lower.position.x, lower.position.y, 0, 0, 0, &search);
    linkPointCount += static_cast<int>(search.points.size()) - RouteEndpointCount;

    PathAreaRoute route;
    route.pathLength = static_cast<unsigned short>(search.pathleft >> PathLengthFractionBits);
    route.closedForReconstruction = 0;
    for (unsigned int index = 1; index < search.points.size() - 1; ++index)
        route.path.push_back(IntPair{search.points[index].x, search.points[index].y});
    routes.push_back(route);
}

void SmartPathfinderData::ConnectGridRow(const Rect32* bounds, int row, const PathAreaGrid* grid)
{
    for (int column = bounds->left; column <= bounds->right; ++column)
    {
        const unsigned int area = grid->cells[row * grid->size + column] & AreaIdentifierMask;
        if (area == InvalidAreaIdentifier)
        {
            continue;
        }
        ConnectAreas(area, grid->cells[row * grid->size + column - 1] & AreaIdentifierMask);
        ConnectAreas(area, grid->cells[(row - 1) * grid->size + column] & AreaIdentifierMask);
        ConnectAreas(area, grid->cells[row * grid->size + column + 1] & AreaIdentifierMask);
        ConnectAreas(area, grid->cells[(row + 1) * grid->size + column] & AreaIdentifierMask);
    }
}

void SmartPathfinderData::FindShortcutConnections(int nodeCount, stl::vector<IntPair>* nodePairs, char apply)
{
    for (int first = 0; first < nodeCount; ++first)
    {
        for (unsigned int outer = 0; outer < nodes[first].links.size(); ++outer)
        {
            const SmartPathLink link = nodes[first].links[outer];
            const unsigned int middle = link.destinationNode;
            const int firstWeight = routes[link.connectionIndex].pathLength;
            for (unsigned int inner = 0; inner < nodes[middle].links.size(); ++inner)
            {
                const SmartPathLink next = nodes[middle].links[inner];
                const unsigned int last = next.destinationNode;
                const int totalWeight = firstWeight + routes[next.connectionIndex].pathLength;
                const unsigned int dx = static_cast<unsigned int>(nodes[first].position.x)
                    - static_cast<unsigned int>(nodes[last].position.x);
                const unsigned int dy = static_cast<unsigned int>(nodes[first].position.y)
                    - static_cast<unsigned int>(nodes[last].position.y);
                const int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
                if (static_cast<double>(distance) * g_pathShortcutDistanceFactor < static_cast<double>(totalWeight))
                    nodePairs->push_back(IntPair{first, static_cast<int>(last)});
            }
        }
    }

    if (apply)
    {
        for (unsigned int index = 0; index < nodePairs->size(); ++index)
            ConnectAreas((*nodePairs)[index].x, (*nodePairs)[index].y);
    }
}

void SmartPathfinderData::BuildConnections(int nodeCount, const PathAreaGrid* grid)
{
    constexpr int GridBorder = 2;
    const int lastInteriorTile = grid->size - GridBorder - 1;
    const Rect32 bounds(GridBorder, GridBorder, lastInteriorTile, lastInteriorTile);
    for (int row = GridBorder; row <= bounds.bottom; ++row)
    {
        ConnectGridRow(&bounds, row, grid);
    }
    stl::vector<IntPair> nodePairs;
    FindShortcutConnections(nodeCount, &nodePairs, 1);
}

unsigned int SmartPathfinderData::GetAreaIndexAtPosition(int x, int y)
{
    const int tileX = (x >> WorldTileShift) - GridBorder;
    const int tileY = (y >> WorldTileShift) - GridBorder;
    const unsigned int packedIndex = (static_cast<unsigned int>(tileY) >> 2) * areaGrid.rowWordStride
        + (static_cast<unsigned int>(tileX) >> 3);
    const unsigned int shift = ((static_cast<unsigned int>(tileX) >> 2) & 1u) * AreaBits;
    const unsigned int block = (areaGrid.data[packedIndex] >> shift) & NoArea;
    if (block < MixedAreaTag)
        return block;

    return mixedAreaBlocks[block - MixedAreaTag].cells[tileX % AreaBlockSide][tileY % AreaBlockSide];
}

void RegisterExitFlagSetter()
{
    atexit(SetExitCallbackFlag);
}

void SetExitCallbackFlag()
{
    const unsigned char flags = g_exitCallbackFlags;
    if ((flags & ExitCallbackRegistered) != 0)
    {
        return;
    }
    g_exitCallbackFlags = static_cast<unsigned char>(flags | ExitCallbackRegistered);
}

const char* CVXSmartPathfinder::GetClassName()
{
    return g_smartPathfinderClassName;
}

void* CVXSmartPathfinder::CastTo(const char* className)
{
    if (className == g_smartPathfinderClassName)
    {
        return this;
    }
    return CVXPathfinder::CastTo(className);
}

CVXSmartPathfinder::CVXSmartPathfinder(bool buildPathfinder)
{
    BlockMapBorders();
    if (!buildPathfinder)
    {
        data = nullptr;
        return;
    }

    SmartPathfinderInit* workspace = new SmartPathfinderInit;
    while (workspace->AdvanceRegionBuild())
    {
    }
    data = new SmartPathfinderData(workspace->areaCount, &workspace->grid, &workspace->areaCenters, true);
    FormatSharedString("Memory used by smart pathfinder data structure: %d\n", SmartPathfinderMemoryUsage(*data));
    delete workspace;
}

void CVXSmartPathfinder::AppendConnectionPath(stl::vector<IntPair>* output, int fromNode, int toNode)
{
    const SmartPathNode& node = data->nodes[fromNode];
    output->push_back(IntPair{node.position.x, node.position.y});
    const short destination = static_cast<short>(toNode);
    const auto connection = stl::find_if(node.links.begin(), node.links.end(),
        [destination](const SmartPathLink& link)
        {
            return static_cast<short>(link.destinationNode) == destination;
        });
    const stl::vector<IntPair>& path = data->routes[connection->connectionIndex].path;
    if (fromNode < toNode)
    {
        for (const IntPair& point : path)
        {
            output->push_back(point);
        }
    }
    else
    {
        for (auto point = path.rbegin(); point != path.rend(); ++point)
        {
            output->push_back(*point);
        }
    }
}

int CVXSmartPathfinder::AppendPathToNode(
    stl::vector<IntPair>* output, Point32 start, unsigned int destinationNode, int reverse)
{
    stl::vector<IntPair> path;
    Point32 current;
    Point32 destination;
    start.ShiftRight(&current, PathCellShift);
    data->nodes[destinationNode].position.ShiftRight(&destination, PathCellShift);
    path.push_back(IntPair{start.x, start.y});

    while (current.x != destination.x || current.y != destination.y)
    {
        const unsigned int cellX = static_cast<unsigned int>(current.x);
        const unsigned int cellY = static_cast<unsigned int>(current.y);
        const unsigned int direction = (data->directionGrid.data[
            data->directionGrid.rowWordStride * cellY + (cellX >> DirectionCellIndexShift)]
            >> ((cellX & DirectionCellIndexMask) * DirectionBitsPerCell)) & DirectionMask;
        switch (direction)
        {
        case PathWest:
            current.x = static_cast<int>(cellX - 1);
            break;
        case PathEast:
            current.x = static_cast<int>(cellX + 1);
            break;
        case PathNorth:
            current.y = static_cast<int>(cellY - 1);
            break;
        case PathSouth:
            current.y = static_cast<int>(cellY + 1);
            break;
        }

        if (path.size() > PathRepeatCheckThreshold)
        {
            const Point32 candidate = GetPathCellCenter(current);
            if (stl::find_if(path.begin(), path.end(), [&candidate](const IntPair& point)
                {
                    return point.x == candidate.x && point.y == candidate.y;
                }) != path.end())
            {
                return 0;
            }
        }

        const Point32 candidate = GetPathCellCenter(current);
        path.push_back(IntPair{candidate.x, candidate.y});
    }

    if (!reverse)
    {
        for (const IntPair& point : path)
        {
            output->push_back(point);
        }
    }
    else
    {
        for (auto point = path.rbegin(); point != path.rend(); ++point)
        {
            output->push_back(*point);
        }
    }
    return 1;
}

void CVXSmartPathfinder::RerouteBlockedPathSegments(
    stl::vector<IntPair>* input, stl::vector<IntPair>* output)
{
    unsigned int index = 0;
    while (index < input->size())
    {
        const IntPair point = (*input)[index];
        if (!IsSmartPathCellBlocked(point))
        {
            output->push_back((*input)[index]);
            ++index;
            continue;
        }

        const IntPair previous = (*input)[index - 1];
        IntPair blocked = (*input)[index];
        while (IsSmartPathCellBlocked(blocked))
        {
            ++index;
            if (index == input->size())
            {
                return;
            }
            blocked = (*input)[index];
        }

        const IntPair next = (*input)[index];
        stl::vector<Point32> detour;
        const Point32 resetCenter = GetPathCellCenter(Point32(next.x, next.y));
        g_pathDestinationCandidates.ResetAroundPoint(resetCenter.x, resetCenter.y, 0, nullptr);
        const Point32 targetCenter = GetPathCellCenter(Point32(next.x, next.y));
        g_pathDestinationCandidates.AddPoint(targetCenter.x, targetCenter.y);
        const Point32 start = GetPathCellCenter(Point32(previous.x, previous.y));
        data->tilePathfinder->SearchPath(start.x, start.y, 0, 0, nullptr, &detour);
        for (unsigned int detourIndex = 1; detourIndex < static_cast<unsigned int>(detour.size()) - 1; ++detourIndex)
        {
            const Point32& detourPoint = detour[detourIndex];
            output->push_back(IntPair{detourPoint.x, detourPoint.y});
        }
    }
}

unsigned int CVXSmartPathfinder::FindPath(
    int x, int y, unsigned int firstDirectPathOption, unsigned int secondDirectPathOption,
    CVXUnit* unit, CVXPath* resultPath)
{
    data->tilePathfinder->SafeLinearize = 0;
    for (SmartPathNode& node : data->nodes)
    {
        node.isDestination = false;
        node.isNearStart = false;
        node.search.heuristic = 0;
        node.search.cost = UnreachedPathCost;
    }

    g_pathDestinationCandidates.PrepareForPathfinding();
    CVXSPath& pathResult = *static_cast<CVXSPath*>(resultPath);
    pathResult.points.clear();

    const Point32 original(x, y);
    Point32 start = original;
    SpatialBitReference coverage;
    g_world->coverageGrid.GetBitReference(&coverage, x, y);
    if (((*coverage.word >> (coverage.bitIndex & 31)) & 1) != 0)
    {
        const Point32 recoveryOffsets[] =
        {
            {0, PathCellSize}, {0, -PathCellSize}, {PathCellSize, 0}, {-PathCellSize, 0},
            {0, 2 * PathCellSize}, {0, -2 * PathCellSize},
            {2 * PathCellSize, 0}, {-2 * PathCellSize, 0},
            {PathCellSize, PathCellSize}, {-PathCellSize, -PathCellSize},
            {PathCellSize, -PathCellSize}, {-PathCellSize, PathCellSize}
        };
        bool recovered = false;
        for (const Point32& offset : recoveryOffsets)
        {
            Point32 candidate(x + offset.x, y + offset.y);
            if (!candidate.IsInside(&g_world->bounds))
            {
                continue;
            }

            SpatialBitReference candidateCoverage;
            SpatialBitReference* candidateReference = g_world->coverageGrid.GetBitReference(
                &candidateCoverage, candidate.x, candidate.y);
            if (((*candidateReference->word >> (candidateReference->bitIndex & 31)) & 1) == 0)
            {
                start = candidate;
                recovered = true;
                break;
            }
        }
        if (!recovered)
        {
            pathResult.points.push_back(start);
            pathResult.points.push_back(start);
            pathResult.destinationState = DestinationUnreachable;
            return 0;
        }
    }

    Point32 startCell;
    const unsigned int startRegionId = DecodeRegionAtPoint(data, start, &startCell);
    SmartPathNode* startRegion = &data->nodes[startRegionId];
    startRegion->isNearStart = true;
    for (const SmartPathLink& link : startRegion->links)
    {
        data->nodes[link.destinationNode].isNearStart = true;
    }

    bool hasNearbyDestination = false;
    for (unsigned int index = 0; index < static_cast<unsigned int>(
        g_pathTargetPointsEnd - g_pathTargetPointsBegin); ++index)
    {
        const unsigned int regionId = DecodeRegionAtPoint(data, g_pathTargetPointsBegin[index]);
        SmartPathNode& node = data->nodes[regionId];
        node.isDestination = true;
        if (node.isNearStart)
        {
            hasNearbyDestination = true;
        }
    }

    if (g_pathTargetPointsBegin == g_pathTargetPointsEnd)
    {
        Point32 target = g_pathTargetPoint;
        Point32 targetCell;
        WorldToPathCell(&targetCell, &target);
        if (targetCell.x >= AreaGridBorder && targetCell.y >= AreaGridBorder &&
            target.x <= g_world->bounds.right && target.y <= g_world->bounds.bottom &&
            IsPathCellPassable(targetCell.x, targetCell.y))
        {
            const unsigned int regionId = DecodeRegionAtPoint(data, g_pathTargetPoint);
            data->nodes[regionId].isDestination = true;
        }
    }

    if (hasNearbyDestination && start.x == original.x && start.y == original.y)
    {
        return data->tilePathfinder->FindPath(
            original.x, original.y, firstDirectPathOption, secondDirectPathOption, unit, resultPath);
    }
    if (BuildDirectPathToNearestCandidate(
        original, firstDirectPathOption, secondDirectPathOption, unit, &pathResult))
    {
        return pathResult.pathleft != 0;
    }

    g_regionSearchHeuristicTarget = g_pathTargetPoint;
    g_activeRegionSearchGraph = data;

    stl::vector<SmartPathSearchRecord*> openRegions;
    unsigned int remaining = RegionSearchLimit;
    SmartPathSearchRecord* current = &startRegion->search;
    current->node = startRegion;
    current->cost = 0;
    current->heuristic = RegionSearchHeuristic(*startRegion);
    current->parent = nullptr;
    openRegions.push_back(current);
    stl::push_heap(openRegions.begin(), openRegions.end(), RegionSearchPriority());
    SmartPathSearchRecord* nearest = current;
    unsigned int nearestHeuristic = current->heuristic;

    for (;;)
    {
        if (openRegions.empty())
        {
            current = nullptr;
            break;
        }

        current = openRegions.front();
        stl::pop_heap(openRegions.begin(), openRegions.end(), RegionSearchPriority());
        openRegions.pop_back();
        if (!current)
        {
            break;
        }
        if (remaining-- == 0)
        {
            current = nullptr;
            break;
        }
        if (current->node->isDestination)
        {
            break;
        }

        for (const SmartPathLink& link : current->node->links)
        {
            SmartPathfinderData* graph = g_activeRegionSearchGraph;
            const PathAreaRoute& route = graph->routes[link.connectionIndex];
            if (route.closedForReconstruction)
            {
                continue;
            }

            SmartPathNode& nextRegion = graph->nodes[link.destinationNode];
            SmartPathSearchRecord& next = nextRegion.search;
            const unsigned int cost = current->cost + route.pathLength;
            if (next.cost <= cost)
            {
                continue;
            }

            const bool queued = next.heuristic != 0 && next.heuristic != ClosedSearchHeuristic;
            next.node = &nextRegion;
            next.cost = cost;
            next.parent = current;
            if (!queued)
            {
                next.heuristic = RegionSearchHeuristic(nextRegion);
                openRegions.push_back(&next);
                stl::push_heap(openRegions.begin(), openRegions.end(), RegionSearchPriority());
            }
        }
        if (current->heuristic < nearestHeuristic)
        {
            nearest = current;
            nearestHeuristic = current->heuristic;
        }
        current->heuristic = ClosedSearchHeuristic;
    }

    bool reachedDestination = current != nullptr;
    if (!current)
    {
        current = nearest;
    }
    if (g_pathTargetPointsBegin == g_pathTargetPointsEnd)
    {
        reachedDestination = false;
    }

    stl::vector<IntPair> corridor;
    bool corridorFailed = false;
    Point32 endpoint;
    if (reachedDestination)
    {
        const Point32 reference = current->parent ? current->parent->node->position : start;
        unsigned int bestDistance = UnreachedPathCost;
        unsigned int closestCandidate = static_cast<unsigned int>(startCell.x);
        for (unsigned int index = 0; index < static_cast<unsigned int>(
            g_pathTargetPointsEnd - g_pathTargetPointsBegin); ++index)
        {
            Point32 candidate = g_pathTargetPointsBegin[index];
            if (data->GetAreaIndexAtPosition(candidate.x, candidate.y) != current->node->id)
            {
                continue;
            }

            candidate = g_pathTargetPointsBegin[index];
            if (CandidateDistance(candidate, reference) < bestDistance)
            {
                candidate = g_pathTargetPointsBegin[index];
                bestDistance = CandidateDistance(candidate, reference);
                closestCandidate = index;
            }
        }
        const Point32 candidate = g_pathTargetPointsBegin[closestCandidate];
        if (!AppendPathToNode(&corridor, candidate, current->node->id, 0))
        {
            corridorFailed = true;
        }
        endpoint = g_pathTargetPointsBegin[closestCandidate];
    }
    else
    {
        GridValueSearch projection;
        projection.target = current->node->id;
        projection.data = data;
        projection.found = 0;
        const Point32 center = current->node->position;
        FindMatchingGridValueAlongLine(
            g_pathTargetPoint.x / PathCellSize, g_pathTargetPoint.y / PathCellSize,
            center.x / PathCellSize, center.y / PathCellSize, &projection);
        if (projection.found)
        {
            if (!AppendPathToNode(&corridor, projection.position, current->node->id, 0))
            {
                corridorFailed = true;
            }
            endpoint = projection.position;
        }
        else
        {
            endpoint = center;
        }
    }

    unsigned int previousRegionId = current->node->id;
    for (SmartPathSearchRecord* parent = current->parent; parent; parent = current->parent)
    {
        current = parent;
        AppendConnectionPath(&corridor, previousRegionId, current->node->id);
        previousRegionId = current->node->id;
    }
    const Point32 center = current->node->position;
    corridor.push_back({center.x, center.y});
    if (!AppendPathToNode(&corridor, start, previousRegionId, 1))
    {
        corridorFailed = true;
    }
    g_pathfindingScratchPoints.reserve(corridor.size());
    g_pathfindingScratchPoints.clear();
    stl::transform(corridor.begin(), corridor.end(),
        stl::back_inserter(g_pathfindingScratchPoints), ToPathPoint);

    if (corridorFailed)
    {
        SetStationaryPath(pathResult, start, g_pathTargetPointsBegin == g_pathTargetPointsEnd
            ? NoDestinationCandidates : DestinationUnreachable);
        return 0;
    }

    stl::vector<IntPair> raster;
    stl::vector<IntPair> path;
    stl::vector<IntPair>* rasterOutput = &raster;
    for (unsigned int segment = static_cast<unsigned int>(corridor.size()) - 1; segment >= 1; --segment)
    {
        AppendLinePoints(
            corridor[segment].x / PathCellSize, corridor[segment].y / PathCellSize,
            corridor[segment - 1].x / PathCellSize, corridor[segment - 1].y / PathCellSize, &rasterOutput);
        if (segment != 1)
        {
            raster.pop_back();
        }
    }

    RerouteBlockedPathSegments(&raster, &path);
    if (unit && !reachedDestination)
    {
        while (path.size() > 1)
        {
            const int clearance = unit->definition->stepLength;
            Point32 translated;
            Point32 lastCell = ToPathPoint(path.back());
            Point32* position = PathCellToWorldCenter(&translated, &lastCell);
            if (IsDestinationClear(unit, position->x, position->y, clearance))
            {
                break;
            }
            path.pop_back();
        }

        Point32 translated;
        if (path.size() == 1)
        {
            endpoint = original;
        }
        else
        {
            Point32 lastCell = ToPathPoint(path.back());
            endpoint = *PathCellToWorldCenter(&translated, &lastCell);
        }
    }

    stl::vector<Point32> smoothingInput;
    smoothingInput.reserve(path.size());
    stl::transform(path.begin(), path.end(), stl::back_inserter(smoothingInput), ToPathPoint);
    SmoothAndConvertPath(&smoothingInput, &pathResult.points, 0);
    pathResult.points.front() = original;
    pathResult.points.push_back(endpoint);
    pathResult.RecalculateLength();

    if (g_pathTargetPointsBegin == g_pathTargetPointsEnd)
    {
        pathResult.destinationState = NoDestinationCandidates;
    }
    else
    {
        pathResult.destinationState = reachedDestination ? DestinationReached : DestinationUnreachable;
    }
    return pathResult.pathleft != 0;
}

Point32* WorldToPathCell(Point32* destination, const Point32* source)
{
    const int x = source->x;
    const int y = source->y;
    destination->x = x >> PathCellShift;
    destination->y = y >> PathCellShift;
    return destination;
}

unsigned int IsPathCellPassable(int x, int y)
{
    const unsigned int centerX = (static_cast<unsigned int>(x) << PathCellShift) + PathCellCenterOffset;
    const unsigned int centerY = (static_cast<unsigned int>(y) << PathCellShift) + PathCellCenterOffset;
    const SpatialBitGrid& grid = g_world->coverageGrid;
    const unsigned int wordIndex = (centerY >> PathCellShift) * grid.wordsPerRow + (centerX >> (PathCellShift + SpatialWordShift));
    const unsigned int bitIndex = (centerX >> PathCellShift) & SpatialBitMask;
    return ~(grid.words[wordIndex] >> bitIndex) & SpatialOccupancyMask;
}

unsigned int CVXSmartPathfinder::GetRegionAt(int x, int y)
{
    SmartPathfinderData* graph = data;
    Point32 position(x, y);
    Point32 cell;
    position.ShiftRight(&cell, PathCellShift);

    const unsigned int tileX = static_cast<unsigned int>(cell.x) - AreaGridBorder;
    const unsigned int tileY = static_cast<unsigned int>(cell.y) - AreaGridBorder;
    const unsigned int packed = graph->areaGrid.data[
        (tileY >> 2) * graph->areaGrid.rowWordStride + (tileX >> 3)];
    unsigned int area = (packed >> (((tileX >> 2) & 1) * 16)) & AreaIdMask;
    if (area >= MixedAreaBase)
    {
        const int subX = static_cast<int>(tileX) % MixedAreaSide;
        const int subY = static_cast<int>(tileY) % MixedAreaSide;
        area = graph->mixedAreaBlocks[area - MixedAreaBase].cells[subX][subY];
    }
    return area;
}

void CVXSmartPathfinder::CollectIntersectingPassages(CVXGate* gate, PersistentUintVector* output)
{
    Point32 start;
    Point32 finish;
    gate->GetPassageStart(&start);
    gate->GetPassageEnd(&finish);

    for (int nodeIndex = 0; nodeIndex < static_cast<int>(data->nodes.size()); ++nodeIndex)
    {
        const SmartPathNode& node = data->nodes[nodeIndex];
        for (const SmartPathLink& link : node.links)
        {
            if (nodeIndex >= link.destinationNode)
            {
                continue;
            }

            const SmartPathNode& other = data->nodes[link.destinationNode];
            const PathAreaRoute& route = data->routes[link.connectionIndex];
            stl::vector<IntPair> points;
            points.push_back({node.position.x, node.position.y});
            points.insert(points.end(), route.path.begin(), route.path.end());
            points.push_back({other.position.x, other.position.y});

            Point32 intersection;
            for (unsigned int pointIndex = 0; pointIndex + 1 < points.size(); ++pointIndex)
            {
                const IntPair& first = points[pointIndex];
                const IntPair& second = points[pointIndex + 1];
                if (IntersectLineSegments(start.x, start.y, finish.x, finish.y,
                    first.x, first.y, second.x, second.y, &intersection))
                {
                    output->values.push_back(link.connectionIndex);
                    break;
                }
            }
        }
    }
}

void CVXSmartPathfinder::RemoveObstacle(void* obstacle)
{
    const CVXGate* gate = static_cast<CVXGate*>(obstacle);
    const stl::vector<unsigned int>& routeIndices = data->gateData[gate->Handle].values;
    for (unsigned int index = 0; index < routeIndices.size(); ++index)
    {
        data->routes[routeIndices[index]].closedForReconstruction = false;
    }
}

void CVXSmartPathfinder::AddObstacle(void* obstacle)
{
    CVXGate* gate = static_cast<CVXGate*>(obstacle);
    auto entry = data->gateData.find(gate->Handle);
    if (entry == data->gateData.end())
    {
        PersistentUintVector passages;
        PersistentUintVector copy(passages);
        stl::map<unsigned short, PersistentUintVector>::value_type value(gate->Handle, copy);
        entry = data->gateData.insert(value).first;
        CollectIntersectingPassages(gate, &entry->second);
    }
    for (unsigned int routeIndex : entry->second.values)
    {
        data->routes[routeIndex].closedForReconstruction = true;
    }
}
