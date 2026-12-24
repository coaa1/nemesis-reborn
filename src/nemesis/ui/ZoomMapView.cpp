#include "ui/ZoomMapView.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "engine/ScriptGeometry.h"
#include "engine/ScriptRegistry.h"
#include "game/ArmySquad.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/Party.h"
#include "game/PlayerScripts.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Settlement.h"
#include "game/Teleport.h"
#include "game/Warehouse.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/Persistent.h"
#include "ui/BasicGame.h"
#include "ui/ChooseDialog.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MinimapLabels.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "world/Area.h"
#include "world/EntityResource.h"
#include "world/EntityShrinker.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/PackedWordGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    windowVisibleFlag = 2,
    defaultMinimapEmptyColor = 0x3dc9,
    zoomMapRefreshNotification = 0x19b383bc,
    zoomMapRefreshDelay = 500
};

Logger* EnsureLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ReportZoomMapError(const char* message)
{
    if (EnsureLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureLogger(), message);
    }
}

void ReleaseBitmap(CBitmap*& bitmap)
{
    if (bitmap)
    {
        delete bitmap;
        bitmap = nullptr;
    }
}

enum
{
    kZoomMapImageFormat = 3,
    kRgb24PixelFormat = 4,
    kUnclippedExtent = 32000,
    kNoExcludedLabel = 0xffffffff,
    kOpaqueCopy = 0xffffffff
};

enum WindowFlag
{
    windowVisible = 2
};

enum ZoomMapEvent
{
    zoomMapShown = 0x19b383bc
};

enum ViewportOutlineStyle
{
    viewportOutlineColor = 0x7fff,
    solidLinePattern = 0xffff
};

const unsigned int expectedMapIconCount = 1024;

Point16& GetTopLeft(CWindow* window)
{
    return reinterpret_cast<Point16&>(window->bounds);
}

Point32 GetDrawPosition(CWindow* window)
{
    Point16 topLeft;
    GetTopLeft(window).CopyTo(&topLeft);
    return Point32(topLeft.x, topLeft.y);
}

void CenterRectangleOn(Rect32& rectangle, const Point32& target)
{
    Point32 center;
    rectangle.GetCenter(&center);
    rectangle.Offset(target.x - center.x, target.y - center.y);
}

void ScaleToZoomMap(ZoomMapView* view, Rect32& rectangle)
{
    Rect32 scaled;
    rectangle = *view->ScaleRectangleToZoomMap(&scaled, &rectangle);
}

void DrawOutline(CDC* renderer, const Rect32& rectangle, const Point32& offset)
{
    Rect16 outline;
    outline.left = static_cast<short>(rectangle.left + offset.x);
    outline.top = static_cast<short>(rectangle.top + offset.y);
    outline.right = static_cast<short>(rectangle.right + offset.x);
    outline.bottom = static_cast<short>(rectangle.bottom + offset.y);
    renderer->DrawRect(&outline, viewportOutlineColor, solidLinePattern);
}

void DrawTextOverlays(CDC* renderer, CWindow* window)
{
    const unsigned int textTarget = reinterpret_cast<unsigned int>(renderer);
    Point32 textPosition(window->bounds[0], window->bounds[1]);
    g_game->helpText->DrawAtOffset(textTarget, &textPosition);

    textPosition = Point32(window->bounds[0], window->bounds[1]);
    g_game->console->DrawLines(textTarget, &textPosition);
}

void DrawGameOverlay(CDC* renderer, CWindow* window)
{
    Point16 offset = GetTopLeft(window);
    g_game->DrawOverlay(renderer, &offset);
}

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

CVXMapObj* GetCentralBuilding(const CVXZoomMapOutlineIcon* icon)
{
    return static_cast<CVXMapObj*>(ResolveHandle(icon->object->centralBuildingId));
}

bool MarksTeleport(const CVXZoomMapOutlineIcon* icon)
{
    return GetCentralBuilding(icon)->GetSelectionClass()->IsDerivedFromName("Teleport") != 0;
}

CVXTeleport* GetTeleport(const CVXZoomMapOutlineIcon* icon)
{
    return static_cast<CVXTeleport*>(CastObject(GetCentralBuilding(icon), g_teleportClassName));
}

bool LeadsTo(CVXTeleport* teleport, const CVXZoomMapOutlineIcon* icon)
{
    const unsigned short candidateHandle = GetCentralBuilding(icon)->Handle;
    GetTeleport(icon);

    unsigned short destinationHandle;
    return *teleport->GetDestinationHandle(&destinationHandle) == candidateHandle;
}

enum
{
    ConnectionMarkerSpacing = 10,
    ConnectionEndpointPadding = 2,
    ConnectionBoundaryGap = 12,
    ShortConnectionLimit = 20,
    ShortConnectionExtension = 5,
    ConnectionBitmapExtent = 32000,
    DegreesPerTurn = 360,
    DegreesPerHalfTurn = 180,
    WorldProjectionYScale = 181,
    WorldProjectionFractionBits = 8
};

const unsigned int ConnectionVisibilityFlag = 1u << 5;
const unsigned int ConnectionDiplomacyFlag = 1u;

Point16 OffsetConnectionEndpoint(Point16 endpoint, const Point16& other, int distance)
{
    Point16 difference;
    Point16 otherEndpoint = other;
    Point16* differenceResult = otherEndpoint.Subtract(&difference, &endpoint);
    Point32 direction;
    direction.Assign(differenceResult);
    Point32 offset;
    Point32* displacement = ScaleDirectionToLength(&offset, direction.x, direction.y, distance);
    endpoint.x = static_cast<short>(endpoint.x + static_cast<short>(displacement->x));
    endpoint.y = static_cast<short>(endpoint.y + static_cast<short>(displacement->y));
    return endpoint;
}

Point32 ScaleConnectionDirection(Point32 direction, int distance, int length)
{
    if (!length)
    {
        return {0, distance};
    }

    Point32 scaled;
    Point32 displacement;
    Point32* scaledDirection = direction.Multiply(&scaled, distance);
    scaledDirection->Divide(&displacement, length);
    return displacement;
}

void DrawConnectionMarker(CDC* renderer, CBitmap* bitmap, int x, int y, int options)
{
    int halfWidth = bitmap->width / 2;
    renderer->DrawBitmapRegion(bitmap, x - halfWidth, y - halfWidth,
                              ConnectionBitmapExtent, ConnectionBitmapExtent, 0, 0, options, 0);
}

unsigned int SelectConnectionArrowFrame(CBitmap* bitmap, Point32 direction)
{
    unsigned int frameCount = bitmap->height / bitmap->width;
    unsigned int squaredLength = direction.x * direction.x + direction.y * direction.y;
    unsigned int bestFrame = 0;
    unsigned int bestDistance = IntegerSquareRoot(squaredLength) * 2 + 1;
    if (!frameCount)
    {
        return bestFrame;
    }

    unsigned int angleBias = DegreesPerHalfTurn / frameCount;
    unsigned int angleNumerator = 0;
    for (unsigned int frame = 0; frame < frameCount; ++frame, angleNumerator += DegreesPerTurn)
    {
        int length = IntegerSquareRoot(squaredLength);
        Point32 unitDirection = {0, 1};
        int unitLength = IntegerSquareRoot(1);
        Point32 unit = ScaleConnectionDirection(unitDirection, length, unitLength);
        double angle = (static_cast<int>(angleNumerator / frameCount + DegreesPerTurn + angleBias)
                        % DegreesPerTurn) * kRadiansPerDegree;
        volatile double sine = sin(angle);
        volatile double unitY = static_cast<double>(unit.y);
        double cosine = cos(angle);
        int rotatedX = static_cast<int>(unit.x * cosine + unitY * sine);
        int rotatedY = static_cast<int>(unitY * cosine - unit.x * sine);
        int errorX = rotatedX - direction.x;
        int errorY = rotatedY - direction.y;
        unsigned int error = IntegerSquareRoot(errorX * errorX + errorY * errorY);
        if (error < bestDistance)
        {
            bestDistance = error;
            bestFrame = frame;
        }
    }
    return bestFrame;
}

void DrawConnectionArrow(CDC* renderer, CBitmap* bitmap, int x, int y,
                                unsigned int frame, int options)
{
    int width = bitmap->width;
    int halfWidth = width / 2;
    renderer->DrawBitmapRegion(bitmap, x - halfWidth, y - halfWidth,
                              width, width, 0, frame * width, options, 0);
}

