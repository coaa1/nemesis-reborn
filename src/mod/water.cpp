// Water that flows instead of flicking. The game showed animated terrain (water, its shores, lava) in a handful of frames and
// switched the whole map to the next one every 200 ms. Now each animated strip is drawn in its current frame and in the next one,
// and the two are cross-faded by how far the 200 ms have gone; the view redraws its animated terrain about 30 times a second.
// The frames themselves still change every 200 ms, exactly as before: only what is shown in between is new.
//
// Fading must not cost a frame its drawing: each animated strip the view asks for is drawn once in the current frame and once in
// the next, and both are kept until the frames move on. In between, a redraw only mixes the two kept strips again, by a weight
// that grows with the time. The view asks for the same strips for as long as it stands still, so a zoomed-out view full of sea
// costs about one drawing of its water every 200 ms, not twelve.
//
// TerrainView::RenderTerrainStrip and TerrainView::UpdateTerrainAnimation take the place of the game's own, and so do:
// - TerrainView::SetBounds: a view that changes its size, zooming out, keeps the terrain it has drawn and draws only its new edges,
//   where the game drew all of it again;
// - TerrainView::RedrawArea: a large area is drawn on all cores, a column of cells on each, the columns being independent. The renderer below is
// the readable one of src/nemesis/world/TerrainView.cpp, proven equal to the original, over a view passed in.
#include "world/TerrainView.h"

#include <emmintrin.h>

#include "base/Geometry.h"
#include "base/Memory.h"
#include "engine/ThreadManager.h"
#include "graphics/Bitmap.h"
#include "graphics/BlockIndexedTexture.h"
#include "graphics/MemoryDC.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "game/ScriptMap.h"
#include "world/World.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainRenderer.h"
#include "game/ScriptAI.h"
#include "editor/MapEditorGame.h"
#include "ui/MapDebugOverlay.h"
#include "scaler.h"

