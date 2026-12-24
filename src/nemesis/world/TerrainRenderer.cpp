#include "world/TerrainRenderer.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "platform/CRuntime.h"
#include "world/PackedByteGrid.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum
{
    kTerrainSampleSpacing = 32,
    kPackedSampleMask = 255,
    kLightLevels = 32,
    kNeutralLightLevel = 16,
    kMaximumLightLevel = 31,
    kShadeDivisor = 20,
    kMaximumSlopeShade = 21,
    kProjectedRowStep = 0x16a0,
    kUnscaledTileWidth = 64,
    kProjectedTileExtent = 0x2d3f,
    kTransparentMaskRow = 0x80,
    kOpaqueMaskRow = 0xc0,
    kKernelRadius = 5,
    kKernelWidth = 11,
    kKernelSize = 121,
    kKernelCenter = 60,
    kMaximumKernelWeight = 256,
    kObstructionHeightScale = 64
};

unsigned int ReadTerrainSample(const PackedGrid32x8& grid, unsigned int x, unsigned int y)
{
    unsigned int shift = ((x >> 5) & 3) * 8;
    return (grid.data[(y >> 5) * grid.rowStrideWords + (x >> 7)] >> shift) & kPackedSampleMask;
}

void WriteTerrainSample(PackedGrid32x8& grid, unsigned int x, unsigned int y, int value)
{
    unsigned int& word = grid.data[(y >> 5) * grid.rowStrideWords + (x >> 7)];
    unsigned int shift = ((x >> 5) & 3) * 8;
    word = (word & ~(static_cast<unsigned int>(kPackedSampleMask) << shift)) |
        (static_cast<unsigned int>(value) << shift);
}

int ClampTerrainValue(int value, int lower, int upper)
{
    if (value < lower)
        return lower;
    if (value > upper)
        return upper;
    return value;
}

unsigned char ShadeTerrainChannel(unsigned char channel, int brightness)
{
    int value = ((brightness - kNeutralLightLevel) * channel) / kShadeDivisor + channel;
    return static_cast<unsigned char>(ClampTerrainValue(value, 0, kPackedSampleMask));
}

void RenderLitTerrainColumn(
    const unsigned char* sourcePixels, unsigned char* destinationPixels,
    int sourcePitch, int destinationPitch, int byteColumn, int scaleShift,
    int sourceTop, int sourceBottom, int top, int bottom, int topLight, int bottomLight)
{
    int firstRow = top >> ((scaleShift + 8) & 31);
    int endRow = bottom >> ((scaleShift + 8) & 31);
    if (firstRow >= endRow)
        return;

    int samplePosition = sourceTop >> (scaleShift & 31);
    int sampleStep = ((sourceBottom >> (scaleShift & 31)) - samplePosition) / (endRow - firstRow);
    int lightStep = (bottomLight - topLight) / (endRow - firstRow);
    int light = topLight;
    if (firstRow < 0)
    {
        light -= lightStep * firstRow;
        samplePosition -= sampleStep * firstRow;
        firstRow = 0;
    }

    const unsigned char* source = sourcePixels + (samplePosition >> 8) * sourcePitch + byteColumn;
    unsigned char* destination = destinationPixels + firstRow * destinationPitch + byteColumn;
    samplePosition &= kPackedSampleMask;
    for (int row = firstRow; row < endRow; ++row)
    {
        int brightness = light >> 8;
        destination[0] = ShadeTerrainChannel(source[0], brightness);
        destination[1] = ShadeTerrainChannel(source[1], brightness);
        destination[2] = ShadeTerrainChannel(source[2], brightness);
        light += lightStep;
        destination += destinationPitch;
        samplePosition += sampleStep;
        source += (samplePosition >> 8) * sourcePitch;
        samplePosition &= kPackedSampleMask;
    }
}

