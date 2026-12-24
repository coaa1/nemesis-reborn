#include "editor/TerrainPaintTool.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "editor/DecorationTool.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/ToolWindow.h"
#include "game/RandomMapPopulation.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "resource/Browseable.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/ImageStripSelector.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/GridStorage.h"
#include "world/MapResourceData.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/PointVisibility.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainEditing.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"

#include "stl/algorithm.h"
#include "stl/deque.h"

namespace
{
const int kTerrainCellSize = 64;
const int kTerrainCellShift = 6;
const int kTerrainWordShift = 8;
const int kTerrainEditCellCount = 1024 * 1024;
const int kInitialAreaMode = 2;
const int kWaterBrushTerrainIndex = 13;
const unsigned int kSnapshotAllLayers = 15;

enum TerrainType
{
    SelectedTerrain = 0,
    GrassTerrain = 1,
    GroundTerrain = 2,
    SandTerrain = 3,
    WaterTerrain = 4,
    RocksTerrain = 5,
    RoadsTerrain = 6
};

enum TerrainEditMask
{
    CurrentStrokeCell = 1,
    PreviousStrokeCell = 2
};

int SnapTerrainCoordinate(int coordinate)
{
    int shifted = static_cast<int>(static_cast<unsigned int>(coordinate) + kTerrainCellSize / 2);
    return shifted - shifted % kTerrainCellSize;
}

int TerrainCaptureRadius(int brushRadius)
{
    return static_cast<int>((static_cast<unsigned int>(brushRadius) + 2u) << kTerrainCellShift);
}

TerrainPaintingEntry* GetTerrainEntry(CBrowseable* node)
{
    return node ? static_cast<TerrainPaintingEntry*>(node->CastTo(kTreeBrowseableClassName)) : nullptr;
}

unsigned int SampleTerrainIndex(int x, int y)
{
    const PackedGrid64x8& grid = g_world->terrainView->terrainGrid;
    unsigned int column = static_cast<unsigned int>(x);
    unsigned int row = static_cast<unsigned int>(y);
    unsigned int packed = grid.data[(row >> kTerrainCellShift) * grid.rowStrideWords
        + (column >> kTerrainWordShift)];
    return (packed >> (((column >> kTerrainCellShift) & 3u) * 8)) & 0xffu;
}

// The editor's tree seen from its browser interface: the tree control follows the browser part.
class ExplorerTreeControl : public CBrowser, public CUITree
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

BrowseableTreeLinks* GetTreeLinks(TerrainPaintingEntry* entry)
{
    return entry ? &entry->treeLinks : nullptr;
}

bool ContainsTerrain(const TerrainPaintingEntry& entry, int terrainIndex)
{
    for (int index = 0; index < entry.terrainTypeCount; ++index)
    {
        if (entry.terrainTypes[index] == terrainIndex)
            return true;
    }
    return false;
}

// The open property dialog stays on screen and moves along with the selection.
void SelectEntryKeepingDialog(TerrainPaintingEntry* entry)
{
    EditorTreeEntry* current = static_cast<EditorTreeEntry*>(g_editorToolsTree->GetCurrentNode());
    if (entry == current)
        return;

    BrowseableTreeLinks* links = GetTreeLinks(entry);
    entry->propertyDialog = current->propertyDialog;
    current->propertyDialog = nullptr;
    g_editorToolsTree->SelectNodeSilently(links);
}

void ClipTerrainRectangle(Rect32& rectangle, const Rect32& bounds)
{
    rectangle.left = stl::max(rectangle.left, bounds.left);
    rectangle.top = stl::max(rectangle.top, bounds.top);
    rectangle.right = stl::min(rectangle.right, bounds.right);
    rectangle.bottom = stl::min(rectangle.bottom, bounds.bottom);
}

void IncludeSnapshotBounds(Rect32& bounds, const TerrainRegionSnapshot& snapshot)
{
    const Rect32 incoming(snapshot.left, snapshot.top, snapshot.right, snapshot.bottom);
    if (static_cast<unsigned int>(bounds.right) - static_cast<unsigned int>(bounds.left) == ~0u)
    {
        bounds = incoming;
        return;
    }
    if (incoming.left > incoming.right || incoming.top > incoming.bottom)
        return;
    if (bounds.left > bounds.right || bounds.top > bounds.bottom)
    {
        bounds = incoming;
        return;
    }
    bounds.left = stl::min(bounds.left, incoming.left);
    bounds.top = stl::min(bounds.top, incoming.top);
    bounds.right = stl::max(bounds.right, incoming.right);
    bounds.bottom = stl::max(bounds.bottom, incoming.bottom);
}

enum TerrainPaintConstants
{
    TerrainCellSize = 64,
    TerrainCellCenter = 32,
    TerrainRepairRadius = 4,
    TerrainRepairMargin = 128,
    TerrainBrushDistanceStride = 21,
    TerrainProjectionMargin = 255,
    TerrainType12 = 12,
    TerrainType13 = 13,
    TerrainHeightClearingCategory = 4
};

PackedGridCellReference TerrainCellLocation(PackedGrid64x8& grid, int x, int y)
{
    PackedGridCellReference cell;
    cell.word = &grid.data[(static_cast<unsigned int>(y) >> 6) * grid.rowStrideWords
        + (static_cast<unsigned int>(x) >> 8)];
    cell.bitOffset = ((static_cast<unsigned int>(x) >> 6) & 3) * 8;
    return cell;
}

unsigned int ReadTerrainCell(PackedGrid64x8& grid, int x, int y)
{
    const PackedGridCellReference cell = TerrainCellLocation(grid, x, y);
    return (*cell.word >> cell.bitOffset) & 255u;
}

void WriteTerrainCell(const PackedGridCellReference& cell, unsigned int value)
{
    *cell.word = (*cell.word & ~(255u << cell.bitOffset)) | (value << cell.bitOffset);
}

void WriteTerrainCell(PackedGrid64x8& grid, int x, int y, unsigned int value)
{
    WriteTerrainCell(TerrainCellLocation(grid, x, y), value);
}

Rect32 ProjectTerrainBounds(const Rect32& bounds, int topMargin)
{
    Point32 projected;
    const int topLeftY = ProjectWorldPosition(&projected, bounds.left, bounds.top)->y;
    const int topRightY = ProjectWorldPosition(&projected, bounds.right, bounds.top)->y;
    const int bottomLeftY = ProjectWorldPosition(&projected, bounds.left, bounds.bottom)->y;
    const int bottomRightY = ProjectWorldPosition(&projected, bounds.right, bounds.bottom)->y;
    return Rect32(bounds.left, stl::min(topLeftY, topRightY) - topMargin,
        bounds.right, stl::max(bottomLeftY, bottomRightY));
}

void ExpandTerrainRepairBounds(Rect32& bounds, int x, int y)
{
    if (bounds.IsEmpty())
    {
        bounds = Rect32(x, y, x, y);
    }
    else
    {
        bounds.left = stl::min(bounds.left, x);
        bounds.top = stl::min(bounds.top, y);
        bounds.right = stl::max(bounds.right, x);
        bounds.bottom = stl::max(bounds.bottom, y);
    }
    bounds.left -= TerrainRepairMargin;
    bounds.top -= TerrainRepairMargin;
    bounds.right += TerrainRepairMargin;
    bounds.bottom += TerrainRepairMargin;
}

const unsigned int kAreaModeControlId = 0x10;

enum TerrainSnapshotLayer
{
    SnapshotTerrain = 1u,
    SnapshotHeight = 2u,
    SnapshotDecor = 4u,
    SnapshotCoverage = 8u
};

const unsigned int HeightCellSize = 32;
const unsigned int DecorCellSize = 64;
const unsigned int CoverageCellSize = 16;
const unsigned int BitsPerGridWord = 32;
const unsigned int ByteCellBits = 8;
const unsigned int DecorCellBits = 16;
const unsigned int CoverageCellBits = 1;
const int SkippedBrushRadius = 4;

unsigned int SnapshotCellCount(int left, int top, int right, int bottom, int cellSize)
{
    const int width = static_cast<int>(static_cast<unsigned int>(right) - left + 1u);
    const int height = static_cast<int>(static_cast<unsigned int>(bottom) - top + 1u);
    return static_cast<unsigned int>(height / cellSize + 1) *
        static_cast<unsigned int>(width / cellSize + 1);
}

template<class Value>
static void CaptureSnapshotGrid(Value* destination, const unsigned int* words, unsigned int rowStride,
    int left, int top, int right, int bottom, unsigned int cellSize, unsigned int bitsPerCell)
{
    const unsigned int cellsPerWord = BitsPerGridWord / bitsPerCell;
    const unsigned int cellMask = (1u << bitsPerCell) - 1u;
    unsigned int index = 0;
    for (unsigned int y = top; static_cast<int>(y) <= bottom; y += cellSize)
    {
        for (unsigned int x = left; static_cast<int>(x) <= right; x += cellSize)
        {
            const unsigned int column = x / cellSize;
            const unsigned int word = words[rowStride * (y / cellSize) + column / cellsPerWord];
            const unsigned int shift = (column % cellsPerWord) * bitsPerCell;
            destination[index++] = static_cast<Value>((word >> shift) & cellMask);
        }
    }
}

template<class Value>
static void RestoreSnapshotGrid(const Value* source, unsigned int* words, unsigned int rowStride,
    int left, int top, int right, int bottom, unsigned int cellSize, unsigned int bitsPerCell)
{
    const unsigned int cellsPerWord = BitsPerGridWord / bitsPerCell;
    const unsigned int cellMask = (1u << bitsPerCell) - 1u;
    unsigned int index = 0;
    for (unsigned int y = top; static_cast<int>(y) <= bottom; y += cellSize)
    {
        for (unsigned int x = left; static_cast<int>(x) <= right; x += cellSize)
        {
            const unsigned int column = x / cellSize;
            unsigned int& word = words[rowStride * (y / cellSize) + column / cellsPerWord];
            const unsigned int shift = (column % cellsPerWord) * bitsPerCell;
            const unsigned int value = source[index++];
            word = (word & ~(cellMask << shift)) | (value << shift);
        }
    }
}

const unsigned int kUnassignedSnapshotGroup = ~0u;

void RemoveFirstSnapshot(stl::deque<TerrainRegionSnapshot*>& snapshots)
{
    if (snapshots.end() - snapshots.begin() > 1)
        snapshots.pop_front();
    else
        snapshots.pop_back();
}
}