enum
{
    kZoomMapPixelFormat = 3,
    kAllMinimapObjects = 0xffff,
    kMinimapPlayerCount = 16,
    kSharesMinimapVision = 0x10,
    kMinimapObjectFlags = 0xc00000,
    kSpatialCellLength = 256,
    kSpatialCellsPerRow = 128
};

enum RectangleOverlap
{
    kOverlapPartial = 1,
    kOverlapComplete = 2
};

void RefreshMinimapObjects(stl::deque<unsigned short>& objectIds)
{
    for (auto objectId = objectIds.begin(); objectId != objectIds.end(); ++objectId)
    {
        RefreshMinimapObject(static_cast<CVXMapObj*>(ResolveHandle(*objectId)));
    }
}

void RefreshObjectsSeenByArmy(PlayerState& player)
{
    for (int squadIndex = 0; squadIndex < static_cast<int>(player.army->squads.size()); ++squadIndex)
    {
        ArmySquad* squad = player.army->squads[squadIndex];
        if (squad->evaluation)
        {
            RefreshMinimapObjects(squad->enemies.objectIds);
            RefreshMinimapObjects(squad->sightObjects.objectIds);
        }
    }
}

// With fog on, only what the current player and the allies sharing their vision can see is drawn.
void DrawObjectsThroughFog()
{
    MinimapMarkerVisitor visitor;
    visitor.objectMask = kAllMinimapObjects;
    visitor.player = g_game->currentPlayer;
    g_minimapSourceIds.clear();
    {
        RectangleArea worldArea(&g_world->bounds);
        g_world->RenderMinimapMarkersInRegion(&worldArea, &visitor);
    }
    RefreshMinimapObjectsInSourceRanges();

    PlayerState* currentPlayer = g_game->currentPlayer;
    for (int playerIndex = 0; playerIndex < kMinimapPlayerCount; ++playerIndex)
    {
        PlayerState& player = g_game->players[playerIndex];
        if (&player == currentPlayer || (player.diplomacyFlags[currentPlayer->playerIndex] & kSharesMinimapVision))
        {
            RefreshObjectsSeenByArmy(player);
        }
    }
}

// Returns false when drawing has to stop.
bool DrawCellObjects(const SpatialObjectCell& cell, const Rect32& cellBounds, RectangleArea& area)
{
    if (!(cell.objectFlags & kMinimapObjectFlags))
    {
        return true;
    }

    const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
    if (overlap != kOverlapPartial && overlap != kOverlapComplete)
    {
        return true;
    }

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (overlap == kOverlapPartial && !object->position.IsInside(&area.bounds))
        {
            continue;
        }
        if ((object->dwFlags & kMinimapObjectFlags) && !DrawVisibleMapObject(object))
        {
            return false;
        }
    }
    return true;
}

void DrawAllObjects()
{
    World* world = g_world;
    RectangleArea area(world->bounds);
    Rect32 queryBounds = area.bounds;
    queryBounds.Intersect(&world->bounds);

    const int firstColumn = queryBounds.left / kSpatialCellLength;
    const int lastColumn = queryBounds.right / kSpatialCellLength;
    const unsigned int firstRow = queryBounds.top / kSpatialCellLength;
    const unsigned int lastRow = queryBounds.bottom / kSpatialCellLength;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int top = row * kSpatialCellLength;
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            const int left = column * kSpatialCellLength;
            const Rect32 cellBounds(left, top, left + kSpatialCellLength, top + kSpatialCellLength);
            if (!DrawCellObjects(world->cells[row * kSpatialCellsPerRow + column], cellBounds, area))
            {
                return;
            }
        }
    }
}

enum
{
    MapRefreshNotification = 0x19b383bc,
    MapRefreshDelay = 500,
    WholeBitmapExtent = 32000
};

enum
{
    ExplorationTileSize = 1024,
    ExplorationCellSize = 32,
    ExplorationLayerCount = 8
};

enum ExplorationTileState
{
    TileUnexplored = 0,
    TileExplored = 3
};

enum MapInputMessage
{
    PointerEnter = 1,
    PointerLeave = 2,
    PointerMove = 0x101,
    LeftButtonDown = 0x111,
    RightButtonDown = 0x121,
    MiddleButtonUp = 0x132
};

const unsigned short NoTarget = 0xffff;

// The view looks down at an angle, which shortens vertical distances by about the square root of two.
int ForeshortenY(int worldY)
{
    return worldY * 181 >> 8;
}

int ScaleZoomMapCoordinate(int coordinate, int origin, int targetExtent, int sourceExtent)
{
    return (targetExtent - 1) * (coordinate - origin) / (sourceExtent - 1);
}

Point32 ProjectWorldPoint(int x, int y)
{
    const Point32 worldPosition(x, y);
    const int terrainHeight = g_world->SampleHeight(&worldPosition);
    return Point32(worldPosition.x, ForeshortenY(worldPosition.y) - terrainHeight);
}

// Every layer owns two bits in a tile's state word.
unsigned int GetTileState(const ExplorationMap& exploration, int x, int y, unsigned int layer)
{
    const PackedGrid1024x16& states = exploration.tileStates;
    const unsigned int column = static_cast<unsigned int>(x) / ExplorationTileSize;
    const unsigned int row = static_cast<unsigned int>(y) / ExplorationTileSize;
    return states.data[row * states.layout.rowStrideWords * 2 + column] >> (layer * 2) & 3;
}

auto& GetPartialTiles(ExplorationMap& exploration, unsigned int layer)
{
    switch (layer)
    {
    case 0:
        return exploration.partialTiles0;
    case 1:
        return exploration.partialTiles1;
    case 2:
        return exploration.partialTiles2;
    case 3:
        return exploration.partialTiles3;
    case 4:
        return exploration.partialTiles4;
    case 5:
        return exploration.partialTiles5;
    case 6:
        return exploration.partialTiles6;
    default:
        return exploration.partialTiles7;
    }
}

bool IsCellExplored(const ExplorationMaskGrid& mask, unsigned int x, unsigned int y)
{
    const unsigned int column = x / ExplorationCellSize;
    const unsigned int row = y / ExplorationCellSize;
    const unsigned int* words = static_cast<const unsigned int*>(mask.data);
    return (words[row * mask.rowStrideWords + column / 8] >> (column % 8 * 4) & 15) != 0;
}

enum KeyMessage
{
    KeyPressed = 0x201,
    KeyReleased = 0x202
};

enum
{
    ZoomMapColumnCount = 1600,
    InitialBoundaryCapacity = 16,
    BoundarySentinel = 99999,
    TerrainProjectionScale = 181,
    OutlinePointerEnter = 1,
    OutlinePointerLeave = 2,
    OutlinePrimaryInput = 0x111,
    OutlineAlternatePrimaryInput = 0x113,
    OutlineSecondaryInput = 0x121,
    Rgb555BitmapFormat = 3,
    OutlineWindowFlags = 3,
    OutlineRedrawFlag = 2,
    BoundaryBuffersInitialized = 1,
    SelectedOutlineColor = 0xffffff,
    HoveredOutlineColor = 0x606060,
    IdleOutlineColor = 0,
    OutlineUpdateNotification = 0x1b004522
};

unsigned int ExpandOutlineColor(unsigned int packedColor)
{
    return ((packedColor & 0x1f) << 19) | ((packedColor & 0x3e0) << 6) | ((packedColor >> 7) & 0xf8);
}

Point32 ProjectOutlinePosition(Point32 position)
{
    int elevation = g_world->SampleHeight(&position);
    position.y = static_cast<int>(static_cast<unsigned int>(position.y) * TerrainProjectionScale) >> 8;
    position.y -= elevation;
    return position;
}

void BlendOutlineImage(CBitmap* destination, CDC* renderer, const Point16& center,
                              CBitmap* image, unsigned int color)
{
    Point32 position;
    position.Assign(&center);
    Rect16 clip = { renderer->clipLeft, renderer->clipTop, renderer->clipRight, renderer->clipBottom };
    Rect32 bounds;
    bounds.Assign(&clip);
    BlendZoomMapIconMask(destination, bounds.left, bounds.top, bounds.right, bounds.bottom,
                         position.x, position.y, image, color);
}