const unsigned int kTerrainTileSize = 64;
const unsigned int kProjectionNumerator = 181;
const unsigned int kProjectionRowBias = 0x2d3f;
const int TerrainCellShift = 6;
const int TerrainCellSize = 1 << TerrainCellShift;
const int TerrainTypeCount = 256;
const int BytesPerPixel = 3;
const unsigned int OpacityShift = 8;
const unsigned int FullOpacity = 1 << OpacityShift;

// A transition mask is selected by the corners that do not have the terrain being drawn.
enum TileCorner
{
    LowerLeftCorner = 1,
    LowerRightCorner = 2,
    UpperRightCorner = 4,
    UpperLeftCorner = 8,
    AllCorners = LowerLeftCorner | LowerRightCorner | UpperRightCorner | UpperLeftCorner
};

int GetTerrainAt(const PackedGrid64x8& terrainGrid, unsigned int x, unsigned int y)
{
    return terrainGrid.GetCell(x >> TerrainCellShift, y >> TerrainCellShift);
}

unsigned char* GetPixelBytes(CBitmap* bitmap, int x, int y)
{
    return static_cast<unsigned char*>(bitmap->GetPixelAddress(x, y));
}

enum
{
    MinimapMaximumWidth = 1024,
    SpatialCellSize = 256,
    SpatialGridColumns = 128,
    DecorCellSize = 64,
    TransitionMaskCount = 16,
    BitmapBgr24 = 4,
    BitmapRgb555 = 3,
    BitmapTopDown = 1
};
}

void ApplyTerrainHeightAndLighting(CBitmap* source, CBitmap* destination, int scaleShift)
{
    TerrainView* terrain = g_world->terrainView;
    const unsigned char* sourcePixels = static_cast<unsigned char*>(source->GetPixelAddress(0, 0));
    unsigned char* destinationPixels = static_cast<unsigned char*>(destination->GetPixelAddress(0, 0));
    int sourcePitch = source->pitch;
    int destinationPitch = destination->pitch;
    unsigned int rowPosition = 0;
    for (unsigned int gridY = 0; static_cast<int>(gridY) < g_world->bounds.bottom - kTerrainSampleSpacing;
         gridY += kTerrainSampleSpacing, rowPosition += kProjectedRowStep)
    {
        unsigned int nextY = gridY + kTerrainSampleSpacing;
        int sourceTop = static_cast<int>(rowPosition & ~255u);
        int sourceBottom = static_cast<int>((rowPosition + kProjectedRowStep) & ~255u);
        int top = static_cast<int>(static_cast<unsigned int>(sourceTop) -
            (ReadTerrainSample(terrain->heightGrid, 0, gridY) << 8));
        int bottom = static_cast<int>(static_cast<unsigned int>(sourceBottom) -
            (ReadTerrainSample(terrain->heightGrid, 0, nextY) << 8));
        int topLight = ReadTerrainSample(terrain->lightingGrid, 0, gridY) << 8;
        int bottomLight = ReadTerrainSample(terrain->lightingGrid, 0, nextY) << 8;
        int column = 0;
        int interpolationShift = (5 - scaleShift) & 31;
        for (unsigned int gridX = 0;
             static_cast<int>(gridX) < g_world->bounds.right - kTerrainSampleSpacing;)
        {
            gridX += kTerrainSampleSpacing;
            int nextTop = static_cast<int>(static_cast<unsigned int>(sourceTop) -
                (ReadTerrainSample(terrain->heightGrid, gridX, gridY) << 8));
            int nextBottom = static_cast<int>(static_cast<unsigned int>(sourceBottom) -
                (ReadTerrainSample(terrain->heightGrid, gridX, nextY) << 8));
            int topStep = (nextTop - top) >> interpolationShift;
            int bottomStep = (nextBottom - bottom) >> interpolationShift;
            int nextTopLight = ReadTerrainSample(terrain->lightingGrid, gridX, gridY) << 8;
            int nextBottomLight = ReadTerrainSample(terrain->lightingGrid, gridX, nextY) << 8;
            int topLightStep = (nextTopLight - topLight) >> interpolationShift;
            int bottomLightStep = (nextBottomLight - bottomLight) >> interpolationShift;
            int endColumn = static_cast<int>(gridX) >> (scaleShift & 31);
            for (int pixelColumn = column; pixelColumn < endColumn; ++pixelColumn)
            {
                RenderLitTerrainColumn(sourcePixels, destinationPixels, sourcePitch, destinationPitch,
                    pixelColumn * 3, scaleShift, sourceTop, sourceBottom, top, bottom, topLight, bottomLight);
                top += topStep;
                bottom += bottomStep;
                topLight += topLightStep;
                bottomLight += bottomLightStep;
            }
            column = endColumn;
            top = nextTop;
            bottom = nextBottom;
            topLight = nextTopLight;
            bottomLight = nextBottomLight;
        }
    }
}

