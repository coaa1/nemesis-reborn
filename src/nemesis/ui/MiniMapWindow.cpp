#include "ui/MiniMapWindow.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DecorationTool.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptRegistry.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/BasicGame.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/PackedWordGrid.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"
#include "world/World.h"

namespace
{
constexpr int kSmallMapSize = 256;
constexpr int kLargeMapSize = 512;
constexpr int kMapHorizontalBorder = 16;
constexpr int kMapVerticalBorder = 35;
constexpr int kMapControlId = 0x4001;
constexpr int kSizeButtonId = 0x5000;
constexpr int kTitleControlId = 0x1007f;
constexpr unsigned int kRefreshNotification = 0x02ddfe89;
constexpr unsigned int kButtonNotification = 0x12345604;
constexpr unsigned int kCaptureEndNotification = 0x02897122;
constexpr int kRefreshInterval = 1000;
constexpr int kMapExtent = 1023;
constexpr int kUnclippedBitmapExtent = 32000;
constexpr unsigned int kOutlineColor = 0x7fff;
constexpr unsigned int kOutlinePattern = 0xffff;

enum MiniMapInput
{
    MousePosition = 2,
    CaptureEnded = 3,
    MouseMove = 0x101,
    MousePress = 0x111,
    MouseRelease = 0x112
};

void CopyMapControlBounds(MiniMapWindow& window, const CWindow* control)
{
    if (!control)
        return;
    window.mapControlLeft = control->bounds[0];
    window.mapControlTop = control->bounds[1];
    window.mapControlRight = control->bounds[2];
    window.mapControlBottom = control->bounds[3];
}

void EnsureMapBitmap(MiniMapWindow& window)
{
    if (window.mapBitmap &&
        window.mapControlRight - window.mapControlLeft + 1 == window.mapBitmap->width &&
        window.mapControlBottom - window.mapControlTop + 1 == window.mapBitmap->height)
        return;
    const int size = window.enlarged ? kLargeMapSize : kSmallMapSize;
    window.RenderMapBitmap(&window.mapBitmap, size, size);
}

void FitMiniMapBounds(Rect16& rectangle, bool enlarged)
{
    const int size = enlarged ? kLargeMapSize : kSmallMapSize;
    rectangle.right = static_cast<short>(rectangle.left + size + kMapHorizontalBorder);
    rectangle.bottom = static_cast<short>(rectangle.top + size + kMapVerticalBorder);
    TranslateRectangleIntoBounds(&rectangle, reinterpret_cast<const Rect16*>(g_mapViewport->bounds));
}

int InitializeMiniMapTitle(MiniMapWindow& window)
{
    const int status = window.InterfaceDialog::Initialize();
    if (status != 0 || !g_gameLocalization)
        return status;
    char title[100] = "Minimap";
    g_gameLocalization->TranslateInPlace(title, sizeof(title), kEmptyTextLiteral);
    CUITextW* control = static_cast<CUITextW*>(window.FindChildOfClass(kTitleControlId, g_cUITextWClassName));
    if (!control)
        return status;
    return reinterpret_cast<int>(control->SetText(reinterpret_cast<const unsigned char*>(title), 0));
}

const int kMinimapBitmapFormat = 3;
const int kSpatialCellSize = 256;
const int kSpatialRowCells = 128;
const unsigned int kDecorCellSize = 64;
const int kPartialAreaOverlap = 1;
const int kFullAreaOverlap = 2;

unsigned short DarkenMinimapMarker(unsigned short color)
{
    const unsigned short quarterChannelMask = 0x3ce7;
    const unsigned short halfChannelMask = 0x7def;
    return ((color >> 2) & quarterChannelMask) + ((color >> 1) & halfChannelMask);
}

void DrawMinimapObjects(MinimapObjectRenderer& renderer, RectangleArea& area, World& world)
{
    Rect32 clipped = area.bounds;
    clipped.Intersect(&world.bounds);
    const unsigned int mask = renderer.objectMask;
    const int firstColumn = clipped.left / kSpatialCellSize;
    const int lastColumn = clipped.right / kSpatialCellSize;
    const unsigned int firstRow = clipped.top / kSpatialCellSize;
    const unsigned int lastRow = clipped.bottom / kSpatialCellSize;
    if (firstRow > lastRow)
        return;

    for (unsigned int row = firstRow; ; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, row * kSpatialCellSize + kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialRowCells + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialAreaOverlap || overlap == kFullAreaOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialAreaOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & mask) && !renderer.DrawObject(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
        if (row == lastRow)
            return;
    }
}
}