enum OutlineControl
{
    OutlineAvailableFlag = 2,
    OutlineInitialFlags = 3,
    OutlineRefreshDelay = 200,
    OutlineRefreshNotification = 0x1b004522
};

enum OutlineInputMessage
{
    OutlinePointerEnterMessage = 1,
    OutlinePointerLeaveMessage = 2,
    OutlinePrimaryInputMessage = 0x111,
    OutlineAlternatePrimaryInputMessage = 0x113,
    OutlineSecondaryInputMessage = 0x121
};

const unsigned int NoOutlineColor = 0xffffffff;

// Isometric foreshortening of the map's y axis: 181 / 256.
const int TerrainProjectionNumerator = 181;

const int TerrainProjectionShift = 8;

CWindow* GetZoomMapWindow()
{
    return g_zoomMapView;
}

CVXScriptObj* GetCentralBuilding(const CVXSettlement* settlement)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(settlement->centralBuildingId));
}

bool IsCentralBuildingSelected(const CVXSettlement* settlement)
{
    CVXScriptObj* centralBuilding = GetCentralBuilding(settlement);
    return g_userInput->GetFirstSelectedObject() == centralBuilding;
}

// A teleport the player has already used is also marked while its other end is selected.
bool IsTeleportOutlineSelected(const CVXSettlement* settlement, const CVXSettlement* destination)
{
    CObject* centralBuilding = GetCentralBuilding(settlement);
    CVXTeleport* teleport =
        centralBuilding ? static_cast<CVXTeleport*>(centralBuilding->CastTo(g_teleportClassName)) : nullptr;
    if (IsCentralBuildingSelected(settlement))
        return true;

    return teleport && teleport->HasPlayerTraversed(g_game->currentPlayer->playerIndex) &&
           IsCentralBuildingSelected(destination);
}

void ForwardMarkerInput(unsigned int message, CVXSettlement* settlement)
{
    Point32 position;
    g_zoomMap->HandleMarkerInput(message, settlement->GetPosition(&position), settlement->centralBuildingId);
}

bool Contains(const Rect16& area, const Point16& point)
{
    return point.x >= area.left && point.x <= area.right && point.y >= area.top && point.y <= area.bottom;
}

enum
{
    outlineRefreshNotification = 0x1b004522,
    outlineAvailabilityFlag = 2,
    outlineRefreshDelay = 200,
    outlinedPixelFormat = 3,
    alternateOutlinedPixelFormat = 6
};

enum
{
    OutlineFilenameCapacity = 512,
    SmallMapRightEdge = 0x1fff,
    MediumMapRightEdge = 0x3fff,
    LargeMapRightEdge = 0x7fff,
    OutlineBitmapOrientation = 1
};
}

ZoomMapView::ZoomMapView(CWindow* parent, int hotkey)
    : InterfaceDialog(parent)
{
    connectionsEnabled = 1;
    arrowTransparentColor = -1;
    pointTransparentColor = -1;
    pointIcon = LoadBitmapFromFile("UI/icons/point.bmp", nullptr, 0);
    arrowIcon = LoadBitmapFromFile("UI/icons/arrow.bmp", nullptr, 0);
    if (pointIcon)
        pointTransparentColor = pointIcon->GetPixel(0, 0);
    if (arrowIcon)
        arrowTransparentColor = arrowIcon->GetPixel(0, 0);

    g_zoomMapView = this;
    primaryHotkey = static_cast<short>(hotkey);
    secondaryHotkey = VK_END;
    minimapEmptyColor = 0;
    mapBitmap = nullptr;
    terrainSourceBitmap = nullptr;
    screenOrigin.x = 0;
    screenOrigin.y = 0;
    imageRight = -1;
    imageBottom = -1;
    projectionHeight = -1;
    projectionWidth = -1;
    const Rect32& mapBounds = g_mapView->projectedMapBounds;
    sourceWidth = mapBounds.right - mapBounds.left + 1;
    sourceHeight = mapBounds.bottom - mapBounds.top + 1;
    worldOriginY = g_mapView->projectedMapBounds.top;
    worldOriginX = g_mapView->projectedMapBounds.left;
    selectionState = 0;
    pointerInside = 0;
    visible = 0;
    hotkeyDisabled = 0;
    hotkeyPressed = 0;
    ModifyFlags(0, windowVisibleFlag, 0);

    if (g_gameplayConfiguration->ReadInteger("zoommap", "ToggleTreshold", &toggleThreshold))
        ReportZoomMapError("Can't load required param : ToggleTresshold");
    // The hotkey is stored by now, so its argument holds the color read next.
    int& emptyColor = hotkey;
    if (g_gameplayConfiguration->ReadInteger("zoommap", "MinimapEmptyColor", &emptyColor))
    {
        ReportZoomMapError("Missing 'MinimapEmptyColor' in Const.ini");
        minimapEmptyColor = defaultMinimapEmptyColor;
    }
    else
    {
        minimapEmptyColor = emptyColor;
    }
    if (InterfaceDialog::LoadFromFile("Commonini/ZoomMap.ini", nullptr, nullptr, reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument)))
        ReportZoomMapError("Can't load required file: ZoomMap.ini");
    unusedFlag = 0;
    InterfaceDialog::Initialize();
    PostNotification(this, zoomMapRefreshNotification, 0, 0, zoomMapRefreshDelay);
}

ZoomMapView::~ZoomMapView()
{
    g_zoomMapView = nullptr;
    ReleaseBitmap(terrainSourceBitmap);
    ReleaseBitmap(mapBitmap);
    ReleaseBitmap(pointIcon);
    ReleaseBitmap(arrowIcon);
}

Rect16 ZoomMapView::GetSourceBounds()
{
    return sourceImageBounds;
}

void ZoomMapView::SetSourceBounds(Rect16 bounds)
{
    sourceImageBounds = bounds;
}

const char* ZoomMapView::SetMapImage(Rect16 bounds, CBitmap* source)
{
    SetBounds(&bounds, 1, 1);
    if (terrainSourceBitmap)
    {
        delete terrainSourceBitmap;
        terrainSourceBitmap = nullptr;
    }

    if (source)
    {
        if (source->pixelFormat == kRgb24PixelFormat)
            ConvertBitmapToRgb555(source, &source, 1);
        terrainSourceBitmap = new CBitmap;
        if (!terrainSourceBitmap)
            return g_outOfMemoryError;
        terrainSourceBitmap->Create(bounds.right - bounds.left + 1, static_cast<short>(bounds.bottom - bounds.top + 1),
            kZoomMapImageFormat, nullptr, 1, 0);
        if (terrainSourceBitmap->width == source->width && terrainSourceBitmap->height == source->height)
        {
            CMemoryDC context(terrainSourceBitmap);
            context.DrawBitmapRegion(source, 0, 0, kUnclippedExtent, kUnclippedExtent, 0, 0, kOpaqueCopy, 0);
        }
        else
        {
            Rect16 destinationRect;
            destinationRect.Set(0, 0, terrainSourceBitmap->width - 1, terrainSourceBitmap->height - 1);
            Rect16 sourceRect;
            sourceRect.Set(0, 0, source->width - 1, source->height - 1);
            Point16 last;
            last.x = terrainSourceBitmap->width - 1;
            last.y = terrainSourceBitmap->height - 1;
            Point16 first;
            first.x = 0;
            first.y = 0;
            ResampleRgb555Bitmap(terrainSourceBitmap, first, last, source, &sourceRect, &destinationRect);
        }
        sourceImageBounds.Set(0, 0, source->width - 1, source->height - 1);
    }
    else
    {
        terrainSourceBitmap = new CBitmap;
        if (!terrainSourceBitmap)
            return g_outOfMemoryError;
        terrainSourceBitmap->Create(bounds.right - bounds.left + 1, static_cast<short>(bounds.bottom - bounds.top + 1),
            kZoomMapImageFormat, nullptr, 1, 0);
        CMemoryDC context(terrainSourceBitmap);
        Rect16 fillRect;
        fillRect.Set(0, 0, static_cast<short>(bounds.right - bounds.left + 1) - 1,
            static_cast<short>(bounds.bottom - bounds.top + 1) - 1);
        context.FillRect(&fillRect, 0);
        sourceImageBounds.Set(0, 0, 0, 0);
    }

    const int imageWidth = terrainSourceBitmap->width;
    const int imageHeight = terrainSourceBitmap->height;
    screenOrigin.y = (static_cast<short>(bounds.bottom - bounds.top + 1) - imageHeight) / 2;
    screenOrigin.x = (static_cast<short>(bounds.right - bounds.left + 1) - imageWidth) / 2;
    imageRight = screenOrigin.x + imageWidth - 1;
    imageBottom = screenOrigin.y + imageHeight - 1;
    screenOrigin.x += bounds.left;
    imageRight += bounds.left;
    screenOrigin.y += bounds.top;
    imageBottom += bounds.top;
    projectionWidth = imageRight - screenOrigin.x + 1;
    projectionHeight = imageBottom - screenOrigin.y + 1;

    {
        stl::vector<MinimapLabel*> labels;
        LoadMapLabels("CurrentMap/labels.xml", &labels);
        DrawMapLabels(terrainSourceBitmap, &labels, kNoExcludedLabel, true);
    }
    RefreshMapIcons();
    return nullptr;
}

