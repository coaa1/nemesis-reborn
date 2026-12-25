#include "world/TerrainView.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "editor/DecorationTool.h"
#include "engine/ScriptRegistry.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/BlockIndexedTexture.h"
#include "graphics/MemoryDC.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MapDebugOverlay.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/Fog.h"
#include "world/GridStorage.h"
#include "world/PackedByteGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainRenderer.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/vector.h"

namespace
{
enum
{
    TerrainAnimationThreadId = 55,
    InvalidTerrainThreadId = 0x12345678,
    TerrainThreadCount = 2,
    TransitionMaskCount = 512,
    DecorCellSize = 64,
    DecorRefreshMargin = 512,
    DecorRefreshBottomMargin = 767,
    MaximumBitmapCopyExtent = 32000,
    TerrainBitmapFormat = 3,
    HeightCellShift = 5,
    HeightCellSize = 1 << HeightCellShift,
    HeightFractionMask = HeightCellSize - 1,
    HeightSamplesPerWord = 4,
    HeightSampleBits = 8,
    HeightSampleMask = 255,
    DecorCodeMask = 0xffff,
    PackedWordShiftMask = 31
};

unsigned int InclusiveTerrainExtent(int first, int last)
{
    return static_cast<unsigned int>(last) - static_cast<unsigned int>(first) + 1;
}

Logger* GetTerrainLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

const int TerrainStripCellSize = 32;
const int ProjectionScale = 181;
const int FixedPointScale = 256;
const int NeutralTerrainLight = 16;

int SampleTerrainGrid(const PackedGrid32x8& grid, unsigned int x, unsigned int y)
{
    return (grid.data[grid.rowStrideWords * (y >> 5) + (x >> 7)] >> (((x >> 5) & 3) * 8)) & 255;
}

// Heights and strips are laid out on a grid of 32 world units; terrain types on a grid of 64.
const int RedrawHeightCellSize = 32;

const int InverseProjectionScale = 362;
const int ProjectionShift = 8;
const int ProjectionUnit = 1 << ProjectionShift;

// The highest terrain can lift rows into view that start this far below the visible area.
const int MaximumHeightInRows = 384;

const short StripPixelFormat = 3;
const int StripOrientation = 1;
const unsigned int TerrainAnimationDelay = 200;
const int NoRun = -1;

int ProjectRow(int row)
{
    return row * ProjectionScale / ProjectionUnit;
}

int FirstRedrawCellRowOnScreen(int screenRow)
{
    return ((screenRow * InverseProjectionScale) >> ProjectionShift) & ~(RedrawHeightCellSize - 1);
}

CBitmap* CreateLockedRedrawStrip(int height)
{
    CBitmap* strip = new CBitmap;
    strip->Create(RedrawHeightCellSize, height, StripPixelFormat, nullptr, StripOrientation, 0);
    LockMemory(strip->pixelsHandle);
    return strip;
}

// Kept out of line: inlined after an access to the bitmap, the null check of delete would be optimized away.
__declspec(noinline) static void DeleteStrip(CBitmap* strip)
{
    delete strip;
}

int HeightAt(const PackedGrid32x8& heights, unsigned int x, unsigned int y)
{
    return heights.GetCell(x / RedrawHeightCellSize, y / RedrawHeightCellSize);
}

enum
{
    TransitionBankSize = 16,
    TransitionBankCount = 32,
    FirstTransitionMask = 1,
    LastTransitionMask = 14,
    TerrainTileSize = 64,
    TerrainStripSize = 32,
    ProjectionNumerator = 181,
    ProjectionDenominator = 256,
    AnimationUpdateDelay = 200,
    TransitionMinimumIntensity = 16,
    TransitionModeMinimumSecondIntensity = 96,
    TransitionMaximumIntensity = 240,
    MaximumByteValue = 255,
    CenteredByteIntensity = 128,
    GeneratedTransitionBankCount = 14,
    InitialTransitionBankCount = 4,
    PackedTerrainCoordinateShift = 6,
    PackedTerrainWordShift = 8,
    PackedTerrainColumnMask = 3,
    PackedTerrainCellBits = 8
};

unsigned char CombineTransitionIntensity(unsigned int first, unsigned int second, int step, int count, int mode)
{
    if (!mode)
    {
        if (first < TransitionMinimumIntensity || second < TransitionMinimumIntensity)
            return 0;
        if (first > TransitionMaximumIntensity || second > TransitionMaximumIntensity)
            return MaximumByteValue;
        double intensity = (int(second) - CenteredByteIntensity) * double(kCenteredIntensityGain) + kIntensityMidpointAndCoordinateScale;
        if (intensity < kZeroFloat)
            intensity = kZeroFloat;
        else if (intensity > kByteIntensityCeiling)
            intensity = kByteIntensityCeiling;
        return static_cast<unsigned char>(int(intensity));
    }
    if (first < TransitionMinimumIntensity || second < TransitionModeMinimumSecondIntensity || first > TransitionMaximumIntensity || second > TransitionMaximumIntensity)
        return 0;
    double fraction = double(step <= count / 2 ? step : count - step) / (double(count) * kHalfUnit);
    double phase = fraction - kHalfUnit;
    double mixed = (kUnitFloat - fraction * kTransitionBlendScale) * first
        + double(second) * fraction * kTransitionBlendScale;
    mixed = mixed - kIntensityMidpointAndCoordinateScale - phase * kSharedDistanceAndIntensityStep;
    int phaseBits = int(static_cast<unsigned int>(int(phase)) << 7);
    int remainder = phaseBits % 8;
    float intensity = float(mixed - remainder + kIntensityMidpointAndCoordinateScale);
    if (intensity > kUpperIntensityBandLowerBound && intensity < kUpperIntensityBandUpperBound)
        return static_cast<unsigned char>(int(double(intensity) - kIntensityMidpointAndCoordinateScale));
    if (intensity > kMiddleIntensityBandLowerBound && intensity < kMiddleIntensityBandUpperBound)
        return static_cast<unsigned char>(int(double(intensity) - kSharedDistanceAndIntensityStep));
    if (intensity > kIntensityMidpointAndCoordinateScale && intensity < kLowerIntensityBandUpperBound)
        return static_cast<unsigned char>(int(double(intensity) - kIntensityOffsetAndSeparationScale));
    return 0;
}

// Heights and strips are laid out on a grid of 32 world units; terrain types on a grid of 64.
const int AnimationHeightCellSize = 32;

const int TerrainTypeCellSize = 64;

bool IsCellAnimated(TerrainView& view, int x, int y)
{
    // Strips beyond the edge of the map repeat its last terrain cell.
    const Rect32& world = view.worldBounds;
    const int cellX = x > world.right - world.left ? x - TerrainTypeCellSize : x;
    const int cellY = y > world.bottom - world.top ? y - TerrainTypeCellSize : y;
    const PackedGridCellReference cell = view.terrainGrid.GetCellLocation(cellX, cellY);
    const unsigned int terrain = (*cell.word >> cell.bitOffset) & 0xff;

    // Neighbours count as well, because their transitions reach into this cell.
    return g_game->terrainLayers[terrain].frameCount > 1 ||
        view.IsTerrainAnimated(x + TerrainTypeCellSize, y) ||
        view.IsTerrainAnimated(x, y + TerrainTypeCellSize) ||
        view.IsTerrainAnimated(x + TerrainTypeCellSize, y + TerrainTypeCellSize);
}

Point32 ProjectPoint(int x, int y)
{
    Point32 projected;
    return *ProjectWorldPosition(&projected, x, y);
}

Rect32 ProjectArea(const Rect32& area)
{
    const Point32 topLeft(area.left, area.top);
    const int height = g_world->SampleHeight(&topLeft);
    const int topLeftRow = ((topLeft.y * ProjectionScale) >> ProjectionShift) - height;
    const Point32 topRight = ProjectPoint(area.right, area.top);
    const Point32 bottomLeft = ProjectPoint(area.left, area.bottom);
    const Point32 bottomRight = ProjectPoint(area.right, area.bottom);
    return Rect32(area.left, stl::min(topLeftRow, topRight.y), area.right, stl::max(bottomLeft.y, bottomRight.y));
}

void RedrawRun(TerrainView& view, Rect32 run)
{
    const Rect32& world = view.worldBounds;
    run.left = stl::max(run.left, world.left);
    run.top = stl::max(run.top, world.top);
    run.right = stl::min(run.right, world.right);
    run.bottom = stl::min(run.bottom, world.bottom);

    const Rect32 dirty = ProjectArea(run);
    view.RedrawArea(dirty);
    g_mapView->InvalidateRectangle(&dirty);
}

void AdvanceTerrainFrames()
{
    for (unsigned int index = 0; index < g_game->terrainLayerCount; ++index)
    {
        TerrainDefinition& terrain = g_game->terrainLayers[index];
        if (++terrain.animationFrame == terrain.frameCount)
            terrain.animationFrame = 0;
    }
}

void RedrawAnimatedTerrain(TerrainView& view)
{
    const int visibleLeft = g_mapView->viewport.left;
    const int visibleRight = g_mapView->viewport.right;
    const int firstRow = FirstRedrawCellRowOnScreen(g_mapView->viewport.top);
    const int endRow = FirstRedrawCellRowOnScreen(g_mapView->viewport.bottom) + MaximumHeightInRows + AnimationHeightCellSize;

    CBitmap* strip = CreateLockedRedrawStrip(ProjectRow(endRow - firstRow + 1));
    CMemoryDC destination(view.bitmap);
    destination.OffsetOrigin(static_cast<short>(-view.viewportBounds.left),
        static_cast<short>(-view.viewportBounds.top));

    const int endColumn = (visibleRight / AnimationHeightCellSize + 1) * AnimationHeightCellSize;
    for (int x = visibleLeft / AnimationHeightCellSize * AnimationHeightCellSize; x < endColumn; x += AnimationHeightCellSize)
    {
        const int left = stl::max(x, visibleLeft);
        const int right = stl::min(x + AnimationHeightCellSize - 1, visibleRight);
        int runStart = NoRun;
        for (int y = firstRow; y <= endRow; y += AnimationHeightCellSize)
        {
            if (y != endRow && IsCellAnimated(view, x, y))
            {
                if (runStart == NoRun)
                    runStart = y;
            }
            else if (runStart != NoRun)
            {
                RedrawRun(view, Rect32(left, runStart, right, y));
                runStart = NoRun;
            }
        }
    }

    UnlockMemory(strip->pixelsHandle);
    DeleteStrip(strip);
}

const unsigned int kTerrainTileSize = 64;
const unsigned int kTerrainCount = 256;
const unsigned int kProjectionNumerator = 181;
const unsigned int kProjectionDenominator = 256;
const unsigned int kTerrainSamplesPerWord = 4;
const unsigned int kTerrainSampleBits = 8;
const unsigned int kTerrainSampleMask = 255;
const unsigned int kTransitionMasksPerBank = 16;
const unsigned int kAllTerrainCorners = 15;
const unsigned int kTransitionAnimationFrames = 14;
const unsigned int kTransitionBanksPerFrame = 2;
const unsigned int kFirstAnimatedTransitionBank = 4;
const unsigned int kSpecialTerrainFirst = 12;
const unsigned int kSpecialTerrainSecond = 13;
const unsigned char kTransparentMaskRow = 0x80;
const unsigned char kOpaqueMaskRow = 0xc0;

unsigned int TerrainAt(const PackedGrid64x8& grid, unsigned int x, unsigned int y)
{
    return (grid.data[grid.rowStrideWords * (y / kTerrainTileSize) + (x / (kTerrainTileSize * kTerrainSamplesPerWord))]
        >> (((x / kTerrainTileSize) % kTerrainSamplesPerWord) * kTerrainSampleBits)) & kTerrainSampleMask;
}

unsigned int CornerMask(const unsigned int (&corners)[4], unsigned int terrain)
{
    unsigned int mask = 0;
    for (unsigned int corner = 0; corner < 4; ++corner)
    {
        if (corners[corner] == terrain)
            mask |= 8 >> corner;
    }
    return mask;
}

unsigned int SaturatedSignedByteDifference(int left, int right)
{
    const int difference = left - right;
    return static_cast<unsigned char>(difference < -128 ? -128 : difference > 127 ? 127 : difference);
}

unsigned short BlendTerrainPixel(unsigned short foreground, unsigned short background, unsigned char weight,
    unsigned short increment, unsigned short redMask, unsigned short greenCenterBits,
    unsigned short blueMask, unsigned short greenMask)
{
    unsigned int inverse = SaturatedSignedByteDifference(
        static_cast<signed char>(blueMask), static_cast<signed char>(weight));
    inverse |= SaturatedSignedByteDifference(static_cast<signed char>(blueMask >> 8), 0) << 8;
    unsigned short blue = static_cast<unsigned short>(
        (foreground & blueMask) * weight + (background & blueMask) * inverse + increment);
    unsigned short green = static_cast<unsigned short>(
        (foreground & greenMask) * weight + (background & greenMask) * inverse + greenCenterBits);
    unsigned short red = static_cast<unsigned short>(
        ((foreground & redMask) >> 10) * weight + ((background & redMask) >> 10) * inverse + increment);
    blue = static_cast<unsigned short>((blue >> 5) + blue) >> 5;
    green = static_cast<unsigned short>((green >> 5) + green) >> 5;
    red = static_cast<unsigned short>((red >> 5) + red) >> 5;
    return static_cast<unsigned short>(blue | (green & greenMask) | static_cast<unsigned short>(red << 10));
}

const unsigned short* DictionaryBlock(
    const unsigned char* indices, const unsigned short* dictionary, int indexFormat)
{
    unsigned int index = indexFormat == 0 ? *indices : *reinterpret_cast<const unsigned short*>(indices);
    return dictionary + index * 4;
}

void CopyDictionaryRow(unsigned short* destination, const unsigned char* indices,
    const unsigned short* dictionary, int indexFormat, unsigned int blockCount)
{
    for (unsigned int block = 0; block < blockCount; ++block)
    {
        const unsigned short* pixels = DictionaryBlock(indices, dictionary, indexFormat);
        stl::copy(pixels, pixels + 4, destination);
        destination += 4;
        indices += indexFormat == 0 ? 1 : 2;
    }
}

struct TerrainBlendConstants
{
    const unsigned short* increment;
    const unsigned short* redMask;
    const unsigned short* greenCenter;
    const unsigned short* blueMask;
    const unsigned short* greenMask;
};

TerrainBlendConstants SelectTerrainBlendConstants(int indexFormat)
{
    if (indexFormat < 0)
    {
        return {kNegativeKindBlendLaneIncrement, kNegativeKindBlendRedMask, kNegativeKindBlendGreenCenterBits,
            kNegativeKindBlendBlueMask, kNegativeKindBlendGreenMask};
    }
    if (indexFormat == 0)
    {
        return {kZeroKindBlendLaneIncrement, kZeroKindBlendRedMask, kZeroKindBlendGreenCenterBits,
            kZeroKindBlendBlueMask, kZeroKindBlendGreenMask};
    }
    return {kPositiveKindBlendLaneIncrement, kPositiveKindBlendRedMask, kPositiveKindBlendGreenCenterBits,
        kPositiveKindBlendBlueMask, kPositiveKindBlendGreenMask};
}

void BlendTerrainRow(unsigned short* destination, const unsigned char* source,
    const unsigned short* dictionary, int indexFormat, const unsigned char* mask, unsigned int width)
{
    const TerrainBlendConstants channels = SelectTerrainBlendConstants(indexFormat);
    while (width)
    {
        const unsigned short* foreground = indexFormat < 0
            ? reinterpret_cast<const unsigned short*>(source) : DictionaryBlock(source, dictionary, indexFormat);
        const unsigned int count = width < 4 ? width : 4;
        const bool fullBlock = width >= 4;
        const unsigned int weights = *reinterpret_cast<const unsigned int*>(mask);
        if (!fullBlock || weights != 0)
        {
            unsigned short blended[4];
            for (unsigned int lane = 0; lane < 4; ++lane)
            {
                blended[lane] = fullBlock && weights == 0xffffffffu ? foreground[lane]
                    : BlendTerrainPixel(foreground[lane], destination[lane], mask[lane],
                        channels.increment[lane], channels.redMask[lane], channels.greenCenter[lane],
                        channels.blueMask[lane], channels.greenMask[lane]);
            }
            for (unsigned int lane = 0; lane < count; ++lane)
                destination[lane] = blended[lane];
        }
        if (!fullBlock)
            return;
        destination += 4;
        source += indexFormat < 0 ? 8 : indexFormat == 0 ? 1 : 2;
        mask += 4;
        width -= 4;
    }
}

unsigned char* InlineBlockIndexAddress(BlockIndexedTexture& texture, unsigned int x, int y)
{
    const unsigned int elementSize = texture.indexFormat == 0 ? 1 : 2;
    return static_cast<unsigned char*>(texture.blockIndices)
        + (texture.indexRowStride * y + (x >> 2)) * elementSize;
}

void DrawTerrainDefinition(TerrainDefinition& terrain, unsigned short* destination, int destinationPitch,
    unsigned int x, int scaledY, int width, int height, unsigned char* mask, int maskPitch,
    bool masked, bool overlay)
{
    int frameStart;
    int sourceRow;
    unsigned char* source;
    int sourcePitch;
    int indexFormat;
    const unsigned short* dictionary = nullptr;
    if (terrain.imageFormat == 0)
    {
        CBitmap* bitmap = terrain.bitmap;
        frameStart = static_cast<int>(terrain.animationFrame * terrain.frameHeight);
        sourcePitch = (bitmap->pitch / 2) * 2;
        const int sourceX = static_cast<int>(x) % bitmap->width;
        sourceRow = scaledY % static_cast<int>(terrain.frameHeight) + frameStart;
        source = static_cast<unsigned char*>(bitmap->GetPixelAddress(sourceX, sourceRow));
        indexFormat = -1;
    }
    else if (terrain.imageFormat == 1)
    {
        BlockIndexedTexture* texture = terrain.vqImage;
        indexFormat = texture->indexFormat;
        if (indexFormat != 0 && indexFormat != 1)
            return;
        sourcePitch = texture->indexRowStride * (indexFormat == 0 ? 1 : 2);
        const unsigned int sourceX = x % texture->pixelWidth;
        frameStart = static_cast<int>(terrain.animationFrame * terrain.frameHeight);
        sourceRow = scaledY % static_cast<int>(terrain.frameHeight) + frameStart;
        source = indexFormat == 0 && !overlay
            ? texture->GetBlockIndexAddress(sourceX, sourceRow)
            : InlineBlockIndexAddress(*texture, sourceX, sourceRow);
        dictionary = texture->blockDictionary;
    }
    else
    {
        return;
    }
    for (int remaining = height; remaining > 0;)
    {
        int rows = frameStart - sourceRow + static_cast<int>(terrain.frameHeight);
        if (rows >= remaining)
            rows = remaining;
        for (int row = 0; row < rows; ++row)
        {
            if (!masked || *mask != kTransparentMaskRow)
            {
                if (!masked || *mask == kOpaqueMaskRow)
                {
                    if (indexFormat < 0)
                        CopyMemory(destination, source, static_cast<unsigned int>(width) * 2);
                    else if (masked || width / 4 >= 0)
                        CopyDictionaryRow(destination, source, dictionary, indexFormat, width / 4);
                }
                else
                {
                    BlendTerrainRow(destination, source, dictionary, indexFormat, mask, width);
                }
            }
            source += sourcePitch;
            destination += destinationPitch;
            if (masked)
                mask += maskPitch;
        }
        source -= sourcePitch * static_cast<int>(terrain.frameHeight);
        sourceRow = frameStart;
        remaining -= rows;
    }
}

void PersistTerrainRectangle(CVXPersistStream* stream, Rect32& rectangle, const char* tag)
{
    XmlTagScope scope(stream, tag);
    stream->SerializeLong(&rectangle.left, "left");
    stream->SerializeLong(&rectangle.top, "top");
    stream->SerializeLong(&rectangle.right, "right");
    stream->SerializeLong(&rectangle.bottom, "bottom");
}
}