TerrainPaintTool::TerrainPaintTool(int* terrainIndices, int count)
    : BrushToolWindow()
{
    CopyMemory(terrainChoices, terrainIndices, static_cast<unsigned int>(count) * sizeof(*terrainIndices));
    if (count == 1)
    {
        selectedTerrainType = SelectedTerrain;
        selectedTerrainIndex = *terrainIndices;
    }
    else
    {
        selectedTerrainType = g_game->terrainLayers[*terrainIndices].terrainType;
        if (selectedTerrainType == WaterTerrain)
        {
            selectedTerrainType = SelectedTerrain;
            selectedTerrainIndex = kWaterBrushTerrainIndex;
        }
    }

    terrainChoiceCount = count;
    areaMode = kInitialAreaMode;
    brushRadius = 1;
    BeginTerrainHeightEdit(&terrainEditValues, &terrainEditMask);
}

int TerrainPaintTool::GetPlacementGridSize()
{
    return kTerrainCellSize;
}

void TerrainPaintTool::SelectTerrainInBrowser()
{
    TerrainPaintingEntry* branch = GetTerrainEntry(g_terrainBrowserRoot->GetFirstChildBrowseable());
    while (branch && !ContainsTerrain(*branch, selectedTerrainIndex))
        branch = GetTerrainEntry(branch->GetNextSiblingBrowseable());
    static_cast<ExplorerTreeControl*>(g_editorToolsTree)->ExpandNode(GetTreeLinks(branch), 1, 1);

    TerrainPaintingEntry* entry = GetTerrainEntry(branch->GetFirstChildBrowseable());
    while (entry && entry->terrainTypes[0] != selectedTerrainIndex)
        entry = GetTerrainEntry(entry->GetNextSiblingBrowseable());
    SelectEntryKeepingDialog(entry);
}