namespace
{
const int ProjectionScale = 181;                           // the view is tilted: world rows times 181/256
const int RedrawHeightCellSize = 32;

const int InverseProjectionScale = 362;
const int ProjectionShift = 8;
const int ProjectionUnit = 1 << ProjectionShift;

// The highest terrain can lift rows into view that start this far below the visible area.
const int MaximumHeightInRows = 384;

const short StripPixelFormat = 3;
const int StripOrientation = 1;
const unsigned int TerrainAnimationDelay = 200;
const short TerrainBitmapFormat = 3;                       // 16 bits a pixel, as the game makes the view's bitmap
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

void AddRedrawColumns(TerrainView& view, Rect32 area);
void DrawRedrawColumns(TerrainView& view);

// Marks a run of cells to be drawn again: it is drawn with the others, by DrawRedrawColumns.
void RedrawRun(TerrainView& view, Rect32 run)
{
    const Rect32& world = view.worldBounds;
    run.left = stl::max(run.left, world.left);
    run.top = stl::max(run.top, world.top);
    run.right = stl::min(run.right, world.right);
    run.bottom = stl::min(run.bottom, world.bottom);

    const Rect32 dirty = ProjectArea(run);
    AddRedrawColumns(view, dirty);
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

// `frame`: which of the terrain's frames to draw.
void DrawTerrainDefinition(TerrainDefinition& terrain, unsigned int frame, unsigned short* destination, int destinationPitch,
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
        frameStart = static_cast<int>(frame * terrain.frameHeight);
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
        frameStart = static_cast<int>(frame * terrain.frameHeight);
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

// Draws again what animates on the screen, in runs of cells.
void RedrawAnimatedTerrain(TerrainView& view)
{
    const int visibleLeft = g_mapView->viewport.left;
    const int visibleRight = g_mapView->viewport.right;
    const int firstRow = FirstRedrawCellRowOnScreen(g_mapView->viewport.top);
    const int endRow = FirstRedrawCellRowOnScreen(g_mapView->viewport.bottom) + MaximumHeightInRows + AnimationHeightCellSize;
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
    DrawRedrawColumns(view);                               // all of them at once, on all cores
}

// A terrain's frame `framesAhead` frames from now, as the frames move on: terrains of one frame stay as they are.
unsigned int FrameAhead(const TerrainDefinition& terrain, unsigned int framesAhead)
{
    return terrain.frameCount < 2 ? terrain.animationFrame : (terrain.animationFrame + framesAhead) % terrain.frameCount;
}

// Draws a strip of terrain as it will be `framesAhead` frames from now. Returns whether any of it animates. It changes
// nothing, so that strips can be drawn on several threads at once.
bool RenderTerrainFrame(TerrainView& view, unsigned int framesAhead, unsigned short* destination, unsigned int destinationPitchPixels,
    int x, int y, int width, int height)
{
    const int transitionFrame = view.animationFrame + static_cast<int>(framesAhead);
    bool animated = false;
    const unsigned int column = x;
    const unsigned int row = y;
    const int scaledY = static_cast<int>(row * kProjectionNumerator) / static_cast<int>(kProjectionDenominator);
    unsigned int nextX = column + kTerrainTileSize;
    if (static_cast<int>(nextX) >= view.worldBounds.right - view.worldBounds.left + 1)
        nextX = column;
    unsigned int nextY = row + kTerrainTileSize;
    if (static_cast<int>(nextY) >= view.worldBounds.bottom - view.worldBounds.top + 1)
        nextY = row;
    const unsigned int corners[4] = {
        TerrainAt(view.terrainGrid, column, row), TerrainAt(view.terrainGrid, nextX, row),
        TerrainAt(view.terrainGrid, nextX, nextY), TerrainAt(view.terrainGrid, column, nextY)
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
        animated |= g_game->terrainLayers[base].frameCount > 1;
        DrawTerrainDefinition(g_game->terrainLayers[base], FrameAhead(g_game->terrainLayers[base], framesAhead),
            destination, destinationPitchPixels,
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
            animated |= terrain.frameCount > 1;
            const int parity = (y / static_cast<int>(kTerrainTileSize)) & 1;
            const int maskX = static_cast<short>(x) % static_cast<int>(kTerrainTileSize);
            const int maskY = (static_cast<short>(y) % static_cast<int>(kTerrainTileSize))
                * static_cast<int>(kProjectionNumerator) / static_cast<int>(kProjectionDenominator);
            CBitmap* maskBitmap = view.transitionMasks[(terrain.transition + parity) * kTransitionMasksPerBank + (cornersPresent ^ kAllTerrainCorners)];
            int maskPitch = maskBitmap->pitch;
            unsigned char* mask = static_cast<unsigned char*>(maskBitmap->GetPixelAddress(maskX, maskY));
            DrawTerrainDefinition(terrain, FrameAhead(terrain, framesAhead), destination, destinationPitchPixels,
                column, scaledY, width, height, mask, maskPitch, true, false);
            const int overlayIndex = terrain.transitionTerrain;
            if (overlayIndex == -1)
                continue;
            animated |= terrain.animateTransition != 0 || g_game->terrainLayers[overlayIndex].frameCount > 1;
            const int overlayMaskSet = terrain.animateTransition == 0
                ? g_game->terrainLayers[overlayIndex].transition : (transitionFrame % kTransitionAnimationFrames) * kTransitionBanksPerFrame + kFirstAnimatedTransitionBank;
            maskBitmap = view.transitionMasks[(overlayMaskSet + parity) * kTransitionMasksPerBank + (cornersPresent ^ kAllTerrainCorners)];
            maskPitch = maskBitmap->pitch;
            mask = static_cast<unsigned char*>(maskBitmap->GetPixelAddress(maskX, maskY));
            DrawTerrainDefinition(g_game->terrainLayers[overlayIndex], FrameAhead(g_game->terrainLayers[overlayIndex], framesAhead),
                destination, destinationPitchPixels,
                column, scaledY, width, height, mask, maskPitch, true, true);
        }
    }
    return animated;
}

// --- Cross-fading ----------------------------------------------------------------------------------------------------------

const unsigned int FadeRedrawInterval = 33;                // milliseconds between redraws of animated terrain while it fades
const unsigned int FadeSteps = 32;                         // 16-bit pixels have 5 bits a channel: 32 steps are all there are
const unsigned int LargestStripWidth = 64;                 // RenderRegion never draws past a terrain tile
const unsigned int LargestStripHeight = 64;

const double FadeBudgetPixels = 4.0e6;                     // a view this large (a screen at 1:1) fades every FadeRedrawInterval

unsigned int g_fadeElapsed;                                // milliseconds since the frames last changed
unsigned int g_fadeInterval = FadeRedrawInterval;          // until the next fading redraw

// Fading redraws every animated pixel in view. With much of the map in view (zoomed out) it is done less often, for about the cost
// a second of a view of FadeBudgetPixels; at that scale the steps cannot be told apart. The frames still change on time.
unsigned int FadeRedrawIntervalFor(const TerrainView& view)
{
    const Rect32& bounds = view.viewportBounds;
    const double pixels = double(bounds.right - bounds.left + 1) * double(bounds.bottom - bounds.top + 1);
    const double interval = FadeRedrawInterval * pixels / FadeBudgetPixels;
    return interval < FadeRedrawInterval ? FadeRedrawInterval
         : interval > TerrainAnimationDelay ? TerrainAnimationDelay : static_cast<unsigned int>(interval);
}

// The weight of the next frame, 0 to FadeSteps.
unsigned int FadeWeight()
{
    return g_fadeElapsed * FadeSteps / TerrainAnimationDelay;
}

// A 16-bit pixel (5 bits of red, green and blue) spread so that each channel can be multiplied without running into the next.
unsigned int SpreadChannels(unsigned short pixel)
{
    const unsigned int RedAndBlue = 0x7c1f, Green = 0x03e0;
    return (pixel & RedAndBlue) | (static_cast<unsigned int>(pixel & Green) << 16);
}

unsigned short JoinChannels(unsigned int spread)
{
    const unsigned int RedAndBlue = 0x7c1f, Green = 0x03e0;
    return static_cast<unsigned short>((spread & RedAndBlue) | ((spread >> 16) & Green));
}

// Mixes `next` into `destination` by weight / FadeSteps, each channel rounded down: (mine * keep + next * weight) / 32.
// Eight pixels at a time; the arithmetic is that of one pixel at a time, channel by channel, so the result is the same.
void CrossFade(unsigned short* destination, unsigned int destinationPitch, const unsigned short* next, unsigned int nextPitch,
    int width, int height, unsigned int weight)
{
    const unsigned int keep = FadeSteps - weight;
    const unsigned int ChannelBits = 5, ChannelMask = 0x1f, RedShift = 10, FadeShift = 5;   // 5-5-5: blue, green, red
    const __m128i keepFactor = _mm_set1_epi16(static_cast<short>(keep));
    const __m128i nextFactor = _mm_set1_epi16(static_cast<short>(weight));
    const __m128i channel = _mm_set1_epi16(ChannelMask);
    for (int row = 0; row < height; ++row, destination += destinationPitch, next += nextPitch)
    {
        int column = 0;
        for (; column + 8 <= width; column += 8)
        {
            const __m128i mine = _mm_loadu_si128(reinterpret_cast<const __m128i*>(destination + column));
            const __m128i theirs = _mm_loadu_si128(reinterpret_cast<const __m128i*>(next + column));
            __m128i mixed = _mm_setzero_si128();
            for (unsigned int shift = 0; shift <= RedShift; shift += ChannelBits)
            {
                const __m128i a = _mm_and_si128(_mm_srli_epi16(mine, static_cast<int>(shift)), channel);
                const __m128i b = _mm_and_si128(_mm_srli_epi16(theirs, static_cast<int>(shift)), channel);
                const __m128i sum = _mm_add_epi16(_mm_mullo_epi16(a, keepFactor), _mm_mullo_epi16(b, nextFactor));
                mixed = _mm_or_si128(mixed, _mm_slli_epi16(_mm_srli_epi16(sum, FadeShift), static_cast<int>(shift)));
            }
            _mm_storeu_si128(reinterpret_cast<__m128i*>(destination + column), mixed);
        }
        for (; column < width; ++column)
        {
            const unsigned int mixed = SpreadChannels(destination[column]) * keep + SpreadChannels(next[column]) * weight;
            destination[column] = JoinChannels(mixed / FadeSteps);
        }
    }
}

// --- Kept strips -----------------------------------------------------------------------------------------------------------

const unsigned int KeptStripSlots = 16384;                 // a power of two; at most three quarters of them are used
const unsigned int KeptStripPixels = 12 * 1024 * 1024;     // 24 MB of pixels for each of the two frames
const unsigned int SlotsInUseLimit = KeptStripSlots / 4 * 3;

struct KeptStrip
{
    int x, y;
    unsigned short width, height;
    unsigned int firstPixel;                               // in KeptFrame::pixels, plus one: 0 is an empty slot
};

// The animated strips drawn in one frame of the animation, the frames counted as they move on.
struct KeptFrame
{
    unsigned int frameNumber;
    unsigned int pixelsUsed;
    unsigned int slotsUsed;
    unsigned short* pixels;
    KeptStrip slots[KeptStripSlots];
};

KeptFrame g_keptFrames[2];                                 // the current frame and the next, by the parity of their numbers
unsigned int g_frameNumber;                                // how often the frames have moved on
const void* g_keptView;                                    // the view and the world they were drawn for
const void* g_keptWorld;

void ForgetKeptFrame(KeptFrame& kept, unsigned int frameNumber)
{
    kept.frameNumber = frameNumber;
    kept.pixelsUsed = 0;
    kept.slotsUsed = 0;
    memset(kept.slots, 0, sizeof(kept.slots));
}

// The strips kept for frame `frameNumber`, none if they were for another.
KeptFrame& KeptFrameFor(unsigned int frameNumber)
{
    KeptFrame& kept = g_keptFrames[frameNumber & 1];
    if (kept.frameNumber != frameNumber)
        ForgetKeptFrame(kept, frameNumber);
    return kept;
}

// Whether strips can be kept now. Terrain only changes in the map editor, which draws it as it is; another view or another
// world forgets them all.
bool CanKeepStrips(const TerrainView& view, int width, int height)
{
    if (g_currentEditorTool || width > static_cast<int>(LargestStripWidth) || height > static_cast<int>(LargestStripHeight))
        return false;
    if (g_keptView != &view || g_keptWorld != g_world)
    {
        g_keptView = &view;
        g_keptWorld = g_world;
        ForgetKeptFrame(g_keptFrames[0], g_frameNumber + 2);
        ForgetKeptFrame(g_keptFrames[1], g_frameNumber + 3);
    }
    for (KeptFrame& kept : g_keptFrames)
    {
        if (!kept.pixels)
            kept.pixels = static_cast<unsigned short*>(VirtualAlloc(nullptr, KeptStripPixels * sizeof(unsigned short),
                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!kept.pixels)
            return false;
    }
    return true;
}

// Strips are drawn on several threads at once: the table of kept strips is changed and read by one at a time.
volatile long g_keptStripsLock;

class KeptStripsLock
{
public:
    KeptStripsLock()
    {
        while (InterlockedExchange(&g_keptStripsLock, 1))
            YieldProcessor();
    }
    ~KeptStripsLock() { InterlockedExchange(&g_keptStripsLock, 0); }
};

unsigned int SlotOf(int x, int y)
{
    return (static_cast<unsigned int>(x) * 73856093u ^ static_cast<unsigned int>(y) * 19349663u) & (KeptStripSlots - 1);
}

// The kept strip at (x, y) of this size, or null.
const unsigned short* FindKeptStrip(const KeptFrame& kept, int x, int y, int width, int height)
{
    KeptStripsLock lock;
    for (unsigned int slot = SlotOf(x, y);; slot = (slot + 1) & (KeptStripSlots - 1))
    {
        const KeptStrip& strip = kept.slots[slot];
        if (!strip.firstPixel)
            return nullptr;
        if (strip.x == x && strip.y == y && strip.width == width && strip.height == height)
            return kept.pixels + strip.firstPixel - 1;
    }
}

// Room for a strip at (x, y) of this size, its rows `width` pixels apart; null when the frame has no more room.
unsigned short* KeepStrip(KeptFrame& kept, int x, int y, int width, int height)
{
    const unsigned int size = static_cast<unsigned int>(width * height);
    KeptStripsLock lock;
    if (kept.slotsUsed >= SlotsInUseLimit || kept.pixelsUsed + size > KeptStripPixels)
        return nullptr;
    unsigned int slot = SlotOf(x, y);
    while (kept.slots[slot].firstPixel)
        slot = (slot + 1) & (KeptStripSlots - 1);
    KeptStrip& strip = kept.slots[slot];
    strip.x = x;
    strip.y = y;
    strip.width = static_cast<unsigned short>(width);
    strip.height = static_cast<unsigned short>(height);
    strip.firstPixel = kept.pixelsUsed + 1;
    ++kept.slotsUsed;
    unsigned short* pixels = kept.pixels + kept.pixelsUsed;
    kept.pixelsUsed += size;
    return pixels;
}

void CopyStrip(unsigned short* destination, unsigned int destinationPitch, const unsigned short* source, unsigned int sourcePitch,
    int width, int height)
{
    for (int row = 0; row < height; ++row, destination += destinationPitch, source += sourcePitch)
        memcpy(destination, source, static_cast<unsigned int>(width) * sizeof(unsigned short));
}


unsigned short* g_savedTerrain;                            // the part of the view's terrain kept while its bitmap changes size
unsigned int g_savedTerrainPixels;

// Copies the pixels of `area` between `pixels` (rows `area`'s width apart) and `bitmap`, which covers `bounds` of the map.
void CopyArea(CBitmap* bitmap, const Rect32& bounds, unsigned short* pixels, const Rect32& area, bool intoBitmap)
{
    const int width = area.right - area.left + 1;
    LockMemory(bitmap->pixelsHandle);
    for (int y = area.top; y <= area.bottom; ++y, pixels += width)
    {
        void* row = bitmap->GetPixelAddress(area.left - bounds.left, y - bounds.top);
        if (intoBitmap)
            memcpy(row, pixels, static_cast<unsigned int>(width) * sizeof(unsigned short));
        else
            memcpy(pixels, row, static_cast<unsigned int>(width) * sizeof(unsigned short));
    }
    UnlockMemory(bitmap->pixelsHandle);
}

// Room for `count` pixels of terrain to be kept.
unsigned short* SavedTerrainRoom(unsigned int count)
{
    if (count > g_savedTerrainPixels)
    {
        if (g_savedTerrain)
            VirtualFree(g_savedTerrain, 0, MEM_RELEASE);
        g_savedTerrain = static_cast<unsigned short*>(VirtualAlloc(nullptr, count * sizeof(unsigned short),
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        g_savedTerrainPixels = g_savedTerrain ? count : 0;
    }
    return g_savedTerrain;
}

// --- Drawing areas on all cores ----------------------------------------------------------------------------------------------

const int SmallestSharedRedraw = 16;                       // columns of cells: fewer are drawn on this thread alone
const int MaximumRedrawParts = scaler::MOST_PARTS;         // as many as scaler::onAllCores shares work out to

int HeightAt(const PackedGrid32x8& heights, int x, int y)
{
    return static_cast<int>(heights.GetCell(x / RedrawHeightCellSize, y / RedrawHeightCellSize));
}

// One column of cells to draw: its pixel columns, the rows of cells that can reach into the area, and the area's rows on the screen.
struct RedrawColumn
{
    int left, right, top, bottom;
    int clipTop, clipBottom;
    int stripHeight;                                       // the rows of the strip the game would draw it in
};

const int MaximumRedrawColumns = 4096;
const int MaximumColumnsOfAnArea = 8192 / 32 + 2;           // a view is at most 8192 pixels wide

struct SharedRedraw
{
    TerrainView* view;
    RedrawColumn columns[MaximumRedrawColumns];
    int columnCount;
    CBitmap* strips[MaximumRedrawParts];
};

SharedRedraw g_redraw;                                     // drawn on the main thread only, so one is enough

void DrawRedrawColumns(TerrainView& view);

// Adds the columns of cells that draw `area` of the view, as TerrainView::RedrawArea finds them. Those added before are drawn
// first when there would be no room.
void AddRedrawColumns(TerrainView& view, Rect32 area)
{
    if (g_redraw.columnCount > MaximumRedrawColumns - MaximumColumnsOfAnArea)
        DrawRedrawColumns(view);
    const int pixelGroupMask = 3;
    const Rect32& bounds = view.viewportBounds;
    area.left = stl::max(area.left & ~pixelGroupMask, bounds.left);
    area.top = stl::max(area.top, bounds.top);
    area.right = stl::min(area.right | pixelGroupMask, bounds.right);
    area.bottom = stl::min(area.bottom, bounds.bottom);
    if (area.left > area.right || area.top > area.bottom)
        return;

    const int firstRow = FirstRedrawCellRowOnScreen(area.top);
    const int lastRow = FirstRedrawCellRowOnScreen(area.bottom) + MaximumHeightInRows + RedrawHeightCellSize - 1;
    int stripBottom = lastRow;
    int stripRight;
    for (int stripLeft = area.left; stripLeft <= area.right; stripLeft = stripRight + 1)
    {
        const int nextCell = (stripLeft & ~(RedrawHeightCellSize - 1)) + RedrawHeightCellSize;
        stripRight = stl::min(nextCell - 1, area.right);

        // Skip cells whose lower edge still lies above the area (where a column starts depends on where the one before ended).
        int stripTop = firstRow;
        for (;;)
        {
            const int edgeRow = stripTop + RedrawHeightCellSize;
            const int heightToClear = ProjectRow(edgeRow) - area.top;
            if (HeightAt(view.heightGrid, stripLeft, edgeRow) <= heightToClear ||
                HeightAt(view.heightGrid, nextCell, edgeRow) <= heightToClear)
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
            if (HeightAt(view.heightGrid, stripLeft, edgeRow) >= heightToReach ||
                HeightAt(view.heightGrid, nextCell, edgeRow) >= heightToReach)
                break;
            stripBottom -= RedrawHeightCellSize;
            if (stripBottom <= stripTop)
                break;
        }
        if (g_redraw.columnCount == MaximumRedrawColumns)
            DrawRedrawColumns(view);
        g_redraw.columns[g_redraw.columnCount++] = {stripLeft, stripRight, stripTop, stripBottom, area.top, area.bottom,
                                                    ProjectRow(lastRow - firstRow + 1) + 1};
    }
}

// Where part `part` of `parts` begins: columns at the same place stay on one thread, in their order, as they may overlap.
int FirstColumnOfPart(int part, int parts)
{
    int index = g_redraw.columnCount * part / parts;
    while (index > 0 && index < g_redraw.columnCount && g_redraw.columns[index].left == g_redraw.columns[index - 1].left)
        ++index;
    return index;
}

void DrawRedrawColumns(void*, int part, int parts)
{
    for (int i = FirstColumnOfPart(part, parts), end = FirstColumnOfPart(part + 1, parts); i < end; ++i)
    {
        const RedrawColumn& column = g_redraw.columns[i];
        g_redraw.view->DrawProjectedTerrainStrip(g_redraw.strips[part], column.left, column.top, column.right, column.bottom,
            column.clipTop, column.clipBottom);
    }
}

// Draws the columns added since the last time, on all cores when there are many, and forgets them.
void DrawRedrawColumns(TerrainView& view)
{
    if (!g_redraw.columnCount)
        return;
    int stripHeight = 0;
    for (int i = 0; i < g_redraw.columnCount; ++i)
        stripHeight = stl::max(stripHeight, g_redraw.columns[i].stripHeight);
    const bool shared = g_redraw.columnCount >= SmallestSharedRedraw &&
        (!g_terrainRegionCallbacks || g_terrainRegionCallbacks->empty());
    if (shared)
    {
        CanKeepStrips(view, 1, 1);                         // the kept strips are made ready here, not on the other threads
        KeptFrameFor(g_frameNumber);
        KeptFrameFor(g_frameNumber + 1);
    }
    const int parts = shared ? scaler::parts() : 1;
    g_redraw.view = &view;
    for (int part = 0; part < parts; ++part)
        g_redraw.strips[part] = CreateLockedRedrawStrip(stripHeight);
    LockMemory(view.bitmap->pixelsHandle);                 // as the game's drawing context kept it locked
    if (shared)
        scaler::onAllCores(DrawRedrawColumns, nullptr);
    else
        DrawRedrawColumns(nullptr, 0, 1);
    UnlockMemory(view.bitmap->pixelsHandle);
    for (int part = 0; part < parts; ++part)
    {
        UnlockMemory(g_redraw.strips[part]->pixelsHandle);
        DeleteStrip(g_redraw.strips[part]);
    }
    g_redraw.columnCount = 0;
}

}  // namespace

// The game's own, but with the columns of cells worked out first, in its order, and then drawn on all cores when there are many.
void TerrainView::RedrawArea(Rect32 area)
{
    AddRedrawColumns(*this, area);
    DrawRedrawColumns(*this);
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
    const int width = bounds.right - bounds.left + 1, height = bounds.bottom - bounds.top + 1;
    if (bitmap && (width != bitmap->width || height != bitmap->height) && !empty)
    {
        const unsigned int kept = static_cast<unsigned int>((overlap.right - overlap.left + 1) * (overlap.bottom - overlap.top + 1));
        if (unsigned short* saved = SavedTerrainRoom(kept))
        {
            CopyArea(bitmap, old, saved, overlap, false);
            if (!bitmap->Create(static_cast<short>(width), static_cast<short>(height), TerrainBitmapFormat, nullptr, 1, 0))
            {
                CopyArea(bitmap, bounds, saved, overlap, true);
                RedrawArea(left);
                RedrawArea(top);
                RedrawArea(right);
                RedrawArea(bottom);
                return;
            }
        }
    }
    if (!bitmap || width != bitmap->width || height != bitmap->height)
    {
        if (!bitmap)
            bitmap = new CBitmap;
        bitmap->Create(static_cast<short>(width), static_cast<short>(height), TerrainBitmapFormat, nullptr, 1, 0);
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

void TerrainView::RenderTerrainStrip(unsigned short* destination, unsigned int destinationPitchPixels,
    int x, int y, int width, int height)
{
    unsigned short scratch[LargestStripWidth * LargestStripHeight];    // the next frame, when it cannot be kept
    if (!CanKeepStrips(*this, width, height))
    {
        const bool animated = RenderTerrainFrame(*this, 0, destination, destinationPitchPixels, x, y, width, height);
        const unsigned int weight = FadeWeight();
        if (!animated || weight == 0 || width > static_cast<int>(LargestStripWidth) || height > static_cast<int>(LargestStripHeight))
            return;
        RenderTerrainFrame(*this, 1, scratch, LargestStripWidth, x, y, width, height);
        CrossFade(destination, destinationPitchPixels, scratch, LargestStripWidth, width, height, weight);
        return;
    }

    // The strip in the current frame: kept, or drawn and kept if it animates. A strip that does not animate is not faded.
    KeptFrame& current = KeptFrameFor(g_frameNumber);
    if (const unsigned short* kept = FindKeptStrip(current, x, y, width, height))
    {
        CopyStrip(destination, destinationPitchPixels, kept, width, width, height);
    }
    else
    {
        if (!RenderTerrainFrame(*this, 0, destination, destinationPitchPixels, x, y, width, height))
            return;
        if (unsigned short* room = KeepStrip(current, x, y, width, height))
            CopyStrip(room, width, destination, destinationPitchPixels, width, height);
    }

    const unsigned int weight = FadeWeight();
    if (weight == 0)
        return;
    KeptFrame& next = KeptFrameFor(g_frameNumber + 1);
    const unsigned short* coming = FindKeptStrip(next, x, y, width, height);
    unsigned int comingPitch = width;
    if (!coming)
    {
        unsigned short* room = KeepStrip(next, x, y, width, height);
        if (!room)
        {
            room = scratch;
            comingPitch = LargestStripWidth;
        }
        RenderTerrainFrame(*this, 1, room, comingPitch, x, y, width, height);
        coming = room;
    }
    CrossFade(destination, destinationPitchPixels, coming, comingPitch, width, height, weight);
}

ThreadRecord* TerrainView::UpdateTerrainAnimation(ThreadRecord* thread)
{
    if (!g_terrainAnimationUpdateSuppression)
    {
        g_fadeElapsed += g_fadeInterval;
        if (g_fadeElapsed >= TerrainAnimationDelay)
        {
            g_fadeElapsed -= TerrainAnimationDelay;
            ++animationFrame;
            AdvanceTerrainFrames();
            ++g_frameNumber;                               // the next frame's kept strips are now the current ones
        }
        if (g_mapViewport->viewportState != g_lastTerrainAnimationTick)
        {
            g_lastTerrainAnimationTick = g_mapViewport->viewportState;
            RedrawAnimatedTerrain(*this);
        }
    }
    g_fadeInterval = FadeRedrawIntervalFor(*this);
    return RescheduleThread(thread, g_fadeInterval);
}