Rect16* ZoomMapView::GetBounds(Rect16* output)
{
    *output = reinterpret_cast<const Rect16&>(bounds);
    return output;
}

void ZoomMapView::Invalidate()
{
    InterfaceDialog::Invalidate(nullptr, 1);
}

bool ZoomMapView::IsVisible()
{
    return visible != 0;
}

CBitmap* ZoomMapView::GetTerrainSourceBitmap(int detach)
{
    CBitmap* bitmap = terrainSourceBitmap;
    if (detach)
    {
        terrainSourceBitmap = nullptr;
    }
    return bitmap;
}

void ZoomMapView::OnOutlinePointerEnter()
{
    ++selectionState;
}

void ZoomMapView::OnOutlinePointerLeave()
{
    --selectionState;
}

int ZoomMapView::IsCommandHintSuppressed()
{
    return selectionState;
}

const char* ZoomMapView::RefreshMapIcons()
{
    stl::vector<CVXZoomMapOutlineIcon*> icons;
    icons.reserve(expectedMapIconCount);

    for (CWindow* child = lastChild; child; child = child->previousSibling)
    {
        CVXZoomMapOutlineIcon* icon =
            static_cast<CVXZoomMapOutlineIcon*>(CastObject(child, g_zoomMapOutlineIconClassName));
        if (!icon)
            continue;

        const int playerIndex = g_game->currentPlayer->playerIndex;
        Point32 position;
        const bool explored =
            g_world->explorationMap->IsPointExplored(icon->object->GetPosition(&position), playerIndex);
        icon->ModifyFlags(explored ? windowVisible : 0, explored ? 0 : windowVisible, 0);
        icons.push_back(icon);
    }

    for (unsigned int sourceIndex = 0; sourceIndex < icons.size(); ++sourceIndex)
    {
        CVXZoomMapOutlineIcon* source = icons[sourceIndex];
        if (!MarksTeleport(source))
            continue;

        CVXTeleport* teleport = GetTeleport(source);
        for (unsigned int candidateIndex = 0; candidateIndex < icons.size(); ++candidateIndex)
        {
            CVXZoomMapOutlineIcon* candidate = icons[candidateIndex];
            if (MarksTeleport(candidate) && LeadsTo(teleport, candidate))
                source->linkedIcon = candidate;
        }
    }

    return RebuildMapObjectBitmap();
}

void ZoomMapView::DrawObjectConnections(CDC* renderer)
{
    if (!connectionsEnabled || !pointIcon || !arrowIcon)
    {
        return;
    }

    for (CVXSettlement* source : g_world->settlements)
    {
        if (!source)
        {
            continue;
        }
        if (!(source->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & ConnectionVisibilityFlag))
        {
            continue;
        }
        if (!ResolveHandle(source->centralBuildingId))
        {
            continue;
        }

        CVXWarehouse* owner = static_cast<CVXWarehouse*>(ResolveHandle(source->warehouseId));
        if (!owner)
        {
            continue;
        }
        CVXWarehouse* connection = static_cast<CVXWarehouse*>(ResolveHandle(owner->supplyTarget.warehouseHandle));
        if (!connection)
        {
            continue;
        }
        if (!ResolveHandle(connection->settlement_handle))
        {
            continue;
        }
        if (ResolveHandle(connection->settlement_handle) == source)
        {
            continue;
        }

        CVXSettlement* target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        if (!ResolveHandle(target->centralBuildingId))
        {
            continue;
        }
        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        if (!(source->player->diplomacyFlags[target->player->playerIndex] & ConnectionDiplomacyFlag))
        {
            continue;
        }

        CVXMapObj* body = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));
        Point32 projectedStart;
        Point32 screenStart;
        Point32* projectedPosition = ProjectWorldPosition(&projectedStart, body->position.x, body->position.y);
        ScalePointToZoomMap(&screenStart, projectedPosition);
        Point16 start = {static_cast<short>(screenStart.x), static_cast<short>(screenStart.y)};

        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        body = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));
        Point32 projectedEnd;
        Point32 screenEnd;
        projectedPosition = ProjectWorldPosition(&projectedEnd, body->position.x, body->position.y);
        ScalePointToZoomMap(&screenEnd, projectedPosition);
        Point16 end = {static_cast<short>(screenEnd.x), static_cast<short>(screenEnd.y)};

        body = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));
        int x = body->position.x;
        int y = body->position.y;
        CVXMapObj* bottomBody = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));
        CVXMapObj* rightBody = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));
        CVXMapObj* topBody = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));
        CVXMapObj* leftBody = static_cast<CVXMapObj*>(ResolveHandle(source->centralBuildingId));

        Rect32 sourceBounds;
        sourceBounds.bottom = y + bottomBody->definition->stepLength;
        sourceBounds.top = y - topBody->definition->stepLength;
        sourceBounds.right = x + rightBody->definition->stepLength;
        sourceBounds.left = x - leftBody->definition->stepLength;
        Rect32 projectedSourceBounds;
        sourceBounds = *ProjectWorldRectangleToZoomMap(&projectedSourceBounds, &sourceBounds);

        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        body = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));
        x = body->position.x;
        y = body->position.y;
        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        bottomBody = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));
        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        rightBody = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));
        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        topBody = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));
        target = static_cast<CVXSettlement*>(ResolveHandle(connection->settlement_handle));
        leftBody = static_cast<CVXMapObj*>(ResolveHandle(target->centralBuildingId));

        Rect32 targetBounds;
        targetBounds.bottom = y + bottomBody->definition->stepLength;
        targetBounds.right = x + rightBody->definition->stepLength;
        targetBounds.top = y - topBody->definition->stepLength;
        targetBounds.left = x - leftBody->definition->stepLength;
        Rect32 projectedTargetBounds;
        targetBounds = *ProjectWorldRectangleToZoomMap(&projectedTargetBounds, &targetBounds);

        int dx = end.x - start.x;
        int dy = end.y - start.y;
        int distance = IntegerSquareRoot(dx * dx + dy * dy);
        int sourceRadius = (sourceBounds.right - sourceBounds.left + 1) / 2;
        int targetRadius = (targetBounds.right - targetBounds.left + 1) / 2;
        if (distance > sourceRadius + targetRadius + ConnectionBoundaryGap)
        {
            start = OffsetConnectionEndpoint(start, end, sourceRadius + ConnectionEndpointPadding);
            end = OffsetConnectionEndpoint(end, start, targetRadius + ConnectionEndpointPadding);
        }

        dx = end.x - start.x;
        dy = end.y - start.y;
        unsigned int remaining = IntegerSquareRoot(dx * dx + dy * dy);
        if (remaining <= ShortConnectionLimit)
        {
            dx = static_cast<short>(end.x - start.x);
            dy = static_cast<short>(end.y - start.y);
            unsigned int squaredLength = dx * dx + dy * dy;
            unsigned int extension = (IntegerSquareRoot(squaredLength) >> 1) + ShortConnectionExtension;
            int length = IntegerSquareRoot(squaredLength);
            Point32 direction = {dx, dy};
            Point32 displacement = ScaleConnectionDirection(direction, extension, length);
            int arrowX = static_cast<short>(start.x + static_cast<short>(displacement.x));
            int arrowY = static_cast<short>(start.y + static_cast<short>(displacement.y));
            unsigned int frame = SelectConnectionArrowFrame(arrowIcon, displacement);
            DrawConnectionArrow(renderer, arrowIcon, arrowX, arrowY, frame, arrowTransparentColor);
            continue;
        }

        CVXWarehouse* otherOwner = static_cast<CVXWarehouse*>(ResolveHandle(connection->supplyTarget.warehouseHandle));
        owner = static_cast<CVXWarehouse*>(ResolveHandle(source->warehouseId));
        bool sameOwner = otherOwner == owner;
        bool reversed = false;

        Point16 first = OffsetConnectionEndpoint(start, end, ConnectionMarkerSpacing);
        Point32 origin = {first.x, first.y};
        Point16 second = OffsetConnectionEndpoint(end, start, ConnectionMarkerSpacing);
        dx = second.x - first.x;
        dy = second.y - first.y;
        int markerX = first.x;
        int markerY = first.y;
        if (first.x > second.x)
        {
            dx = first.x - second.x;
            dy = first.y - second.y;
            origin = {second.x, second.y};
            markerX = second.x;
            markerY = second.y;
            reversed = true;
        }

        unsigned int squaredLength = dx * dx + dy * dy;
        unsigned int markerCount = 0;
        for (unsigned int step = 0; ; step += ConnectionMarkerSpacing)
        {
            Point32 direction = {dx, dy};
            int length = GetVectorLength(dx, dy);
            Point32 displacement = ScaleConnectionDirection(direction, step, length);
            markerX += displacement.x;
            markerY += displacement.y;
            unsigned int lengthToEnd = IntegerSquareRoot(squaredLength);
            if (lengthToEnd < step)
            {
                break;
            }
            DrawConnectionMarker(renderer, pointIcon, markerX, markerY, pointTransparentColor);
            ++markerCount;
            markerX = origin.x;
            markerY = origin.y;
        }

        if (!sameOwner)
        {
            if (!reversed)
            {
                markerX = start.x;
                markerY = start.y;
            }
            else
            {
                int extension = markerCount * ConnectionMarkerSpacing;
                Point32 direction = {dx, dy};
                int length = GetVectorLength(dx, dy);
                Point32 displacement = ScaleConnectionDirection(direction, extension, length);
                markerX = origin.x + displacement.x;
                markerY = origin.y + displacement.y;
            }
            DrawConnectionMarker(renderer, pointIcon, markerX, markerY, pointTransparentColor);
        }

        first = OffsetConnectionEndpoint(start, end, ConnectionMarkerSpacing);
        origin = {first.x, first.y};
        second = OffsetConnectionEndpoint(end, start, ConnectionMarkerSpacing);
        dx = second.x - first.x;
        dy = second.y - first.y;
        squaredLength = dx * dx + dy * dy;

        Point32 direction = {dx, dy};
        int arrowX;
        int arrowY;
        if (first.x <= second.x)
        {
            int extension = markerCount * ConnectionMarkerSpacing;
            int length = IntegerSquareRoot(squaredLength);
            Point32 displacement = ScaleConnectionDirection(direction, extension, length);
            arrowX = first.x + displacement.x;
            arrowY = first.y + displacement.y;
        }
        else
        {
            int length = IntegerSquareRoot(squaredLength);
            Point32 displacement = ScaleConnectionDirection(direction, ConnectionMarkerSpacing, length);
            arrowX = second.x + displacement.x;
            arrowY = second.y + displacement.y;
        }
        unsigned int frame = SelectConnectionArrowFrame(arrowIcon, direction);
        DrawConnectionArrow(renderer, arrowIcon, arrowX, arrowY, frame, arrowTransparentColor);
    }
}