void RenderTerrainTextures(CBitmap* destination, unsigned int scaleShift)
{
    TerrainTextureRenderer renderer;
    renderer.destinationImage = destination;
    renderer.scaleShift = static_cast<int>(scaleShift);
    renderer.tilePixelWidth = kUnscaledTileWidth >> (scaleShift & 31);
    unsigned int fixedPointShift = (scaleShift + 8u) & 31;
    renderer.tilePixelHeight = static_cast<int>((1u << fixedPointShift) + kProjectedTileExtent) >> fixedPointShift;
    renderer.LoadTerrainBitmaps();
    renderer.RenderTiles();
    renderer.ReleaseCachedResources();
}

void TerrainTextureRenderer::ReleaseCachedResources()
{
    for (CBitmap*& bitmap : additionalCachedResources)
    {
        if (bitmap)
        {
            UnlockMemory(bitmap->pixelsHandle);
            delete bitmap;
        }
    }
    for (CBitmap*& bitmap : cachedResources)
    {
        if (bitmap)
        {
            UnlockMemory(bitmap->pixelsHandle);
            delete bitmap;
        }
    }
}

void TerrainTextureRenderer::RenderTiles()
{
    World* world = g_world;
    unsigned int shift = (static_cast<unsigned int>(scaleShift) + 8) & 31;
    int boundary = static_cast<int>((1u << shift) + kProjectionRowBias) >> shift;
    Point32 origin = {0, 0};
    Point32 destination = {0, 0};
    if (static_cast<int>(static_cast<unsigned int>(world->bounds.bottom)
        - static_cast<unsigned int>(world->bounds.top) + 1) <= 0)
        return;

    do
    {
        destination.x = 0;
        origin.x = 0;
        if (destinationImage->width > 0)
        {
            const int span = static_cast<int>(static_cast<unsigned int>(boundary)
                - static_cast<unsigned int>(destination.y));
            do
            {
                RenderTile(&destination, &origin, span);
                origin.x = static_cast<int>(static_cast<unsigned int>(origin.x) + kTerrainTileSize);
                destination.x = static_cast<int>(static_cast<unsigned int>(destination.x) + tilePixelWidth);
            } while (destination.x < destinationImage->width);
            world = g_world;
        }
        destination.y = boundary;
        shift = (static_cast<unsigned int>(scaleShift) + 8) & 31;
        boundary = static_cast<int>((1u << shift) + kProjectionRowBias
            + static_cast<unsigned int>(origin.y) * kProjectionNumerator) >> shift;
        if (boundary > destinationImage->height)
            boundary = destinationImage->height;
        origin.y = static_cast<int>(static_cast<unsigned int>(origin.y) + kTerrainTileSize);
    } while (origin.y < static_cast<int>(static_cast<unsigned int>(world->bounds.bottom)
        - static_cast<unsigned int>(world->bounds.top) + 1));
}

