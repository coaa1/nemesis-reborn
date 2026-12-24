#include "editor/DecorationTool.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/TerrainPaintTool.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptArguments.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/ImageStripSelector.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/DecorObject.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/PackedWordGrid.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainPassability.h"
#include "world/TerrainView.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const int kDecorTileSize = 64;
const int kDecorSubcellSize = 4;
const int kDecorSubcellsPerTile = 16;
const int kBrushDistanceStride = 21;
const unsigned int kDecorCellsPerWord = 2;
const unsigned int kDecorCellBits = 16;
const unsigned int kDecorCellMask = 0xffff;
const unsigned int kDecorIdMask = 0xff;
const unsigned int kDecorOffsetShift = 8;
const int kDeleteUndoRadius = 5 * kDecorTileSize;
const int kProjectedYScale = 181;
const int kProjectionFractionBits = 8;
const int kUndoPaddingTiles = 6;
const unsigned int kDecorUndoData = 12;
const unsigned int kDeleteKeyMessage = 0x202;
const unsigned int kDeleteKey = 0x2e;
const unsigned int kOverlayColor = 0xffffff;
const int kOverlayLinePattern = 0xffff;
const int kCircleSegments = 32;
const double kCircleAngleStep = 0.19625;
const int kBrushMarkerHalfSize = 5;

int SnapDecorTile(int coordinate)
{
    return coordinate - coordinate % kDecorTileSize;
}

unsigned int ReadDecorCell(const PackedGrid64x16& grid, unsigned int x, unsigned int y)
{
    unsigned int index = (y / kDecorTileSize) * grid.rowStride + x / (kDecorTileSize * kDecorCellsPerWord);
    unsigned int shift = ((x / kDecorTileSize) % kDecorCellsPerWord) * kDecorCellBits;
    return (grid.cells[index] >> shift) & kDecorCellMask;
}

void ClearDecorCell(PackedGrid64x16& grid, unsigned int x, unsigned int y)
{
    unsigned int index = (y / kDecorTileSize) * grid.rowStride + x / (kDecorTileSize * kDecorCellsPerWord);
    unsigned int shift = ((x / kDecorTileSize) % kDecorCellsPerWord) * kDecorCellBits;
    grid.cells[index] &= ~(kDecorCellMask << shift);
}

void TranslateInPlace(stl::string& text, const stl::string& suffix)
{
    text = g_gameLocalization->TranslateNoteText(text, suffix);
}

constexpr int kDecorCellSize = 64;
constexpr unsigned int kDecorCodeMask = 0xffffu;

void ClearDecorCell(int x, int y, unsigned int decorCode)
{
    PackedGridCellReference cell;
    g_world->decorGrid.GetCellReference(&cell, x, y);
    *cell.word &= ~(kDecorCodeMask << (cell.bitOffset & 31));
    Point32 position = {x, y};
    Point32 offset;
    Point32 adjusted;
    Point32* decorOffset = GetDecorPositionOffset(&offset, decorCode);
    position.Add(&adjusted, decorOffset);
    RebuildTerrainBlockingForObject(g_decorEntityResourceIds[decorCode & 255], adjusted.x, adjusted.y);
}

void MergeDecorBounds(Rect32& bounds, Rect32& addition)
{
    if (addition.IsEmpty())
        return;
    if (bounds.IsEmpty())
    {
        bounds = addition;
        return;
    }
    bounds.left = stl::min(bounds.left, addition.left);
    bounds.top = stl::min(bounds.top, addition.top);
    bounds.right = stl::max(bounds.right, addition.right);
    bounds.bottom = stl::max(bounds.bottom, addition.bottom);
}

constexpr int DecorCellSize = 64;
constexpr int DecorCellCenter = DecorCellSize / 2;
constexpr int SpatialCellSize = 256;
constexpr int BrushDistanceStride = 21;
constexpr unsigned int DecorKindMask = 0xff;
constexpr unsigned int DecorCodeMask = 0xffff;
constexpr int DecorOffsetShift = 8;
constexpr unsigned int WordBitMask = 31;

unsigned int ReadDecorCell(int x, int y)
{
    PackedGridCellReference cell = g_world->decorGrid.GetCellReference(x, y);
    return *cell.word >> (cell.bitOffset & WordBitMask);
}

void WriteDecorCell(int x, int y, unsigned int code)
{
    PackedGridCellReference cell = g_world->decorGrid.GetCellReference(x, y);
    unsigned int shift = cell.bitOffset & WordBitMask;
    *cell.word &= ~(DecorCodeMask << shift);
    *cell.word |= code << shift;
}

void ExpandDecorDirtyBounds(Rect32& dirty, const Rect32& bounds)
{
    if (bounds.left < dirty.left)
    {
        dirty.left = bounds.left;
    }
    if (bounds.top < dirty.top)
    {
        dirty.top = bounds.top;
    }
    if (bounds.right > dirty.right)
    {
        dirty.right = bounds.right;
    }
    if (bounds.bottom > dirty.bottom)
    {
        dirty.bottom = bounds.bottom;
    }
}

bool HasPositiveDecorExtent(const Rect32& bounds)
{
    return static_cast<int>(static_cast<unsigned int>(bounds.right) - bounds.left + 1) > 0
        && static_cast<int>(static_cast<unsigned int>(bounds.bottom) - bounds.top + 1) > 0;
}

void ExpandAndRedrawDecorBounds(Rect32& dirty)
{
    if (!HasPositiveDecorExtent(dirty))
    {
        return;
    }
    dirty.left -= DecorCellCenter;
    dirty.top -= DecorCellCenter;
    dirty.right += DecorCellCenter;
    dirty.bottom += DecorCellCenter;
    g_world->terrainView->RedrawArea(dirty);
    g_mapView->InvalidateRectangle(&dirty);
}

enum
{
    DecorGridSpacing = 64,
    DecorDistanceTableStride = 21,
    SpatialCellsPerRow = 128,
    RedrawMargin = 32,
    MaximumPercentRoll = 100,
    MaximumDecorOffsetIndex = 255,
    PresentationRandomGenerator = 1
};