TerrainView::TerrainView(int left, int top, int right, int bottom)
    : CVXThreadable(g_game->threadManagers[2], 0, 1),
      heightGrid(InclusiveTerrainExtent(left, right), InclusiveTerrainExtent(top, bottom)),
      lightingGrid(InclusiveTerrainExtent(left, right), InclusiveTerrainExtent(top, bottom)),
      terrainGrid(InclusiveTerrainExtent(left, right), InclusiveTerrainExtent(top, bottom)),
      auxiliaryGrid(InclusiveTerrainExtent(left, right), InclusiveTerrainExtent(top, bottom)),
      worldBounds(left, top, right, bottom)
{
    InitializeRgb555ShadeTables();
    bitmap = nullptr;
    viewportBounds = Rect32(0, 0, -1, -1);
    for (unsigned int index = 0; index < TransitionMaskCount; ++index)
        transitionMasks[index] = nullptr;
    animationFrame = 0;
}

unsigned int TerrainView::GetThreadCount()
{
    return TerrainThreadCount;
}

void TerrainView::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    const unsigned int threadId = thread->id;
    while (threadId != TerrainAnimationThreadId && threadId != InvalidTerrainThreadId)
    {
    }
    if (threadId == TerrainAnimationThreadId)
    {
        UpdateTerrainAnimation(thread);
        return;
    }
    if (!GetTerrainLogger()->reportInvalidThread)
        return;
    LogFormatted(GetTerrainLogger(), "\r\n ");
    Logger* logger = GetTerrainLogger();
    LogFormattedWithContinuationPrefix(logger, "Invalid thread ID: %d", thread->id);
}

