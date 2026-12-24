#include "ui/MinimapObjectRenderer.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "editor/DecorationTool.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/Palette.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"
#include "world/EntityShrinker.h"
#include "world/MapObject.h"
#include "world/TerrainRenderer.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
const unsigned int editorOnlyObjectFlag = 0x08000000;
const int smallMinimapSize = 256;
const int largeMinimapSize = 512;
const int omittedFootprintRadius = -15000000;
const int wallEndpointKind = 7;
const int solidLinePattern = 0xffff;
const unsigned int alphaScale = 256;

enum MinimapObjectFlags : unsigned int
{
    MinimapPending = 0x00100000,
    MinimapRestricted = 0x00200000,
    MinimapUnit = 0x00400000,
    MinimapBuilding = 0x00800000,
    MinimapInvisible = 0x08040000,
    MinimapUnitSuppressed = 0x04000000
};

enum
{
    MinimapDiamondRadius = 5,
    SpatialCellSize = 256,
    SpatialRowCells = 128,
    ProjectedYMultiplier = 181,
    ProjectedYShift = 8,
    MaximumHsvBrightness = 0xfff,
    MinimapBrightnessBoost = 0x2aa,
    AlternateHighlightSeason = 3,
    AlternateSelectedColor = 0x2fef,
    SelectedColor = 0x7fff,
    InvalidObjectHandle = 0xffff,
    PackedDecorResourceMask = 0xff,
    PackedDecorOffsetShift = 8,
    Rgb555ChannelMask = 31,
    Rgb555ChannelMidpoint = 4,
    RgbChannelHighBits = 0xf8,
    MinimapMarkerExtent = 2
};

struct MinimapBgrColor
{
    unsigned char blue;
    unsigned char green;
    unsigned char red;
    unsigned char alpha;
};

struct MinimapHsvColor
{
    unsigned short hue;
    unsigned short saturation;
    unsigned short brightness;
};

constexpr unsigned int PendingMinimapMarker = 0x00100000;
constexpr int RefreshRangeCellSize = 256;
constexpr int RefreshRangeSpatialRowCells = 128;
constexpr int CircleIntersects = 1;
constexpr int CircleContains = 2;

bool RefreshMinimapObjectsInCircle(World& world, Circle& circle)
{
    Rect32 bounds(circle.center.x - circle.radius, circle.center.y - circle.radius,
                  circle.center.x + circle.radius, circle.center.y + circle.radius);
    bounds.Intersect(&world.bounds);
    const int left = bounds.left / RefreshRangeCellSize;
    const int right = bounds.right / RefreshRangeCellSize;
    const unsigned int bottom = bounds.bottom / RefreshRangeCellSize;
    for (unsigned int row = bounds.top / RefreshRangeCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * RefreshRangeCellSize, row * RefreshRangeCellSize,
                          (left + 1) * RefreshRangeCellSize, row * RefreshRangeCellSize + RefreshRangeCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * RefreshRangeSpatialRowCells + column];
            if (cell.objectFlags & PendingMinimapMarker)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            circle.ClassifyPoint(&object->position) != CircleContains)
                        {
                            continue;
                        }
                        if ((object->dwFlags & PendingMinimapMarker) && !RefreshMinimapObjectCallback(object))
                        {
                            return false;
                        }
                    }
                }
            }
            cellBounds.Offset(RefreshRangeCellSize, 0);
        }
    }
    return true;
}

enum
{
    MinimapRefreshPending = 0x00100000,
    MinimapFogHidden = 0x00200000,
    MinimapUnitObject = 0x00400000,
    MinimapBuildingObject = 0x00800000,
    MinimapExcludedObject = 0x08040000
};

const unsigned int UnitHiddenOnMinimap = 0x04000000;

CVXScriptObj* CastScriptObject(CObject* object, const char* className)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo(className)) : nullptr;
}

bool IsExplored(const CVXMapObj* object, unsigned int playerIndex)
{
    const Point32 position = object->position;
    return g_world->explorationMap->IsPointExplored(&position, playerIndex);
}