void TerrainTextureRenderer::RenderTile(Point32* destination, Point32* tileOrigin, int pixelHeight)
{
    const Rect32& worldBounds = g_world->bounds;
    const PackedGrid64x8& terrainGrid = g_world->terrainView->terrainGrid;

    // Tiles on the right and bottom edges of the world have no neighbour to blend with.
    const int left = tileOrigin->x;
    const int top = tileOrigin->y;
    int right = left + TerrainCellSize;
    if (right >= worldBounds.right - worldBounds.left + 1)
    {
        right = left;
    }
    int bottom = top + TerrainCellSize;
    if (bottom >= worldBounds.bottom - worldBounds.top + 1)
    {
        bottom = top;
    }

    const int upperLeft = GetTerrainAt(terrainGrid, left, top);
    const int upperRight = GetTerrainAt(terrainGrid, right, top);
    const int lowerRight = GetTerrainAt(terrainGrid, right, bottom);
    const int lowerLeft = GetTerrainAt(terrainGrid, left, bottom);

    const int lowestTerrain = stl::min(stl::min(upperLeft, upperRight), stl::min(lowerRight, lowerLeft));
    CopyTerrainStrip(destination, tileOrigin, lowestTerrain, pixelHeight);

    for (int terrainIndex = lowestTerrain + 1; terrainIndex < TerrainTypeCount; ++terrainIndex)
    {
        int corners = 0;
        if (upperLeft == terrainIndex)
        {
            corners |= UpperLeftCorner;
        }
        if (upperRight == terrainIndex)
        {
            corners |= UpperRightCorner;
        }
        if (lowerRight == terrainIndex)
        {
            corners |= LowerRightCorner;
        }
        if (lowerLeft == terrainIndex)
        {
            corners |= LowerLeftCorner;
        }
        if (corners)
        {
            BlendTerrainTransition(destination, tileOrigin, terrainIndex, pixelHeight, corners ^ AllCorners);
        }
    }
}

void TerrainTextureRenderer::CopyTerrainStrip(
    const Point32* position, const Point32* tileOrigin, int terrainIndex, int rowCount)
{
    CBitmap* texture = cachedResources[terrainIndex];
    if (!texture)
    {
        return;
    }
    const int left = position->x;
    const int top = position->y;
    for (int row = 0; row < rowCount; ++row)
    {
        const int y = top + row;
        unsigned char* target =
            GetPixelBytes(destinationImage, static_cast<unsigned short>(left), static_cast<unsigned short>(y));
        const unsigned char* source = GetPixelBytes(texture, left % texture->width, y % texture->height);
        memcpy(target, source, tilePixelWidth * BytesPerPixel);
    }
}

void TerrainTextureRenderer::BlendTerrainTransition(
    Point32* position, Point32* tileOrigin, int terrainIndex, int height, int maskIndex)
{
    CBitmap* texture = cachedResources[terrainIndex];
    CBitmap* mask = additionalCachedResources[maskIndex];
    if (!texture || !mask)
    {
        return;
    }
    const int textureLeft = position->x % texture->width;
    for (int row = 0; row < height; ++row)
    {
        const int y = position->y + row;
        unsigned char* target =
            GetPixelBytes(destinationImage, static_cast<unsigned short>(position->x), static_cast<unsigned short>(y));
        const unsigned char* source = GetPixelBytes(texture, textureLeft, y % texture->height);
        const unsigned char* opacities = GetPixelBytes(mask, 0, row);
        for (int column = 0; column < tilePixelWidth; ++column)
        {
            const unsigned int opacity = opacities[column];
            for (int channel = 0; channel < BytesPerPixel; ++channel)
            {
                *target = static_cast<unsigned char>(
                    (*source * opacity + *target * (FullOpacity - opacity)) >> OpacityShift);
                ++source;
                ++target;
            }
        }
    }
}