void TerrainView::InitializeThreadsAndScheduleInitialCommand()
{
    InitializeThreads();
    ScheduleThread(TerrainAnimationThreadId, 0);
}

TerrainView::~TerrainView()
{
    for (unsigned int index = 0; index < TransitionMaskCount; ++index)
    {
        if (transitionMasks[index])
        {
            UnlockMemory(transitionMasks[index]->pixelsHandle);
            delete transitionMasks[index];
        }
    }
    delete bitmap;
}

void TerrainView::SetBounds(Rect32 bounds)
{
    const Rect32 old = viewportBounds;
    Rect32 overlap(stl::max(bounds.left, old.left), stl::max(bounds.top, old.top),
                   stl::min(bounds.right, old.right), stl::min(bounds.bottom, old.bottom));
    Rect32 top(bounds.left, bounds.top, bounds.right, stl::min(bounds.bottom, old.top - 1));
    Rect32 bottom(bounds.left, stl::max(bounds.top, old.bottom + 1), bounds.right, bounds.bottom);
    Rect32 left(bounds.left, overlap.top, stl::min(old.left - 1, bounds.right), overlap.bottom);
    Rect32 right(stl::max(old.right + 1, bounds.left), overlap.top, bounds.right, overlap.bottom);
    viewportBounds = bounds;
    const bool empty = overlap.left > overlap.right || overlap.top > overlap.bottom;
    if (!bitmap || bounds.right - bounds.left + 1 != bitmap->width ||
        bounds.bottom - bounds.top + 1 != bitmap->height)
    {
        if (!bitmap)
            bitmap = new CBitmap;
        bitmap->Create(bounds.right - bounds.left + 1, bounds.bottom - bounds.top + 1,
                       TerrainBitmapFormat, nullptr, 1, 0);
    }
    else if (!empty)
    {
        Move16BitSurfaceRectangle(bitmap, stl::max(overlap.left - old.left, 0),
                                 stl::max(overlap.top - old.top, 0),
                                 stl::max(overlap.left - bounds.left, 0),
                                 stl::max(overlap.top - bounds.top, 0),
                                 overlap.right - overlap.left + 1, overlap.bottom - overlap.top + 1);
        RedrawArea(left);
        RedrawArea(top);
        RedrawArea(right);
        RedrawArea(bottom);
        return;
    }
    RedrawArea(viewportBounds);
}