void InitializeMiniMapBoundsDefaults()
{
    g_miniMapWindowBounds = {751, 80, 1024, 372};
    atexit(FinalizeMiniMapBoundsDefaults);
}

void FinalizeMiniMapBoundsDefaults()
{
}

MiniMapWindow::MiniMapWindow(unsigned int parent)
    : InterfaceDialog(reinterpret_cast<CWindow*>(parent))
{
    delete g_miniMapWindow;
    g_miniMapWindow = this;
    draggingMap = 0;
    mapControlLeft = 1;
    mapControlTop = 20;
    mapControlRight = 512;
    mapControlBottom = 531;
    mapBounds = Rect32(0, 0, 511, 511);
    mapBitmap = nullptr;
    enlarged = 0;
    LoadFromFile("commonini/MiniMap.ini", nullptr, nullptr,
                 reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));
    InitializeMiniMapTitle(*this);
    FitMiniMapBounds(g_miniMapWindowBounds, enlarged != 0);
    CUIDialog::SetBounds(&g_miniMapWindowBounds, 1, 1);
    CopyMapControlBounds(*this, static_cast<CWindow*>(FindChildOfClass(kMapControlId, g_uiControlClassName)));
    EnsureMapBitmap(*this);
    PostNotification(this, kRefreshNotification, 0, 0, kRefreshInterval);
}

MiniMapWindow::~MiniMapWindow()
{
    g_miniMapWindow = nullptr;
    g_miniMapWindowBounds = {bounds[0], bounds[1], bounds[2], bounds[3]};
    delete mapBitmap;
    mapBitmap = nullptr;
}

int MiniMapWindow::Initialize()
{
    return InitializeMiniMapTitle(*this);
}

Rect16* MiniMapWindow::AdjustWindowBounds(Rect16* rectangle)
{
    FitMiniMapBounds(*rectangle, enlarged != 0);
    return rectangle;
}

void MiniMapWindow::SetBounds(const void* rectangle, int redraw, int moveChildren)
{
    CUIDialog::SetBounds(rectangle, redraw, moveChildren);
    CopyMapControlBounds(*this, static_cast<CWindow*>(FindChildOfClass(kMapControlId, g_uiControlClassName)));
    EnsureMapBitmap(*this);
}

void MiniMapWindow::DrawContents(void* renderer, Rect16* clip)
{
    CopyMapControlBounds(*this, static_cast<CWindow*>(FindChildOfClass(kMapControlId, g_uiControlClassName)));
    CDC* context = static_cast<CDC*>(renderer);
    context->DrawBitmapRegion(mapBitmap, static_cast<unsigned short>(mapControlLeft),
                              static_cast<unsigned short>(mapControlTop),
                              kUnclippedBitmapExtent, kUnclippedBitmapExtent, 0, 0, ~0u, 0);
    Point32 position;
    Point32* center = UnprojectTerrainPoint(
        &position, (g_mapView->viewport.right + g_mapView->viewport.left) / 2,
        (g_mapView->viewport.bottom + g_mapView->viewport.top) / 2);
    const Rect32& worldBounds = g_world->bounds;
    const int width = mapControlRight - mapControlLeft;
    const int height = mapControlBottom - mapControlTop;
    const int worldWidth = worldBounds.right - worldBounds.left;
    const int worldHeight = worldBounds.bottom - worldBounds.top;
    const int targetX = width * (center->x - worldBounds.left) / worldWidth + mapControlLeft;
    const int targetY = height * (center->y - worldBounds.top) / worldHeight + mapControlTop;
    Rect32 outline(
        mapControlLeft - worldBounds.left * width / worldWidth,
        mapControlTop - worldBounds.top * height / worldHeight,
        (kMapExtent - worldBounds.left) * width / worldWidth + mapControlLeft,
        (kMapExtent - worldBounds.top) * height / worldHeight + mapControlTop);
    position.x = height;
    outline.GetCenter(&position);
    const int deltaX = targetX - position.x;
    const int deltaY = targetY - position.y;
    outline.left += deltaX;
    outline.top += deltaY;
    outline.right += deltaX;
    outline.bottom += deltaY;
    Rect16 rectangle = {
        static_cast<short>(outline.left), static_cast<short>(outline.top),
        static_cast<short>(outline.right), static_cast<short>(outline.bottom)
    };
    context->DrawRect(&rectangle, kOutlineColor, kOutlinePattern);
}

void MiniMapWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    FindChildOfClass(kSizeButtonId, g_cUIButtonClassName);
    CWindow* area = static_cast<CWindow*>(FindChildOfClass(kMapControlId, g_uiControlClassName));
    CopyMapControlBounds(*this, area);
    const Point16* point = reinterpret_cast<const Point16*>(argument);
    switch (message)
    {
    case CaptureEnded:
        draggingMap = 0;
        desktop->PostNotification(desktop, kCaptureEndNotification, 0, 0, 0);
        break;
    case MousePosition:
        mouseX = point->x;
        mouseY = point->y;
        break;
    case MouseMove:
    case MouseRelease:
    {
        mouseX = point->x;
        mouseY = point->y;
        Rect16 titleBounds = {
            bounds[0], bounds[1], static_cast<short>(bounds[0] + 140), static_cast<short>(bounds[1] + 20)
        };
        Invalidate(&titleBounds, 0);
        if (desktop->mouseCapture == this && draggingMap)
        {
            const Rect32& worldBounds = g_world->bounds;
            Point32 target;
            target.x = (worldBounds.right - worldBounds.left) * (point->x - mapControlLeft) /
                       (mapControlRight - mapControlLeft) + worldBounds.left;
            target.y = (worldBounds.bottom - worldBounds.top) * (point->y - mapControlTop) /
                       (mapControlBottom - mapControlTop) + worldBounds.top;
            if (target.x < worldBounds.left)
                target.x = worldBounds.left;
            if (target.x > worldBounds.right)
                target.x = worldBounds.right;
            if (target.y < worldBounds.top)
                target.y = worldBounds.top;
            if (target.y > worldBounds.bottom)
                target.y = worldBounds.bottom;
            const int terrainHeight = g_world->SampleHeight(&target);
            target.y = (target.y * 181 >> 8) - terrainHeight;
            g_mapView->CenterOn(target.x, target.y, 0);
        }
        if (message == MouseRelease && draggingMap)
            desktop->SetMouseCapture(nullptr);
        break;
    }
    case MousePress:
        if (!area || point->x < area->bounds[0] || point->x > area->bounds[2] ||
            point->y < area->bounds[1] || point->y > area->bounds[3] ||
            static_cast<short>(ResolveChildCommandCode(argument, 0)) != 0)
        {
            lastDragPoint[0] = point->x;
            lastDragPoint[1] = point->y;
            dragMode = static_cast<unsigned short>(ResolveChildCommandCode(argument, 0));
            if (dragMode)
                desktop->SetMouseCapture(this);
            if (parent->lastChild != this)
                static_cast<CUIDialog*>(parent)->BringChildToFront(this, 1);
            return;
        }
        desktop->SetMouseCapture(this);
        draggingMap = 1;
        mouseX = point->x;
        mouseY = point->y;
        break;
    default:
        CUIDialog::HandleInputMessage(message, argument);
        return;
    }
    if (!draggingMap)
        CUIDialog::HandleInputMessage(message, argument);
}

