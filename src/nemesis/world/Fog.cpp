#include "world/Fog.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/Area.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/PackedNibbleGrid.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int FogCellSize = 16;
const int FogBufferExtraColumns = 2;
const int FogBufferExtraRows = 25;
const int FogGridStep = 32;
const int FogFalloff = 96;
const int FogIntensityMask = 15;
const unsigned int VisibilityThreadId = 17;
const int ProjectionScale = 181;
const int BufferProjectionScale = 362;
const int ProjectionShift = 8;
const int FogShadeLevels = 17;
const unsigned int PackedWordBitMask = 31;
const int HighColorShift = 10;
const int FogMaskExtraCells = 2;
const int FogShadeStep = 68;
const int ColorComponentMaximum = 31;
const unsigned int GreenComponentMask = 0x03e0;
const unsigned int RedBlueComponentMask = 0x7c1f;
const unsigned int LowColorMask = 0x03ff;
const unsigned int HighColorMask = 0xfc00;
const int ColorScaleShift = 5;

Logger* GetFogLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

int FogRadialIntensity(int distance, int radius)
{
    if (distance > radius)
    {
        return 0;
    }
    if (distance < radius - FogFalloff)
    {
        return FogIntensityMask;
    }
    return static_cast<unsigned short>((radius - distance) * FogIntensityMask / FogFalloff);
}

int ProjectFogCorner(int x, int y)
{
    Point32 corner = {x, y};
    const unsigned int height = g_world->SampleHeight(&corner);
    const int projectedY =
        static_cast<int>(static_cast<unsigned int>(corner.y) * ProjectionScale) >> ProjectionShift;
    return static_cast<int>(static_cast<unsigned int>(projectedY) - height);
}

unsigned int ScaleFogColor(unsigned int color, int scale)
{
    if (scale > FogGridStep)
    {
        return color;
    }
    return (((color & GreenComponentMask) * scale >> ColorScaleShift) & GreenComponentMask)
        | (((color & RedBlueComponentMask) * scale >> ColorScaleShift) & RedBlueComponentMask);
}

enum
{
    DitherAmplitude = 32,
    DitherPatternExtent = 8,
    DitherTableExtent = 16,
    FogSortValue = 5000,
    RevealSourceReserve = 256
};

enum
{
    FogRevealExcluded = 0x08000000,
    FogMapExtent = 32768
};

const int SpatialCellSize = 256;
const int VisibilityMargin = 1024;
const unsigned short UnrevealedVisibility = 0x2000;
const unsigned short FullVisibility = 0x3c00;

unsigned int ReadFogCell(const FogCellReference& cell)
{
    return (*cell.word >> (cell.shift & 31)) & 3u;
}

int RelativeFogCoordinate(int coordinate, int origin)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) - static_cast<unsigned int>(origin))
        / FogCellSize;
}

enum FogProcessingConstants
{
    DitherPatternSide = 8,
    DitherTableSide = 16,
    InteriorRadiusThreshold = 362,
    FogBlockSize = 256,
    BufferCellSize = 16,
    InteriorFullVisibility = 0x3c00,
    WordShiftMask = 31
};

enum FogBlockState : unsigned int
{
    EmptyBlock = 0,
    OccupiedBlock = 1,
    InteriorBlock = 2,
    BlockStateMask = 3
};

void WriteBlockState(PackedGrid32x4& grid, const Point32& position, unsigned int state)
{
    const FogCellReference cell = grid.LocateCell(position.x, position.y);
    *cell.word &= ~(BlockStateMask << (cell.shift & WordShiftMask));
    *cell.word |= state << (cell.shift & WordShiftMask);
}

enum
{
    SpatialGridWidth = 128,
    RevealSearchMargin = 1024,
    FogInterpolationSteps = 4,
    TerrainProjectionScale = 181,
    TerrainProjectionShift = 8,
    FogCellShift = 4,
    FogShadeBandShift = 9,
    FogShadeLevelShift = 10,
    FullyVisibleShadeBand = 30,
    FogPatternRowMask = 7,
    PartialCellOverlap = 1,
    CompleteCellOverlap = 2,
    NoFogRun = -1
};

const unsigned short ObjectVisibilityThreshold = 0x3000;
const unsigned int FogShadeBandMask = 0xfe00;
const unsigned int FogSampleLowWordMask = 0xffff;
const unsigned int FogLevelFractionMask = 1023;
const int MaximumShadedVisibility = 0x3a00;
const unsigned int ScriptObjectFlag = 0x00400000;
const unsigned int EditorOnlyVisibleFlag = 0x08000000;
constexpr int kFogSampleSpacing = 16;
constexpr int kFogFalloffWidth = 32;
constexpr short kFogOutsideIntensity = 0x2000;
constexpr short kFogFullIntensity = 0x3e00;
const unsigned int VisibilityPhaseCount = 4;

enum FogObjectFlags
{
    KeepHiddenStateFlag = 0x00040000,
    AlwaysHiddenByFogFlag = 0x00200000
};

const unsigned int SharedVisionFlag = 0x10;

bool HasFlag(const CVXMapObj* object, unsigned int flag)
{
    return object && (object->dwFlags & flag);
}

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

bool IsFogAffectedEffect(CVXMapObj* object)
{
    if (CastObject(object, g_cvxArrowShotClassName))
    {
        return true;
    }
    const stl::string className = object->GetSelectionClass()->className;
    return className == "Watersteps";
}
}

int __stdcall ComputeFogCellSpan(int extent)
{
    return extent / FogCellSize + 1;
}

const char* CVXFog::GetClassName()
{
    return g_fogClassName;
}

void* CVXFog::CastTo(const char* className)
{
    if (className == g_fogClassName)
    {
        return this;
    }
    void* match = CVXVisible::CastTo(className);
    if (!match)
    {
        match = CVXThreadable::CastTo(className);
    }
    return match;
}