unsigned int TerrainView::SampleHeight(unsigned int x, unsigned int y)
{
    if (static_cast<int>(x) < worldBounds.left || static_cast<int>(x) > worldBounds.right ||
        static_cast<int>(y) < worldBounds.top || static_cast<int>(y) > worldBounds.bottom)
        return 0;
    const unsigned int column = x >> HeightCellShift;
    const unsigned int row = y >> HeightCellShift;
    unsigned int index = row * heightGrid.rowStrideWords + (column / HeightSamplesPerWord);
    const unsigned int shift = (column & (HeightSamplesPerWord - 1)) * HeightSampleBits;
    if (!(x & HeightFractionMask) && !(y & HeightFractionMask))
        return (heightGrid.data[index] >> shift) & HeightSampleMask;
    int topLeft, topRight, bottomLeft, bottomRight;
    if ((column & (HeightSamplesPerWord - 1)) == HeightSamplesPerWord - 1)
    {
        topLeft = heightGrid.data[index] >> ((HeightSamplesPerWord - 1) * HeightSampleBits);
        topRight = topLeft;
        if (column < heightGrid.maxColumn)
            topRight = heightGrid.data[index + 1] & HeightSampleMask;
        if (row < heightGrid.maxRow)
            index += heightGrid.rowStrideWords;
        bottomLeft = heightGrid.data[index] >> ((HeightSamplesPerWord - 1) * HeightSampleBits);
        bottomRight = bottomLeft;
        if (column < heightGrid.maxColumn)
            bottomRight = heightGrid.data[index + 1] & HeightSampleMask;
    }
    else
    {
        unsigned int pair = heightGrid.data[index] >> shift;
        topLeft = pair & HeightSampleMask;
        topRight = (pair >> HeightSampleBits) & HeightSampleMask;
        bottomLeft = topLeft;
        bottomRight = topRight;
        if (row < heightGrid.maxRow)
        {
            pair = heightGrid.data[index + heightGrid.rowStrideWords] >> shift;
            bottomLeft = pair & HeightSampleMask;
            bottomRight = (pair >> HeightSampleBits) & HeightSampleMask;
        }
    }
    const int fractionX = x & HeightFractionMask;
    const int fractionY = y & HeightFractionMask;
    const int top = topLeft + (topRight - topLeft) * fractionX / HeightCellSize;
    const int bottom = bottomLeft + (bottomRight - bottomLeft) * fractionX / HeightCellSize;
    return top + (bottom - top) * fractionY / HeightCellSize;
}

void TerrainView::Draw(void* renderer)
{
    if (!bitmap)
    {
        return;
    }

    static_cast<CDC*>(renderer)->DrawBitmapRegion(
        bitmap,
        static_cast<unsigned short>(viewportBounds.left),
        static_cast<unsigned short>(viewportBounds.top),
        MaximumBitmapCopyExtent,
        MaximumBitmapCopyExtent,
        0,
        0,
        -1,
        0);
}

