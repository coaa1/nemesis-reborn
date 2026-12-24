#include "editor/PathfinderDebugWindow.h"

#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"
#include "world/Path.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kDebugWindowFlags = 2;
constexpr int kDebugMapScale = 16;
constexpr int kPercentageScale = 100;
constexpr int kPathCostFractionBits = 16;
constexpr unsigned int kSolidLinePattern = 0xffff;
constexpr int kBitmapCopyExtent = 32000;
constexpr int kPathFailureCost = 1000000000;
constexpr int kMaximumIncludedReferenceCost = 10000000;
constexpr unsigned int kBenchmarkSeed = 12345;
constexpr int kShortPathRange = 500;
constexpr unsigned int kShortPathSamples = 950;
constexpr unsigned int kLongPathSamples = 900;

int DebugBitmapCoordinate(int coordinate)
{
    return static_cast<short>(coordinate) / kDebugMapScale;
}

bool IsPathfindingCellBlocked(const Point32& point)
{
    const unsigned int cellX = static_cast<unsigned int>(point.x) / kDebugMapScale;
    const unsigned int cellY = static_cast<unsigned int>(point.y) / kDebugMapScale;
    constexpr unsigned int kBitsPerWord = 32;
    const unsigned int word = g_world->coverageGrid.words[
        cellY * g_world->coverageGrid.wordsPerRow + cellX / kBitsPerWord];
    return ((word >> (cellX % kBitsPerWord)) & 1u) != 0;
}

void SelectRandomUnblockedPoint(Point32& point, int extent)
{
    do
    {
        const int y = rand() % extent;
        const int x = rand() % extent;
        point = {x, y};
    }
    while (IsPathfindingCellBlocked(point));
}

enum PathfinderDebugMessage
{
    SelectPathStart = 0x111,
    SelectPathTarget = 0x112,
    InspectPathfinderArea = 0x121
};

const int PathfindingCellSize = 16;
const int PathfindingCellCenter = 8;
const unsigned int SelectedPathColor = 0xffff00;
const unsigned int ScratchPathColor = 0xff2f2f;
const unsigned int ReferencePathColor = 0x20ff20;
}

PathfinderDebugWindow::PathfinderDebugWindow()
    : CWindow(g_uiRootWindow, nullptr, kDebugWindowFlags)
{
    const Rect16 initialBounds = {256, 0, 1280, 1024};
    CWindow::SetBounds(&initialBounds, 1, 0);
    pathfinder = new CVXSmartPathfinder(true);
}

void PathfinderDebugWindow::Draw(void* renderer, Rect16* clipBounds)
{
    static_cast<CDC*>(renderer)->DrawBitmapRegion(
        g_pathfinderDebugBitmap, static_cast<unsigned short>(bounds[0]), static_cast<unsigned short>(bounds[1]),
        kBitmapCopyExtent, kBitmapCopyExtent, 0, 0, ~0u, 0);
}

void __stdcall DrawPathfinderDebugPath(stl::vector<Point32>* points, unsigned int color)
{
    CMemoryDC context(g_pathfinderDebugBitmap);
    for (unsigned int index = 0; index < points->size() - 1; ++index)
    {
        const Point32& from = (*points)[index];
        const Point32& to = (*points)[index + 1];
        context.DrawLine(
            DebugBitmapCoordinate(from.x),
            DebugBitmapCoordinate(from.y),
            DebugBitmapCoordinate(to.x),
            DebugBitmapCoordinate(to.y),
            color, kSolidLinePattern);
    }
}

__declspec(noinline) int PathfinderDebugWindow::EvaluatePathCost(CVXPathfinder* pathfinder, unsigned int drawColor)
{
    CVXSPath path;
    g_pathDestinationCandidates.ResetAroundPoint(target.x, target.y, 0, nullptr);
    g_pathDestinationCandidates.AddPoint(target.x, target.y);
    pathfinder->FindPath(start.x, start.y, 0, 0, nullptr, &path);
    if (drawColor != 0)
    {
        DrawPathfinderDebugPath(&path.points, drawColor);
    }
    const Point32& endpoint = path.points.back();
    if (endpoint.x != target.x || endpoint.y != target.y)
    {
        return kPathFailureCost;
    }
    return path.pathleft >> kPathCostFractionBits;
}