void CVXFog::DispatchThread(void* context)
{
    ThreadRecord* message = static_cast<ThreadRecord*>(context);
    if (message->id == VisibilityThreadId)
    {
        OnThreadTick(message);
        return;
    }
    if (GetFogLogger()->reportInvalidThread)
    {
        LogFormatted(GetFogLogger(), "\r\n ");
        Logger* logger = GetFogLogger();
        LogFormattedWithContinuationPrefix(logger, "Invalid thread ID: %d", message->id);
    }
}

void CVXFog::Initialize()
{
    signed char pattern[DitherPatternExtent * DitherPatternExtent];
    BuildDitherMatrix8x8(pattern, DitherAmplitude);
    for (int row = 0; row < DitherTableExtent; ++row)
    {
        for (int column = 0; column < DitherTableExtent; ++column)
        {
            int value = pattern[(row % DitherPatternExtent) * DitherPatternExtent +
                                column % DitherPatternExtent] * DitherAmplitude;
            signedDitherOffsets[row][column] = value;
            nonnegativeDitherOffsets[row][column] = value < 0 ? 0 : value;
        }
    }
    visibilityWorkBuffer = nullptr;
    previousVisibility = nullptr;
    sortNode.Register(this, FogSortValue, 0);
    SynchronizeViewBounds();
    g_fogRevealSources.reserve(RevealSourceReserve);
    visibilityFogEnabled = 1;
    explorationFogEnabled = 1;
}

void CVXFog::StartVisibilityThread()
{
    CVXThreadable::InitializeThreads();
    ScheduleThread(VisibilityThreadId, 0);
}

CVXFog::~CVXFog()
{
    sortNode.Unregister();
    if (previousVisibility)
    {
        GetMemoryPool()->Free(previousVisibility);
        previousVisibility = nullptr;
    }
    if (visibilityWorkBuffer)
    {
        GetMemoryPool()->Free(visibilityWorkBuffer);
        visibilityWorkBuffer = nullptr;
    }
}

void CVXFog::EnableVisibilityFog()
{
    visibilityFogEnabled = 1;
}

void CVXFog::DisableVisibilityFog()
{
    visibilityFogEnabled = 0;
}

void CVXFog::EnableExplorationFog()
{
    explorationFogEnabled = 1;
}

void CVXFog::DisableExplorationFog()
{
    explorationFogEnabled = 0;
}

void CVXFog::Persist(CVXPersistStream* stream)
{
    stream->SerializeUnsignedInt(&visibilityFogEnabled, "visible");
    stream->SerializeUnsignedInt(&explorationFogEnabled, "explvisible");
    if (stream->loading == 1)
    {
        Initialize();
    }
}

void CVXFog::SynchronizeViewBounds()
{
    x = g_mapView->viewport.left;
    sortNode.cachedX = x;
    y = g_mapView->viewport.top;
    sortNode.cachedY = y;
    const Rect32 bounds = g_mapView->viewport;
    SetViewBounds(bounds.left, bounds.top, bounds.right, bounds.bottom);
    updateBounds = g_mapView->viewport;
    ReorderVisibleSortNode(&sortNode);
}

void CVXFog::MoveBufferRegion(void* buffer, int sourceX, int sourceY, int destinationX,
    int destinationY, int width, int height)
{
    unsigned short* cells = static_cast<unsigned short*>(buffer);
    const bool backwards = destinationY > sourceY || (destinationY == sourceY && destinationX > sourceX);
    for (unsigned int row = 0; row < static_cast<unsigned int>(height); ++row)
    {
        const unsigned int offset = backwards ? static_cast<unsigned int>(height) - 1 - row : row;
        unsigned short* source = cells + (sourceY + offset) * bufferStride + sourceX;
        unsigned short* destination = cells + (destinationY + offset) * bufferStride + destinationX;
        memmove(destination, source, static_cast<unsigned int>(width) * sizeof(unsigned short));
    }
}