enum CircleRelation
{
    PartlyInsideCircle = 1,
    InsideCircle = 2
};

const unsigned int AnyObject = ~0u;
const unsigned int DecorationIdMask = 0xff;
const unsigned int EmptyDecorCode = 0;

int RandomBetween(int minimum, int maximum)
{
    return g_game->randomGenerators[PresentationRandomGenerator].NextInt(minimum, maximum);
}

unsigned short ChooseRandomDecoration(const CVXDecorToolWnd& tool)
{
    return static_cast<unsigned short>(tool.decorationChoices[RandomBetween(0, tool.decorationChoiceCount - 1)]);
}

unsigned int MakeDecorCode(int offsetIndex, unsigned int decorationId)
{
    return ((offsetIndex << 8) + decorationId) & DecorCodeMask;
}

unsigned int ReadDecorCode(int x, int y)
{
    const PackedGridCellReference cell = g_world->decorGrid.GetCellReference(x, y);
    return (*cell.word >> cell.bitOffset) & DecorCodeMask;
}

__forceinline void WriteDecorCode(int x, int y, unsigned int decorCode)
{
    const PackedGridCellReference cell = g_world->decorGrid.GetCellReference(x, y);
    *cell.word &= ~(DecorCodeMask << cell.bitOffset);
    *cell.word |= decorCode << cell.bitOffset;
}

__forceinline void PlaceDecor(int x, int y, unsigned int decorCode)
{
    WriteDecorCode(x, y, decorCode);
    ApplyTerrainDecorBlocking(decorCode, x, y);
}

__forceinline void RebuildBlockingAroundDecor(int x, int y, unsigned int decorCode)
{
    Point32 gridPosition(x, y);
    Point32 offset;
    Point32 decorPosition;
    gridPosition.Add(&decorPosition, GetDecorPositionOffset(&offset, decorCode));
    RebuildTerrainBlockingForObject(g_decorEntityResourceIds[decorCode & DecorationIdMask],
                                    decorPosition.x, decorPosition.y);
}

__forceinline void RemoveDecor(int x, int y, unsigned int decorCode)
{
    WriteDecorCode(x, y, EmptyDecorCode);
    RebuildBlockingAroundDecor(x, y, decorCode);
}

Rect32 GetDecorBounds(unsigned int decorCode, int x, int y)
{
    Rect32 bounds;
    GetProjectedGraphicBounds(decorCode, x, y, &bounds);
    return bounds;
}

int GetInclusiveLength(int first, int last)
{
    return last - first + 1;
}

// Returns false once the collector refuses further objects.
bool CollectUnitsInCell(const SpatialObjectCell& cell, Circle& circle, Rect32& cellBounds,
                               UnitIdCollector& collector)
{
    if (!(cell.objectFlags & collector.objectMask))
    {
        return true;
    }

    const int cellRelation = circle.ClassifyRectangle(&cellBounds);
    if (cellRelation != PartlyInsideCircle && cellRelation != InsideCircle)
    {
        return true;
    }

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (cellRelation == PartlyInsideCircle && circle.ClassifyPoint(&object->position) != InsideCircle)
        {
            continue;
        }
        if ((object->dwFlags & collector.objectMask) && !collector.AppendUnitIdentifier(object))
        {
            return false;
        }
    }
    return true;
}