void TerrainView::DrawProjectedTerrainStrip(
    CBitmap* source, int left, int top, int right, int bottom, int clipTop, int clipBottom)
{
    unsigned char* sourcePixels = static_cast<unsigned char*>(source->GetPixelAddress(0, 0));
    unsigned char* destinationPixels = static_cast<unsigned char*>(bitmap->GetPixelAddress(0, 0));
    source->GetPixelAddress(0, 0);
    unsigned char* copyPixels = static_cast<unsigned char*>(bitmap->GetPixelAddress(0, 0));
    int destinationPitch = bitmap->pitch;
    int sourcePitch = source->pitch;
    int sourceWords = sourcePitch / 2;
    int destinationWords = destinationPitch / 2;
    unsigned int copyBytes = (right - left) * 2 + 2;
    RenderRegion(source, left, top, right, bottom);

    unsigned int projected = static_cast<unsigned int>(top) * ProjectionScale;
    int projectedOrigin = projected & ~255u;
    unsigned char* copyBase = copyPixels +
        (left - destinationWords * viewportBounds.top - viewportBounds.left) * 2;
    unsigned int fractionX = static_cast<unsigned int>(left) & 31;
    for (int row = top; row <= bottom; row += TerrainStripCellSize, projected += TerrainStripCellSize * ProjectionScale)
    {
        int upperBase = projected & ~255u;
        int lowerBase = (projected + TerrainStripCellSize * ProjectionScale) & ~255u;
        int upperLeftHeight = SampleTerrainGrid(heightGrid, left, row);
        int upperRightHeight = SampleTerrainGrid(heightGrid, static_cast<unsigned int>(left) + TerrainStripCellSize, row);
        int lowerLeftHeight = SampleTerrainGrid(heightGrid, left, static_cast<unsigned int>(row) + TerrainStripCellSize);
        int lowerRightHeight = SampleTerrainGrid(heightGrid, static_cast<unsigned int>(left) + TerrainStripCellSize,
            static_cast<unsigned int>(row) + TerrainStripCellSize);
        int upperSlope = (upperLeftHeight - upperRightHeight) * 8;
        int lowerSlope = (lowerLeftHeight - lowerRightHeight) * 8;
        int upperY = upperBase - upperLeftHeight * FixedPointScale;
        int lowerY = lowerBase - lowerLeftHeight * FixedPointScale;
        int upperLeftLight = SampleTerrainGrid(lightingGrid, left, row);
        int upperRightLight = SampleTerrainGrid(lightingGrid, static_cast<unsigned int>(left) + TerrainStripCellSize, row);
        int lowerLeftLight = SampleTerrainGrid(lightingGrid, left, static_cast<unsigned int>(row) + TerrainStripCellSize);
        int lowerRightLight = SampleTerrainGrid(lightingGrid, static_cast<unsigned int>(left) + TerrainStripCellSize,
            static_cast<unsigned int>(row) + TerrainStripCellSize);
        int upperLightSlope = (upperRightLight - upperLeftLight) * 8;
        int lowerLightSlope = (lowerRightLight - lowerLeftLight) * 8;
        int upperLight = upperLeftLight * FixedPointScale;
        int lowerLight = lowerLeftLight * FixedPointScale;
        upperY += fractionX * upperSlope;
        lowerY += fractionX * lowerSlope;
        upperLight += fractionX * upperLightSlope;
        lowerLight += fractionX * lowerLightSlope;

        if (upperSlope == 0 && lowerSlope == 0 && upperLeftHeight == lowerLeftHeight &&
            upperLightSlope == 0 && lowerLightSlope == 0 &&
            (upperLight & ~255) == NeutralTerrainLight * FixedPointScale &&
            (lowerLight & ~255) == NeutralTerrainLight * FixedPointScale)
        {
            int textureY = upperBase - projectedOrigin;
            int firstY = upperY >> 8;
            int lastY = lowerY >> 8;
            if (firstY < clipTop)
            {
                textureY += ((lowerBase - upperBase) / (lastY - firstY)) * (clipTop - firstY);
                firstY = clipTop;
            }
            if (lastY > clipBottom)
                lastY = clipBottom;
            if (firstY <= lastY)
            {
                unsigned char* sourceRow = sourcePixels + (textureY >> 8) * sourcePitch;
                unsigned char* destinationRow = copyBase + firstY * destinationWords * 2;
                for (int count = lastY - firstY + 1; count != 0; --count)
                {
                    stl::copy(sourceRow, sourceRow + copyBytes, destinationRow);
                    sourceRow += sourceWords * 2;
                    destinationRow += destinationWords * 2;
                }
            }
        }
        else
        {
            for (int x = left; x <= right; ++x)
            {
                int firstY = upperY >> 8;
                int lastY = lowerY >> 8;
                if (firstY < lastY)
                {
                    int textureY = upperBase - projectedOrigin;
                    int textureStep = (lowerBase - upperBase) / (lastY - firstY);
                    int lightStep = (lowerLight - upperLight) / (lastY - firstY);
                    int light = upperLight;
                    if (firstY < clipTop)
                    {
                        textureY += (clipTop - firstY) * textureStep;
                        light += (clipTop - firstY) * lightStep;
                        firstY = clipTop;
                    }
                    unsigned char* sourcePixel = sourcePixels + (textureY >> 8) * sourcePitch + (x - left) * 2;
                    unsigned char* destinationPixel = destinationPixels +
                        (firstY - viewportBounds.top) * destinationPitch + (x - viewportBounds.left) * 2;
                    if (lastY > clipBottom)
                        lastY = clipBottom + 1;
                    textureY &= 255;
                    while (firstY < lastY)
                    {
                        unsigned int pixel = *reinterpret_cast<unsigned short*>(sourcePixel);
                        int shade = light >> 8;
                        *reinterpret_cast<unsigned short*>(destinationPixel) =
                            g_rgb555RedShadeTable[shade][pixel >> 10] |
                            g_rgb555GreenBlueShadeTable[shade][(pixel & 1023) >> 5][pixel & 31];
                        destinationPixel += destinationPitch;
                        textureY += textureStep;
                        light += lightStep;
                        sourcePixel += (textureY >> 2) & ~63;
                        textureY &= 255;
                        ++firstY;
                    }
                }
                upperY += upperSlope;
                lowerY += lowerSlope;
                upperLight += upperLightSlope;
                lowerLight += lowerLightSlope;
            }
        }
    }
}

void TerrainView::RedrawArea(Rect32 area)
{
    const int pixelGroupMask = 3;
    area.left = stl::max(area.left & ~pixelGroupMask, viewportBounds.left);
    area.top = stl::max(area.top, viewportBounds.top);
    area.right = stl::min(area.right | pixelGroupMask, viewportBounds.right);
    area.bottom = stl::min(area.bottom, viewportBounds.bottom);
    if (area.left > area.right || area.top > area.bottom)
        return;

    CMemoryDC destination(bitmap);
    destination.OffsetOrigin(static_cast<short>(-viewportBounds.left), static_cast<short>(-viewportBounds.top));

    const int firstRow = FirstRedrawCellRowOnScreen(area.top);
    const int lastRow = FirstRedrawCellRowOnScreen(area.bottom) + MaximumHeightInRows + RedrawHeightCellSize - 1;
    CBitmap* strip = CreateLockedRedrawStrip(ProjectRow(lastRow - firstRow + 1) + 1);

    int stripBottom = lastRow;
    int stripRight;
    for (int stripLeft = area.left; stripLeft <= area.right; stripLeft = stripRight + 1)
    {
        const int nextCell = (stripLeft & ~(RedrawHeightCellSize - 1)) + RedrawHeightCellSize;
        stripRight = stl::min(nextCell - 1, area.right);

        // Skip cells whose lower edge still lies above the area.
        int stripTop = firstRow;
        for (;;)
        {
            const int edgeRow = stripTop + RedrawHeightCellSize;
            const int heightToClear = ProjectRow(edgeRow) - area.top;
            if (HeightAt(heightGrid, stripLeft, edgeRow) <= heightToClear ||
                HeightAt(heightGrid, nextCell, edgeRow) <= heightToClear)
                break;
            stripTop = edgeRow;
            if (stripTop >= stripBottom)
                break;
        }

        // Skip cells whose upper edge already lies below the area.
        stripBottom = lastRow;
        for (;;)
        {
            const int edgeRow = stripBottom - (RedrawHeightCellSize - 1);
            const int heightToReach = ProjectRow(edgeRow) - area.bottom;
            if (HeightAt(heightGrid, stripLeft, edgeRow) >= heightToReach ||
                HeightAt(heightGrid, nextCell, edgeRow) >= heightToReach)
                break;
            stripBottom -= RedrawHeightCellSize;
            if (stripBottom <= stripTop)
                break;
        }

        DrawProjectedTerrainStrip(strip, stripLeft, stripTop, stripRight, stripBottom, area.top, area.bottom);
    }

    UnlockMemory(strip->pixelsHandle);
    DeleteStrip(strip);
}