void TerrainPaintTool::SelectTerrainType()
{
    stl::fill(terrainChoices, terrainChoices + ARRAYSIZE(terrainChoices), 0);
    terrainChoiceCount = 0;
    for (int index = 0; index < static_cast<int>(g_game->terrainLayerCount); ++index)
    {
        if (g_game->terrainLayers[index].terrainType == selectedTerrainType)
            terrainChoices[terrainChoiceCount++] = index;
    }

    TerrainPaintingEntry* branch = GetTerrainEntry(g_terrainBrowserRoot->GetFirstChildBrowseable());
    while (branch && g_game->terrainLayers[branch->terrainTypes[0]].terrainType != selectedTerrainType)
        branch = GetTerrainEntry(branch->GetNextSiblingBrowseable());

    BrowseableTreeLinks* branchLinks = GetTreeLinks(branch);
    SelectEntryKeepingDialog(branch);
    static_cast<ExplorerTreeControl*>(g_editorToolsTree)->CollapseNode(branchLinks, 1, 1);
}

void TerrainPaintTool::UpdateStatus()
{
    char text[1000];
    BrushToolWindow::UpdateStatus();
    CVXBasicGame* game = g_game;
    if (selectedTerrainType == SelectedTerrain)
    {
        TranslateFormat(g_gameLocalization, text, "Terrain [ %s1 ]",
            game->terrainLayers[selectedTerrainIndex].display.c_str());
    }
    else
    {
        const char* terrainName = nullptr;
        switch (selectedTerrainType)
        {
        case GrassTerrain: terrainName = "Grass"; break;
        case GroundTerrain: terrainName = "Ground"; break;
        case SandTerrain: terrainName = "Sand"; break;
        case WaterTerrain: terrainName = "Water"; break;
        case RocksTerrain: terrainName = "Rocks"; break;
        case RoadsTerrain: terrainName = "Roads"; break;
        }
        if (terrainName)
            TranslateFormat(g_gameLocalization, text, "Terrain type [ %s1 ]", terrainName);
    }
    game->placementStatusText->SetText(text);
}

