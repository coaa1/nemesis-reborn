#include "ui/MinimapTerrainRenderer.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "engine/ScriptInterpreter.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/TerrainRenderer.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr int SceneTileSize = 1024;
constexpr short Rgb555Format = 3;
constexpr unsigned int RedMask = 0x7c00;
constexpr unsigned int GreenMask = 0x03e0;
constexpr unsigned int BlueMask = 0x001f;

int GetMiniMapScaleShift(int mapWidth)
{
    const unsigned int tileCount = mapWidth / SceneTileSize;
    int shift = 0;
    while (tileCount >= (1u << (shift & 31)))
    {
        ++shift;
    }
    return shift - 1;
}

void AverageMiniMapTile(CBitmap& sourceBitmap, CBitmap& output, const Rect32& tile,
                               const Rect32& mapBounds, int scaleShift, int sampleStep, int averageShift)
{
    Rect32 clipped = tile;
    clipped.left = stl::max(clipped.left, mapBounds.left);
    clipped.top = stl::max(clipped.top, mapBounds.top);
    clipped.right = stl::min(clipped.right, mapBounds.right);
    clipped.bottom = stl::min(clipped.bottom, mapBounds.bottom);
    const int shift = scaleShift & 31;
    clipped.left = (clipped.left - mapBounds.left) >> shift;
    clipped.top = (clipped.top - mapBounds.top) >> shift;
    clipped.right = (clipped.right - mapBounds.left) >> shift;
    clipped.bottom = (clipped.bottom - mapBounds.top) >> shift;
    clipped.bottom = stl::min(clipped.bottom, output.height - 1);
    const int blockSize = 1 << shift;
    for (int y = clipped.top; y <= clipped.bottom; ++y)
    {
        unsigned short* destination = static_cast<unsigned short*>(output.GetPixelAddress(clipped.left, y));
        for (int x = clipped.left; x <= clipped.right; ++x)
        {
            int red = 0;
            int green = 0;
            int blue = 0;
            for (int sampleY = 0; sampleY < blockSize; sampleY += sampleStep)
            {
                const unsigned short* source = static_cast<unsigned short*>(
                    sourceBitmap.GetPixelAddress((x - clipped.left) << shift,
                                                 ((y - clipped.top) << shift) + sampleY));
                for (int sampleX = 0; sampleX < blockSize; sampleX += sampleStep)
                {
                    const unsigned int pixel = *source;
                    red += pixel & RedMask;
                    green += pixel & GreenMask;
                    blue += pixel & BlueMask;
                    source += sampleStep;
                }
            }
            *destination++ = static_cast<unsigned short>(((red >> (averageShift & 31)) & RedMask) |
                                                         ((green >> (averageShift & 31)) & GreenMask) |
                                                         ((blue >> (averageShift & 31)) & BlueMask));
        }
    }
}

void RenderSceneTiles(MapView& scene, CMemoryDC& context, CBitmap& tileBitmap,
                             CBitmap& output, int scaleShift)
{
    const Rect32& mapBounds = scene.projectedMapBounds;
    int sampleStep = 1;
    int averageShift = scaleShift * 2;
    const int mapWidth = g_mapView->projectedMapBounds.right - g_mapView->projectedMapBounds.left + 1;
    if (mapWidth > 16384)
    {
        sampleStep = 4;
        averageShift -= 4;
    }
    else if (mapWidth > 8192)
    {
        sampleStep = 2;
        averageShift -= 2;
    }

    Rect32 tile(mapBounds.left, mapBounds.top,
                mapBounds.left + SceneTileSize - 1, mapBounds.top + SceneTileSize - 1);
    while (tile.top <= mapBounds.bottom)
    {
        while (tile.left <= mapBounds.right)
        {
            g_mapView->SetViewport(tile, static_cast<CBitmap*>(nullptr));
            g_mapViewport->InvalidateTranslucentUnitList();
            {
                stl::vector<int> objects;
                stl::vector<int> otherObjects;
                g_mapView->CollectRedrawObjects(&objects, 1);
                context.CMemoryDC::OffsetOrigin(static_cast<short>(-(tile.left + context.originX)),
                                     static_cast<short>(-(tile.top + context.originY)));
                scene.DrawRegion(&context, &tile, &objects);
                g_mapViewport->RefreshViewport();
            }
            AverageMiniMapTile(tileBitmap, output, tile, mapBounds, scaleShift, sampleStep, averageShift);
            tile.left += SceneTileSize;
            tile.right += SceneTileSize;
            tile.right = stl::min(tile.right, mapBounds.right);
        }
        tile.left = mapBounds.left;
        tile.top += SceneTileSize;
        tile.bottom += SceneTileSize;
        tile.right = tile.left + SceneTileSize - 1;
        tile.bottom = stl::min(tile.bottom, mapBounds.bottom);
    }
}