int MiniMapWindow::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    unsigned int senderId = notification->source ? notification->source->GetId() : 0;
    if (notification->notificationCode == kRefreshNotification)
    {
        delete mapBitmap;
        mapBitmap = nullptr;
        CopyMapControlBounds(*this, static_cast<CWindow*>(FindChildOfClass(kMapControlId, g_uiControlClassName)));
        EnsureMapBitmap(*this);
        Invalidate(nullptr, 0);
        PostNotification(this, kRefreshNotification, 0, 0, kRefreshInterval);
    }
    if (notification->notificationCode == kButtonNotification && senderId == kSizeButtonId)
    {
        enlarged = enlarged == 0;
        FitMiniMapBounds(g_miniMapWindowBounds, enlarged != 0);
        SetBounds(&g_miniMapWindowBounds, 1, 1);
    }
    return InterfaceDialog::HandleEvent(event);
}

const char* MiniMapWindow::RenderMapBitmap(CBitmap** output, int width, int height)
{
    if (!*output)
        *output = new CBitmap;
    if (!*output)
        return g_outOfMemoryError;

    const char* error = (*output)->Create(width, height, kMinimapBitmapFormat, nullptr, 1, 0);
    if (error)
        return error;

    LockMemory((*output)->pixelsHandle);
    const int mapSize = g_world->bounds.right - g_world->bounds.left + 1;
    int exponent = 10;
    for (; exponent < 32; ++exponent)
    {
        if ((1u << exponent) == static_cast<unsigned int>(mapSize))
            break;
    }
    const int shift = exponent - ((enlarged != 0) + 8);

    for (int y = 0; y < height; ++y)
    {
        unsigned short* pixel = static_cast<unsigned short*>((*output)->GetPixelAddress(0, y));
        const unsigned int worldY = static_cast<unsigned int>(y) << shift;
        for (int x = 0; x < width; ++x)
        {
            const unsigned int worldX = static_cast<unsigned int>(x) << shift;
            TerrainView& terrain = *g_world->terrainView;
            const unsigned int shade =
                (terrain.lightingGrid.data[terrain.lightingGrid.rowStrideWords * (worldY >> 5) + (worldX >> 7)]
                 >> (((worldX >> 5) & 3) * 8)) & 255;
            const unsigned int type =
                (terrain.terrainGrid.data[terrain.terrainGrid.rowStrideWords * (worldY >> 6) + (worldX >> 8)]
                 >> (((worldX >> 6) & 3) * 8)) & 255;
            const unsigned short color = g_game->terrainLayers[type].minimapColor;
            *pixel++ = g_rgb555RedShadeTable[shade][color >> 10] |
                       g_rgb555GreenBlueShadeTable[shade][(color & 1023) >> 5][color & 31];
        }
    }

    CVXBasicGame::InitializeDecorPositionOffsets();
    unsigned short* pixels = static_cast<unsigned short*>((*output)->GetPixelAddress(0, 0));
    for (unsigned int y = 0; static_cast<int>(y) < mapSize; y += kDecorCellSize)
    {
        for (unsigned int x = 0; static_cast<int>(x) < mapSize; x += kDecorCellSize)
        {
            const PackedGrid64x16& decor = g_world->decorGrid;
            const unsigned int marker =
                (decor.cells[decor.rowStride * (y >> 6) + (x >> 7)] >> (((x >> 6) & 1) * 16)) & 65535;
            if (!marker)
                continue;

            const unsigned int index = marker >> 8;
            const int pixelY = static_cast<int>(y + g_decorPositionOffsets[index].y) >> shift;
            const int pixelX = static_cast<int>(x + g_decorPositionOffsets[index].x) >> shift;
            int pixelIndex = (*output)->width * pixelY + pixelX;
            pixels[pixelIndex] = DarkenMinimapMarker(pixels[pixelIndex]);
            if (pixelY + 1 < height)
            {
                pixelIndex += (*output)->width;
                pixels[pixelIndex] = DarkenMinimapMarker(pixels[pixelIndex]);
            }
        }
    }

    {
        MinimapObjectRenderer renderer(*output, shift, enlarged);
        RectangleArea area(g_world->bounds);
        DrawMinimapObjects(renderer, area, *g_world);
    }
    UnlockMemory((*output)->pixelsHandle);
    return nullptr;
}