void TerrainPaintTool::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (leftButtonDown || rightButtonDown)
    {
        return;
    }

    ReadOptionsFromDialog(g_toolOptionsDialog);
    BrushToolWindow::HandleKeyEvent(message, key, keyData);
    WriteOptionsToDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void TerrainPaintTool::OnClick(int x, int y)
{
    Point32 projectedPosition;
    Point32* position = UnprojectTerrainPoint(&projectedPosition, x, y);
    lastPaintX = position->x;
    lastPaintY = position->y;
    lastPaintX = SnapTerrainCoordinate(lastPaintX);
    lastPaintY = SnapTerrainCoordinate(lastPaintY);
    g_undoSystem->RecordRegionAroundPoint(lastPaintX, lastPaintY, TerrainCaptureRadius(GetBrushRadius()),
        1, kSnapshotAllLayers);
    PaintTerrain(lastPaintX, lastPaintY);
    MarkEditorModified();
}

void TerrainPaintTool::ContinueToolAction(int x, int y)
{
    Point32 position = {x, y};
    UnprojectTerrainPoint(&position, x, y);
    unsigned int dx = static_cast<unsigned int>(lastPaintX) - static_cast<unsigned int>(position.x);
    unsigned int dy = static_cast<unsigned int>(lastPaintY) - static_cast<unsigned int>(position.y);
    if (IntegerSquareRoot(dx * dx + dy * dy) <= kTerrainCellSize / 2)
        return;

    g_undoSystem->RecordRegionAroundPoint(position.x, position.y, TerrainCaptureRadius(GetBrushRadius()),
        0, kSnapshotAllLayers);
    for (int index = 0; index < kTerrainEditCellCount; ++index)
    {
        if (terrainEditMask[index] == CurrentStrokeCell)
            terrainEditMask[index] = PreviousStrokeCell;
    }
    PaintTerrain(position.x, position.y);
    lastPaintX = SnapTerrainCoordinate(position.x);
    lastPaintY = SnapTerrainCoordinate(position.y);
    InvalidateBrushBounds();
}

void TerrainPaintTool::FinishToolAction(int x, int y)
{
    if (selectedTerrainType == SelectedTerrain
        && g_game->terrainLayers[selectedTerrainIndex].terrainType == WaterTerrain)
    {
        stl::fill(terrainEditMask, terrainEditMask + kTerrainEditCellCount, 0);
    }
}

void TerrainPaintTool::CycleSelection(int x, int y)
{
    Point32 position = {x, y};
    UnprojectTerrainPoint(&position, x, y);
    selectedTerrainIndex = SampleTerrainIndex(position.x, position.y);
    SelectTerrainInBrowser();
}

void TerrainPaintTool::ContinueToolValueAdjustment(int x, int y)
{
    Point32 position = {x, y};
    UnprojectTerrainPoint(&position, x, y);
    unsigned int dx = static_cast<unsigned int>(lastPaintX) - static_cast<unsigned int>(position.x);
    unsigned int dy = static_cast<unsigned int>(lastPaintY) - static_cast<unsigned int>(position.y);
    if (IntegerSquareRoot(dx * dx + dy * dy) <= kTerrainCellSize)
        return;

    lastPaintX = position.x;
    lastPaintY = position.y;
    selectedTerrainIndex = SampleTerrainIndex(position.x, position.y);
    if (selectedTerrainType == SelectedTerrain)
    {
        SelectTerrainInBrowser();
    }
    else
    {
        selectedTerrainType = g_game->terrainLayers[selectedTerrainIndex].terrainType;
        SelectTerrainType();
    }
    UpdateStatus();
    InvalidateBrushBounds();
}