void CollectUnitsInCircle(Circle& circle, UnitIdCollector& collector)
{
    Rect32 searchBounds;
    circle.GetBoundingRectangle(&searchBounds);
    searchBounds.Intersect(&g_world->bounds);

    const int firstColumn = searchBounds.left / SpatialCellSize;
    const int lastColumn = searchBounds.right / SpatialCellSize;
    const unsigned int firstRow = searchBounds.top / SpatialCellSize;
    const unsigned int lastRow = searchBounds.bottom / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const SpatialObjectCell* rowCells = g_world->cells + row * SpatialCellsPerRow;
        const int top = row * SpatialCellSize;
        Rect32 cellBounds(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                          top + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            if (!CollectUnitsInCell(rowCells[column], circle, cellBounds, collector))
            {
                return;
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

bool IsPositionBlocked(const Point32& position)
{
    const SpatialBitGrid& grid = g_world->coverageGrid;
    const unsigned int cellX = static_cast<unsigned int>(position.x) >> 4;
    const unsigned int cellY = static_cast<unsigned int>(position.y) >> 4;
    const unsigned int coverage = grid.words[cellY * grid.wordsPerRow + (cellX >> 5)];
    return ((coverage >> (cellX & 31)) & 1) != 0;
}

bool IsAnyUnitBlocked(const ScriptObjectList& units)
{
    for (unsigned short handle : units.objectIds)
    {
        const CVXMapObj* unit = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (IsPositionBlocked(unit->position))
        {
            return true;
        }
    }
    return false;
}

Rect32 PaintSelectedDecor(CVXDecorToolWnd& tool, int x, int y)
{
    const unsigned int previousCode = ReadDecorCode(x, y);
    RemoveDecor(x, y, previousCode);

    const unsigned int decorCode = MakeDecorCode(tool.decorOffsetIndex, tool.selectedDecorationId);
    PlaceDecor(x, y, decorCode);

    Rect32 dirtyBounds = GetDecorBounds(decorCode, x, y);
    if (previousCode & DecorationIdMask)
    {
        Rect32 previousBounds = GetDecorBounds(previousCode, x, y);
        MergeDecorBounds(dirtyBounds, previousBounds);
    }

    tool.selectedDecorationId = ChooseRandomDecoration(tool);
    return dirtyBounds;
}

void ScatterDecorAt(const CVXDecorToolWnd& tool, int x, int y, const ScriptObjectList& nearbyUnits,
                           Rect32& dirtyBounds)
{
    if (RandomBetween(0, MaximumPercentRoll) > tool.placementProbability)
    {
        return;
    }

    const unsigned int previousCode = ReadDecorCode(x, y);
    if (previousCode & DecorationIdMask)
    {
        return;
    }
    RemoveDecor(x, y, previousCode);

    const unsigned short decorationId = ChooseRandomDecoration(tool);
    const unsigned int decorCode = MakeDecorCode(RandomBetween(0, MaximumDecorOffsetIndex), decorationId);
    PlaceDecor(x, y, decorCode);
    if (IsAnyUnitBlocked(nearbyUnits))
    {
        RemoveDecor(x, y, decorCode);
        return;
    }

    Rect32 decorBounds = GetDecorBounds(decorCode, x, y);
    if (GetInclusiveLength(dirtyBounds.left, dirtyBounds.right) == 0)
    {
        dirtyBounds = decorBounds;
        return;
    }
    MergeDecorBounds(dirtyBounds, decorBounds);
}

Rect32 ScatterDecorInBrush(CVXDecorToolWnd& tool, int centerX, int centerY)
{
    const Rect32& worldBounds = g_world->terrainView->worldBounds;
    const int worldWidth = GetInclusiveLength(worldBounds.left, worldBounds.right);
    const int worldHeight = GetInclusiveLength(worldBounds.top, worldBounds.bottom);
    const int brushRadius = tool.GetBrushRadius();

    UnitIdCollector collector = {AnyObject, ScriptObjectList(0u)};
    const int searchRadius = (brushRadius + 1) * DecorGridSpacing;
    Circle searchCircle = {{centerX, centerY}, searchRadius, searchRadius * searchRadius};
    CollectUnitsInCircle(searchCircle, collector);

    Rect32 dirtyBounds(0, 0, 0, 0);
    for (int row = -brushRadius; row <= brushRadius; ++row)
    {
        const int y = centerY + row * DecorGridSpacing;
        if (y < 0)
        {
            continue;
        }
        if (y >= worldHeight)
        {
            break;
        }
        for (int column = -brushRadius; column <= brushRadius; ++column)
        {
            const int x = centerX + column * DecorGridSpacing;
            if (x < 0)
            {
                continue;
            }
            if (x >= worldWidth)
            {
                break;
            }
            if (g_decorBrushDistances[column * DecorDistanceTableStride + row] <= brushRadius)
            {
                ScatterDecorAt(tool, x, y, collector.unitIds, dirtyBounds);
            }
        }
    }
    return dirtyBounds;
}

void RedrawPaintedDecorBounds(Rect32 bounds)
{
    if (GetInclusiveLength(bounds.left, bounds.right) <= 0 || GetInclusiveLength(bounds.top, bounds.bottom) <= 0)
    {
        return;
    }
    bounds.left -= RedrawMargin;
    bounds.top -= RedrawMargin;
    bounds.right += RedrawMargin;
    bounds.bottom += RedrawMargin;
    g_world->terrainView->RedrawArea(bounds);
    g_mapView->InvalidateRectangle(&bounds);
}

constexpr int kMaximumDecorationTypes = 80;
constexpr int kAreaModeControlId = 16;
constexpr int kProbabilityControlId = 17;
constexpr unsigned int kPreviewArgumentType = 1;
constexpr unsigned int kBrushArgumentType = 2;
constexpr unsigned int kHighlightArgument = 7;

void ClearDecorDrawingArguments(CVXVisibleDecorObj* decoration)
{
    decoration->drawingArguments.packedTypes = 0;
    decoration->drawingArguments.count = 0;
    for (unsigned int& value : decoration->drawingArguments.values)
    {
        value = 0;
    }
    decoration->drawingArgumentFlags = 0;
}

bool IsDecorInsideMap(const CVXVisibleDecorObj* decoration)
{
    return decoration->y >= 0 && decoration->y < static_cast<int>(g_world->decorGrid.height) &&
           decoration->x >= 0 && decoration->x < static_cast<int>(g_world->decorGrid.width);
}

Point32 GetDecorCell(const CVXVisibleDecorObj* decoration)
{
    Point32 position;
    UnprojectTerrainPoint(&position, decoration->x, decoration->y);
    position.x -= position.x % kDecorCellSize;
    position.y -= position.y % kDecorCellSize;
    return position;
}

enum
{
    DecorationCellSize = 64,
    DecorationModeControlId = 0x10,
    DecorationProbabilityControlId = 0x11,
    SkippedDecorationMode = 4,
    ReplacementDecorationMode = 5,
    DecorationModeSetting = 0,
    DecorationProbabilitySetting = 1
};

constexpr unsigned int kAlternateChildPlacement = 3;
}

void CVXDecorToolWnd::InvalidateVisibleEntities()
{
    DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
    while (IsNonzero(iterator))
    {
        VisibleSortNode* entry = ReadDecorEntryWord(iterator);
        if (!entry->layerIndex)
        {
            static_cast<CVXVisibleEntity*>(entry->owner)->InvalidateView();
        }
        g_mapView->AdvanceObjectIterator(iterator);
    }
    FreeDecorEntryStorage(iterator);
}

const char* CVXDecorToolWnd::GetClassName()
{
    return g_decorToolWndClassName;
}

void* CVXDecorToolWnd::CastTo(const char* className)
{
    if (className == g_decorToolWndClassName)
    {
        return this;
    }
    return CVXToolWnd::CastTo(className);
}

CVXDecorToolWnd::CVXDecorToolWnd(unsigned int* entries, int entryCount)
    : previewDecor(nullptr), hoveredDecor(nullptr)
{
    brushRadius = 1;
    decorationChoices = entries;
    decorationChoiceCount = entryCount;
    deleteMode = entries == nullptr;
    if (deleteMode)
    {
        return;
    }
    int choice = g_game->randomGenerators[1].NextInt(0, entryCount - 1);
    selectedDecorationId = static_cast<unsigned short>(decorationChoices[choice]);
    const Rect32& viewport = g_mapView->viewport;
    int centerX = static_cast<int>(static_cast<unsigned int>(viewport.right) +
        static_cast<unsigned int>(viewport.left)) / 2;
    int centerY = static_cast<int>(static_cast<unsigned int>(viewport.bottom) +
        static_cast<unsigned int>(viewport.top)) / 2;
    toolCursorPosition.x = centerX;
    placementScreenX = centerX;
    toolCursorPosition.y = centerY;
    placementScreenY = centerY;
    Point32 position;
    UnprojectTerrainPoint(&position, centerX, centerY);
    placementWorldPosition.x = SnapDecorTile(position.x);
    placementWorldPosition.y = SnapDecorTile(position.y);
    decorOffsetIndex = 0;
}

CVXDecorToolWnd::~CVXDecorToolWnd()
{
    if (previewDecor)
    {
        delete previewDecor;
        RebuildVisibleDecor();
    }
}

void CVXDecorToolWnd::InitializeTool()
{
    CVXToolWnd::InitializeTool();
    ReadOptionsFromDialog(g_toolOptionsDialog);
}

void CVXDecorToolWnd::UpdateStatus()
{
    char text[512];
    BrushToolWindow::UpdateStatus();
    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    if (deleteMode)
    {
        CopyString(text, "Delete decorations");
    }
    else
    {
        BuildBrowseableNameChain(text);
    }
    g_gameLocalization->TranslateInPlace(text, sizeof(text), "editor");
    game->editorSelection->SetText(text);
}

void CVXDecorToolWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (leftButtonDown || rightButtonDown)
    {
        return;
    }
    ReadOptionsFromDialog(g_toolOptionsDialog);
    InvalidateToolOverlay(placementWorldPosition.x, placementWorldPosition.y);
    BrushToolWindow::HandleKeyEvent(message, key, keyData);
    if (message == kDeleteKeyMessage && static_cast<unsigned short>(key) == kDeleteKey &&
        !deleteMode && !areaMode && hoveredDecor)
    {
        g_undoSystem->RecordRegionAroundPoint(placementWorldPosition.x, placementWorldPosition.y,
            kDeleteUndoRadius, 1, kDecorUndoData);
        hoveredDecor->InvalidateView();
        unsigned int cell = ReadDecorCell(g_world->decorGrid, placementWorldPosition.x, placementWorldPosition.y);
        ClearDecorCell(g_world->decorGrid, placementWorldPosition.x, placementWorldPosition.y);
        const Point32& offset = g_decorPositionOffsets[cell >> kDecorOffsetShift];
        RebuildTerrainBlockingForObject(g_decorEntityResourceIds[cell & kDecorIdMask],
            placementWorldPosition.x + offset.x, placementWorldPosition.y + offset.y);
        RebuildVisibleDecor();
        previewDecor = nullptr;
        hoveredDecor = nullptr;
        UpdateDecorPreview(toolCursorPosition.x, toolCursorPosition.y);
    }
    UpdateDecorPreview(toolCursorPosition.x, toolCursorPosition.y);
    InvalidateToolOverlay(placementWorldPosition.x, placementWorldPosition.y);
    WriteOptionsToDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void CVXDecorToolWnd::RefreshTerrainAfterHeightChange()
{
    BrushToolWindow::RefreshTerrainAfterHeightChange();
    previewDecor = nullptr;
    hoveredDecor = nullptr;
    UpdateDecorPreview(toolCursorPosition.x, toolCursorPosition.y);
}

void CVXDecorToolWnd::DrawToolOverlay(void* target)
{
    if (!areaMode && !deleteMode)
    {
        return;
    }
    CDC* drawing = static_cast<CDC*>(target);
    Rect16 unusedBounds;
    drawing->GetBounds(&unusedBounds);
    const Rect32& terrainBounds = g_world->terrainView->worldBounds;
    int width = terrainBounds.right - terrainBounds.left + 1;
    int height = terrainBounds.bottom - terrainBounds.top + 1;
    int centerX = placementWorldPosition.x;
    int centerY = placementWorldPosition.y;
    int range = GetBrushRadius();
    int radius = range * kDecorTileSize + kDecorTileSize / 2;
    Point32 point = {centerX + radius, centerY};
    point.ClampToRect(&g_world->bounds);
    Point32 previous;
    ProjectWorldPosition(&previous, point.x, point.y);
    for (int segment = 1; segment <= kCircleSegments; ++segment)
    {
        double angle = segment * kCircleAngleStep;
        point.x = centerX + static_cast<int>(cos(angle) * radius);
        point.y = centerY + static_cast<int>(sin(angle) * radius);
        point.ClampToRect(&g_world->bounds);
        Point32 next;
        ProjectWorldPosition(&next, point.x, point.y);
        drawing->DrawLine(previous.x, previous.y, next.x, next.y, kOverlayColor, kOverlayLinePattern);
        previous = next;
    }
    for (int row = -range, y = centerY - range * kDecorTileSize; row <= range; ++row, y += kDecorTileSize)
    {
        for (int column = -range, x = centerX - range * kDecorTileSize;
            column <= range; ++column, x += kDecorTileSize)
        {
            if (g_decorBrushDistances[column * kBrushDistanceStride + row] > range ||
                x < 0 || x >= width || y < 0 || y >= height)
            {
                continue;
            }
            Point32 top = {x, y - kBrushMarkerHalfSize};
            top.ClampToRect(&g_world->bounds);
            Point32 screenTop;
            ProjectWorldPosition(&screenTop, top.x, top.y);
            Point32 bottom = {x, y + kBrushMarkerHalfSize};
            bottom.ClampToRect(&g_world->bounds);
            Point32 screenBottom;
            ProjectWorldPosition(&screenBottom, bottom.x, bottom.y);
            drawing->DrawLine(screenTop.x, screenTop.y, screenBottom.x, screenBottom.y,
                kOverlayColor, kOverlayLinePattern);
            Point32 left = {x - kBrushMarkerHalfSize, y};
            left.ClampToRect(&g_world->bounds);
            Point32 screenLeft;
            ProjectWorldPosition(&screenLeft, left.x, left.y);
            Point32 right = {x + kBrushMarkerHalfSize, y};
            right.ClampToRect(&g_world->bounds);
            Point32 screenRight = right;
            int elevation = g_world->SampleHeight(&screenRight);
            drawing->DrawLine(screenLeft.x, screenLeft.y, screenRight.x,
                ((screenRight.y * kProjectedYScale) >> kProjectionFractionBits) - elevation, kOverlayColor, kOverlayLinePattern);
        }
    }
}

void CVXDecorToolWnd::OnClick(int x, int y)
{
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    int radius = static_cast<int>((static_cast<unsigned int>(GetBrushRadius()) + kUndoPaddingTiles) * kDecorTileSize);
    g_undoSystem->RecordRegionAroundPoint(placementWorldPosition.x, placementWorldPosition.y,
        radius, 1, kDecorUndoData);
    if (deleteMode)
    {
        EraseDecor(placementWorldPosition.x, placementWorldPosition.y);
    }
    else
    {
        PaintDecor(placementWorldPosition.x, placementWorldPosition.y);
    }
    MarkEditorModified();
}

void CVXDecorToolWnd::ContinueToolAction(int x, int y)
{
    Point32 position;
    unsigned short offsetIndex = static_cast<unsigned short>(x);
    if (!areaMode && !deleteMode)
    {
        GetDecorPlacementCoordinates(x, y, &position, &offsetIndex);
    }
    else
    {
        Point32 transformed;
        UnprojectTerrainPoint(&transformed, x, y);
        int shiftedX = static_cast<int>(static_cast<unsigned int>(transformed.x) + kDecorTileSize / 2);
        int shiftedY = static_cast<int>(static_cast<unsigned int>(transformed.y) + kDecorTileSize / 2);
        position.x = SnapDecorTile(shiftedX);
        position.y = SnapDecorTile(shiftedY);
    }
    if (position.x == placementWorldPosition.x && position.y == placementWorldPosition.y)
    {
        return;
    }
    InvalidateToolOverlay(placementWorldPosition.x, placementWorldPosition.y);
    InvalidateToolOverlay(position.x, position.y);
    placementWorldPosition = position;
    decorOffsetIndex = offsetIndex;
    int radius = static_cast<int>((static_cast<unsigned int>(GetBrushRadius()) + kUndoPaddingTiles) * kDecorTileSize);
    g_undoSystem->RecordRegionAroundPoint(placementWorldPosition.x, placementWorldPosition.y,
        radius, 0, kDecorUndoData);
    if (deleteMode)
    {
        EraseDecor(placementWorldPosition.x, placementWorldPosition.y);
    }
    else
    {
        PaintDecor(placementWorldPosition.x, placementWorldPosition.y);
    }
}

void CVXDecorToolWnd::CycleSelection(int x, int y)
{
    if (deleteMode)
    {
        CVXToolWnd::RefreshSelectedToolInterface();
        return;
    }
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    if (areaMode != 0)
        return;

    previewDecor->InvalidateView();
    int index = 0;
    for (; index < decorationChoiceCount; ++index)
    {
        if (decorationChoices[index] == static_cast<unsigned int>(selectedDecorationId))
            break;
    }
    ++index;
    if (index == decorationChoiceCount)
        index = 0;
    selectedDecorationId = static_cast<unsigned short>(decorationChoices[index]);
    RebuildVisibleDecor();
    previewDecor = nullptr;
    UpdateDecorPreview(x, y);
}

void CVXDecorToolWnd::ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument)
{
    CycleSelection(static_cast<int>(firstArgument), static_cast<int>(secondArgument));
}

void CVXDecorToolWnd::InvalidateToolOverlay(int x, int y)
{
    const int radius = GetBrushRadius();
    if (areaMode == 0 && deleteMode == 0)
    {
        if (previewDecor)
            previewDecor->InvalidateView();
        return;
    }

    Point32 clamped = {x, y};
    clamped.ClampToRect(&g_world->bounds);
    Point32 position = clamped;
    const unsigned int height = g_world->SampleHeight(&position);
    const int projectedY = static_cast<int>(
        static_cast<unsigned int>(static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8) - height);
    const unsigned int horizontalExtent = static_cast<unsigned int>(radius) << 6;
    const unsigned int verticalExtent = static_cast<unsigned int>(radius) << 7;
    Rect32 bounds = {
        static_cast<int>(static_cast<unsigned int>(position.x) - horizontalExtent - 160u),
        static_cast<int>(static_cast<unsigned int>(projectedY) - verticalExtent - 192u),
        static_cast<int>(static_cast<unsigned int>(position.x) + horizontalExtent + 160u),
        static_cast<int>(static_cast<unsigned int>(projectedY) + verticalExtent + 192u)
    };
    g_mapView->InvalidateRectangle(&bounds);
}

int GetDecorPlacementCoordinates(int screenX, int screenY, Point32* tileOrigin, unsigned short* offsetIndex)
{
    Point32 position = {screenX, screenY};
    UnprojectTerrainPoint(&position, screenX, screenY);
    *tileOrigin = position;
    int localX = position.x % kDecorTileSize;
    int localY = position.y % kDecorTileSize;
    int originX = position.x - localX;
    int originY = position.y - localY;
    int cellX = localX / kDecorSubcellSize + ((localX & (kDecorSubcellSize - 1)) >= kDecorSubcellSize / 2);
    int cellY = localY / kDecorSubcellSize + ((localY & (kDecorSubcellSize - 1)) >= kDecorSubcellSize / 2);
    tileOrigin->x = originX;
    tileOrigin->y = originY;
    if (static_cast<short>(cellX) == kDecorSubcellsPerTile &&
        originX + kDecorTileSize < static_cast<int>(g_world->decorGrid.width))
    {
        tileOrigin->x = originX + kDecorTileSize;
        cellX = 0;
    }
    if (static_cast<short>(cellY) == kDecorSubcellsPerTile)
    {
        tileOrigin->y += kDecorTileSize;
        cellY = 0;
    }
    int index = cellY * kDecorSubcellsPerTile + cellX;
    *offsetIndex = static_cast<unsigned short>(index);
    return index;
}

void CVXDecorToolWnd::OnMouseMove(int x, int y)
{
    BrushToolWindow::OnMouseMove(x, y);
    Point32 tile;
    if (areaMode == 0 && deleteMode == 0)
    {
        unsigned short offsetIndex = static_cast<unsigned short>(x);
        GetDecorPlacementCoordinates(x, y, &tile, &offsetIndex);
        if (offsetIndex != decorOffsetIndex
            || tile.x != placementWorldPosition.x || tile.y != placementWorldPosition.y)
        {
            placementWorldPosition = tile;
            decorOffsetIndex = offsetIndex;
            previewDecor->InvalidateView();
            Point32 offset = g_decorPositionOffsets[decorOffsetIndex];
            Point32 adjusted;
            placementWorldPosition.Add(&adjusted, &offset);
            Point32 world = adjusted;
            world.ClampToRect(&g_world->bounds);
            Point32 previewPosition;
            ProjectWorldPosition(&previewPosition, world.x, world.y);
            previewDecor->SetAnimation(0, 0, &previewPosition);
            previewDecor->UpdateLayerSortPositions();
            previewDecor->InvalidateView();
            CVXVisibleDecorObj* replacement = FindDecorAtPlacementCell();
            CVXVisibleDecorObj* previous = hoveredDecor;
            if (replacement != previous)
            {
                if (previous)
                {
                    DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
                    while (IsNonzero(iterator))
                    {
                        VisibleSortNode* entry = ReadDecorEntryWord(iterator);
                        if (!entry->layerIndex && entry->owner)
                        {
                            CVXVisibleDecorObj* decor = static_cast<CVXVisibleDecorObj*>(
                                entry->owner->CastTo(g_cvxVisibleDecorObjClassName));
                            if (decor && decor == previous)
                            {
                                hoveredDecor->drawingArguments = TaggedArgumentList();
                                hoveredDecor->drawingArgumentFlags = 0;
                                hoveredDecor->InvalidateView();
                                break;
                            }
                        }
                        g_mapView->AdvanceObjectIterator(iterator);
                    }
                }
                hoveredDecor = replacement;
            }
        }
    }
    else
    {
        Point32 world;
        Point32 offset(DecorCellCenter, DecorCellCenter);
        UnprojectTerrainPoint(&world, x, y);
        Point32 adjusted;
        world.Add(&adjusted, &offset);
        tile.x = adjusted.x - adjusted.x % DecorCellSize;
        tile.y = adjusted.y - adjusted.y % DecorCellSize;
        if (tile.x != placementWorldPosition.x || tile.y != placementWorldPosition.y)
        {
            InvalidateToolOverlay(placementWorldPosition.x, placementWorldPosition.y);
            InvalidateToolOverlay(tile.x, tile.y);
            placementWorldPosition = tile;
        }
    }
    placementScreenX = toolCursorPosition.x;
    placementScreenY = toolCursorPosition.y;
}

void CVXDecorToolWnd::PaintDecor(int x, int y)
{
    const Rect32 dirtyBounds = areaMode ? ScatterDecorInBrush(*this, x, y) : PaintSelectedDecor(*this, x, y);
    RebuildVisibleDecor();
    if (!areaMode)
    {
        previewDecor = nullptr;
    }
    UpdateDecorPreview(toolCursorPosition.x, toolCursorPosition.y);
    RedrawPaintedDecorBounds(dirtyBounds);
}

bool UnitIdCollector::AppendUnitIdentifier(CVXMapObj* object)
{
    return unitIds.AppendUnitIdentifier(object);
}

void CVXDecorToolWnd::EraseDecor(int centerX, int centerY)
{
    TerrainView* terrain = g_world->terrainView;
    int width = terrain->worldBounds.right - terrain->worldBounds.left + 1;
    int height = terrain->worldBounds.bottom - terrain->worldBounds.top + 1;
    Rect32 dirty(0, 0, 0, 0);
    int radius = GetBrushRadius();
    for (int dy = -radius, y = centerY - radius * DecorCellSize;
        dy <= radius; ++dy, y += DecorCellSize)
    {
        if (y < 0)
        {
            continue;
        }
        if (y >= height)
        {
            break;
        }
        for (int dx = -radius, x = centerX - radius * DecorCellSize;
            dx <= radius; ++dx, x += DecorCellSize)
        {
            if (x < 0)
            {
                continue;
            }
            if (x >= width)
            {
                break;
            }
            if (g_decorBrushDistances[dx * BrushDistanceStride + dy] > radius)
            {
                continue;
            }
            unsigned int value = ReadDecorCell(x, y);
            WriteDecorCell(x, y, 0);
            unsigned int kind = value & DecorKindMask;
            if (!kind)
            {
                continue;
            }
            unsigned int offsetIndex = (value & DecorCodeMask) >> DecorOffsetShift;
            Point32 offset = g_decorPositionOffsets[offsetIndex];
            Point32 position(x, y);
            Point32 adjusted;
            position.Add(&adjusted, &offset);
            RebuildTerrainBlockingForObject(g_decorEntityResourceIds[kind], adjusted.x, adjusted.y);
            Rect32 bounds;
            GetProjectedGraphicBounds(value & DecorCodeMask, x, y, &bounds);
            if (bounds.right - bounds.left + 1 == 0)
            {
                dirty = bounds;
            }
            else if (bounds.left <= bounds.right && bounds.top <= bounds.bottom)
            {
                if (dirty.IsEmpty())
                {
                    dirty = bounds;
                }
                else
                {
                    ExpandDecorDirtyBounds(dirty, bounds);
                }
            }
        }
    }
    RebuildVisibleDecor();
    ExpandAndRedrawDecorBounds(dirty);
}

void CVXDecorToolWnd::UpdateDecorPreview(int screenX, int screenY)
{
    CollectDecorInBrush();
    UpdateDecorBrushHighlights();
    if (deleteMode)
    {
        return;
    }

    if (!areaMode)
    {
        if (!previewDecor)
        {
            GetDecorPlacementCoordinates(screenX, screenY, &placementWorldPosition, &decorOffsetIndex);
            previewDecor = new DecorationPlacementPreview(
                &placementWorldPosition, selectedDecorationId, &previewDecor);
            previewDecor->animationActive = 0;
            previewDecor->RestartAnimationScheduling();
            hoveredDecor = FindDecorAtPlacementCell();
        }
        else
        {
            previewDecor->InvalidateView();
        }

        Point32 offset = g_decorPositionOffsets[decorOffsetIndex];
        Point32 position;
        placementWorldPosition.Add(&position, &offset);
        position.ClampToRect(&g_world->bounds);
        Point32 projected;
        ProjectWorldPosition(&projected, position.x, position.y);
        previewDecor->SetAnimation(0, 0, &projected);
        previewDecor->UpdateLayerSortPositions();
        previewDecor->InvalidateView();
    }

    if (areaMode)
    {
        if (previewDecor)
        {
            previewDecor->InvalidateView();
            if (previewDecor)
            {
                delete previewDecor;
                previewDecor = nullptr;
            }
            RebuildVisibleDecor();
        }
        CVXVisibleDecorObj* wanted = hoveredDecor;
        if (wanted)
        {
            DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
            while (IsNonzero(iterator))
            {
                VisibleSortNode* entry = ReadDecorEntryWord(iterator);
                if (!entry->layerIndex && entry->owner)
                {
                    auto* decoration = static_cast<CVXVisibleDecorObj*>(
                        entry->owner->CastTo(g_cvxVisibleDecorObjClassName));
                    if (decoration && decoration == wanted)
                    {
                        ClearDecorDrawingArguments(hoveredDecor);
                        hoveredDecor->InvalidateView();
                        hoveredDecor = nullptr;
                        break;
                    }
                }
                g_mapView->AdvanceObjectIterator(iterator);
            }
        }
    }

    CollectDecorInBrush();
    UpdateDecorBrushHighlights();
    if (previewDecor)
    {
        ClearDecorDrawingArguments(previewDecor);
        previewDecor->drawingArguments.Append(kPreviewArgumentType, kHighlightArgument);
        previewDecor->InvalidateView();
        if (hoveredDecor)
        {
            ClearDecorDrawingArguments(hoveredDecor);
            hoveredDecor->drawingArguments.Append(kBrushArgumentType, kHighlightArgument);
            hoveredDecor->InvalidateView();
        }
    }
}

CVXVisibleDecorObj* CVXDecorToolWnd::FindDecorAtPlacementCell()
{
    DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
    while (IsNonzero(iterator))
    {
        VisibleSortNode* entry = ReadDecorEntryWord(iterator);
        if (!entry->layerIndex && entry->owner)
        {
            auto* decoration = static_cast<CVXVisibleDecorObj*>(
                entry->owner->CastTo(g_cvxVisibleDecorObjClassName));
            if (decoration &&
                (!decoration->decorObject || !decoration->decorObject->CastTo(g_decorObjectClassName)) &&
                decoration != previewDecor && IsDecorInsideMap(decoration))
            {
                Point32 cell = GetDecorCell(decoration);
                if (cell.x == placementWorldPosition.x && cell.y == placementWorldPosition.y)
                {
                    FreeDecorEntryStorage(iterator);
                    return decoration;
                }
            }
        }
        g_mapView->AdvanceObjectIterator(iterator);
    }
    FreeDecorEntryStorage(iterator);
    return nullptr;
}

bool IsWithinDecorBrush(int x1, int y1, int x2, int y2, int radius)
{
    int dx = static_cast<int>(static_cast<unsigned int>(SnapDecorTile(x1)) -
        static_cast<unsigned int>(SnapDecorTile(x2)));
    int dy = static_cast<int>(static_cast<unsigned int>(SnapDecorTile(y1)) -
        static_cast<unsigned int>(SnapDecorTile(y2)));
    if (dx < 0)
    {
        dx = static_cast<int>(0u - static_cast<unsigned int>(dx));
    }
    if (dy < 0)
    {
        dy = static_cast<int>(0u - static_cast<unsigned int>(dy));
    }
    dx /= kDecorTileSize;
    dy /= kDecorTileSize;
    if (dx > radius || dy > radius)
    {
        return false;
    }
    return g_decorBrushDistances[dx * kBrushDistanceStride + dy] <= radius;
}

void CVXDecorToolWnd::CollectDecorInBrush()
{
    previousBrushDecorations = brushDecorations;
    brushDecorations.clear();

    DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
    for (; IsNonzero(iterator); g_mapView->AdvanceObjectIterator(iterator))
    {
        VisibleSortNode* entry = ReadDecorEntryWord(iterator);
        if (entry->layerIndex != 0)
        {
            continue;
        }

        CVXVisibleDecorObj* visible = entry->owner
            ? static_cast<CVXVisibleDecorObj*>(static_cast<CObject*>(entry->owner)->CastTo(g_cvxVisibleDecorObjClassName))
            : nullptr;
        if (!visible)
        {
            continue;
        }

        void* decor = entry->owner ? static_cast<CObject*>(entry->owner)->CastTo(g_decorObjectClassName) : nullptr;
        if (decor || visible == previewDecor || visible->y < 0 ||
            visible->y >= static_cast<int>(g_world->decorGrid.height) || visible->x < 0 ||
            visible->x >= static_cast<int>(g_world->decorGrid.width))
        {
            continue;
        }

        Point32 position;
        UnprojectTerrainPoint(&position, visible->x, visible->y);
        position.x -= position.x % DecorationCellSize;
        position.y -= position.y % DecorationCellSize;

        int radius = GetBrushRadius();
        if (IsWithinDecorBrush(position.x, position.y, placementWorldPosition.x, placementWorldPosition.y, radius))
        {
            brushDecorations.insert(brushDecorations.end(), visible);
        }
    }
    FreeDecorEntryStorage(iterator);
}

void CVXDecorToolWnd::UpdateDecorBrushHighlights()
{
    for (CVXVisibleDecorObj* decoration : brushDecorations)
    {
        for (auto previous = previousBrushDecorations.begin(); previous != previousBrushDecorations.end(); ++previous)
        {
            if (*previous == decoration)
            {
                previousBrushDecorations.erase(previous);
                ClearDecorDrawingArguments(decoration);
                decoration->drawingArguments.Append(kBrushArgumentType, kHighlightArgument);
                decoration->InvalidateView();
                break;
            }
        }
    }

    for (CVXVisibleDecorObj* decoration : previousBrushDecorations)
    {
        DecorObjectIterator* iterator = g_mapView->BeginObjectIteration();
        while (IsNonzero(iterator))
        {
            VisibleSortNode* entry = ReadDecorEntryWord(iterator);
            if (entry && entry->owner == decoration)
            {
                ClearDecorDrawingArguments(decoration);
                decoration->InvalidateView();
                break;
            }
            g_mapView->AdvanceObjectIterator(iterator);
        }
        FreeDecorEntryStorage(iterator);
    }
}

void CVXDecorToolWnd::ReadOptionsFromDialog(CUIControl* dialog)
{
    auto* optionsDialog = static_cast<CUIDialog*>(static_cast<CWindow*>(dialog));
    if (!deleteMode)
    {
        auto* probability = static_cast<CUITextW*>(
            optionsDialog->FindChildOfClass(kProbabilityControlId, g_cUITextWClassName));
        if (probability)
        {
            char text[128];
            probability->CopyText(text, 127);
            placementProbability = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
            if (placementProbability < 0)
            {
                placementProbability = 0;
            }
            if (placementProbability > 100)
            {
                placementProbability = 100;
            }
        }
    }

    ImageStripSelector* areaControl = static_cast<ImageStripSelector*>(
        optionsDialog->FindChildOfClass(kAreaModeControlId, g_uiControlClassName));
    if (areaControl && areaControl->selectedIndex != areaMode)
    {
        InvalidateToolOverlay(toolCursorPosition.x, toolCursorPosition.y);
        areaMode = areaControl->selectedIndex;
    }
    WriteOptionsToDialog(dialog);
    UpdateDecorPreview(toolCursorPosition.x, toolCursorPosition.y);
}

void CVXDecorToolWnd::WriteOptionsToDialog(CUIControl* dialog)
{
    auto* optionsDialog = static_cast<CUIDialog*>(static_cast<CWindow*>(dialog));
    if (!deleteMode)
    {
        auto* probability = static_cast<CUITextW*>(
            optionsDialog->FindChildOfClass(kProbabilityControlId, g_cUITextWClassName));
        if (probability)
        {
            char text[128];
            sprintf(text, "%d", placementProbability);
            probability->SetText(reinterpret_cast<const unsigned char*>(text), 1);
        }
    }

    ImageStripSelector* areaControl = static_cast<ImageStripSelector*>(
        optionsDialog->FindChildOfClass(kAreaModeControlId, g_uiControlClassName));
    if (areaControl)
    {
        int selectedIndex = areaMode;
        if (selectedIndex < 0)
        {
            selectedIndex = 0;
        }
        else if (selectedIndex > areaControl->frameCount - 1)
        {
            selectedIndex = areaControl->frameCount - 1;
        }
        areaControl->selectedIndex = selectedIndex;
        areaControl->Invalidate(areaControl->bounds, 1);
    }
}

int CVXDecorToolWnd::GetBrushRadius()
{
    constexpr int largestAreaMode = 4;
    constexpr int largestBrushRadius = 5;
    return areaMode == largestAreaMode ? largestBrushRadius : areaMode;
}

int CVXDecorToolWnd::GetPlacementGridSize()
{
    return kDecorCellSize;
}

DecorationToolEntry* DecorationToolEntry::CreateAndRegisterChild(const char* label)
{
    DecorationToolEntry* entry = CreateGroup(label);
    g_editorToolsTree->InsertNode(entry, this, kAlternateChildPlacement);
    return entry;
}

void DecorationToolEntry::AddDecorationType(unsigned int decorationType)
{
    if (decorationTypeCount < kMaximumDecorationTypes)
    {
        decorationTypes[decorationTypeCount++] = decorationType;
    }
}

DecorationToolEntry* DecorationPaletteEntry::CreateGroup(const char* label)
{
    return new DecorationToolEntry(label, dialogIniPath);
}

DecorationToolEntry* DecorationToolEntry::CreateGroup(const char* label)
{
    auto* entry = new DecorationToolEntry(label, "EditorIni/DecorSettings.ini");
    RegisterEditorObject(entry);
    return entry;
}

void DecorationToolEntry::CreatePropertyDialog()
{
    if (decorationTypeCount <= 0)
    {
        return;
    }

    EditorTreeEntry::CreatePropertyDialog();
    SwitchEditorTool(propertyDialog, new CVXDecorToolWnd(decorationTypes, decorationTypeCount));

    CUITextW* probabilityControl = static_cast<CUITextW*>(
        propertyDialog->FindChildOfClass(DecorationProbabilityControlId, g_cUITextWClassName));
    if (probabilityControl)
    {
        char text[128];
        sprintf(text, "%d", g_decorationDialogSettings[DecorationProbabilitySetting]);
        probabilityControl->SetText(text, 1);
    }

    ImageStripSelector* modeControl = static_cast<ImageStripSelector*>(
        propertyDialog->FindChildOfClass(DecorationModeControlId, g_uiControlClassName));
    if (modeControl)
    {
        int selectedMode = g_decorationDialogSettings[DecorationModeSetting];
        if (selectedMode < 0)
        {
            selectedMode = 0;
        }
        else if (selectedMode > modeControl->frameCount - 1)
        {
            selectedMode = modeControl->frameCount - 1;
        }
        modeControl->selectedIndex = selectedMode;
        modeControl->Invalidate(modeControl->bounds, 1);
    }
}

void DecorationToolEntry::ClosePropertyDialog()
{
    if (decorationTypeCount <= 0)
    {
        return;
    }

    CUITextW* probabilityControl = static_cast<CUITextW*>(
        propertyDialog->FindChildOfClass(DecorationProbabilityControlId, g_cUITextWClassName));
    if (probabilityControl)
    {
        char text[128];
        probabilityControl->CopyText(text, 127);
        g_decorationDialogSettings[DecorationProbabilitySetting] =
            ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
    }

    ImageStripSelector* modeControl = static_cast<ImageStripSelector*>(
        propertyDialog->FindChildOfClass(DecorationModeControlId, g_uiControlClassName));
    if (modeControl)
    {
        g_decorationDialogSettings[DecorationModeSetting] = modeControl->selectedIndex;
        if (g_decorationDialogSettings[DecorationModeSetting] == SkippedDecorationMode)
        {
            g_decorationDialogSettings[DecorationModeSetting] = ReplacementDecorationMode;
        }
    }

    EditorTreeEntry::ClosePropertyDialog();
}