void RequestMinimapRefresh(CVXMapObj* object)
{
    object->dwFlags |= MinimapRefreshPending;
    if (object->spatialCell)
        object->spatialCell->objectFlags |= MinimapRefreshPending;
}
}

bool MinimapObjectRenderer::DrawObject(CVXMapObj* object)
{
    CObject* base = object ? static_cast<CObject*>(object) : nullptr;
    auto* script = base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
    const int state = IsNullOrDead(script);
    if (state == 0)
    {
        if (g_editorMode == 0 && (script->dwFlags & editorOnlyObjectFlag) && script)
        {
            return true;
        }
    }
    else if (script)
    {
        return true;
    }

    Point32 endpoints[2];
    endpoints[0] = object->position;
    const int shift = coordinateShift & 31;
    int x = object->position.x >> shift;
    int y = object->position.y >> shift;
    const int mapSize = largeMap ? largeMinimapSize : smallMinimapSize;
    unsigned short color = 0;
    if (script)
    {
        color = script->player->minimapColor;
        CObject* scriptBase = static_cast<CObject*>(script);
        void* unit = scriptBase ? scriptBase->CastTo(g_unitClassName) : nullptr;
        if (unit)
        {
            if (x + 1 >= mapSize)
            {
                x = mapSize - 2;
            }
            if (y + 1 >= mapSize)
            {
                y = mapSize - 2;
            }
            auto* pixels = static_cast<unsigned short*>(
                bitmap->GetPixelAddress(x, y));
            pixels[0] = color;
            pixels[1] = color;
            pixels[bitmap->pitch / 2] = color;
            pixels[bitmap->pitch / 2 + 1] = color;
            return true;
        }
        auto* definition = reinterpret_cast<ScriptClassDefinition*>(script->definition);
        if (definition->IsDerivedFromName("Wall") || definition->IsDerivedFromName("Gate"))
        {
            auto* entity = reinterpret_cast<EntityResource*>(script->GetDefinitionData());
            entity->GetPointsByKind(wallEndpointKind, endpoints, 2);
            const int startX = (endpoints[0].x + script->position.x) >> shift;
            const int startY = (endpoints[0].y + script->position.y) >> shift;
            const int endX = (endpoints[1].x + script->position.x) >> shift;
            const int endY = (endpoints[1].y + script->position.y) >> shift;
            drawingContext->DrawLine(startX, startY, endX, endY, color, solidLinePattern);
            return true;
        }
    }

    const int radiusValue = object->definition->selectionCircleRadius;
    if (radiusValue == omittedFootprintRadius)
    {
        return true;
    }
    int radius = static_cast<short>(radiusValue >> shift) - 1;
    if (radius < 1)
    {
        radius = 1;
    }
    const int extent = static_cast<short>(radius);
    for (int dy = -extent; dy <= extent; ++dy)
    {
        const int row = y + dy;
        if (row < 0)
        {
            continue;
        }
        if (row >= mapSize)
        {
            return true;
        }
        auto* pixels = static_cast<unsigned short*>(
            bitmap->GetPixelAddress(x - radius, row));
        for (int dx = -extent; dx <= extent; ++dx)
        {
            const int column = x + dx;
            if (column < 0)
            {
                continue;
            }
            if (column >= mapSize)
            {
                break;
            }
            if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) <= extent)
            {
                pixels[dx + extent] = color;
            }
        }
    }
    return true;
}