void TerrainPaintTool::FinishToolValueAdjustment(int x, int y)
{
    if (selectedTerrainType != SelectedTerrain)
        SelectTerrainType();
}

void TerrainPaintTool::PaintTerrain(int x, int y)
{
    const TerrainView* terrainView = g_world->terrainView;
    const int width = terrainView->worldBounds.right - terrainView->worldBounds.left + 1;
    const int height = terrainView->worldBounds.bottom - terrainView->worldBounds.top + 1;
    x += TerrainCellCenter;
    y += TerrainCellCenter;
    const int radius = GetBrushRadius();
    const int diameter = radius * TerrainRepairMargin;
    Rect32 dirty(0, 0, diameter + TerrainProjectionMargin, diameter + TerrainProjectionMargin);
    Point32 center;
    dirty.GetCenter(&center);
    dirty.left += x - center.x;
    dirty.right += x - center.x;
    dirty.top += y - center.y;
    dirty.bottom += y - center.y;

    if (selectedTerrainIndex != TerrainType13 && selectedTerrainIndex != TerrainType12)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            const int tileX = x + dx * TerrainCellSize;
            if (tileX < 0)
                continue;
            if (tileX >= width)
                break;
            for (int dy = -radius; dy <= radius; ++dy)
            {
                const int tileY = y + dy * TerrainCellSize;
                if (tileY < 0)
                    continue;
                if (tileY >= height)
                    break;
                if (g_decorBrushDistances[dx * TerrainBrushDistanceStride + dy] > radius)
                    continue;
                if (!selectedTerrainType)
                {
                    WriteTerrainCell(g_world->terrainView->terrainGrid, tileX, tileY, selectedTerrainIndex);
                }
                else
                {
                    const PackedGridCellReference cell =
                        TerrainCellLocation(g_world->terrainView->terrainGrid, tileX, tileY);
                    const int choice = g_game->randomGenerators[1].NextInt(0, terrainChoiceCount - 1);
                    WriteTerrainCell(cell, terrainChoices[choice]);
                }
                for (int dxNeighbor = -TerrainRepairRadius; dxNeighbor <= TerrainRepairRadius; ++dxNeighbor)
                {
                    const int neighborX = tileX + dxNeighbor * TerrainCellSize;
                    if (neighborX < 0)
                        continue;
                    if (neighborX >= width)
                        break;
                    for (int dyNeighbor = -TerrainRepairRadius; dyNeighbor <= TerrainRepairRadius; ++dyNeighbor)
                    {
                        const int neighborY = tileY + dyNeighbor * TerrainCellSize;
                        if (neighborY < 0)
                            continue;
                        if (neighborY >= height)
                            break;
                        if (ReadTerrainCell(g_world->terrainView->terrainGrid, neighborX, neighborY) == TerrainType13
                            && !IsSurroundedByTerrainTypes12Or13(neighborX, neighborY))
                        {
                            WriteTerrainCell(g_world->terrainView->terrainGrid, neighborX, neighborY, TerrainType12);
                            ExpandTerrainRepairBounds(dirty, neighborX, neighborY);
                        }
                    }
                }
            }
        }
    }
    else
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            const int tileX = x + dx * TerrainCellSize;
            if (tileX < 0)
                continue;
            if (tileX >= width)
                break;
            for (int dy = -radius; dy <= radius; ++dy)
            {
                const int tileY = y + dy * TerrainCellSize;
                if (tileY < 0)
                    continue;
                if (tileY >= height)
                    break;
                if (g_decorBrushDistances[dx * TerrainBrushDistanceStride + dy] > radius)
                    continue;
                if (selectedTerrainIndex != TerrainType13
                    || ReadTerrainCell(g_world->terrainView->terrainGrid, tileX, tileY) != TerrainType13)
                {
                    WriteTerrainCell(g_world->terrainView->terrainGrid, tileX, tileY, TerrainType12);
                }
            }
        }
        const bool overrideSurroundingTest = g_keyboardInput->IsKeyDown(VK_SHIFT) != 0;
        if (selectedTerrainIndex == TerrainType13)
        {
            for (int dx = -radius; dx <= radius; ++dx)
            {
                const int tileX = x + dx * TerrainCellSize;
                if (tileX < 0)
                    continue;
                if (tileX >= width)
                    break;
                for (int dy = -radius; dy <= radius; ++dy)
                {
                    const int tileY = y + dy * TerrainCellSize;
                    if (tileY < 0)
                        continue;
                    if (tileY >= height)
                        break;
                    if (g_decorBrushDistances[dx * TerrainBrushDistanceStride + dy] > radius)
                        continue;
                    if (ReadTerrainCell(g_world->terrainView->terrainGrid, tileX, tileY) != TerrainType13
                        && (IsSurroundedByTerrainTypes12Or13(tileX, tileY) || overrideSurroundingTest))
                    {
                        WriteTerrainCell(g_world->terrainView->terrainGrid, tileX, tileY, TerrainType13);
                    }
                }
            }
        }
    }

    ClipTerrainRectangle(dirty, g_world->bounds);
    Rect32 affected = dirty;
    Rect32 redraw = ProjectTerrainBounds(affected, TerrainProjectionMargin);
    if (!selectedTerrainType
        && g_game->terrainLayers[selectedTerrainIndex].terrainType == TerrainHeightClearingCategory)
    {
        const int side = diameter + TerrainRepairMargin - 1;
        Rect32 inner(0, 0, side, side);
        inner.Offset(x - side / 2, y - side / 2);
        ClipTerrainRectangle(inner, g_world->bounds);
        SetTerrainHeightInRect(inner.left, inner.top, inner.right, inner.bottom, 0, &affected);
        ClearTerrainDecorInRect(inner.left, inner.top, inner.right, inner.bottom);
        RebuildVisibleDecor();
        ClipTerrainRectangle(affected, g_world->bounds);
        const Rect32 extra = ProjectTerrainBounds(affected, 0);
        redraw.UnionWith(&extra);
    }

    if (!g_keyboardInput->IsKeyDown(VK_SHIFT))
        PlaceNearbySettlementTemplates(&dirty, g_game->terrainSettlementLibrary);
    RebuildTerrainBlockingInRect(dirty.left, dirty.top, dirty.right, dirty.bottom);
    RemoveTerrainIncompatibleObjectsInRect(dirty.left, dirty.top, dirty.right, dirty.bottom, &redraw);
    ClipTerrainRectangle(redraw, g_mapView->projectedMapBounds);
    g_world->terrainView->RedrawArea(redraw);
    g_mapView->InvalidateRectangle(&redraw);
}