__declspec(noinline) static void ReleaseBitmap(CBitmap* bitmap)
{
    if (bitmap)
    {
        delete bitmap;
    }
}

void InstallMiniMap(CBitmap* output, unsigned int savedFogState)
{
    Rect16 bounds;
    // The bounds query reuses the saved fog state as its initial coordinate pair.
    bounds.left = static_cast<short>(savedFogState);
    bounds.top = static_cast<short>(savedFogState >> 16);
    g_zoomMap->GetBounds(&bounds);
    g_zoomMap->SetMapImage(bounds, output);
    g_world->minimapBitmap = nullptr;
}

void IgnoreProgress()
{
    ReportScriptError();
}

const int kMinimapMaximumWidth = 1024;
const int kMinimapOversampling = 2;
const int kBgr24BitmapFormat = 4;
const int kRgb555BitmapFormat = 3;
const int kMinimapBitmapOrientation = 1;
const int kSpatialCellSize = 256;
const int kSpatialRowCells = 128;
const int kDecorTileSize = 64;
const unsigned int kAllObjectFlags = 0xffffffffu;

unsigned int GetMinimapScaleShift(const Rect32& screen)
{
    const unsigned int quotient = (screen.right - screen.left + 1) / kMinimapMaximumWidth;
    unsigned int shift = 0;
    if (quotient != 0)
    {
        do
        {
            ++shift;
        } while (quotient >= (1u << (shift & 31)));
    }
    return shift;
}

int ProjectMinimapY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * 181) >> 8;
}

struct MinimapGeometry
{
    unsigned int scaleShift;
    int width;
    int height;
    int scale;
    Rect32 scaledScreen;
};

MinimapGeometry GetMinimapGeometry()
{
    const Rect32& screen = g_mapView->projectedMapBounds;
    const Rect32& mapBounds = g_world->bounds;
    MinimapGeometry geometry;
    geometry.scaleShift = GetMinimapScaleShift(screen);
    geometry.width = (mapBounds.right - mapBounds.left + 1) >> (geometry.scaleShift & 31);
    geometry.height = (ProjectMinimapY(mapBounds.bottom) - ProjectMinimapY(mapBounds.top) + 1)
        >> (geometry.scaleShift & 31);
    geometry.scale = 1u << (geometry.scaleShift & 31);
    geometry.scaledScreen = Rect32(screen.left / geometry.scale, screen.top / geometry.scale,
                                  screen.right / geometry.scale, screen.bottom / geometry.scale);
    return geometry;
}

void CreateLockedBitmap(CBitmap* bitmap, int width, int height, short format)
{
    bitmap->Create(width, static_cast<short>(height), format, nullptr, kMinimapBitmapOrientation, 0);
    LockMemory(bitmap->pixelsHandle);
}

void ReleaseLockedBitmap(CBitmap* bitmap)
{
    UnlockMemory(bitmap->pixelsHandle);
    delete bitmap;
}

void InitializeCollector(MiniMapImageCollector& collector, const Rect32& scaledScreen)
{
    collector.objectMask = kAllObjectFlags;
    collector.xBias = -g_mapView->projectedMapBounds.left;
    collector.yBias = -g_mapView->projectedMapBounds.top;
    collector.xScaleNumerator = scaledScreen.right - scaledScreen.left;
    collector.yScaleNumerator = scaledScreen.bottom - scaledScreen.top;
    collector.xScaleDenominator = g_mapView->projectedMapBounds.right - g_mapView->projectedMapBounds.left + 1;
    collector.yScaleDenominator = g_mapView->projectedMapBounds.bottom - g_mapView->projectedMapBounds.top + 1;
    collector.outputOriginX = scaledScreen.left;
    collector.outputOriginY = scaledScreen.top;
}