bool CVXFog::UpdateView()
{
    SynchronizeViewBounds();
    const Rect32 oldBounds = bufferBounds;
    const Rect32 viewport = g_mapView->viewport;
    Rect32 newBounds;
    ComputeFogBufferBounds(&newBounds, viewport.left, viewport.top, viewport.right, viewport.bottom);
    const Rect32 overlap(
        stl::max(oldBounds.left, newBounds.left),
        stl::max(oldBounds.top, newBounds.top),
        stl::min(oldBounds.right, newBounds.right),
        stl::min(oldBounds.bottom, newBounds.bottom));

    bufferBounds = newBounds;
    bufferOrigin.x = newBounds.left;
    bufferOrigin.y = newBounds.top;

    if (previousVisibility &&
        newBounds.right - newBounds.left + 1 == oldBounds.right - oldBounds.left + 1 &&
        newBounds.bottom - newBounds.top + 1 == oldBounds.bottom - oldBounds.top + 1)
    {
        if (overlap.left > overlap.right || overlap.top > overlap.bottom)
        {
            UpdateVisibilityRegion(newBounds.left, newBounds.top, newBounds.right, newBounds.bottom, true);
            return false;
        }

        const int destinationY = stl::max(overlap.top - newBounds.top, 0) / FogCellSize;
        const int destinationX = stl::max(overlap.left - newBounds.left, 0) / FogCellSize;
        const int sourceY = stl::max(overlap.top - oldBounds.top, 0) / FogCellSize;
        const int sourceX = stl::max(overlap.left - oldBounds.left, 0) / FogCellSize;
        const int height = (overlap.bottom - overlap.top + 1) / FogCellSize;
        const int width = (overlap.right - overlap.left + 1) / FogCellSize;
        MoveBufferRegion(previousVisibility, sourceX, sourceY, destinationX, destinationY, width, height);
        MoveBufferRegion(visibilityWorkBuffer, sourceX, sourceY, destinationX, destinationY, width, height);

        const int middleTop = stl::max(newBounds.top, oldBounds.top);
        const int middleBottom = stl::min(newBounds.bottom, oldBounds.bottom);
        UpdateVisibilityRegion(newBounds.left, middleTop,
            stl::min(oldBounds.left - 1, newBounds.right), middleBottom, true);
        UpdateVisibilityRegion(newBounds.left, newBounds.top, newBounds.right,
            stl::min(newBounds.bottom, oldBounds.top - 1), true);
        UpdateVisibilityRegion(stl::max(oldBounds.right + 1, newBounds.left), middleTop,
            newBounds.right, middleBottom, true);
        UpdateVisibilityRegion(newBounds.left, stl::max(newBounds.top, oldBounds.bottom + 1),
            newBounds.right, newBounds.bottom, true);
        return false;
    }

    if (previousVisibility)
    {
        GetMemoryPool()->Free(previousVisibility);
        previousVisibility = nullptr;
    }
    if (visibilityWorkBuffer)
    {
        GetMemoryPool()->Free(visibilityWorkBuffer);
        visibilityWorkBuffer = nullptr;
    }
    visibilityUpdatePhase = 0;
    bufferStride = (bufferBounds.right - bufferBounds.left + 1) / FogCellSize + 1;
    bufferBytes = ((bufferBounds.bottom - bufferBounds.top + 1) / FogCellSize + 1) * bufferStride * 2;
    previousVisibility = static_cast<unsigned short*>(GetMemoryPool()->Allocate(bufferBytes));
    visibilityWorkBuffer = static_cast<unsigned short*>(GetMemoryPool()->Allocate(bufferBytes));
    UpdateVisibilityRegion(bufferBounds.left, bufferBounds.top, bufferBounds.right, bufferBounds.bottom, true);
    return false;
}

Rect32* __stdcall ComputeFogBufferBounds(Rect32* result, int left, int top, int right, int bottom)
{
    const int alignedLeft = left / FogCellSize * FogCellSize;
    const int scaledTop = static_cast<int>(static_cast<unsigned int>(top) * BufferProjectionScale) >> ProjectionShift;
    const int alignedTop = scaledTop / FogCellSize * FogCellSize;
    const int width = static_cast<int>(static_cast<unsigned int>(right) - static_cast<unsigned int>(left) + 1);
    const int scaledHeight = static_cast<int>(
        (static_cast<unsigned int>(bottom) - static_cast<unsigned int>(top) + 1) * BufferProjectionScale)
        >> ProjectionShift;
    result->left = alignedLeft;
    result->top = alignedTop;
    result->right = static_cast<int>((static_cast<unsigned int>(width / FogCellSize) + FogBufferExtraColumns) * FogCellSize
        + static_cast<unsigned int>(alignedLeft));
    result->bottom = static_cast<int>((static_cast<unsigned int>(scaledHeight / FogCellSize) + FogBufferExtraRows) * FogCellSize
        + static_cast<unsigned int>(alignedTop));
    return result;
}

int CVXFog::AreNeighborCellsCovered(int x, int y, int left, int top, int right, int bottom)
{
    if (x < left || x > right || y < top || y > bottom)
    {
        left -= VisibilityMargin;
        top -= VisibilityMargin;
        right += VisibilityMargin;
        bottom += VisibilityMargin;
    }
    left = stl::max(left, g_world->bounds.left);
    top = stl::max(top, g_world->bounds.top);
    right = stl::min(right, g_world->bounds.right);
    bottom = stl::min(bottom, g_world->bounds.bottom);
    const int west = x - SpatialCellSize;
    const int east = x + SpatialCellSize;
    const int north = y - SpatialCellSize;
    const int south = y + SpatialCellSize;
    const Point32 neighbors[] = {
        {west, north}, {x, north}, {east, north}, {east, y},
        {east, south}, {x, south}, {west, south}, {west, y}
    };
    for (const Point32& neighbor : neighbors)
    {
        if (neighbor.x >= left && neighbor.x <= right && neighbor.y >= top && neighbor.y <= bottom)
        {
            FogCellReference cell;
            fogMap.LocateCell(&cell, neighbor.x, neighbor.y);
            if (ReadFogCell(cell) == 0)
                return false;
        }
    }
    return true;
}

void CVXFog::CullInteriorVisibilitySources(
    stl::vector<CVXScriptObj*>* sources, int left, int top, int right, int bottom)
{
    stl::vector<Point32> occupiedBlocks;
    fogMap.Clear();
    for (auto sourceEntry = sources->begin(); sourceEntry != sources->end(); ++sourceEntry)
    {
        CVXScriptObj* source = *sourceEntry;
        if (source->definition->sightRadius <= InteriorRadiusThreshold)
        {
            continue;
        }
        const Point32 position(source->position.x, source->position.y);
        const FogCellReference query = fogMap.LocateCell(source->position.x, source->position.y);
        if (((*query.word >> (query.shift & WordShiftMask)) & BlockStateMask) == EmptyBlock)
        {
            const FogCellReference cell = fogMap.LocateCell(position.x, position.y);
            *cell.word &= ~(static_cast<unsigned int>(BlockStateMask) << (cell.shift & WordShiftMask));
            *cell.word |= OccupiedBlock << (cell.shift & WordShiftMask);
            occupiedBlocks.push_back(position);
        }
    }

    for (auto block = occupiedBlocks.begin(); block != occupiedBlocks.end(); ++block)
    {
        const Point32 position = *block;
        if (!AreNeighborCellsCovered(position.x, position.y, left, top, right, bottom))
        {
            continue;
        }
        WriteBlockState(fogMap, position, InteriorBlock);

        const int blockX = position.x / FogBlockSize * FogBlockSize;
        const int blockY = position.y / FogBlockSize * FogBlockSize;
        Rect32 cells = Rect32(stl::max(blockX, left), stl::max(blockY, top),
                              stl::min(blockX + FogBlockSize - 1, right),
                              stl::min(blockY + FogBlockSize - 1, bottom)).SubtractOffset(&bufferOrigin);
        cells.left /= BufferCellSize;
        cells.top /= BufferCellSize;
        cells.right /= BufferCellSize;
        cells.bottom /= BufferCellSize;
        for (int row = cells.top; row <= cells.bottom; ++row)
        {
            for (int column = cells.left; column <= cells.right; ++column)
            {
                visibilityWorkBuffer[row * bufferStride + column] = InteriorFullVisibility;
            }
        }
    }

    stl::vector<CVXScriptObj*> retainedSources;
    for (auto source = sources->begin(); source != sources->end(); ++source)
    {
        const FogCellReference cell = fogMap.LocateCell((*source)->position.x, (*source)->position.y);
        if (((*cell.word >> (cell.shift & WordShiftMask)) & BlockStateMask) != InteriorBlock)
        {
            retainedSources.push_back(*source);
        }
    }
    *sources = retainedSources;
}