void TerrainPaintTool::ReadOptionsFromDialog(CUIControl* dialog)
{
    CUIDialog& options = static_cast<CUIDialog&>(static_cast<CWindow&>(*dialog));
    ImageStripSelector* control = static_cast<ImageStripSelector*>(
        options.FindChildOfClass(kAreaModeControlId, g_uiControlClassName));
    if (control)
        areaMode = control->selectedIndex;
    WriteOptionsToDialog(dialog);
}

void TerrainPaintTool::WriteOptionsToDialog(CUIControl* dialog)
{
    CUIDialog& options = static_cast<CUIDialog&>(static_cast<CWindow&>(*dialog));
    ImageStripSelector* control = static_cast<ImageStripSelector*>(
        options.FindChildOfClass(kAreaModeControlId, g_uiControlClassName));
    if (!control)
        return;

    int selection = areaMode;
    if (selection < 0)
        selection = 0;
    else
    {
        const int lastIndex = static_cast<int>(static_cast<unsigned int>(control->frameCount) - 1u);
        if (selection > lastIndex)
            selection = lastIndex;
    }
    control->selectedIndex = selection;
    control->Invalidate(control->bounds, 1);
}

int TerrainPaintTool::GetBrushRadius()
{
    return static_cast<int>(static_cast<unsigned int>(areaMode) + (areaMode >= SkippedBrushRadius));
}