bool __stdcall DrawVisibleMapObject(CVXMapObj* object)
{
    CObject* runtimeObject = object;
    CVXScriptObj* script = runtimeObject
        ? static_cast<CVXScriptObj*>(runtimeObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (IsNullOrDead(script) || (script->dwFlags & MinimapInvisible))
        return true;

    Point32 position = script->position;
    int playerIndex = g_game->currentPlayer - g_game->players;
    if (!g_world->explorationMap->IsPointExplored(&position, playerIndex))
        return true;

    CVXUnit* unit = script && (script->dwFlags & MinimapUnit) ? static_cast<CVXUnit*>(script) : nullptr;
    if (!IsNullOrDead(unit))
    {
        if (!unit->GetUnitFlags(MinimapUnitSuppressed) &&
            ((g_game->currentPlayer->visibilityMask & unit->dwFlags) || !(unit->dwFlags & MinimapRestricted)))
            DrawMinimapObjectMarker(unit);
    }
    else
    {
        CVXScriptObj* building = script && (script->dwFlags & MinimapBuilding) ? script : nullptr;
        if (!IsNullOrDead(building))
        {
            CObject* runtimeBuilding = building;
            if (runtimeBuilding)
            {
                CVXCatapult* catapult = static_cast<CVXCatapult*>(runtimeBuilding->CastTo(g_cvxCatapultClassName));
                if (catapult && ((g_game->currentPlayer->visibilityMask & catapult->dwFlags) ||
                                !(catapult->dwFlags & MinimapRestricted)))
                    DrawMinimapObjectDiamond(catapult);
            }
        }
    }
    return true;
}

void DrawMinimapObjectMarker(CVXMapObj* object)
{
    unsigned short color = static_cast<unsigned short>(GetMinimapObjectColor(static_cast<CVXScriptObj*>(object)));
    ZoomMapView* view = g_zoomMapView;
    Point32 point = object->position;
    int elevation = g_world->SampleHeight(&point);
    int x = ((view->projectionWidth - 1) * (point.x - view->worldOriginX)) / (view->sourceWidth - 1);
    int y = ((view->projectionHeight - 1) *
        (((point.y * ProjectedYMultiplier) >> ProjectedYShift) - elevation - view->worldOriginY)) /
        (view->sourceHeight - 1);
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    CBitmap* bitmap = g_zoomMapView->mapBitmap;
    if (x > bitmap->width - MinimapMarkerExtent)
        x = bitmap->width - MinimapMarkerExtent;
    if (y > bitmap->height - MinimapMarkerExtent)
        y = bitmap->height - MinimapMarkerExtent;
    unsigned short* pixel = static_cast<unsigned short*>(bitmap->GetPixelAddress(x, y));
    pixel[0] = color;
    pixel[1] = color;
    pixel[g_zoomMapView->mapBitmap->pitch / 2] = color;
    pixel[g_zoomMapView->mapBitmap->pitch / 2 + 1] = color;
}

int GetMinimapObjectColor(CVXScriptObj* object)
{
    unsigned short handle = static_cast<unsigned short>(object->Handle);
    if (g_userInput->IsObjectSelected(&handle) ||
        (object && (object->dwFlags & MinimapUnit) &&
         g_userInput->IsObjectSelected(&static_cast<CVXUnit*>(object)->attachedHeroId)))
        return g_game->season == AlternateHighlightSeason ? AlternateSelectedColor : SelectedColor;

    unsigned short packed = object->player->minimapColor;
    MinimapBgrColor color =
    {
        static_cast<unsigned char>(((packed & Rgb555ChannelMask) << 3) + Rgb555ChannelMidpoint),
        static_cast<unsigned char>((((packed >> 5) & Rgb555ChannelMask) << 3) + Rgb555ChannelMidpoint),
        static_cast<unsigned char>((((packed >> 10) & Rgb555ChannelMask) << 3) + Rgb555ChannelMidpoint),
        0
    };
    MinimapHsvColor hsv;
    ConvertBgrToHsv(&hsv, &color);
    hsv.brightness = static_cast<unsigned short>(hsv.brightness + MinimapBrightnessBoost);
    if (hsv.brightness > MaximumHsvBrightness)
        hsv.brightness = MaximumHsvBrightness;
    ConvertHsvToBgr(&color, &hsv);
    return (color.blue >> 3) + (((color.red & RgbChannelHighBits) << 5) + (color.green & RgbChannelHighBits)) * 4;
}

void DrawMinimapObjectDiamond(CVXMapObj* object)
{
    int color = GetMinimapObjectColor(static_cast<CVXScriptObj*>(object));
    ZoomMapView* view = g_zoomMapView;
    Point32 position = object->position;
    int elevation = g_world->SampleHeight(&position);
    int projectedY = ((position.y * ProjectedYMultiplier) >> ProjectedYShift) - elevation;
    int centerX = ((view->projectionWidth - 1) * (position.x - view->worldOriginX)) / (view->sourceWidth - 1);
    int centerY = ((view->projectionHeight - 1) * (projectedY - view->worldOriginY)) / (view->sourceHeight - 1);
    if (centerX < 0)
        centerX = 0;
    if (centerY < 0)
        centerY = 0;
    int maxX = g_zoomMapView->mapBitmap->width - 1;
    if (centerX > maxX)
        centerX = maxX;
    int maxY = g_zoomMapView->mapBitmap->height - 1;
    if (centerY > maxY)
        centerY = maxY;

    for (int dy = -MinimapDiamondRadius; dy <= MinimapDiamondRadius; ++dy)
    {
        int y = centerY + dy;
        if (y < 0)
            continue;
        CBitmap* bitmap = g_zoomMapView->mapBitmap;
        if (y > bitmap->height - 1)
            return;
        unsigned short* pixel = static_cast<unsigned short*>(
            bitmap->GetPixelAddress(centerX - MinimapDiamondRadius, y));
        for (int dx = -MinimapDiamondRadius; dx <= MinimapDiamondRadius; ++dx, ++pixel)
        {
            int x = centerX + dx;
            if (x < 0)
                continue;
            if (x > g_zoomMapView->mapBitmap->width - 1)
                break;
            int distanceY = dy < 0 ? -dy : dy;
            int distanceX = dx < 0 ? -dx : dx;
            if (distanceX + distanceY <= MinimapDiamondRadius)
                *pixel = static_cast<unsigned short>(color);
        }
    }
}

void RefreshMinimapObjectsInSourceRanges()
{
    for (unsigned short handle : g_minimapSourceIds)
    {
        CVXScriptObj* source = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (!source)
        {
            continue;
        }
        Circle circle;
        circle.center.x = source->position.x;
        circle.center.y = source->position.y;
        circle.radius = source->sight;
        circle.radiusSquared = circle.radius * circle.radius;
        RefreshMinimapObjectsInCircle(*g_world, circle);
    }
}

bool __stdcall RefreshMinimapObjectCallback(CVXMapObj* object)
{
    CObject* runtimeObject = object;
    object->dwFlags &= ~MinimapRefreshPending;
    if (object->spatialCell)
        RecalculateSpatialCellFlags(object->spatialCell);

    if (object->dwFlags & MinimapFogHidden)
        return true;

    if (object->dwFlags & MinimapUnitObject)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(object);
        if (!IsNullOrDead(unit) && !unit->GetUnitFlags(UnitHiddenOnMinimap))
            DrawMinimapObjectMarker(unit);
        return true;
    }

    CVXScriptObj* catapult = CastScriptObject(runtimeObject, g_cvxCatapultClassName);
    if (!IsNullOrDead(catapult))
        DrawMinimapObjectDiamond(catapult);
    return true;
}