Point32* __stdcall ProjectWorldPosition(Point32* output, int x, int y)
{
    Point32 position = {x, y};
    unsigned int height = g_world->SampleHeight(&position);
    int projectedY = static_cast<int>(static_cast<unsigned int>(y) * WorldProjectionYScale) >> WorldProjectionFractionBits;
    output->x = x;
    output->y = static_cast<int>(static_cast<unsigned int>(projectedY) - height);
    return output;
}

const char* ZoomMapView::RebuildMapObjectBitmap()
{
    if (!mapBitmap)
    {
        mapBitmap = new CBitmap;
        if (!mapBitmap)
        {
            return g_outOfMemoryError;
        }

        const char* error = mapBitmap->Create(terrainSourceBitmap->width, terrainSourceBitmap->height,
                                              kZoomMapPixelFormat, nullptr, 1, 0);
        if (error)
        {
            return error;
        }
    }

    ApplyTerrainIntervalMask(0, 0, mapBitmap->width - 1, mapBitmap->height - 1);

    LockMemory(mapBitmap->pixelsHandle);
    if (g_game->fog->visibilityFogEnabled)
    {
        DrawObjectsThroughFog();
    }
    else
    {
        DrawAllObjects();
    }
    UnlockMemory(mapBitmap->pixelsHandle);
    return nullptr;
}