TerrainRegionSnapshot::TerrainRegionSnapshot(
    int requestedLeft, int requestedTop, int requestedRight, int requestedBottom,
    unsigned int value, unsigned int flags)
    : left(stl::max(requestedLeft, 0)),
      top(stl::max(requestedTop, 0)),
      right(stl::min(requestedRight, g_world->terrainView->worldBounds.right)),
      bottom(stl::min(requestedBottom, g_world->terrainView->worldBounds.bottom)),
      layerFlags(flags),
      groupSequence(value),
      grid64ByteData(nullptr),
      grid32ByteData(nullptr),
      grid64WordData(nullptr),
      grid16BitData(nullptr)
{
    if (layerFlags & SnapshotTerrain)
    {
        grid64ByteData = new unsigned char[SnapshotCellCount(left, top, right, bottom, TerrainCellSize)];
        const PackedGrid64x8& grid = g_world->terrainView->terrainGrid;
        CaptureSnapshotGrid(grid64ByteData, grid.data, grid.rowStrideWords,
            left, top, right, bottom, TerrainCellSize, ByteCellBits);
    }
    if (layerFlags & SnapshotHeight)
    {
        grid32ByteData = new unsigned char[SnapshotCellCount(left, top, right, bottom, HeightCellSize)];
        const PackedGrid32x8& grid = g_world->terrainView->heightGrid;
        CaptureSnapshotGrid(grid32ByteData, grid.data, grid.rowStrideWords,
            left, top, right, bottom, HeightCellSize, ByteCellBits);
    }
    if (layerFlags & SnapshotDecor)
    {
        const unsigned int byteCount =
            SnapshotCellCount(left, top, right, bottom, DecorCellSize) * sizeof(unsigned short);
        grid64WordData = new unsigned short[byteCount / sizeof(unsigned short)];
        const PackedGrid64x16& grid = g_world->decorGrid;
        CaptureSnapshotGrid(grid64WordData, grid.cells, grid.rowStride,
            left, top, right, bottom, DecorCellSize, DecorCellBits);
    }
    if (layerFlags & SnapshotCoverage)
    {
        grid16BitData = new unsigned char[SnapshotCellCount(left, top, right, bottom, CoverageCellSize)];
        const SpatialBitGrid& grid = g_world->coverageGrid;
        CaptureSnapshotGrid(grid16BitData, grid.words, grid.wordsPerRow,
            left, top, right, bottom, CoverageCellSize, CoverageCellBits);
    }
}

int TerrainRegionSnapshot::GetDataSize()
{
    unsigned int total = 0;
    if (layerFlags & SnapshotTerrain)
    {
        total += SnapshotCellCount(left, top, right, bottom, TerrainCellSize);
    }
    if (layerFlags & SnapshotHeight)
    {
        total += SnapshotCellCount(left, top, right, bottom, HeightCellSize);
    }
    if (layerFlags & SnapshotDecor)
    {
        total += SnapshotCellCount(left, top, right, bottom, DecorCellSize) * sizeof(unsigned short);
    }
    if (layerFlags & SnapshotCoverage)
    {
        total += SnapshotCellCount(left, top, right, bottom, CoverageCellSize);
    }
    return static_cast<int>(total);
}

void TerrainRegionSnapshot::Restore()
{
    if ((layerFlags & SnapshotTerrain) && top <= bottom && left <= right)
    {
        PackedGrid64x8& grid = g_world->terrainView->terrainGrid;
        RestoreSnapshotGrid(grid64ByteData, grid.data, grid.rowStrideWords,
            left, top, right, bottom, TerrainCellSize, ByteCellBits);
    }
    if ((layerFlags & SnapshotHeight) && top <= bottom && left <= right)
    {
        PackedGrid32x8& grid = g_world->terrainView->heightGrid;
        RestoreSnapshotGrid(grid32ByteData, grid.data, grid.rowStrideWords,
            left, top, right, bottom, HeightCellSize, ByteCellBits);
    }
    if ((layerFlags & SnapshotDecor) && top <= bottom && left <= right)
    {
        PackedGrid64x16& grid = g_world->decorGrid;
        RestoreSnapshotGrid(grid64WordData, grid.cells, grid.rowStride,
            left, top, right, bottom, DecorCellSize, DecorCellBits);
    }
    if (layerFlags & SnapshotHeight)
    {
        TerrainView* terrain = g_world->terrainView;
        UpdateTerrainShadingInRect(&terrain->heightGrid, &terrain->lightingGrid, left, top, right, bottom);
    }
    if ((layerFlags & SnapshotTerrain) && !(layerFlags & SnapshotCoverage))
    {
        UpdateTerrainBlocking(left, top, right, bottom);
    }
    if ((layerFlags & SnapshotCoverage) && top <= bottom && left <= right)
    {
        SpatialBitGrid& grid = g_world->coverageGrid;
        RestoreSnapshotGrid(grid16BitData, grid.words, grid.wordsPerRow,
            left, top, right, bottom, CoverageCellSize, CoverageCellBits);
    }
}

TerrainRegionSnapshot::~TerrainRegionSnapshot()
{
    if ((layerFlags & SnapshotTerrain) && grid64ByteData)
    {
        delete[] grid64ByteData;
        grid64ByteData = nullptr;
    }
    if ((layerFlags & SnapshotHeight) && grid32ByteData)
    {
        delete[] grid32ByteData;
        grid32ByteData = nullptr;
    }
    if ((layerFlags & SnapshotDecor) && grid64WordData)
    {
        delete[] grid64WordData;
        grid64WordData = nullptr;
    }
    if ((layerFlags & SnapshotCoverage) && grid16BitData)
    {
        delete[] grid16BitData;
        grid16BitData = nullptr;
    }
}