void RefreshMinimapObject(CVXMapObj* object)
{
    CVXUnit* unit = object && (object->dwFlags & MinimapUnit) ? static_cast<CVXUnit*>(object) : nullptr;
    CVXScriptObj* building = object && (object->dwFlags & MinimapBuilding)
        ? static_cast<CVXScriptObj*>(object) : nullptr;
    if ((IsNullOrDead(unit) && IsNullOrDead(building)) ||
        (object->dwFlags & MinimapRestricted) || !(object->dwFlags & MinimapPending))
        return;

    object->dwFlags &= ~MinimapPending;
    if (object->spatialCell)
        RecalculateSpatialCellFlags(object->spatialCell);

    if (!IsNullOrDead(unit) && !unit->GetUnitFlags(MinimapUnitSuppressed) && unit->holderId == InvalidObjectHandle &&
        ((g_game->currentPlayer->visibilityMask & unit->dwFlags) || !(unit->dwFlags & MinimapRestricted)))
    {
        DrawMinimapObjectMarker(unit);
        return;
    }
    if (building)
    {
        CObject* runtimeBuilding = building;
        CVXCatapult* catapult = runtimeBuilding
            ? static_cast<CVXCatapult*>(runtimeBuilding->CastTo(g_cvxCatapultClassName)) : nullptr;
        if (!IsNullOrDead(catapult))
            DrawMinimapObjectDiamond(catapult);
    }
}