int ZoomMapView::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    InterfaceDialog* dialog = this;
    if (notification->notificationCode == MapRefreshNotification && visible)
    {
        delete mapBitmap;
        mapBitmap = nullptr;

        RefreshMapIcons();
        dialog->Invalidate(nullptr, 0);
        dialog->PostNotification(dialog, MapRefreshNotification, 0, 0, MapRefreshDelay);

        if (!IsCommandHintSuppressed() && pointerInside)
        {
            const int controlPressed = g_keyboardInput->IsKeyDown(VK_CONTROL);
            g_userInput->UpdateCommandHint(hoverPosition.x, hoverPosition.y, nullptr, controlPressed);
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

void ZoomMapView::HandleMapInput(unsigned int message, Point32* position, unsigned int target)
{
    if (message != LeftButtonDown && message != RightButtonDown)
    {
        return;
    }
    if (g_userInput->inputEnabled)
    {
        return;
    }

    unsigned short targetId = LOWORD(target);
    if (message == RightButtonDown)
    {
        if (g_userInput->pendingCommand)
        {
            g_userInput->SetPendingCommand(nullptr);
        }
        else
        {
            g_userInput->HandleZoomMapInputMessage(message, position, &targetId);
        }
        return;
    }
    if (g_userInput->pendingCommand && !g_userInput->IsCatapultBuildActionActive())
    {
        g_userInput->HandleZoomMapInputMessage(message, position, &targetId);
        return;
    }

    if (!g_userInput->pendingCommand)
    {
        viewCenter = ProjectWorldPoint(position->x, position->y);
    }

    const bool wasSelected = g_userInput->IsObjectSelected(&targetId) != 0;
    g_userInput->HandleZoomMapInputMessage(message, position, &targetId);
    CVXMapObj* targetObject = static_cast<CVXMapObj*>(ResolveHandle(targetId));
    if (targetId != NoTarget && (!wasSelected || !g_userInput->IsObjectSelected(&targetId)) &&
        targetObject->IsVisibleTo(g_game->currentPlayer))
    {
        return;
    }
    g_mapView->CenterOn(viewCenter.x, viewCenter.y, 0);
    Hide();
}

void ZoomMapView::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* mouse = reinterpret_cast<const Point16*>(argument);
    switch (message)
    {
    case PointerEnter:
        pointerInside = true;
        break;

    case PointerLeave:
        SelectCursor("default");
        pointerInside = false;
        break;

    case PointerMove:
        if (pointerInside)
        {
            const Point32 localPoint(mouse->x - bounds[0], mouse->y - bounds[1]);
            hoverPosition = UnscalePoint(localPoint);
            const int controlDown = g_keyboardInput->IsKeyDown(VK_CONTROL);
            g_userInput->UpdateCommandHint(hoverPosition.x, hoverPosition.y, nullptr, controlDown);
        }
        break;

    case LeftButtonDown:
    case RightButtonDown:
    {
        const int projectedX = (sourceWidth - 1) * (mouse->x - screenOrigin.x) /
            (projectionWidth - 1) + worldOriginX;
        const int projectedY = (sourceHeight - 1) * (mouse->y - screenOrigin.y) /
            (projectionHeight - 1) + worldOriginY;
        Point32 worldPosition;
        UnprojectTerrainPoint(&worldPosition, projectedX, projectedY);
        // Only the low word names the target; the high word is unused and keeps what the argument held.
        HandleMapInput(message, &worldPosition, MAKELONG(NoTarget, HIWORD(argument)));
        break;
    }

    case MiddleButtonUp:
        Toggle();
        break;

    default:
        CUIDialog::HandleInputMessage(message, argument);
        break;
    }
}

int ZoomMapView::SetHotkeyDisabled(int disabled)
{
    hotkeyDisabled = disabled;
    return disabled;
}

void ZoomMapView::HandleHotkey(unsigned int message, unsigned int key, unsigned int)
{
    if (hotkeyDisabled || g_editorMode)
        return;

    const short pressedKey = static_cast<short>(key);
    const bool isHotkey = pressedKey == primaryHotkey || pressedKey == secondaryHotkey;
    if (message == KeyPressed)
    {
        if (!isHotkey || hotkeyPressed)
            return;
        hotkeyPressed = 1;
        if (!visible)
        {
            // Shown while held; a short press leaves it open until the next one.
            hotkeyPressTime = g_keyboardInput->GetEventStamp();
            Show();
            return;
        }
    }
    else if (message == KeyReleased)
    {
        if (!isHotkey)
        {
            if (pressedKey == VK_MENU)
                connectionsEnabled = !connectionsEnabled;
            return;
        }
        hotkeyPressed = 0;
        if (g_keyboardInput->GetEventStamp() - hotkeyPressTime <= static_cast<unsigned int>(toggleThreshold))
            return;
    }
    else
    {
        return;
    }

    Hide();
    g_mapView->CenterOn(viewCenter.x, viewCenter.y, 0);
}

void ZoomMapView::CaptureMapViewCenter()
{
    const Rect32& viewport = g_mapView->viewport;
    viewCenter = Point32((viewport.left + viewport.right) / 2, (viewport.top + viewport.bottom) / 2);
}

void ZoomMapView::Draw(void* renderer, Rect16*)
{
    CDC* canvas = static_cast<CDC*>(renderer);
    Rect16 imageBounds;
    imageBounds.left = static_cast<short>(screenOrigin.x);
    imageBounds.top = static_cast<short>(screenOrigin.y);
    imageBounds.right = static_cast<short>(imageRight);
    imageBounds.bottom = static_cast<short>(imageBottom);

    Rect16 margins[4];
    SubtractRectangle(reinterpret_cast<const Rect16*>(bounds), &imageBounds,
        &margins[0], &margins[1], &margins[2], &margins[3]);
    for (const Rect16& margin : margins)
    {
        canvas->FillRect(&margin, 0);
    }
    canvas->DrawBitmapRegion(mapBitmap, static_cast<unsigned short>(screenOrigin.x),
        static_cast<unsigned short>(screenOrigin.y), WholeBitmapExtent, WholeBitmapExtent, 0, 0, 0xffffffff, 0);
}

void ZoomMapView::DrawContents(void* renderer, Rect16* clip)
{
    CDC* canvas = static_cast<CDC*>(renderer);
    ZoomMapView* view = this;

    Point16 savedOrigin;
    canvas->GetOrigin(&savedOrigin);
    canvas->originX = static_cast<short>(canvas->originX + view->screenOrigin.x);
    canvas->originY = static_cast<short>(canvas->originY + view->screenOrigin.y);
    view->DrawObjectConnections(canvas);
    canvas->originX = savedOrigin.x;
    canvas->originY = savedOrigin.y;

    Rect32 viewport = g_mapView->viewport;
    CenterRectangleOn(viewport, view->viewCenter);
    ScaleToZoomMap(view, viewport);
    DrawOutline(canvas, viewport, view->screenOrigin);

    CWindow* window = view;
    DrawGameOverlay(canvas, window);
    DrawTextOverlays(canvas, window);
    g_teamStatus->DrawZoomMapStatusOverlay(canvas, GetDrawPosition(window));
    g_teamStatus->DrawZoomMapScoreOverlay(canvas, GetDrawPosition(window));
    g_globalSpells->DrawZoomMap(canvas, GetDrawPosition(window));
}

void ZoomMapView::Show()
{
    selectionState = 0;
    g_userInput->CommitPendingSelection();

    const Rect32& viewport = g_mapView->viewport;
    viewCenter.x = (viewport.left + viewport.right) / 2;
    viewCenter.y = (viewport.top + viewport.bottom) / 2;
    visible = 1;

    ModifyFlags(windowVisible, 0, 1);
    PostNotification(g_zoomMapView, zoomMapShown, 0, 0, 0);
}

int ZoomMapView::Hide()
{
    if (!visible)
        return 0;

    g_userInput->ClearZoomMapSelectionSlots();
    visible = false;
    g_zoomMapView->ModifyFlags(0, windowVisibleFlag, true);
    return 1;
}

void ZoomMapView::Toggle()
{
    if (visible)
        Hide();
    else
        Show();
}

__declspec(noinline) Point32* ZoomMapView::ScalePointToZoomMap(Point32* output, const Point32* input)
{
    const int x = ScaleZoomMapCoordinate(input->x, worldOriginX, projectionWidth, sourceWidth);
    const int y = ScaleZoomMapCoordinate(input->y, worldOriginY, projectionHeight, sourceHeight);
    output->x = x;
    output->y = y;
    return output;
}

Rect32* ZoomMapView::ScaleRectangleToZoomMap(Rect32* output, const Rect32* input)
{
    const int left = ScaleZoomMapCoordinate(input->left, worldOriginX, projectionWidth, sourceWidth);
    const int top = ScaleZoomMapCoordinate(input->top, worldOriginY, projectionHeight, sourceHeight);
    const int right = ScaleZoomMapCoordinate(input->right, worldOriginX, projectionWidth, sourceWidth);
    const int bottom = ScaleZoomMapCoordinate(input->bottom, worldOriginY, projectionHeight, sourceHeight);
    output->top = top;
    output->right = right;
    output->left = left;
    output->bottom = bottom;
    return output;
}

Point32 ZoomMapView::UnscalePoint(const Point32& point)
{
    const int projectedX = (sourceWidth - 1) * point.x / (projectionWidth - 1) + worldOriginX;
    const int projectedY = (sourceHeight - 1) * point.y / (projectionHeight - 1) + worldOriginY;

    Point32 worldPoint;
    UnprojectTerrainPoint(&worldPoint, projectedX, projectedY);
    return worldPoint;
}

Rect32* ZoomMapView::TransformRectangleCorners(Rect32* output, const Rect32* input)
{
    Point32 topLeft;
    Point32 bottomRight;
    topLeft = UnscalePoint(Point32(input->left, input->top));
    bottomRight = UnscalePoint(Point32(input->right, input->bottom));
    *output = Rect32(topLeft.x, topLeft.y, bottomRight.x, bottomRight.y);
    return output;
}

Rect32* ZoomMapView::ProjectWorldRectangleToZoomMap(Rect32* output, const Rect32* input)
{
    struct Corners
    {
        Point32 topLeft;
        Point32 bottomRight;
    };

    Point32 corner(input->left, input->top);
    int terrainHeight = g_world->SampleHeight(&corner);
    corner.y = ForeshortenY(corner.y) - terrainHeight;
    Point32 projected = corner;
    Corners scaled;
    ScalePointToZoomMap(&scaled.topLeft, &projected);

    corner.x = input->right;
    corner.y = input->bottom;
    terrainHeight = g_world->SampleHeight(&corner);
    corner.y = ForeshortenY(corner.y) - terrainHeight;
    projected = corner;
    ScalePointToZoomMap(&scaled.bottomRight, &projected);

    output->left = scaled.topLeft.x;
    output->top = scaled.topLeft.y;
    output->right = scaled.bottomRight.x;
    output->bottom = scaled.bottomRight.y;
    return output;
}

bool __stdcall FindTerrainLayerBoundaryDown(Point32* point, int targetY)
{
    const unsigned int layer = g_game->currentPlayer - g_game->players;
    if (layer >= ExplorationLayerCount)
    {
        point->y = targetY;
        return true;
    }

    const bool startsExplored = g_world->explorationMap->IsPointExplored(point, layer);
    const int tileX = point->x / ExplorationTileSize * ExplorationTileSize;
    int y = point->y / ExplorationTileSize * ExplorationTileSize;
    while (y < targetY)
    {
        ExplorationMap& exploration = *g_world->explorationMap;
        const unsigned int state = GetTileState(exploration, tileX, y, layer);
        if (state == TileUnexplored || state == TileExplored)
        {
            const bool tileExplored = state == TileExplored;
            if (tileExplored != startsExplored)
            {
                point->y = stl::min(y - 1, targetY);
                return !tileExplored;
            }
            y += ExplorationTileSize;
            point->y = y;
            continue;
        }

        const int tileEnd = y + ExplorationTileSize;
        const Point16 tileOrigin = {static_cast<short>(tileX), static_cast<short>(y)};
        const auto tile = GetPartialTiles(exploration, layer).find(tileOrigin);
        for (y = stl::max(point->y, y) / ExplorationCellSize * ExplorationCellSize; y < tileEnd;
             y += ExplorationCellSize)
        {
            const bool cellExplored = IsCellExplored(*tile->second, point->x - tileX, y - tile->first.y);
            if (cellExplored != startsExplored)
            {
                point->y = stl::min(y - 1, targetY);
                return !cellExplored;
            }
        }
    }
    point->y = targetY;
    return startsExplored;
}

void ZoomMapView::ApplyTerrainIntervalMask(int left, int top, int right, int bottom)
{
    Rect32 area(left, top, right, bottom);
    Rect32 transformed;
    TransformRectangleCorners(&transformed, &area);
    LockMemory(mapBitmap->pixelsHandle);
    LockMemory(terrainSourceBitmap->pixelsHandle);

    if (!(g_zoomMapBoundaryInitializationFlags & BoundaryBuffersInitialized))
    {
        g_zoomMapBoundaryInitializationFlags |= BoundaryBuffersInitialized;
        atexit(DestroyZoomMapTerrainBoundaryBuffers);
    }

    if (g_reserveZoomMapBoundaryCapacity)
    {
        for (int column = 0; column < ZoomMapColumnCount; ++column)
            g_zoomMapTerrainBoundaries[column].reserve(InitialBoundaryCapacity);
    }
    for (int column = 0; column < ZoomMapColumnCount; ++column)
        g_zoomMapTerrainBoundaries[column].clear();

    for (int x = area.left; x <= area.right; ++x)
    {
        Point32 screenTop = { x, area.top };
        Point32 screenBottom = { x, area.bottom };
        Point32 start = UnscalePoint(screenTop);
        Point32 finish = UnscalePoint(screenBottom);
        if (finish.y >= g_world->bounds.bottom)
            finish.y = g_world->bounds.bottom;

        while (start.y < finish.y)
        {
            Point32 end = start;
            if (!FindTerrainLayerBoundaryDown(&end, finish.y))
            {
                Point32 projectedStart = ProjectOutlinePosition(start);
                Point32 outputStart;
                ScalePointToZoomMap(&outputStart, &projectedStart);
                Point32 projectedEnd = ProjectOutlinePosition(end);
                Point32 outputEnd;
                ScalePointToZoomMap(&outputEnd, &projectedEnd);
                g_zoomMapTerrainBoundaries[x].push_back(outputStart.y);
                g_zoomMapTerrainBoundaries[x].push_back(outputEnd.y);
            }
            start.y = end.y + 1;
        }
    }

    bool inside[ZoomMapColumnCount] = {};
    for (int column = 0; column < ZoomMapColumnCount; ++column)
    {
        g_zoomMapTerrainBoundaries[column].push_back(BoundarySentinel);
        g_zoomMapTerrainBoundaryCursors[column] = g_zoomMapTerrainBoundaries[column].data();
    }

    for (int y = area.top; y <= area.bottom; ++y)
    {
        unsigned short* destination = static_cast<unsigned short*>(mapBitmap->GetPixelAddress(0, y));
        unsigned short* source = static_cast<unsigned short*>(terrainSourceBitmap->GetPixelAddress(0, y));
        for (int x = area.left; x <= area.right; ++x)
        {
            bool state = inside[x];
            destination[x] = state ? static_cast<unsigned short>(minimapEmptyColor) : source[x];
            if (*g_zoomMapTerrainBoundaryCursors[x] <= y)
            {
                ++g_zoomMapTerrainBoundaryCursors[x];
                inside[x] = !state;
            }
        }
    }
    UnlockMemory(mapBitmap->pixelsHandle);
    UnlockMemory(terrainSourceBitmap->pixelsHandle);
}

void DestroyZoomMapTerrainBoundaryBuffers()
{
    for (int column = ZoomMapColumnCount; column > 0; --column)
        g_zoomMapTerrainBoundaries[column - 1].~vector();
}

const char* CVXZoomMapOutlineIcon::GetClassName()
{
    return g_zoomMapOutlineIconClassName;
}

void* CVXZoomMapOutlineIcon::CastTo(const char* className)
{
    if (className == g_zoomMapOutlineIconClassName)
        return this;
    return CUIControl::CastTo(className);
}

CVXZoomMapOutlineIcon::CVXZoomMapOutlineIcon(CVXSettlement* settlement)
    : CUIControl(GetZoomMapWindow(), nullptr, OutlineInitialFlags, 0, 0, nullptr),
      baseImage(nullptr), overlayImage(nullptr), colorIndex(NoOutlineColor), color(0), selected(0), hovered(0),
      object(settlement), linkedIcon(nullptr)
{
    CVXScriptObj* centralBuilding = GetCentralBuilding(settlement);

    Point32 projected;
    settlement->GetPosition(&projected);
    int elevation = g_world->SampleHeight(&projected);
    projected.y = (projected.y * TerrainProjectionNumerator >> TerrainProjectionShift) - elevation;

    const ZoomMapView& view = *g_zoomMapView;
    int x = (view.projectionWidth - 1) * (projected.x - view.worldOriginX) / (view.sourceWidth - 1);
    int y = (view.projectionHeight - 1) * (projected.y - view.worldOriginY) / (view.sourceHeight - 1);
    center.x = static_cast<short>(view.screenOrigin.x + x);
    center.y = static_cast<short>(view.screenOrigin.y + y);

    baseImage = LoadZoomMapColorOutlineBitmap(centralBuilding->GetSelectionClass()->GetEntityResource());
    overlayImage = LoadZoomMapBlackOutlineBitmap(centralBuilding->GetSelectionClass()->GetEntityResource());
    UpdateBounds();

    // Stays unavailable until the first refresh finds the settlement explored.
    ModifyFlags(0, OutlineAvailableFlag, 0);
    PostNotification(this, OutlineRefreshNotification, 0, 0, 0);
}

void CVXZoomMapOutlineIcon::UpdateBounds()
{
    CBitmap* image = overlayImage ? overlayImage : baseImage;
    if (!image)
        return;
    short width = image->width;
    short height = image->height;
    short offsetY = static_cast<short>(center.y - height / 2);
    short offsetX = static_cast<short>(center.x - width / 2);
    imageBounds.left = offsetX;
    imageBounds.top = offsetY;
    imageBounds.right = static_cast<short>(static_cast<short>(width - 1) + offsetX);
    imageBounds.bottom = static_cast<short>(static_cast<short>(height - 1) + offsetY);
    SetBounds(&imageBounds, 1, 0);
}

CVXZoomMapOutlineIcon::~CVXZoomMapOutlineIcon()
{
    delete baseImage;
    delete overlayImage;
}

void CVXZoomMapOutlineIcon::Draw(void* renderer, Rect16* bounds)
{
    colorIndex = object->player->playerIndex;
    color = ExpandOutlineColor(g_game->players[colorIndex].minimapColor);
    CDC* context = static_cast<CDC*>(renderer);
    CBitmap* destination = context->GetBackingBitmap();
    if (baseImage)
        BlendOutlineImage(destination, context, center, baseImage, color);
    if (overlayImage)
    {
        unsigned int overlayColor = selected ? SelectedOutlineColor :
                                    hovered ? HoveredOutlineColor : IdleOutlineColor;
        BlendOutlineImage(destination, context, center, overlayImage, overlayColor);
    }
}

void CVXZoomMapOutlineIcon::UpdateColor(const ZoomMapColorSelection* selection)
{
    unsigned int index = -1;
    if (object)
        index = object->player->playerIndex;
    else
    {
        for (int candidate = 0; candidate < selection->count; ++candidate)
        {
            if ((selection->mask >> ((candidate * 8) & 31)) == 0)
                index = selection->indices[candidate];
        }
    }
    colorIndex = index;
    color = ExpandOutlineColor(g_game->players[index].minimapColor);
}

void CVXZoomMapOutlineIcon::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (!g_world || !g_mapView || !g_zoomMap || !g_zoomMap->IsVisible())
        return;

    if (!object)
    {
        CUIControl::HandleInputMessage(message, argument);
        return;
    }

    switch (message)
    {
    case OutlinePointerEnterMessage:
        g_zoomMap->OnOutlinePointerEnter();
        return;
    case OutlinePointerLeaveMessage:
        SelectCursor("default");
        SetHovered(false);
        g_zoomMap->OnOutlinePointerLeave();
        return;
    case OutlinePrimaryInputMessage:
    case OutlineAlternatePrimaryInputMessage:
        ForwardMarkerInput(OutlinePrimaryInputMessage, object);
        SetSelected(IsCentralBuildingSelected(object));
        return;
    case OutlineSecondaryInputMessage:
        ForwardMarkerInput(OutlineSecondaryInputMessage, object);
        return;
    }

    SetHovered(Contains(imageBounds, *reinterpret_cast<const Point16*>(argument)));
    CVXScriptObj* centralBuilding = GetCentralBuilding(object);
    g_userInput->UpdateCommandHint(-1, -1, centralBuilding, g_keyboardInput->IsKeyDown(VK_CONTROL));
    CUIControl::HandleInputMessage(message, argument);
}