void TerrainTextureRenderer::LoadTerrainBitmaps()
{
    stl::string temporary;
    const char* error;
    char path[1024];
    stl::fill(cachedResources, cachedResources + 256, nullptr);
    for (unsigned int index = 0; index < g_game->terrainLayers.size(); ++index)
    {
        sprintf(path, "minimap/zoom%d/terrain/%s", (1u << (scaleShift & 31)) << 1,
            g_game->terrainLayers[index].minimap.c_str());
        char* resource = TranslateSeason(path, g_game->season);
        cachedResources[index] = LoadBitmapFromFile(resource, &error, 0);
        GetMemoryPool()->Free(resource);
        if (cachedResources[index])
        {
            LockMemory(cachedResources[index]->pixelsHandle);
        }
    }
    for (unsigned int index = 0; index < TransitionMaskCount; ++index)
    {
        additionalCachedResources[index] = nullptr;
        additionalCachedResources[TransitionMaskCount + index] = nullptr;
    }
    for (unsigned int mask = 1; mask < TransitionMaskCount - 1; ++mask)
    {
        const int first = '0' | ((mask >> 3) & 1);
        const int second = '0' | ((mask >> 2) & 1);
        const int third = '0' | ((mask >> 1) & 1);
        const int fourth = '0' | (mask & 1);
        sprintf(path, "minimap/zoom%d/terrain/transitions/c%c%c%c%c.bmp",
            (1u << (scaleShift & 31)) << 1, first, second, third, fourth);
        additionalCachedResources[mask] = LoadBitmapFromFile(path, nullptr, 0);
        if (additionalCachedResources[mask])
        {
            LockMemory(additionalCachedResources[mask]->pixelsHandle);
        }
        sprintf(path, "minimap/zoom%d/terrain/transitions/d%c%c%c%c.bmp",
            (1u << (scaleShift & 31)) << 1, first, second, third, fourth);
        additionalCachedResources[TransitionMaskCount + mask] = LoadBitmapFromFile(path, nullptr, 0);
        if (additionalCachedResources[TransitionMaskCount + mask])
        {
            LockMemory(additionalCachedResources[TransitionMaskCount + mask]->pixelsHandle);
        }
    }
}

void InitializeRgb555ShadeTables()
{
    for (int component = 0; component < kLightLevels; ++component)
    {
        int adjustment = -kNeutralLightLevel * component;
        for (int level = 0; level < kLightLevels; ++level)
        {
            int value = ClampTerrainValue(adjustment / kShadeDivisor + component, 0, kMaximumLightLevel);
            g_rgb555RedShadeTable[level][component] = static_cast<unsigned short>(value << 10);
            adjustment += component;
        }
    }
    for (int green = 0; green < kLightLevels; ++green)
    {
        for (int blue = 0; blue < kLightLevels; ++blue)
        {
            for (int level = 0; level < kLightLevels; ++level)
            {
                g_rgb555GreenBlueShadeTable[level][green][blue] = static_cast<unsigned short>(
                    ((g_rgb555RedShadeTable[level][blue] >> 5) | g_rgb555RedShadeTable[level][green]) >> 5);
            }
        }
    }
}

void PrepareTerrainTransitionMask(CBitmap* bitmap)
{
    unsigned char* row = static_cast<unsigned char*>(bitmap->GetPixelAddress(0, 0));
    for (int y = 0; y < bitmap->height; ++y)
    {
        int transparentCount = 0;
        int opaqueCount = 0;
        for (int x = 0; x < bitmap->width; ++x)
        {
            unsigned char value = static_cast<unsigned char>(row[x] >> 3);
            row[x] = value;
            if (value == 0)
                ++transparentCount;
            else if (value == kMaximumLightLevel)
                ++opaqueCount;
        }
        if (transparentCount == bitmap->width)
            stl::fill(row, row + bitmap->width, static_cast<unsigned char>(kTransparentMaskRow));
        else if (opaqueCount == bitmap->width)
            stl::fill(row, row + bitmap->width, static_cast<unsigned char>(kOpaqueMaskRow));
        row += bitmap->pitch;
    }
}