TerrainEditHistory::TerrainEditHistory(unsigned int retainedParameter)
    : snapshotDataSize(0), snapshotDataSizeLimit(retainedParameter), undoPosition(0),
      snapshotCount(0), affectedBounds(0, 0, 0, 0)
{
}

TerrainEditHistory::~TerrainEditHistory()
{
    DiscardRedoHistory(snapshotCount);
}

void TerrainEditHistory::RecordRegion(
    int left, int top, int right, int bottom, int startNewGroup, unsigned int layerFlags)
{
    DiscardRedoHistory(undoPosition);
    unsigned int sequence = snapshotCount ? snapshots[0]->groupSequence : 0;
    if (startNewGroup)
        ++sequence;
    TerrainRegionSnapshot* snapshot = new TerrainRegionSnapshot(left, top, right, bottom, sequence, layerFlags);
    snapshotDataSize += snapshot->GetDataSize();
    while (snapshotDataSize > snapshotDataSizeLimit && !snapshots.empty())
    {
        TerrainRegionSnapshot* oldest = snapshots[--snapshotCount];
        snapshotDataSize -= oldest->GetDataSize();
        delete oldest;
        snapshots.pop_back();
    }
    snapshots.push_front(snapshot);
    ++snapshotCount;
    undoPosition = 0;
}

void TerrainEditHistory::RecordRegionAroundPoint(
    int centerX, int centerY, int radius, unsigned int startNewGroup, unsigned int layerFlags)
{
    const unsigned int x = static_cast<unsigned int>(centerX);
    const unsigned int y = static_cast<unsigned int>(centerY);
    const unsigned int extent = static_cast<unsigned int>(radius);
    RecordRegion(static_cast<int>(x - extent), static_cast<int>(y - extent),
        static_cast<int>(x + extent), static_cast<int>(y + extent), startNewGroup, layerFlags);
}

int TerrainEditHistory::Undo(int processGroup)
{
    if (!snapshotCount || static_cast<int>(undoPosition) >= static_cast<int>(snapshotCount))
        return 0;
    affectedBounds = Rect32(0, 0, 0, 0);
    unsigned int sequence = ~0u;
    for (;;)
    {
        TerrainRegionSnapshot* snapshot = snapshots[undoPosition];
        if (sequence == ~0u)
            sequence = snapshot->groupSequence;
        else if (snapshot->groupSequence != sequence)
            return 1;
        TerrainRegionSnapshot* redo = new TerrainRegionSnapshot(
            snapshot->left, snapshot->top, snapshot->right, snapshot->bottom,
            snapshot->groupSequence, snapshot->layerFlags);
        snapshotDataSize += redo->GetDataSize();
        redoSnapshots.push_front(redo);
        IncludeSnapshotBounds(affectedBounds, *snapshot);
        snapshot->Restore();
        ++undoPosition;
        if (undoPosition == snapshotCount || !processGroup)
            return 1;
    }
}

int TerrainEditHistory::Redo(int processGroup)
{
    if (undoPosition == 0)
        return 0;

    unsigned int group = kUnassignedSnapshotGroup;
    for (;;)
    {
        TerrainRegionSnapshot* volatile snapshot = redoSnapshots[0];
        if (group == kUnassignedSnapshotGroup)
            group = snapshot->groupSequence;
        else if (snapshot->groupSequence != group)
            return 1;

        IncludeSnapshotBounds(affectedBounds, *snapshot);
        snapshot->Restore();
        const int dataSize = snapshot->GetDataSize();
        snapshotDataSize -= dataSize;
        delete snapshot;
        redoSnapshots.erase(redoSnapshots.begin());
        --undoPosition;
        if (undoPosition == 0 || processGroup == 0)
            return 1;
    }
}

void TerrainEditHistory::DiscardRedoHistory(int amount)
{
    if (amount == 0)
        return;

    do
    {
        TerrainRegionSnapshot* snapshot = snapshots[0];
        const int dataSize = snapshot->GetDataSize();
        snapshotDataSize -= dataSize;
        delete snapshot;
        RemoveFirstSnapshot(snapshots);
        --snapshotCount;
    } while (--amount != 0);

    if (redoSnapshots.size() == 0)
        return;

    for (int index = 0; index < static_cast<int>(redoSnapshots.size()); ++index)
    {
        TerrainRegionSnapshot* snapshot = redoSnapshots[index];
        const int dataSize = snapshot->GetDataSize();
        snapshotDataSize -= dataSize;
        delete snapshot;
    }
    redoSnapshots.clear();
}