int CVXZoomMapOutlineIcon::HandleEvent(void* event)
{
    if (static_cast<WindowEvent*>(event)->notificationCode != OutlineRefreshNotification)
        return CUIControl::HandleEvent(event);

    Point32 position;
    unsigned int playerIndex = g_game->currentPlayer->playerIndex;
    bool explored = g_world->explorationMap->IsPointExplored(object->GetPosition(&position), playerIndex);
    ModifyFlags(explored ? OutlineAvailableFlag : 0, explored ? 0 : OutlineAvailableFlag, 0);

    if (g_zoomMap->IsVisible())
    {
        SetSelected(linkedIcon ? IsTeleportOutlineSelected(object, linkedIcon->object)
                               : IsCentralBuildingSelected(object));
        if (hovered)
        {
            CVXScriptObj* target = GetCentralBuilding(object);
            Point32 targetPosition = GetCentralBuilding(object)->position;
            g_userInput->UpdateCommandHint(targetPosition.x, targetPosition.y, target,
                                           g_keyboardInput->IsKeyDown(VK_CONTROL));
        }
    }
    else
    {
        hovered = false;
    }

    PostNotification(this, OutlineRefreshNotification, 0, 0, OutlineRefreshDelay);
    return 0;
}

void CVXZoomMapOutlineIcon::SetSelected(int selected)
{
    CVXZoomMapOutlineIcon* icon = this;
    for (;;)
    {
        if (icon->selected != selected)
        {
            icon->Invalidate(nullptr, 1);
        }
        icon->selected = selected;
        if (!icon->object)
        {
            return;
        }

        CVXMapObj* mapObject = static_cast<CVXMapObj*>(ResolveHandle(icon->object->centralBuildingId));
        if (!reinterpret_cast<ScriptClassDefinition*>(mapObject->definition)->IsDerivedFromName("Teleport"))
        {
            return;
        }
        mapObject = static_cast<CVXMapObj*>(ResolveHandle(icon->object->centralBuildingId));
        if (!mapObject)
        {
            return;
        }
        CObject* castableObject = mapObject;
        if (!castableObject)
        {
            return;
        }
        CVXTeleport* teleport = static_cast<CVXTeleport*>(castableObject->CastTo(g_teleportClassName));
        if (!teleport || !teleport->HasPlayerTraversed(g_game->currentPlayer->playerIndex))
        {
            return;
        }

        CVXZoomMapOutlineIcon* linked = icon->linkedIcon;
        if (!linked)
        {
            return;
        }
        selected = icon->selected;
        if (linked->selected == selected)
        {
            return;
        }
        icon = linked;
    }
}