int MiniMapImageCollector::CollectObjectImage(CVXMapObj* object)
{
    CObject* runtimeObject = object;
    if (runtimeObject && runtimeObject->CastTo(g_unitClassName))
        return 1;

    Point32 interpolated;
    Point32 point = *object->GetInterpolatedPosition(&interpolated);
    int height = g_world->SampleHeight(&point);
    point.y = (static_cast<int>(static_cast<unsigned int>(point.y) * ProjectedYMultiplier) >>
               ProjectedYShift) - height;
    int x = static_cast<int>((static_cast<unsigned int>(xBias) + point.x) *
                              static_cast<unsigned int>(xScaleNumerator)) / xScaleDenominator + outputOriginX;
    int y = static_cast<int>((static_cast<unsigned int>(yBias) + point.y) *
                              static_cast<unsigned int>(yScaleNumerator)) / yScaleDenominator + outputOriginY;
    images.push_back(MiniMapImageRecord{x, y, reinterpret_cast<unsigned int>(object->GetDefinitionData())});
    return 1;
}

int MiniMapImageCollector::CollectPackedImage(unsigned int packed, int x, int y)
{
    unsigned int resource = reinterpret_cast<unsigned int>(g_decorEntityResourceIds[packed & PackedDecorResourceMask]);
    Point32 offset = g_decorPositionOffsets[packed >> PackedDecorOffsetShift];
    Point32 input = {x, y};
    Point32 transformed;
    input.Add(&transformed, &offset);
    Point32 point = transformed;
    int height = g_world->SampleHeight(&point);
    point.y = ((point.y * ProjectedYMultiplier) >> ProjectedYShift) - height;
    images.push_back(MiniMapImageRecord{
        ((xBias + point.x) * xScaleNumerator) / xScaleDenominator + outputOriginX,
        ((yBias + point.y) * yScaleNumerator) / yScaleDenominator + outputOriginY,
        resource});
    return 1;
}

bool MinimapMarkerVisitor::VisitObject(CVXMapObj* object)
{
    CObject* runtimeObject = object;
    if (object->dwFlags & MinimapExcludedObject)
        return true;

    CVXScriptObj* scriptObject = CastScriptObject(runtimeObject, g_scriptObjClassName);
    if (!scriptObject)
        return true;

    if (object->dwFlags & MinimapUnitObject)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(object);
        if (IsNullOrDead(unit) || unit->GetUnitFlags(UnitHiddenOnMinimap))
            return true;

        if (unit->dwFlags & player->visibilityMask)
        {
            DrawMinimapObjectMarker(unit);
            return true;
        }
        if (unit->dwFlags & MinimapFogHidden)
            return true;

        if (unit->definition->explorationMarkerEnabled && IsExplored(unit, g_game->currentPlayer - g_game->players))
        {
            DrawMinimapObjectMarker(unit);
            return true;
        }
    }
    else if (object->dwFlags & MinimapBuildingObject)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(object);
        if (IsNullOrDead(building))
            return true;

        if (building->dwFlags & player->visibilityMask)
        {
            if (CVXScriptObj* catapult = CastScriptObject(runtimeObject, g_cvxCatapultClassName))
                DrawMinimapObjectDiamond(catapult);
            if (building->sight > 0)
                g_minimapSourceIds.push_back(building->Handle);
            return true;
        }
        if (building->dwFlags & MinimapFogHidden)
            return true;

        CVXScriptObj* catapult = CastScriptObject(runtimeObject, g_cvxCatapultClassName);
        if (!catapult)
            return true;

        if (catapult->definition->explorationMarkerEnabled && IsExplored(catapult, player->playerIndex))
        {
            DrawMinimapObjectDiamond(catapult);
            return true;
        }
    }
    else
    {
        if (!IsNullOrDead(scriptObject) && (scriptObject->dwFlags & player->visibilityMask) && scriptObject->sight > 0)
            g_minimapSourceIds.push_back(object->Handle);
        return true;
    }

    RequestMinimapRefresh(object);
    return true;
}