__forceinline void CollectObjectImages(MiniMapImageCollector& collector, World& world)
{
    RectangleArea area(world.bounds);
    Rect32 scan = area.bounds;
    collector.world = &world;
    scan.Intersect(&world.bounds);
    const unsigned int mask = collector.objectMask;
    const int firstColumn = scan.left / kSpatialCellSize;
    const int columnCount = scan.right / kSpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = scan.bottom / kSpatialCellSize;
    for (unsigned int row = scan.top / kSpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialRowCells + firstColumn + column];
            if (cell.objectFlags & mask)
            {
                const int relation = area.ClassifyRectangleOverlap(&cellBounds);
                if (relation == 1 || relation == 2)
                {
                    CVXMapObj* object = cell.firstObject;
                    while (object)
                    {
                        if ((relation != 1 || object->position.IsInside(&area.bounds)) &&
                            (object->dwFlags & mask) && !collector.CollectObjectImage(object))
                        {
                            return;
                        }
                        object = object->nextInCell;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

void CollectDecorImages(MiniMapImageCollector& collector, World& world)
{
    Rect32 scan = world.bounds;
    scan.left -= scan.left % kDecorTileSize;
    scan.top -= scan.top % kDecorTileSize;
    scan.Intersect(&world.bounds);
    for (int y = scan.top; y <= scan.bottom; y += kDecorTileSize)
    {
        for (int x = scan.left; x <= scan.right; x += kDecorTileSize)
        {
            const unsigned int packed = world.decorGrid.cells[
                (static_cast<unsigned int>(x) >> 7) + world.decorGrid.rowStride *
                (static_cast<unsigned int>(y) >> 6)];
            const unsigned int tile = (packed >> (((static_cast<unsigned int>(x) >> 6) & 1) * 16)) & 0xffff;
            if (tile && !collector.CollectPackedImage(tile, x, y))
            {
                return;
            }
        }
    }
}

bool MinimapImageComesBefore(const MiniMapImageRecord& left, const MiniMapImageRecord& right)
{
    return left.centerY < right.centerY;
}

void InitializeRenderer(MinimapEntityRenderer& renderer, int scale)
{
    renderer.scale = scale;
    for (unsigned int shade = 0; shade < 32; ++shade)
    {
        renderer.shades[shade] = shade * 255 / 31;
    }
}

void ConvertToRgb555(CBitmap* source, CBitmap* destination)
{
    void* sourcePixels = source->GetPixelAddress(0, 0);
    unsigned short* destinationPixels = static_cast<unsigned short*>(destination->GetPixelAddress(0, 0));
    signed char dither[64];
    BuildDitherMatrix8x8(dither, 8);
    ConvertBgr24ToRgb555Dithered(sourcePixels, destinationPixels, source->pitch, destination->pitch,
                               source->width, source->height, 0, dither, 0, 0);
}

CBitmap* CropBitmap(CBitmap* source, const Rect32& bounds)
{
    CBitmap* bitmap = new CBitmap;
    const int width = bounds.right - bounds.left + 1;
    const int height = bounds.bottom - bounds.top + 1;
    bitmap->Create(width, static_cast<short>(height), kRgb555BitmapFormat, nullptr, kMinimapBitmapOrientation, 0);
    CMemoryDC renderer(bitmap);
    renderer.CMemoryDC::DrawBitmapRegion(source, 0, 0, width, height, bounds.left, bounds.top, kAllObjectFlags, 0);
    return bitmap;
}
}

void BuildMiniMapFromScene(stl::string filename)
{
    const Rect32& initialBounds = g_mapView->projectedMapBounds;
    const int mapWidth = initialBounds.right - initialBounds.left + 1;
    const int mapHeight = initialBounds.bottom - initialBounds.top + 1;
    const int scaleShift = GetMiniMapScaleShift(mapWidth);

    CBitmap* output = new CBitmap;
    CBitmap* tileBitmap = new CBitmap;
    output->Create(mapWidth >> (scaleShift & 31), mapHeight >> (scaleShift & 31),
                   Rgb555Format, nullptr, 1, 0);
    tileBitmap->Create(SceneTileSize, SceneTileSize, Rgb555Format, nullptr, 1, 0);

    MapView* scene = g_mapView;
    if (g_game->console)
    {
        g_game->console->Clear();
    }
    const Rect32 savedViewport = g_mapView->viewport;
    const unsigned int fogWasEnabled = g_game->IsFogEnabled();
    g_game->ApplyFogDisable();
    {
        CMemoryDC context(tileBitmap);
        LockMemory(output->pixelsHandle);
        RenderSceneTiles(*scene, context, *tileBitmap, *output, scaleShift);
        const Rect32& mapBounds = scene->projectedMapBounds;
        if (savedViewport.left <= mapBounds.right && savedViewport.right >= mapBounds.left &&
            savedViewport.top <= mapBounds.bottom && savedViewport.bottom >= mapBounds.top)
        {
            g_mapView->SetViewport(savedViewport, static_cast<CBitmap*>(nullptr));
        }
        if (fogWasEnabled)
        {
            g_game->EnableFog();
        }
        g_mapOutputCompletionResetWord = 0;
        UnlockMemory(output->pixelsHandle);
        if (filename.empty())
        {
            InstallMiniMap(output, fogWasEnabled);
        }
        else
        {
            SaveBitmapToFile(filename.c_str(), output, -1);
        }
    }
    ReleaseBitmap(tileBitmap);
    ReleaseBitmap(output);
}

bool CompareMiniMapImagePositions(const void* left, const void* right)
{
    const MiniMapImageRecord& leftImage = *static_cast<const MiniMapImageRecord*>(left);
    const MiniMapImageRecord& rightImage = *static_cast<const MiniMapImageRecord*>(right);
    if (leftImage.centerY != rightImage.centerY)
    {
        return leftImage.centerY < rightImage.centerY;
    }
    return leftImage.centerX < rightImage.centerX;
}

// Compiler gap: not proven equal to the original (different: 9 of 185 trials agree. First difference: call #27 to 00000011: ecx is 0x10 in the original, 0xe00 in the rebuilt). The game runs the original machine code for this function.
void BuildMiniMapFromTerrainAndObjects(stl::string filename, void (__cdecl *progress)())
{
    if (!progress)
    {
        progress = IgnoreProgress;
    }

    const MinimapGeometry geometry = GetMinimapGeometry();
    const unsigned int scaleShift = geometry.scaleShift;
    const int width = geometry.width;
    const int height = geometry.height;
    const int scale = geometry.scale;
    const Rect32& scaledScreen = geometry.scaledScreen;

    CBitmap* terrain = new CBitmap;
    CBitmap* litTerrain = new CBitmap;
    CBitmap* scene = new CBitmap;
    CBitmap* convertedScene = new CBitmap;

    CreateLockedBitmap(terrain, width * kMinimapOversampling, height * kMinimapOversampling, kBgr24BitmapFormat);
    progress();
    const int terrainScaleShift = scaleShift - 1;
    RenderTerrainTextures(terrain, terrainScaleShift);
    progress();

    CreateLockedBitmap(litTerrain, width * kMinimapOversampling, height * kMinimapOversampling, kBgr24BitmapFormat);
    progress();
    ApplyTerrainHeightAndLighting(terrain, litTerrain, terrainScaleShift);
    progress();
    ReleaseLockedBitmap(terrain);

    CreateLockedBitmap(scene, width, height, kBgr24BitmapFormat);
    progress();
    DownsampleImage2x(litTerrain, scene);
    progress();
    ReleaseLockedBitmap(litTerrain);

    CreateLockedBitmap(convertedScene, width, height, kRgb555BitmapFormat);

    MiniMapImageCollector collector;
    InitializeCollector(collector, scaledScreen);
    CollectObjectImages(collector, *g_world);
    progress();
    CollectDecorImages(collector, *g_world);
    progress();

    stl::sort(collector.images.begin(), collector.images.end(), MinimapImageComesBefore);
    MinimapEntityRenderer renderer;
    InitializeRenderer(renderer, scale);
    for (const MiniMapImageRecord& image : collector.images)
    {
        renderer.DrawMinimapEntity(scene, image.centerX, image.centerY, image.resource);
    }
    progress();

    ConvertToRgb555(scene, convertedScene);
    progress();
    ReleaseLockedBitmap(scene);

    CBitmap* minimap = CropBitmap(convertedScene, scaledScreen);
    progress();
    ReleaseLockedBitmap(convertedScene);

    if (filename.empty())
    {
        delete g_world->minimapBitmap;
        g_world->minimapBitmap = minimap;
        return;
    }
    SaveBitmapToFile(filename.c_str(), minimap, -1);
    delete minimap;
}