void CVXZoomMapOutlineIcon::SetHovered(int hovered)
{
    CVXZoomMapOutlineIcon* icon = this;
    for (;;)
    {
        if (icon->hovered != hovered)
        {
            icon->Invalidate(nullptr, 1);
        }
        CVXSettlement* settlement = icon->object;
        icon->hovered = hovered;
        if (!settlement)
        {
            return;
        }

        CVXMapObj* mapObject = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (!reinterpret_cast<ScriptClassDefinition*>(mapObject->definition)->IsDerivedFromName("Teleport"))
        {
            return;
        }
        mapObject = static_cast<CVXMapObj*>(ResolveHandle(icon->object->centralBuildingId));
        if (!mapObject)
        {
            return;
        }
        CObject* castableObject = mapObject;
        if (!castableObject)
        {
            return;
        }
        CVXTeleport* teleport = static_cast<CVXTeleport*>(castableObject->CastTo(g_teleportClassName));
        if (!teleport || !teleport->HasPlayerTraversed(g_game->currentPlayer->playerIndex))
        {
            return;
        }

        CVXZoomMapOutlineIcon* linked = icon->linkedIcon;
        if (!linked)
        {
            return;
        }
        hovered = icon->hovered;
        if (linked->hovered == hovered)
        {
            return;
        }
        icon = linked;
    }
}

int CVXZoomMapOutlineIcon::HitTest(const void* point)
{
    const Point16& position = *static_cast<const Point16*>(point);
    short column = static_cast<short>(position.x - bounds[0]);
    short row = static_cast<short>(position.y - bounds[1]);
    if (!CUIControl::HitTest(point))
    {
        return 0;
    }

    if (overlayImage->pixelFormat != outlinedPixelFormat &&
        overlayImage->pixelFormat != alternateOutlinedPixelFormat)
    {
        return 1;
    }

    LockMemory(overlayImage->pixelsHandle);
    const short* cells = static_cast<const short*>(overlayImage->GetPixelAddress(0, row));
    bool leftClear = true;
    bool rightClear = true;
    for (short scan = column; scan != 0;)
    {
        --scan;
        if (cells[scan] != 0)
        {
            leftClear = false;
            break;
        }
    }

    int lastColumn = overlayImage->width - 1;
    for (short scan = column; scan != lastColumn;)
    {
        ++scan;
        if (cells[scan] != 0)
        {
            rightClear = false;
            break;
        }
    }

    UnlockMemory(overlayImage->pixelsHandle);
    return !leftClear && !rightClear;
}

CBitmap* LoadScaledZoomMapOutlineBitmap(EntityResource* resource, const char* name)
{
    char filename[OutlineFilenameCapacity];
    {
        stl::string suffix = EntityNameNormalizer::Normalize(GetEntityResourcePath(resource));
        int rightEdge = g_world->bounds.right;
        int zoom = rightEdge == SmallMapRightEdge ? 8 :
                   rightEdge == MediumMapRightEdge ? 16 :
                   rightEdge == LargeMapRightEdge ? 32 : 0;
        sprintf(filename, "outlines/zoom%d/%s_%s.bmp", zoom, name, suffix.c_str());
    }

    const char* loadError;
    CBitmap* source = LoadBitmapFromFile(filename, &loadError, 0);
    if (!source)
    {
        return nullptr;
    }

    Rect16 sourceView = g_zoomMap->GetSourceBounds();
    Rect16 targetView;
    g_zoomMap->GetBounds(&targetView);
    short sourceViewWidth = static_cast<short>(sourceView.right - sourceView.left + 1);
    if (sourceViewWidth == 1)
    {
        delete source;
        return nullptr;
    }

    int width = static_cast<short>(targetView.right - targetView.left + 1) * source->width / sourceViewWidth;
    int height = static_cast<short>(targetView.bottom - targetView.top + 1) * source->height /
                 static_cast<short>(sourceView.bottom - sourceView.top + 1);
    CBitmap* scaled = new CBitmap;
    scaled->Create(width, static_cast<short>(height), Rgb555BitmapFormat, nullptr, OutlineBitmapOrientation, 0);

    Point16 origin(0, 0);
    Point16 last(static_cast<short>(width - 1), static_cast<short>(height - 1));
    Rect16 input = {0, 0, static_cast<short>(source->width - 1), static_cast<short>(source->height - 1)};
    Rect16 output = {0, 0, last.x, last.y};
    ResampleRgb555Bitmap(scaled, origin, last, source, &input, &output);
    delete source;
    return scaled;
}

CBitmap* LoadZoomMapColorOutlineBitmap(EntityResource* resource)
{
    return LoadScaledZoomMapOutlineBitmap(resource, "color");
}

CBitmap* LoadZoomMapBlackOutlineBitmap(EntityResource* resource)
{
    return LoadScaledZoomMapOutlineBitmap(resource, "black");
}