const char* TerrainView::LoadTransitionMasks()
{
    for (int index = 0; index < TransitionBankCount * TransitionBankSize; ++index)
    {
        if (transitionMasks[index])
        {
            UnlockMemory(transitionMasks[index]->pixelsHandle);
            delete transitionMasks[index];
        }
    }
    const char* error;
    transitionMasks[1] = LoadBitmapFromFile("terrain/transitions/a0001.bmp", &error, 0);
    transitionMasks[2] = LoadBitmapFromFile("terrain/transitions/a0010.bmp", &error, 0);
    transitionMasks[3] = LoadBitmapFromFile("terrain/transitions/a0011.bmp", &error, 0);
    transitionMasks[4] = LoadBitmapFromFile("terrain/transitions/a0100.bmp", &error, 0);
    transitionMasks[5] = LoadBitmapFromFile("terrain/transitions/a0101.bmp", &error, 0);
    transitionMasks[6] = LoadBitmapFromFile("terrain/transitions/a0110.bmp", &error, 0);
    transitionMasks[7] = LoadBitmapFromFile("terrain/transitions/a0111.bmp", &error, 0);
    transitionMasks[8] = LoadBitmapFromFile("terrain/transitions/a1000.bmp", &error, 0);
    transitionMasks[9] = LoadBitmapFromFile("terrain/transitions/a1001.bmp", &error, 0);
    transitionMasks[10] = LoadBitmapFromFile("terrain/transitions/a1010.bmp", &error, 0);
    transitionMasks[11] = LoadBitmapFromFile("terrain/transitions/a1011.bmp", &error, 0);
    transitionMasks[12] = LoadBitmapFromFile("terrain/transitions/a1100.bmp", &error, 0);
    transitionMasks[13] = LoadBitmapFromFile("terrain/transitions/a1101.bmp", &error, 0);
    transitionMasks[14] = LoadBitmapFromFile("terrain/transitions/a1110.bmp", &error, 0);
    transitionMasks[17] = LoadBitmapFromFile("terrain/transitions/b0001.bmp", &error, 0);
    transitionMasks[18] = LoadBitmapFromFile("terrain/transitions/b0010.bmp", &error, 0);
    transitionMasks[19] = LoadBitmapFromFile("terrain/transitions/b0011.bmp", &error, 0);
    transitionMasks[20] = LoadBitmapFromFile("terrain/transitions/b0100.bmp", &error, 0);
    transitionMasks[21] = LoadBitmapFromFile("terrain/transitions/b0101.bmp", &error, 0);
    transitionMasks[22] = LoadBitmapFromFile("terrain/transitions/b0110.bmp", &error, 0);
    transitionMasks[23] = LoadBitmapFromFile("terrain/transitions/b0111.bmp", &error, 0);
    transitionMasks[24] = LoadBitmapFromFile("terrain/transitions/b1000.bmp", &error, 0);
    transitionMasks[25] = LoadBitmapFromFile("terrain/transitions/b1001.bmp", &error, 0);
    transitionMasks[26] = LoadBitmapFromFile("terrain/transitions/b1010.bmp", &error, 0);
    transitionMasks[27] = LoadBitmapFromFile("terrain/transitions/b1011.bmp", &error, 0);
    transitionMasks[28] = LoadBitmapFromFile("terrain/transitions/b1100.bmp", &error, 0);
    transitionMasks[29] = LoadBitmapFromFile("terrain/transitions/b1101.bmp", &error, 0);
    transitionMasks[30] = LoadBitmapFromFile("terrain/transitions/b1110.bmp", &error, 0);
    transitionMasks[33] = LoadBitmapFromFile("terrain/transitions/c0001.bmp", &error, 0);
    transitionMasks[34] = LoadBitmapFromFile("terrain/transitions/c0010.bmp", &error, 0);
    transitionMasks[35] = LoadBitmapFromFile("terrain/transitions/c0011.bmp", &error, 0);
    transitionMasks[36] = LoadBitmapFromFile("terrain/transitions/c0100.bmp", &error, 0);
    transitionMasks[37] = LoadBitmapFromFile("terrain/transitions/c0101.bmp", &error, 0);
    transitionMasks[38] = LoadBitmapFromFile("terrain/transitions/c0110.bmp", &error, 0);
    transitionMasks[39] = LoadBitmapFromFile("terrain/transitions/c0111.bmp", &error, 0);
    transitionMasks[40] = LoadBitmapFromFile("terrain/transitions/c1000.bmp", &error, 0);
    transitionMasks[41] = LoadBitmapFromFile("terrain/transitions/c1001.bmp", &error, 0);
    transitionMasks[42] = LoadBitmapFromFile("terrain/transitions/c1010.bmp", &error, 0);
    transitionMasks[43] = LoadBitmapFromFile("terrain/transitions/c1011.bmp", &error, 0);
    transitionMasks[44] = LoadBitmapFromFile("terrain/transitions/c1100.bmp", &error, 0);
    transitionMasks[45] = LoadBitmapFromFile("terrain/transitions/c1101.bmp", &error, 0);
    transitionMasks[46] = LoadBitmapFromFile("terrain/transitions/c1110.bmp", &error, 0);
    transitionMasks[49] = LoadBitmapFromFile("terrain/transitions/d0001.bmp", &error, 0);
    transitionMasks[50] = LoadBitmapFromFile("terrain/transitions/d0010.bmp", &error, 0);
    transitionMasks[51] = LoadBitmapFromFile("terrain/transitions/d0011.bmp", &error, 0);
    transitionMasks[52] = LoadBitmapFromFile("terrain/transitions/d0100.bmp", &error, 0);
    transitionMasks[53] = LoadBitmapFromFile("terrain/transitions/d0101.bmp", &error, 0);
    transitionMasks[54] = LoadBitmapFromFile("terrain/transitions/d0110.bmp", &error, 0);
    transitionMasks[55] = LoadBitmapFromFile("terrain/transitions/d0111.bmp", &error, 0);
    transitionMasks[56] = LoadBitmapFromFile("terrain/transitions/d1000.bmp", &error, 0);
    transitionMasks[57] = LoadBitmapFromFile("terrain/transitions/d1001.bmp", &error, 0);
    transitionMasks[58] = LoadBitmapFromFile("terrain/transitions/d1010.bmp", &error, 0);
    transitionMasks[59] = LoadBitmapFromFile("terrain/transitions/d1011.bmp", &error, 0);
    transitionMasks[60] = LoadBitmapFromFile("terrain/transitions/d1100.bmp", &error, 0);
    transitionMasks[61] = LoadBitmapFromFile("terrain/transitions/d1101.bmp", &error, 0);
    transitionMasks[62] = LoadBitmapFromFile("terrain/transitions/d1110.bmp", &error, 0);
    for (int mask = FirstTransitionMask; mask <= LastTransitionMask; ++mask)
    {
        for (int bank = 0; bank < InitialTransitionBankCount; ++bank)
            LockMemory(transitionMasks[bank * TransitionBankSize + mask]->pixelsHandle);
    }
    GenerateTransitionMasks(0, 2, InitialTransitionBankCount, GeneratedTransitionBankCount, 1);
    GenerateTransitionMasks(1, 3, InitialTransitionBankCount + 1, GeneratedTransitionBankCount, 1);
    for (int index = 0; index < TransitionBankCount * TransitionBankSize; ++index)
    {
        if (transitionMasks[index])
            PrepareTerrainTransitionMask(transitionMasks[index]);
    }
    return error;
}