void UpdateTerrainShadingInRect(
    PackedGrid32x8* heights, PackedGrid32x8* shading,
    unsigned int startX, unsigned int startY, int endX, int endY)
{
    for (unsigned int y = startY; static_cast<int>(y) <= endY; y += kTerrainSampleSpacing)
    {
        for (unsigned int x = startX; static_cast<int>(x) <= endX; x += kTerrainSampleSpacing)
        {
            int value = kNeutralLightLevel;
            if (static_cast<int>(y + kTerrainSampleSpacing) < static_cast<int>(heights->height) &&
                static_cast<int>(x + kTerrainSampleSpacing) < static_cast<int>(heights->width))
            {
                unsigned int right = ReadTerrainSample(*heights, x + kTerrainSampleSpacing, y);
                unsigned int below = ReadTerrainSample(*heights, x, y + kTerrainSampleSpacing);
                unsigned int current = ReadTerrainSample(*heights, x, y);
                value = static_cast<int>(current - ((right + below) >> 1) + kNeutralLightLevel);
                value = ClampTerrainValue(value, 0, kMaximumSlopeShade);
            }
            WriteTerrainSample(*shading, x, y, value);
        }
    }
}

void CalculateTerrainPrelighting(
    PackedGrid32x8* heightMap, PackedGrid32x8* lightMap,
    unsigned int left, unsigned int top, int right, int bottom, int minimum,
    double lightX, double lightY, double lightZ)
{
    int maxX = lightMap->width - kTerrainSampleSpacing;
    int maxY = lightMap->height - kTerrainSampleSpacing;
    double angle;
    if (lightX > kLightNearZeroLowerBound && lightX < kVectorNearZeroTolerance)
    {
        angle = (lightY < kFloatingZero ? 1 : 0) * kNegativeVerticalLightAzimuthOffsetDegrees +
            kVerticalLightAzimuthBaseDegrees;
    }
    else
    {
        angle = atan(lightY / lightX) * kLightAzimuthArctangentScale;
        if (lightX * lightY > kFloatingZero)
        {
            if (lightX < kFloatingZero)
                angle += kLightAzimuthHalfTurnDegrees;
        }
        else
        {
            if (lightX < kFloatingZero)
                angle += kLightAzimuthHalfTurnDegrees;
            else
                angle += kLightAzimuthFullTurnDegrees;
        }
    }
    double inverseLength = kFloatingUnity / sqrt(lightZ * lightZ + lightY * lightY + lightX * lightX);
    lightX *= inverseLength;
    lightY *= inverseLength;
    double normalizedLightZ = inverseLength * lightZ;
    double brightRange = kFloatingUnity - normalizedLightZ;
    double darkRange = normalizedLightZ + kFloatingUnity;
    for (unsigned int y = top; static_cast<int>(y) < bottom; y += kTerrainSampleSpacing)
    {
        for (unsigned int x = left; static_cast<int>(x) < right; x += kTerrainSampleSpacing)
        {
            double normalX;
            double normalY;
            double normalZ;
            if (y == 0 || x == 0 || static_cast<int>(y) >= maxX || static_cast<int>(x) >= maxY)
            {
                normalX = 0;
                normalY = kFloatingZero;
                normalZ = kFloatingUnity;
            }
            else
            {
                double heightDifferenceX = static_cast<double>(ReadTerrainSample(*heightMap, x - 32, y)) -
                    static_cast<double>(ReadTerrainSample(*heightMap, x + 32, y));
                double heightDifferenceY = static_cast<double>(ReadTerrainSample(*heightMap, x, y - 32)) -
                    static_cast<double>(ReadTerrainSample(*heightMap, x, y + 32));
                double inverseNormalLength = kFloatingUnity / sqrt(heightDifferenceY * heightDifferenceY +
                    heightDifferenceX * heightDifferenceX + kTerrainNormalVerticalComponentSquared);
                normalX = heightDifferenceX * inverseNormalLength;
                normalY = heightDifferenceY * inverseNormalLength;
                normalZ = inverseNormalLength + inverseNormalLength;
            }
            double dot = normalX * lightX + normalY * lightY + normalZ * normalizedLightZ;
            int value;
            if (dot > normalizedLightZ - kVectorNearZeroTolerance)
            {
                value = static_cast<int>(((dot - normalizedLightZ) * kMaximumMaskIntensity) / brightRange +
                    kTerrainNeutralLightIntensity);
                if (value > kMaximumLightLevel)
                    value = kMaximumLightLevel;
            }
            else
            {
                value = static_cast<int>((dot + kFloatingUnity) * (kNeutralLightLevel - minimum) / darkRange + minimum);
                if (value < minimum)
                    value = minimum;
                if (value > kNeutralLightLevel)
                    value = kNeutralLightLevel;
            }
            WriteTerrainSample(*lightMap, x, y, value);
        }
    }

    int direction = static_cast<int>((angle + kLightDirectionRoundingDegrees) * kLightDirectionSectorsPerDegree);
    int weights[kKernelSize];
    FillMemory(weights, 0, sizeof(weights));
    if ((direction & 1) == 0)
    {
        bool transpose = direction == 0 || direction == 4;
        for (int offset = 0; offset < kKernelRadius; ++offset)
        {
            for (int span = offset; span < offset + kKernelRadius; ++span)
            {
                int column = direction == 6 ? offset : kKernelWidth - 1 - offset;
                int row = span;
                if (transpose)
                    stl::swap(column, row);
                weights[column + row * kKernelWidth] = 1;
            }
        }
    }
    else
    {
        bool lower = direction == 1 || direction == 7;
        for (int offset = 0; offset < kKernelRadius; ++offset)
        {
            for (int row = 0; row < kKernelRadius; ++row)
            {
                int column = direction < 4 ? kKernelWidth - 1 - offset : offset;
                weights[column + row * kKernelWidth + (lower ? 6 * kKernelWidth : 0)] = 1;
            }
        }
    }
    int total = 0;
    for (int column = 0; column < kKernelWidth; ++column)
    {
        for (int row = 0; row < kKernelWidth; ++row)
        {
            int& weight = weights[column + row * kKernelWidth];
            if (weight == 0)
                continue;
            double distanceX = kKernelRadius - column;
            double distanceY = kKernelRadius - row;
            weight = static_cast<int>(kLightKernelWeightNumerator /
                sqrt(distanceX * distanceX + distanceY + distanceY));
            weight = ClampTerrainValue(weight, 1, kMaximumKernelWeight);
            total += weight * kObstructionHeightScale;
        }
    }
    for (unsigned int y = top; static_cast<int>(y) < bottom; y += kTerrainSampleSpacing)
    {
        for (unsigned int x = left; static_cast<int>(x) < right; x += kTerrainSampleSpacing)
        {
            unsigned int centerHeight = ReadTerrainSample(*heightMap, x, y);
            int obstruction = 0;
            for (int offsetY = -kKernelRadius; offsetY <= kKernelRadius; ++offsetY)
            {
                for (int offsetX = -kKernelRadius; offsetX <= kKernelRadius; ++offsetX)
                {
                    if (offsetX == 0 && offsetY == 0)
                        continue;
                    int sampleX = x + offsetX * kTerrainSampleSpacing;
                    if (sampleX < 0)
                        sampleX = 0;
                    if (sampleX > maxX)
                        sampleX = maxX;
                    int sampleY = y + offsetY * kTerrainSampleSpacing;
                    if (sampleY < 0)
                        sampleY = 0;
                    if (sampleY > maxY)
                        sampleY = maxY;
                    unsigned int neighborHeight = ReadTerrainSample(*heightMap, sampleX, sampleY);
                    if (neighborHeight > centerHeight)
                        obstruction += weights[kKernelCenter + offsetY + offsetX * kKernelWidth] *
                            (neighborHeight - centerHeight);
                }
            }
            if (obstruction > total)
                obstruction = total;
            int value = kMaximumLightLevel - (obstruction * kMaximumLightLevel) / total;
            if (value < minimum)
                value = minimum;
            if (value < static_cast<int>(ReadTerrainSample(*lightMap, x, y)))
                WriteTerrainSample(*lightMap, x, y, value);
        }
    }
}