void CVXFog::UpdateVisibilityRegion(int left, int top, int right, int bottom, int save)
{
    if (left > right || top > bottom || (!visibilityFogEnabled && !explorationFogEnabled))
    {
        return;
    }

    Rect32 requested(left, top, right, bottom);
    if (visibilityFogEnabled)
    {
        World* world = g_world;
        Rect32 searchBounds(
            stl::max(left - RevealSearchMargin, world->bounds.left),
            stl::max(top - RevealSearchMargin, world->bounds.top),
            stl::min(right + RevealSearchMargin, world->bounds.right),
            stl::min(bottom + RevealSearchMargin, world->bounds.bottom));

        FogRevealContext reveal;
        reveal.visibilityMask = g_game->currentPlayer->visibilityMask;
        reveal.fog = this;
        reveal.clipBounds = WorldRectToBufferCells(left, top, right, bottom);
        g_fogRevealSources.clear();
        for (int row = reveal.clipBounds.top; row <= reveal.clipBounds.bottom; ++row)
        {
            for (int column = reveal.clipBounds.left; column <= reveal.clipBounds.right; ++column)
            {
                reveal.fog->visibilityWorkBuffer[reveal.fog->bufferStride * row + column] = UnrevealedVisibility;
            }
        }

        {
            RectangleArea region(searchBounds);
            world = g_world;
            region.CopyViewBounds(&searchBounds);
            searchBounds.Intersect(&world->bounds);
            const unsigned int visibilityMask = reveal.visibilityMask;
            const int firstColumn = searchBounds.left / SpatialCellSize;
            const int lastColumn = searchBounds.right / SpatialCellSize;
            const unsigned int lastRow = static_cast<unsigned int>(searchBounds.bottom / SpatialCellSize);
            bool keepGoing = true;
            for (unsigned int row = static_cast<unsigned int>(searchBounds.top / SpatialCellSize);
                 row <= lastRow && keepGoing; ++row)
            {
                Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
                                  (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
                for (int column = firstColumn; column <= lastColumn; ++column)
                {
                    SpatialObjectCell& cell = world->cells[row * SpatialGridWidth + column];
                    if (cell.objectFlags & visibilityMask)
                    {
                        const int overlap = region.ClassifyRectangleOverlap(&cellBounds);
                        if (overlap == PartialCellOverlap || overlap == CompleteCellOverlap)
                        {
                            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                            {
                                if (overlap == PartialCellOverlap && !object->position.IsInside(&region.bounds))
                                {
                                    continue;
                                }
                                if ((object->dwFlags & visibilityMask) && !CollectFogRevealSource(object))
                                {
                                    keepGoing = false;
                                    break;
                                }
                            }
                        }
                    }
                    if (!keepGoing)
                    {
                        break;
                    }
                    cellBounds.Offset(SpatialCellSize, 0);
                }
            }
        }
        CullInteriorVisibilitySources(&g_fogRevealSources, left, top, right, bottom);
        reveal.ApplyRevealSources();
    }
    else
    {
        const Rect32 cells = WorldRectToBufferCells(left, top, right, bottom);
        for (int row = cells.top; row <= cells.bottom; ++row)
        {
            for (int column = cells.left; column <= cells.right; ++column)
            {
                visibilityWorkBuffer[bufferStride * row + column] = FullVisibility;
            }
        }
    }

    if (explorationFogEnabled)
    {
        const int playerIndex = static_cast<int>(g_game->currentPlayer - g_game->players);
        g_world->explorationMap->AccumulateRegionMask(this, requested, playerIndex);
    }
    if (save)
    {
        const Rect32 cells = WorldRectToBufferCells(left, top, right, bottom);
        for (int row = cells.top; row <= cells.bottom; ++row)
        {
            for (int column = cells.left; column <= cells.right; ++column)
            {
                const int index = bufferStride * row + column;
                previousVisibility[index] = visibilityWorkBuffer[index];
                visibilityWorkBuffer[index] = 0;
            }
        }
        return;
    }

    for (unsigned int index = 0; index < bufferBytes / sizeof(unsigned short); ++index)
    {
        const int difference = static_cast<int>(visibilityWorkBuffer[index]) - previousVisibility[index];
        visibilityWorkBuffer[index] = static_cast<unsigned short>(difference / FogInterpolationSteps);
    }
}

Rect32 CVXFog::WorldRectToBufferCells(int left, int top, int right, int bottom)
{
    Rect32 result;
    result.left = RelativeFogCoordinate(left, bufferOrigin.x);
    result.top = RelativeFogCoordinate(top, bufferOrigin.y);
    result.right = RelativeFogCoordinate(right, bufferOrigin.x);
    result.bottom = RelativeFogCoordinate(bottom, bufferOrigin.y);
    return result;
}

bool __stdcall CollectFogRevealSource(CVXMapObj* volatile object)
{
    if (object->dwFlags & FogRevealExcluded)
    {
        return true;
    }

    CObject* base = object;
    CVXScriptObj* script = base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
    if (!IsNullOrDead(script) && script->sight != 0)
    {
        g_fogRevealSources.push_back(script);
    }
    return true;
}

void FogRevealContext::ApplyRevealSources()
{
    for (CVXScriptObj* source : g_fogRevealSources)
    {
        Point32 center;
        source->GetInterpolatedPosition(&center);
        fog->radialMasks.GetMask(source->sight);
        const int diameter = ComputeFogCellSpan(source->sight) * 2;
        Rect32 bounds(0, 0, diameter, diameter);
        Point32 relative = {center.x - fog->bufferOrigin.x, center.y - fog->bufferOrigin.y};
        Point32 cell;
        relative.Divide(&cell, kFogSampleSpacing);
        bounds.Offset(cell.x - (bounds.right + bounds.left) / 2,
            cell.y - (bounds.top + bounds.bottom) / 2);
        bounds.left = stl::max(bounds.left, clipBounds.left);
        bounds.top = stl::max(bounds.top, clipBounds.top);
        bounds.right = stl::min(bounds.right, clipBounds.right);
        bounds.bottom = stl::min(bounds.bottom, clipBounds.bottom);

        const int radius = source->sight;
        const float outerSquared = static_cast<float>(radius * radius);
        const float innerSquared = static_cast<float>(
            static_cast<double>(radius - kFogFalloffWidth) * (radius - kFogFalloffWidth));
        const float scale = kFogRadialFalloffNumerator / (outerSquared - innerSquared);
        for (int y = bounds.top; y <= bounds.bottom; ++y)
        {
            const int dy = fog->bufferOrigin.y - center.y + y * kFogSampleSpacing;
            double dx = static_cast<double>(fog->bufferOrigin.x + bounds.left * kFogSampleSpacing - center.x);
            double distanceSquared = dx * dx + static_cast<double>(dy * dy);
            for (int x = bounds.left; x <= bounds.right; ++x)
            {
                unsigned short& pixel = fog->visibilityWorkBuffer[fog->bufferStride * y + x];
                if (pixel != kFogFullIntensity)
                {
                    short intensity;
                    if (distanceSquared > outerSquared)
                        intensity = kFogOutsideIntensity;
                    else if (distanceSquared > innerSquared)
                        intensity = static_cast<short>(
                            static_cast<int>((outerSquared - distanceSquared) * scale) + kFogOutsideIntensity);
                    else
                        intensity = kFogFullIntensity;

                    if (intensity >= static_cast<short>(pixel))
                        pixel = intensity;
                }
                distanceSquared = dx * kSharedDistanceAndIntensityStep +
                    distanceSquared + kFogSquaredDistanceStepBias;
                dx += kFogSampleHorizontalStep;
            }
        }
    }
}

void CVXFog::BuildFogRectangles(int left, int top, int right, int bottom)
{
    fogRectangles.clear();
    for (int column = left; column < right; column += FogCellSize)
    {
        int runStart = NoFogRun;
        for (int row = top; row <= bottom; row += FogCellSize)
        {
            bool closeRun = row == bottom;
            if (!closeRun)
            {
                const Point32 cell = WorldToFogCell(column, row);
                const int index = bufferStride * cell.y + cell.x;
                closeRun = visibilityWorkBuffer[index] == 0 &&
                           visibilityWorkBuffer[index + bufferStride] == 0 &&
                           visibilityWorkBuffer[index + 1] == 0 &&
                           visibilityWorkBuffer[index + bufferStride + 1] == 0;
            }
            if (!closeRun)
            {
                if (runStart == NoFogRun)
                {
                    runStart = row;
                }
                continue;
            }
            if (runStart == NoFogRun)
            {
                continue;
            }

            const int runRight = stl::min(column + FogCellSize - 1, right);
            const int runLeft = stl::max(column, left);
            const Rect32& worldBounds = g_world->bounds;
            Rect32 projected;
            fogRectangles.push_back(*ProjectTerrainRectangle(
                &projected, stl::max(runLeft, worldBounds.left), stl::max(runStart, worldBounds.top),
                stl::min(runRight, worldBounds.right), stl::min(row, worldBounds.bottom)));
            runStart = NoFogRun;
        }
    }
}

Rect32* __stdcall ProjectTerrainRectangle(Rect32* result, int left, int top, int right, int bottom)
{
    const int upperLeft = ProjectFogCorner(left, top);
    const int upperRight = ProjectFogCorner(right, top);
    const int lowerLeft = ProjectFogCorner(left, bottom);
    const int lowerRight = ProjectFogCorner(right, bottom);
    result->left = left;
    result->top = stl::min(upperLeft, upperRight);
    result->right = right;
    result->bottom = stl::max(lowerLeft, lowerRight);
    return result;
}

Point32 CVXFog::WorldToFogCell(int x, int y)
{
    Point32 result;
    result.x = RelativeFogCoordinate(x, bufferOrigin.x);
    result.y = RelativeFogCoordinate(y, bufferOrigin.y);
    return result;
}

unsigned int CVXFog::SampleVisibility(unsigned int x, unsigned int y)
{
    const int column = static_cast<int>(x - bufferOrigin.x) / FogCellSize;
    const int row = static_cast<int>(y - bufferOrigin.y) / FogCellSize;
    const unsigned int index = static_cast<unsigned int>(row) * bufferStride + column;
    const unsigned int fractionX = x & (FogCellSize - 1);
    const unsigned int fractionY = y & (FogCellSize - 1);
    if (fractionX + fractionY == 0)
    {
        return previousVisibility[index];
    }
    const unsigned int topLeft = previousVisibility[index];
    const unsigned int topRight = previousVisibility[index + 1];
    const unsigned int bottomLeft = previousVisibility[index + bufferStride];
    const unsigned int bottomRight = previousVisibility[index + bufferStride + 1];
    const unsigned int top = topLeft + (((topRight - topLeft) * fractionX) >> FogCellShift);
    const unsigned int bottom = bottomLeft + (((bottomRight - bottomLeft) * fractionX) >> FogCellShift);
    return static_cast<unsigned short>(top + (((bottom - top) * fractionY) >> FogCellShift));
}

void InitializeFogShadeTables()
{
    for (int level = 0; level < FogShadeLevels; ++level)
    {
        const int scale = level * FogShadeStep / ColorComponentMaximum;
        for (unsigned int color = 0; color <= LowColorMask; ++color)
        {
            g_fogShadeLowBits[level][color] = static_cast<unsigned short>(ScaleFogColor(color, scale) & LowColorMask);
        }
        for (unsigned int component = 0; component <= ColorComponentMaximum; ++component)
        {
            g_fogShadeHighBits[level][component] =
                static_cast<unsigned short>(ScaleFogColor(component << HighColorShift, scale) & HighColorMask);
        }
    }
}

void CVXFog::ShadeConstantRectangle(
    CDC* target, int left, int right, int top, int bottom, unsigned int shade)
{
    shade = static_cast<unsigned short>(shade);
    if ((shade >> FogShadeBandShift) == FullyVisibleShadeBand)
    {
        return;
    }
    const int surfaceX = target->originX + left;
    const int surfaceY = target->originY + top;
    CBitmap* surface = target->GetBackingBitmap();
    unsigned char* rowBytes = static_cast<unsigned char*>(surface->GetPixelAddress(surfaceX, surfaceY));
    surface = target->GetBackingBitmap();
    const int pitch = surface->pitch;
    const int maximumShade = MaximumShadedVisibility;
    if (shade > maximumShade)
    {
        return;
    }
    if (shade <= FogLevelFractionMask)
    {
        for (int row = top; row <= bottom; ++row)
        {
            FillMemory(rowBytes, 0, static_cast<unsigned int>(right - left) * sizeof(unsigned short));
            rowBytes += pitch;
        }
        return;
    }
    for (int row = top; row <= bottom; ++row)
    {
        unsigned short* pixels = reinterpret_cast<unsigned short*>(rowBytes);
        for (int column = 0; column < right - left; ++column)
        {
            int level = signedDitherOffsets[(static_cast<unsigned int>(row) & FogPatternRowMask) + column / FogCellSize][column % FogCellSize] + shade;
            if (level <= maximumShade)
            {
                level >>= FogShadeLevelShift;
                const unsigned int color = pixels[column];
                pixels[column] = g_fogShadeHighBits[level][color >> FogShadeLevelShift] | g_fogShadeLowBits[level][color & FogLevelFractionMask];
            }
        }
        rowBytes += pitch;
    }
}

void CVXFog::ShadeInterpolatedRectangle(void* target, int left, int right, int top, int bottom,
    unsigned int* leftValue, unsigned int* rightValue, unsigned int nextLeft, unsigned int nextRight)
{
    CDC* surface = static_cast<CDC*>(target);
    nextLeft = static_cast<unsigned short>(nextLeft);
    nextRight = static_cast<unsigned short>(nextRight);
    const unsigned int initial = static_cast<unsigned short>(*leftValue);
    if (initial == static_cast<unsigned short>(*rightValue) && initial == nextLeft && initial == nextRight)
    {
        ShadeConstantRectangle(surface, left, right, top, bottom, initial);
        *leftValue = (*leftValue & ~FogSampleLowWordMask) | nextLeft;
        *rightValue = (*rightValue & ~FogSampleLowWordMask) | nextRight;
        return;
    }

    const int surfaceX = surface->originX + left;
    const int surfaceY = surface->originY + top;
    unsigned short* pixels = static_cast<unsigned short*>(
        surface->GetBackingBitmap()->GetPixelAddress(surfaceX, surfaceY));
    const int pitch = surface->GetBackingBitmap()->pitch;
    const int rowCount = bottom - top + 1;
    int leftLevel = static_cast<unsigned short>(*leftValue);
    int rightLevel = static_cast<unsigned short>(*rightValue);
    const int leftStep = (int(nextLeft) - leftLevel) / rowCount;
    const int rightStep = (int(nextRight) - rightLevel) / rowCount;
    const auto* pattern = signedDitherOffsets;
    if (!(leftLevel & ~FogLevelFractionMask) || !(rightLevel & ~FogLevelFractionMask) || !(nextLeft & ~FogLevelFractionMask) || !(nextRight & ~FogLevelFractionMask))
    {
        pattern = nonnegativeDitherOffsets;
    }

    for (int scanline = top; scanline <= bottom; ++scanline)
    {
        const int width = right - left;
        const int valueStep = (rightLevel - leftLevel) / width;
        int value = leftLevel;
        for (int column = 0; column < width; ++column)
        {
            int level = pattern[scanline & FogPatternRowMask][column] + value;
            if (level <= MaximumShadedVisibility)
            {
                level >>= FogShadeLevelShift;
                const unsigned int color = pixels[column];
                pixels[column] = g_fogShadeHighBits[level][color >> FogShadeLevelShift] | g_fogShadeLowBits[level][color & FogLevelFractionMask];
            }
            value += valueStep;
        }
        pixels = reinterpret_cast<unsigned short*>(reinterpret_cast<unsigned char*>(pixels) + pitch);
        leftLevel += leftStep;
        rightLevel += rightStep;
    }
    *leftValue = (*leftValue & ~FogSampleLowWordMask) | nextLeft;
    *rightValue = (*rightValue & ~FogSampleLowWordMask) | nextRight;
}

void CVXFog::Draw(void* target, int flags)
{
    if (!visibilityFogEnabled && !explorationFogEnabled)
    {
        return;
    }

    CDC* surface = static_cast<CDC*>(target);
    Rect16 bounds;
    surface->GetClipRect(&bounds);
    int column = bounds.left / FogCellSize * FogCellSize;
    const int endColumn = (bounds.right / FogCellSize + 1) * FogCellSize;
    const int top = bounds.top;
    const int bottom = bounds.bottom;
    Point32 upper;
    Point32 lower;
    UnprojectTerrainPoint(&upper, bounds.left, top);
    UnprojectTerrainPoint(&lower, bounds.left, bottom);

    for (int nextColumn = column + FogCellSize; column < endColumn;
         column = nextColumn, nextColumn += FogCellSize)
    {
        const Point32 leftLower = lower;
        const int leftX = upper.x;
        int leftY = upper.y;
        int row = top;
        const int screenX = stl::min(nextColumn, static_cast<int>(bounds.right) + 1);
        Point32 upperResult;
        upper = *UnprojectTerrainPointFromHint(&upperResult, screenX, row, upper);
        const int rightX = upper.x;
        int rightY = upper.y;
        Point32 lowerResult;
        lower = *UnprojectTerrainPointFromHint(&lowerResult, screenX, bottom, leftLower);
        const Point32 rightLower = lower;
        unsigned int leftValue = SampleVisibility(leftX, leftY);
        unsigned int rightValue = SampleVisibility(rightX, rightY);
        leftY = (leftY / FogCellSize + 1) * FogCellSize;
        rightY = (rightY / FogCellSize + 1) * FogCellSize;

        do
        {
            int runLength = 0;
            if (leftY <= leftLower.y)
            {
                while (rightY <= rightLower.y &&
                       ((rightValue ^ leftValue) & FogShadeBandMask) == 0 &&
                       ((SampleVisibility(leftX, leftY) ^ leftValue) & FogShadeBandMask) == 0 &&
                       ((SampleVisibility(rightX, rightY) ^ rightValue) & FogShadeBandMask) == 0)
                {
                    leftY += FogCellSize;
                    rightY += FogCellSize;
                    ++runLength;
                    if (leftY > leftLower.y)
                    {
                        break;
                    }
                }
                if (runLength != 0)
                {
                    leftY -= FogCellSize;
                    rightY -= FogCellSize;
                }
            }

            Point32 leftProbe(leftX, leftY);
            const int leftHeight = g_world->SampleHeight(&leftProbe);
            const int leftRow = ((leftProbe.y * TerrainProjectionScale) >> TerrainProjectionShift) - leftHeight;
            Point32 rightProbe(rightX, rightY);
            const int rightHeight = g_world->SampleHeight(&rightProbe);
            const int rightRow = ((rightProbe.y * TerrainProjectionScale) >> TerrainProjectionShift) - rightHeight;

            if (runLength > 1)
            {
                const int lastRow = stl::min(stl::min(leftRow, rightRow), bottom);
                ShadeConstantRectangle(surface, leftX, rightX, row, lastRow, leftValue);
            }
            else
            {
                if (leftRow < rightRow)
                {
                    const int lastRow = stl::min(bottom, leftRow);
                    if (bottom <= leftRow)
                    {
                        leftY = leftLower.y;
                    }
                    if (lastRow >= row)
                    {
                        Point32 sample;
                        UnprojectTerrainPointFromHint(&sample, rightX, lastRow, Point32(leftX, leftY));
                        const unsigned int rightSample = SampleVisibility(sample.x, sample.y);
                        const unsigned int leftSample = SampleVisibility(leftX, leftY);
                        ShadeInterpolatedRectangle(surface, leftX, rightX, row, lastRow,
                                                   &leftValue, &rightValue, leftSample, rightSample);
                    }
                }
                else
                {
                    const int lastRow = stl::min(bottom, rightRow);
                    if (bottom <= rightRow)
                    {
                        rightY = rightLower.y;
                    }
                    if (lastRow >= row)
                    {
                        Point32 sample;
                        UnprojectTerrainPointFromHint(&sample, leftX, lastRow, Point32(rightX, rightY));
                        const unsigned int rightSample = SampleVisibility(rightX, rightY);
                        const unsigned int leftSample = SampleVisibility(sample.x, sample.y);
                        ShadeInterpolatedRectangle(surface, leftX, rightX, row, lastRow,
                                                   &leftValue, &rightValue, leftSample, rightSample);
                    }
                }
                leftY += FogCellSize;
                rightY += FogCellSize;
            }
            row = stl::min(leftRow, rightRow) + 1;
        } while (row <= bottom);
    }
}

__declspec(noinline) void CVXFog::InvalidateFogRectangles()
{
    for (unsigned int index = 0; index < fogRectangles.size(); ++index)
    {
        g_mapView->InvalidateRectangle(&fogRectangles[index]);
    }
}

int CVXFog::IsObjectHiddenByFog(CVXVisibleObj* visibleObject)
{
    if (!visibleObject || !visibilityFogEnabled)
    {
        return false;
    }

    CVXMapObj* object = visibleObject->owner;
    if (HasFlag(object, ScriptObjectFlag))
    {
        const PlayerState* player = static_cast<CVXScriptObj*>(object)->player;
        if (player->diplomacyFlags[g_game->currentPlayer->playerIndex] & SharedVisionFlag)
        {
            return false;
        }
        if (HasFlag(object, AlwaysHiddenByFogFlag))
        {
            return true;
        }
        if (object->GetSelectionClass()->IsDerivedFromName("Animal"))
        {
            return false;
        }
    }
    else if (!IsFogAffectedEffect(object))
    {
        return false;
    }

    Point32 interpolated;
    const Point32* position = visibleObject->owner->GetInterpolatedPosition(&interpolated);
    if (position->x < bufferBounds.left || position->x > bufferBounds.right ||
        position->y < bufferBounds.top || position->y > bufferBounds.bottom)
    {
        return true;
    }
    position = visibleObject->owner->GetInterpolatedPosition(&interpolated);
    return static_cast<unsigned short>(SampleVisibility(position->x, position->y)) < ObjectVisibilityThreshold;
}

void CVXFog::UpdateObjectVisibility()
{
    const MapView* view = g_mapView;
    for (unsigned int bin = 0; bin < view->zBinCount; ++bin)
    {
        for (VisibleSortNode* node = view->zBinLists[bin]->head; node; node = node->next)
        {
            if (!node->layerIndex)
            {
                continue;
            }
            CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(CastObject(node->owner, g_cvxVisibleObjClassName));
            if (!visible)
            {
                continue;
            }

            CVXMapObj* object = visible->owner;
            if (HasFlag(object, EditorOnlyVisibleFlag))
            {
                visible->SetHiddenState(g_editorMode == 0);
                continue;
            }
            if (HasFlag(object, KeepHiddenStateFlag) && g_visibleDestinationLocks == 0)
            {
                continue;
            }
            if (HasFlag(object, ScriptObjectFlag) || IsFogAffectedEffect(object))
            {
                visible->SetSecondaryHiddenState(IsObjectHiddenByFog(visible));
            }
        }
    }
}

void CVXFog::OnThreadTick(ThreadRecord* message)
{
    if (++visibilityUpdatePhase == VisibilityPhaseCount)
    {
        visibilityUpdatePhase = 0;
        UpdateVisibilityRegion(bufferBounds.left, bufferBounds.top, bufferBounds.right, bufferBounds.bottom, false);
        BuildFogRectangles(bufferBounds.left, bufferBounds.top, bufferBounds.right, bufferBounds.bottom);
        UpdateObjectVisibility();
    }
    for (unsigned int index = 0; index < (bufferBytes >> 1); ++index)
    {
        previousVisibility[index] += visibilityWorkBuffer[index];
    }
    InvalidateFogRectangles();
    const int delay = stl::min(100000 / g_game->speed, 100);
    RescheduleThread(message, delay);
}

void* AllocateVisibleRadialMaskContainer()
{
    return static_cast<CVXPersistent*>(new CVXFog(0));
}

void __stdcall AccumulateRadialGridMask(PackedGrid32x4* grid, int left, int top, int right, int bottom,
    int centerX, int centerY, int radius)
{
    const int maskExtent = (radius / FogCellSize + FogMaskExtraCells) * FogGridStep;
    Rect32 bounds = {0, 0, maskExtent, maskExtent};
    Point32 center;
    bounds.GetCenter(&center);
    bounds.Offset(centerX - center.x, centerY - center.y);
    const int originX = -bounds.left;
    const int originY = -bounds.top;
    bounds.left += FogCellSize;
    bounds.top += FogCellSize;
    bounds.right -= FogCellSize;
    bounds.bottom -= FogCellSize;

    const int startX = stl::max(left, bounds.left) / FogGridStep * FogGridStep;
    const int startY = stl::max(top, bounds.top) / FogGridStep * FogGridStep;
    const int endX = stl::min(right, bounds.right) / FogGridStep * FogGridStep;
    const int endY = stl::min(bottom, bounds.bottom) / FogGridStep * FogGridStep;
    for (int x = startX; x <= endX; x += FogGridStep)
    {
        for (int y = startY; y <= endY; y += FogGridStep)
        {
            if (x < bounds.left || x > bounds.right || y < bounds.top || y > bounds.bottom)
            {
                continue;
            }
            const int gridX = x - left;
            const int gridY = y - top;
            PackedGridCellReference current;
            grid->GetCellReference(&current, gridX, gridY);
            const unsigned short oldValue =
                static_cast<unsigned short>((*current.word >> (current.bitOffset & PackedWordBitMask)) & FogIntensityMask);
            int dx = x - centerX;
            int dy = y - centerY;
            const int topLeftDistance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            dx = x + FogGridStep - centerX;
            const int topRightDistance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            dx = x - centerX;
            dy = y + FogGridStep - centerY;
            const int bottomLeftDistance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            dx = x + FogGridStep - centerX;
            const int bottomRightDistance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            const int fractionX = (x + originX) % FogCellSize;
            const int fractionY = (y + originY) % FogCellSize;
            const int topLeftIntensity = FogRadialIntensity(topLeftDistance, radius);
            const int topRightIntensity = FogRadialIntensity(topRightDistance, radius);
            const int bottomLeftIntensity = FogRadialIntensity(bottomLeftDistance, radius);
            const int bottomRightIntensity = FogRadialIntensity(bottomRightDistance, radius);
            const int upper = topLeftIntensity + (topRightIntensity - topLeftIntensity) * fractionX / FogCellSize;
            const int lower = bottomLeftIntensity + (bottomRightIntensity - bottomLeftIntensity) * fractionX / FogCellSize;
            const unsigned short value =
                static_cast<unsigned short>(upper + (lower - upper) * fractionY / FogCellSize);
            if (value > oldValue)
            {
                PackedGridCellReference destination;
                grid->GetCellReference(&destination, gridX, gridY);
                *destination.word &= ~(FogIntensityMask << (destination.bitOffset & PackedWordBitMask));
                *destination.word |= static_cast<unsigned int>(value) << (destination.bitOffset & PackedWordBitMask);
            }
        }
    }
}