const char* TerrainView::GenerateTransitionMasks(int firstBank, int secondBank, int destinationBank, int count, int mode)
{
    for (int mask = FirstTransitionMask; mask <= LastTransitionMask; ++mask)
    {
        CBitmap* first = transitionMasks[firstBank * TransitionBankSize + mask];
        CBitmap* second = transitionMasks[secondBank * TransitionBankSize + mask];
        LockMemory(first->pixelsHandle);
        LockMemory(second->pixelsHandle);
        for (int step = 0; step < count; ++step)
        {
            CBitmap*& destination = transitionMasks[(destinationBank + step * 2) * TransitionBankSize + mask];
            destination = new CBitmap;
            if (!destination)
                return g_outOfMemoryError;
            const char* error = destination->Create(static_cast<unsigned short>(first->width), first->height,
                first->pixelFormat, nullptr, 1, 0);
            if (error)
                return error;
            LockMemory(destination->pixelsHandle);
            for (int y = 0; y < first->height; ++y)
            {
                const unsigned char* firstRow = static_cast<unsigned char*>(first->GetPixelAddress(0, y));
                const unsigned char* secondRow = static_cast<unsigned char*>(second->GetPixelAddress(0, y));
                unsigned char* destinationRow = static_cast<unsigned char*>(destination->GetPixelAddress(0, y));
                for (int x = 0; x < first->width; ++x)
                    destinationRow[x] = CombineTransitionIntensity(firstRow[x], secondRow[x], step, count, mode);
            }
        }
        UnlockMemory(first->pixelsHandle);
        UnlockMemory(second->pixelsHandle);
    }
    return nullptr;
}

void TerrainView::RenderRegion(CBitmap* destination, int left, int top, int right, int bottom)
{
    CMemoryDC context(destination);
    int initialScaledY = int(static_cast<unsigned int>(top) * ProjectionNumerator) / ProjectionDenominator;
    int scaledY = initialScaledY;
    int width = int(static_cast<unsigned int>(right) - static_cast<unsigned int>(left) + 1u);
    int tileWidth = TerrainTileSize - left % TerrainTileSize;
    if (width >= tileWidth)
        width = tileWidth;
    int y = top;
    do
    {
        int nextY = int((static_cast<unsigned int>(y) & ~63u) + TerrainTileSize);
        int endY = int(static_cast<unsigned int>(bottom) + 1u);
        if (endY < nextY)
            nextY = endY;
        int nextScaledY = int(static_cast<unsigned int>(nextY) * ProjectionNumerator) / ProjectionDenominator;
        int height = int(static_cast<unsigned int>(nextScaledY) - static_cast<unsigned int>(scaledY));
        unsigned int pitchPixels = static_cast<unsigned int>(int(destination->pitch)) >> 1;
        int offsetY = int(static_cast<unsigned int>(scaledY) - static_cast<unsigned int>(initialScaledY));
        unsigned short* pixels = static_cast<unsigned short*>(destination->GetPixelAddress(0, offsetY));
        RenderTerrainStrip(pixels, pitchPixels, left, y, width, height);
        y = nextY;
        scaledY = nextScaledY;
    } while (y <= bottom);
    Rect32 rectangle(left, top, right, bottom);
    if (g_terrainRegionCallbacks)
    {
        for (auto callback : *g_terrainRegionCallbacks)
            callback.invoke(&context, &rectangle);
    }
}

int TerrainView::IsTerrainAnimated(unsigned int x, unsigned int y)
{
    if (int(y) >= int(static_cast<unsigned int>(worldBounds.bottom) - worldBounds.top + 1u))
        y -= TerrainTileSize;
    if (int(x) >= int(static_cast<unsigned int>(worldBounds.right) - worldBounds.left + 1u))
        x -= TerrainTileSize;
    unsigned int packed = terrainGrid.data[(y >> PackedTerrainCoordinateShift) * terrainGrid.rowStrideWords + (x >> PackedTerrainWordShift)];
    unsigned int terrainIndex = (packed >> (((x >> PackedTerrainCoordinateShift) & PackedTerrainColumnMask) * PackedTerrainCellBits)) & MaximumByteValue;
    return g_game->terrainLayers[terrainIndex].frameCount > 1u;
}

// Compiler gap: not proven equal to the original (different: 268 of 270 trials agree. First difference: original: return ; rebuilt: fault access to 0xc2aa4000 (after 9 calls)). The unmodded game runs the original machine code for this function; Nemesis.exe replaces it with the version in src/mod/water.cpp.
ThreadRecord* TerrainView::UpdateTerrainAnimation(ThreadRecord* thread)
{
    if (!g_terrainAnimationUpdateSuppression)
    {
        ++animationFrame;
        AdvanceTerrainFrames();
        if (g_mapViewport->viewportState != g_lastTerrainAnimationTick)
        {
            g_lastTerrainAnimationTick = g_mapViewport->viewportState;
            RedrawAnimatedTerrain(*this);
        }
    }
    return RescheduleThread(thread, TerrainAnimationDelay);
}