void PathfinderDebugWindow::BenchmarkPathfinders()
{
    const int extent = g_world->bounds.right - g_world->bounds.left + 1;
    srand(kBenchmarkSeed);
    int maximumDeviation = 0;
    int candidateTotal = 0;
    int referenceTotal = 0;
    for (unsigned int sample = 0; sample < kShortPathSamples; ++sample)
    {
        SelectRandomUnblockedPoint(start, extent);
        do
        {
            const int y = rand() % kShortPathRange;
            const int x = rand() % kShortPathRange;
            target = {start.x + x, start.y + y};
        }
        while (target.x < g_world->bounds.left || target.x > g_world->bounds.right ||
               target.y < g_world->bounds.top || target.y > g_world->bounds.bottom ||
               IsPathfindingCellBlocked(target));

        const int referenceCost = EvaluatePathCost(g_referencePathfinder, 0);
        const int candidateCost = EvaluatePathCost(pathfinder, 0);
        const int deviation = candidateCost * kPercentageScale / referenceCost;
        maximumDeviation = stl::max(maximumDeviation, deviation);
        if (referenceCost < kMaximumIncludedReferenceCost)
        {
            referenceTotal += referenceCost;
            candidateTotal += candidateCost;
        }
    }
    PrintConsoleFormatted(g_game->console, "*** Short (<500) path stats ***");
    PrintConsoleFormatted(g_game->console, "Deviation (avg/max): %d/%d",
        candidateTotal * kPercentageScale / referenceTotal, maximumDeviation);

    srand(kBenchmarkSeed);
    maximumDeviation = 0;
    int pathTotal = 0;
    for (unsigned int sample = 0; sample < kLongPathSamples; ++sample)
    {
        SelectRandomUnblockedPoint(start, extent);
        unsigned int distance;
        do
        {
            SelectRandomUnblockedPoint(target, extent);
            const int deltaX = start.x - target.x;
            const int deltaY = start.y - target.y;
            distance = IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
        }
        while (distance <= kShortPathRange);

        const int pathCost = EvaluatePathCost(pathfinder, 0);
        const int deviation = pathCost * kPercentageScale;
        maximumDeviation = stl::max(maximumDeviation, deviation);
        pathTotal += pathCost;
    }
    PrintConsoleFormatted(g_game->console, "*** Long (>500) path stats ***");
    PrintConsoleFormatted(g_game->console, "Deviation (avg/max): %d/%d",
        pathTotal * kPercentageScale / static_cast<int>(kLongPathSamples), maximumDeviation);
}

void PathfinderDebugWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == SelectPathStart || message == SelectPathTarget)
    {
        Point16* position = reinterpret_cast<Point16*>(argument);
        ScreenToLocal(position);
        Point32 cellOrigin(position->x * PathfindingCellSize, position->y * PathfindingCellSize);
        Point32 cellCenter(PathfindingCellCenter, PathfindingCellCenter);
        Point32 endpoint;
        cellOrigin.Add(&endpoint, &cellCenter);
        if (message == SelectPathStart)
        {
            start = endpoint;
            return;
        }

        target = endpoint;
        int pathLength = EvaluatePathCost(pathfinder, SelectedPathColor);
        DrawPathfinderDebugPath(&g_pathfindingScratchPoints, ScratchPathColor);
        EvaluatePathCost(pathfinder, SelectedPathColor);
        int comparisonLength = EvaluatePathCost(g_referencePathfinder, ReferencePathColor);
        Invalidate(nullptr, 1);
        int difference = static_cast<int>(static_cast<unsigned int>(pathLength) -
                                          static_cast<unsigned int>(comparisonLength));
        PrintConsoleFormatted(g_game->console, "Pathlen: %d/%d (+%d)", pathLength, comparisonLength, difference);
        return;
    }

    if (message != InspectPathfinderArea)
    {
        return;
    }

    if (g_pathfinderDebugBitmap)
    {
        delete g_pathfinderDebugBitmap;
        g_pathfinderDebugBitmap = nullptr;
    }
    g_pathfinderDebugBitmap = LoadBitmapFromFile("areas_ex.bmp", nullptr, 0);
    Invalidate(nullptr, 1);
    Point16* position = reinterpret_cast<Point16*>(argument);
    ScreenToLocal(position);
    unsigned int area = pathfinder->GetRegionAt(position->x * PathfindingCellSize + PathfindingCellCenter,
                                              position->y * PathfindingCellSize + PathfindingCellCenter);
    PrintConsoleFormatted(g_game->console, "Area: (%d)", area);
}