void ReleaseCachedMinimapEntityBitmap(stl::pair<const unsigned int, CBitmap*>* entry)
{
    UnlockMemory(entry->second->pixelsHandle);
    delete entry->second;
}

MinimapEntityRenderer::~MinimapEntityRenderer()
{
    for (auto& entry : bitmapCache)
    {
        ReleaseCachedMinimapEntityBitmap(&entry);
    }
}

CBitmap* MinimapEntityRenderer::GetMinimapEntityBitmap(unsigned int resource)
{
    stl::map<unsigned int, CBitmap*>::iterator cached = bitmapCache.find(resource);
    if (cached != bitmapCache.end())
    {
        return cached->second;
    }

    const char* resourcePath = GetEntityResourcePath(reinterpret_cast<EntityResource*>(resource));
    if (!resourcePath)
    {
        return 0;
    }

    stl::string entityName = EntityNameNormalizer::MakeMinimapEntityName(resourcePath);
    sprintf(g_minimapEntityBitmapPathBuffer, "minimap/zoom%d/entities/%s.bmp", scale, entityName.c_str());

    const char* error;
    CBitmap* bitmap = LoadBitmapFromFile(g_minimapEntityBitmapPathBuffer, &error, 0);
    if (error || !bitmap)
    {
        return 0;
    }

    // Cached bitmaps stay locked so that drawing can read their pixels directly.
    LockMemory(bitmap->pixelsHandle);
    bitmapCache[resource] = bitmap;
    return bitmap;
}

void MinimapEntityRenderer::DrawMinimapEntity(CBitmap* destination, int centerX, int centerY,
                                             unsigned int resource)
{
    CBitmap* source = GetMinimapEntityBitmap(resource);
    if (!source)
    {
        return;
    }

    const int halfWidth = source->width / 2;
    const int halfHeight = source->height / 2;
    const short left = static_cast<short>(centerX - halfWidth);
    const short top = static_cast<short>(centerY - halfHeight);
    const int firstRow = centerY - halfHeight < 0 ? halfHeight - centerY : 0;
    short lastRow = source->height;
    if (halfHeight + centerY > destination->height)
    {
        lastRow = static_cast<short>(destination->height - centerY + halfHeight);
    }
    const short firstColumn = static_cast<short>(centerX - halfWidth < 0 ? halfWidth - centerX : 0);
    const short lastColumn = static_cast<short>(source->width -
        (halfWidth + centerX > destination->width ? halfWidth - destination->width + centerX : 0));

    for (int row = firstRow; static_cast<short>(row) < lastRow; ++row)
    {
        auto* destinationPixels = static_cast<unsigned char*>(
            destination->GetPixelAddress(static_cast<unsigned short>(left) |
                (static_cast<unsigned int>(static_cast<unsigned short>(top)) << 16), static_cast<short>(top + row)));
        const auto* sourcePixels = static_cast<unsigned int*>(
            source->GetPixelAddress(0, static_cast<short>(row)));
        for (int column = firstColumn; column < lastColumn; ++column)
        {
            const unsigned int color = sourcePixels[column];
            const unsigned int alpha = color >> 24;
            if (alpha == 0)
            {
                continue;
            }

            const unsigned int inverseAlpha = alphaScale - alpha;
            for (int channel = 0; channel < 3; ++channel)
            {
                unsigned char& component = destinationPixels[column * 3 + channel];
                const unsigned int sourceComponent = (color >> (channel * 8)) & 255;
                component = static_cast<unsigned char>(
                    (component * inverseAlpha + sourceComponent * alpha) >> 8);
            }
        }
    }
}