void CalculateTerrainDirectionalLighting(
    TerrainView* terrain, unsigned int left, unsigned int top, unsigned int right, unsigned int bottom,
    int minimum, int lightX, int lightY, int lightZ)
{
    double inverseLength = kFloatingUnity /
        sqrt(static_cast<double>(lightZ) * lightZ + static_cast<double>(lightY) * lightY +
            static_cast<double>(lightX) * lightX);
    double normalizedLightX = lightX * inverseLength;
    double normalizedLightY = lightY * inverseLength;
    double normalizedLightZ = lightZ * inverseLength;
    double denominator = normalizedLightZ + kFloatingUnity;
    double threshold = minimum * denominator * kMinimumLightIntensityNormalization - kFloatingUnity;
    double slope = (normalizedLightZ - threshold) / denominator;
    left -= left & (kTerrainSampleSpacing - 1);
    top -= top & (kTerrainSampleSpacing - 1);
    right += kTerrainSampleSpacing - (right & (kTerrainSampleSpacing - 1));
    bottom += kTerrainSampleSpacing - (bottom & (kTerrainSampleSpacing - 1));
    int lastX = terrain->heightGrid.width - kTerrainSampleSpacing;
    int lastY = terrain->heightGrid.height - kTerrainSampleSpacing;
    if (static_cast<int>(right) > lastX)
        right = lastX;
    if (static_cast<int>(bottom) > lastY)
        bottom = lastY;
    for (unsigned int y = top; static_cast<int>(y) <= static_cast<int>(bottom); y += kTerrainSampleSpacing)
    {
        for (unsigned int x = left; static_cast<int>(x) <= static_cast<int>(right); x += kTerrainSampleSpacing)
        {
            double normalX;
            double normalY;
            double normalZ;
            if (x != 0 && x != static_cast<unsigned int>(lastX) &&
                y != 0 && y != static_cast<unsigned int>(lastY))
            {
                unsigned int height = ReadTerrainSample(terrain->heightGrid, x, y);
                unsigned int rightHeight = ReadTerrainSample(terrain->heightGrid, x + kTerrainSampleSpacing, y);
                unsigned int belowHeight = ReadTerrainSample(terrain->heightGrid, x, y + kTerrainSampleSpacing);
                double heightDifferenceX = static_cast<double>(height) - static_cast<double>(rightHeight);
                double heightDifferenceY = static_cast<double>(height) - static_cast<double>(belowHeight);
                double inverseNormalLength = kFloatingUnity /
                    sqrt(heightDifferenceY * heightDifferenceY + heightDifferenceX * heightDifferenceX + kFloatingUnity);
                normalX = heightDifferenceX * inverseNormalLength;
                normalY = heightDifferenceY * inverseNormalLength;
                normalZ = inverseNormalLength;
            }
            else
            {
                normalX = 0.0;
                normalY = kFloatingZero;
                normalZ = kFloatingUnity;
            }
            double dot = normalZ * normalizedLightZ + normalY * normalizedLightY + normalX * normalizedLightX;
            double intensity;
            if (!(dot > normalizedLightZ))
            {
                intensity = ((dot + kFloatingUnity) * slope + threshold) * kTerrainNeutralLightIntensity;
            }
            else
            {
                intensity = (dot - normalizedLightZ) * kMaximumMaskIntensity /
                    (kFloatingUnity - normalizedLightZ) + kTerrainNeutralLightIntensity;
            }
            int value = static_cast<int>(intensity);
            if (value < minimum)
                value = minimum;
            if (value > kMaximumLightLevel)
                value = kMaximumLightLevel;
            WriteTerrainSample(terrain->lightingGrid, x, y, value);
        }
    }
}