void TerrainView::RenderTerrainStrip(unsigned short* destination, unsigned int destinationPitchPixels,
    int x, int y, int width, int height)
{
    const unsigned int column = x;
    const unsigned int row = y;
    const int scaledY = static_cast<int>(row * kProjectionNumerator) / static_cast<int>(kProjectionDenominator);
    unsigned int nextX = column + kTerrainTileSize;
    if (static_cast<int>(nextX) >= worldBounds.right - worldBounds.left + 1)
        nextX = column;
    unsigned int nextY = row + kTerrainTileSize;
    if (static_cast<int>(nextY) >= worldBounds.bottom - worldBounds.top + 1)
        nextY = row;
    const unsigned int corners[4] = {
        TerrainAt(terrainGrid, column, row), TerrainAt(terrainGrid, nextX, row),
        TerrainAt(terrainGrid, nextX, nextY), TerrainAt(terrainGrid, column, nextY)
    };
    unsigned int base = 0;
    for (; base < kTerrainCount; ++base)
    {
        if (!CornerMask(corners, base))
            continue;
        if (base == kSpecialTerrainFirst)
        {
            bool onlySpecialTerrains = true;
            for (unsigned int corner : corners)
            {
                if (corner != kSpecialTerrainFirst && corner != kSpecialTerrainSecond)
                    onlySpecialTerrains = false;
            }
            if (!onlySpecialTerrains)
                continue;
        }
        break;
    }
    if (base < kTerrainCount)
    {
        DrawTerrainDefinition(g_game->terrainLayers[base], destination, destinationPitchPixels,
            column, scaledY, width, height, nullptr, 0, false, false);
    }
    for (int pass = 0; pass < 3; ++pass)
    {
        for (unsigned int terrainIndex = 0; terrainIndex < kTerrainCount; ++terrainIndex)
        {
            if (terrainIndex == base)
                continue;
            if (pass == 0)
            {
                if (terrainIndex == kSpecialTerrainFirst || terrainIndex == kSpecialTerrainSecond)
                    continue;
            }
            else if (terrainIndex != (pass == 1 ? kSpecialTerrainFirst : kSpecialTerrainSecond))
            {
                continue;
            }
            const unsigned int cornersPresent = CornerMask(corners, terrainIndex);
            if (!cornersPresent)
                continue;
            TerrainDefinition& terrain = g_game->terrainLayers[terrainIndex];
            const int parity = (y / static_cast<int>(kTerrainTileSize)) & 1;
            const int maskX = static_cast<short>(x) % static_cast<int>(kTerrainTileSize);
            const int maskY = (static_cast<short>(y) % static_cast<int>(kTerrainTileSize))
                * static_cast<int>(kProjectionNumerator) / static_cast<int>(kProjectionDenominator);
            CBitmap* maskBitmap = transitionMasks[(terrain.transition + parity) * kTransitionMasksPerBank + (cornersPresent ^ kAllTerrainCorners)];
            int maskPitch = maskBitmap->pitch;
            unsigned char* mask = static_cast<unsigned char*>(maskBitmap->GetPixelAddress(maskX, maskY));
            DrawTerrainDefinition(terrain, destination, destinationPitchPixels,
                column, scaledY, width, height, mask, maskPitch, true, false);
            const int overlayIndex = terrain.transitionTerrain;
            if (overlayIndex == -1)
                continue;
            const int overlayMaskSet = terrain.animateTransition == 0
                ? g_game->terrainLayers[overlayIndex].transition : (animationFrame % kTransitionAnimationFrames) * kTransitionBanksPerFrame + kFirstAnimatedTransitionBank;
            maskBitmap = transitionMasks[(overlayMaskSet + parity) * kTransitionMasksPerBank + (cornersPresent ^ kAllTerrainCorners)];
            maskPitch = maskBitmap->pitch;
            mask = static_cast<unsigned char*>(maskBitmap->GetPixelAddress(maskX, maskY));
            DrawTerrainDefinition(g_game->terrainLayers[overlayIndex], destination, destinationPitchPixels,
                column, scaledY, width, height, mask, maskPitch, true, true);
        }
    }
}

void TerrainView::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "terain");
    PersistTerrainRectangle(stream, viewportBounds, "rcview");
    PersistTerrainRectangle(stream, worldBounds, "rcmap");
    stream->SerializeInt(&animationFrame, "frame");
    stream->SerializeObjectReference(&heightGrid, "height");
    stream->SerializeObjectReference(&lightingGrid, "light");
    stream->SerializeObjectReference(&auxiliaryGrid, "transitions");
    stream->SerializeObjectReference(&terrainGrid, "terrain");
}

void RebuildVisibleDecor()
{
    stl::allocator<CVXVisible*> objectAllocator;
    stl::vector<CVXVisible*> objects;
    DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
    while (IsNonzero(iterator))
    {
        VisibleSortNode* entry = ReadDecorEntryWord(iterator);
        if (!entry->layerIndex)
            objects.push_back(entry->owner);
        g_mapView->AdvanceObjectIterator(iterator);
    }
    FreeDecorEntryStorage(iterator);

    for (CVXVisible* object : objects)
    {
        if (!object)
            continue;
        CVXVisibleDecorObj* visible = static_cast<CVXVisibleDecorObj*>(
            object->CastTo(g_cvxVisibleDecorObjClassName));
        if (visible && (!visible->decorObject || !visible->decorObject->CastTo(g_decorObjectClassName)))
            delete visible;
    }

    Rect32 scan;
    const Rect32& projectedBounds = g_mapView->projectedMapBounds;
    scan = *g_mapView->UnprojectTerrainBounds(&scan, projectedBounds.left, projectedBounds.top,
                                             projectedBounds.right, projectedBounds.bottom);
    scan.left -= scan.left % DecorCellSize;
    scan.top -= scan.top % DecorCellSize;
    World* world = g_world;
    scan.Intersect(&world->bounds);
    bool keepScanning = true;
    for (int y = scan.top; y <= scan.bottom && keepScanning; y += DecorCellSize)
    {
        for (int x = scan.left; x <= scan.right; x += DecorCellSize)
        {
            PackedGridCellReference reference;
            PackedGridCellReference* cell = world->decorGrid.GetCellReference(&reference, x, y);
            unsigned int decorCode = (*cell->word >> (cell->bitOffset & PackedWordShiftMask)) & DecorCodeMask;
            Point32 position = {x, y};
            if (decorCode && !CreateVisibleTerrainDecor(decorCode, &position))
            {
                keepScanning = false;
                break;
            }
        }
    }

    MapView* view = g_mapView;
    Rect32 area = view->viewport;
    area.left -= DecorRefreshMargin;
    area.top -= DecorRefreshMargin;
    area.right += DecorRefreshMargin;
    area.bottom += DecorRefreshBottomMargin;
    area.left = stl::max(area.left, view->projectedMapBounds.left);
    area.top = stl::max(area.top, view->projectedMapBounds.top);
    area.right = stl::min(area.right, view->projectedMapBounds.right);
    area.bottom = stl::min(area.bottom, view->projectedMapBounds.bottom);
    Rect32 unprojected;
    Rect32* regionBounds = view->UnprojectTerrainBounds(&unprojected, area.left, area.top,
                                                      area.right, area.bottom);
    RectangleArea region(*regionBounds);
    g_world->RefreshObjectPositionsInRegion(&region, &objectAllocator);
}

__declspec(noinline) bool __stdcall CreateVisibleTerrainDecor(unsigned int decorCode, const Point32* position)
{
    Rect32 bounds;
    GetProjectedGraphicBounds(decorCode, position->x, position->y, &bounds);
    const Rect32& viewport = g_mapView->viewport;
    if (viewport.left > bounds.right || viewport.right < bounds.left ||
        viewport.top > bounds.bottom || viewport.bottom < bounds.top)
        return true;
    CVXVisibleDecorObj* object = new CVXVisibleDecorObj(position, decorCode);
    if (object)
        object->RestartAnimationScheduling();
    return true;
}
