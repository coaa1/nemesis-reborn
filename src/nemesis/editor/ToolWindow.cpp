#include "editor/ToolWindow.h"

#include "base/Geometry.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DecorationTool.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/TerrainPaintTool.h"
#include "game/RandomMapPopulation.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/ImageStripSelector.h"
#include "ui/MapOutlineRenderer.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/Fog.h"
#include "world/MapResourceData.h"
#include "world/PackedByteGrid.h"
#include "world/TerrainEditing.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"

#include "stl/algorithm.h"

namespace
{
constexpr int kTerrainCellSize = 32;
constexpr int kTerrainGridSize = 1024;
constexpr int kTerrainCellCount = kTerrainGridSize * kTerrainGridSize;
constexpr int kTerrainWorldSize = kTerrainGridSize * kTerrainCellSize;
constexpr int kBrushDistanceRowSize = 21;
constexpr int kMaximumHeight = 255;
constexpr int kSmoothingCenterWeight = 64;
constexpr unsigned char kHeightAdjusted = 1;
constexpr unsigned char kHeightSmoothed = 2;

enum HeightBrushValueMode
{
    CenteredSliderValue = 1,
    FixedBrushValue = 3,
    PositiveSliderValue = 4
};

int GetHeightBrushStrength(int mode)
{
    switch (mode)
    {
    case CenteredSliderValue:
        return static_cast<int>((static_cast<unsigned int>(g_terrainHeightEditValue) + 100u) * 256u) / 201;
    case FixedBrushValue:
        return 50;
    case PositiveSliderValue:
        return static_cast<int>(static_cast<unsigned int>(g_terrainHeightEditValue) * 256u) / 101;
    default:
        return -13;
    }
}

void InitializeBrushBounds(Rect32& bounds, int x, int y)
{
    bounds.left = x * kTerrainCellSize;
    bounds.top = y * kTerrainCellSize;
    bounds.right = bounds.left - 1;
    bounds.bottom = bounds.top - 1;
}

void IncludeBrushCell(Rect32& bounds, int x, int y)
{
    const int worldX = x * kTerrainCellSize;
    const int worldY = y * kTerrainCellSize;
    bounds.left = stl::min(bounds.left, worldX);
    bounds.right = stl::max(bounds.right, worldX);
    bounds.top = stl::min(bounds.top, worldY);
    bounds.bottom = stl::max(bounds.bottom, worldY);
}

constexpr int kBrushDistanceStride = 21;
constexpr int kLargestAreaMode = 4;
constexpr unsigned int kToolMouseMove = 0x101;
constexpr unsigned int kToolLeftDown = 0x111;
constexpr unsigned int kToolLeftUp = 0x112;
constexpr unsigned int kToolLeftDoubleClick = 0x113;
constexpr unsigned int kToolRightDown = 0x121;
constexpr unsigned int kToolRightUp = 0x122;
constexpr unsigned int kToolRightDoubleClick = 0x123;

enum BrushShortcut
{
    UndoBrush = 1,
    RedoBrush = 2,
    DecreaseBrushArea = 3,
    IncreaseBrushArea = 4
};

void ClampToolPosition(Point32& position, const Rect32& bounds)
{
    if (position.x < bounds.left)
        position.x = bounds.left;
    if (position.x > bounds.right)
        position.x = bounds.right;
    if (position.y < bounds.top)
        position.y = bounds.top;
    if (position.y > bounds.bottom)
        position.y = bounds.bottom;
}

enum
{
    kHeightToolTerrainWorldSize = kTerrainCellSize * kTerrainGridSize,
    kHeightToolTerrainCellCount = kTerrainGridSize * kTerrainGridSize,
    kHeightValueControlId = 0x6662,
    kBrushAreaControlId = 0x10,
    kRelativeHeightMode = 1,
    kFixedHeightMode = 3,
    kSetHeightMode = 4,
    kTerrainHeightUndoKind = 11,
    kMaximumTerrainHeight = 255,
    kMaximumHeightAdjustment = 64
};

enum HeightAdjustmentMode
{
    RaiseLowerHeight = 1,
    SmoothHeight = 3,
    SetTerrainHeight = 4
};

enum
{
    TerrainCellSize = 32,
    TerrainHeightBufferSize = 1024 * 1024,
    BrushAreaControlId = 0x10,
    HeightValueControlId = 0x6662,
    HeightHistoryComponents = 11,
    HeightAdjustmentLimit = 100,
    HeightKeyStep = 20,
    HeightKeyLimit = 255,
    HeightAdjustmentKeyMessage = 0x202
};

int ClampHeightValue(int value, int minimum, int maximum)
{
    if (value < minimum)
    {
        return minimum;
    }
    return value > maximum ? maximum : value;
}

const int kHeightEditRowSize = 1024;
const int kToolStatusBufferSize = 512;
const int kUnsetBrushCoordinate = -1;
const unsigned int kHeightCellsPerWord = 4;
const unsigned int kBitsPerHeight = 8;
const unsigned int kHeightValueMask = 255;
const int kShadingMargin = 96;
const int kTerrainRefreshMargin = 32;
const int kTerrainHeightScreenMargin = 255;
const unsigned int kHeightEditSnapshotFlags = 11;
const unsigned int kToolWindowFlags = 3;
const unsigned int kWorldProjectionScale = 181;
const int kWorldProjectionShift = 8;
const int kTerrainRedrawOffsetX = 32;
const int kTerrainRedrawOffsetY = 128;

void ClipTerrainRectangle(Rect32& rectangle, const Rect32& bounds)
{
    rectangle.left = stl::max(rectangle.left, bounds.left);
    rectangle.top = stl::max(rectangle.top, bounds.top);
    rectangle.right = stl::min(rectangle.right, bounds.right);
    rectangle.bottom = stl::min(rectangle.bottom, bounds.bottom);
}

void ExpandTerrainRectangle(Rect32& rectangle, int margin)
{
    rectangle.left -= margin;
    rectangle.top -= margin;
    rectangle.right += margin;
    rectangle.bottom += margin;
}

void StoreTerrainHeight(PackedGrid32x8& heights, int column, int row, unsigned char height)
{
    const unsigned int worldX = static_cast<unsigned int>(column) * kTerrainCellSize;
    const unsigned int worldY = static_cast<unsigned int>(row) * kTerrainCellSize;
    const unsigned int shift = (worldX / kTerrainCellSize % kHeightCellsPerWord) * kBitsPerHeight;
    const unsigned int index = worldY / kTerrainCellSize * heights.rowStrideWords
        + worldX / (kTerrainCellSize * kHeightCellsPerWord);
    unsigned int& packedHeights = heights.data[index];
    packedHeights = (packedHeights & ~(kHeightValueMask << shift))
        | (static_cast<unsigned int>(height) << shift);
}

void UpdateCurrentToolStatus()
{
    if (g_currentEditorTool)
    {
        g_currentEditorTool->UpdateStatus();
        return;
    }

    char label[kToolStatusBufferSize];
    CVXBasicGame* game = g_game;
    BuildBrowseableNameChain(label);
    game->placementStatusText->SetText(label);
}

enum
{
    RaiseLowerHeightAdjustment = 1,
    SetTerrainHeightAdjustment = 4
};

const int HeightDragAdjustmentLimit = 100;
const int kMaxHeight = 255;
const int kMaxHeightAdjustment = 64;
const int kStrengthRange = 256;
const int kFixedModeStrength = 50;
const int kDefaultStrength = -13;
const unsigned char kBrushedCell = 1;
const unsigned char kLastProcessedCellCode = 8;

enum
{
    kAdjustBySignedPercentage = 1,
    kAdjustByFixedStrength = 3,
    kAdjustByPercentage = 4
};

int Clamp(int value, int lowest, int highest)
{
    return stl::max(lowest, stl::min(highest, value));
}

int GetAdjustmentStrength(int mode)
{
    switch (mode)
    {
    case kAdjustBySignedPercentage:
        return (g_terrainHeightEditValue + 100) * kStrengthRange / 201;
    case kAdjustByFixedStrength:
        return kFixedModeStrength;
    case kAdjustByPercentage:
        return g_terrainHeightEditValue * kStrengthRange / 101;
    default:
        return kDefaultStrength;
    }
}

int GetHeightAdjustment(int mode)
{
    return Clamp(GetAdjustmentStrength(mode) / 2 - kMaxHeightAdjustment, -kMaxHeightAdjustment, kMaxHeightAdjustment);
}

bool IsCellAlreadyProcessed(unsigned char cellCode)
{
    return cellCode != 0 && cellCode <= kLastProcessedCellCode;
}

void ExtendBounds(Rect32* bounds, int x, int y)
{
    bounds->left = stl::min(bounds->left, x);
    bounds->right = stl::max(bounds->right, x);
    bounds->top = stl::min(bounds->top, y);
    bounds->bottom = stl::max(bounds->bottom, y);
}

struct EditorToolBrowser : public CBrowser, public CUITree
{
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};

enum
{
    kAbsoluteHeightMode = 4,
    kHeightAdjustmentLimit = 100,
    kHeightKeyStep = 20,
    kToolKeyMessage = 0x202,
    kIncreaseHeightKey = '*',
    kDecreaseHeightKey = '/',
    kBrushOutlineColor = 0x7fff,
    kInactiveBrushPosition = -1
};
}

TerrainHeightToolWindow::TerrainHeightToolWindow(int initialHeightAdjustmentMode, int initialSmoothingEnabled)
    : BrushToolWindow()
{
    g_terrainHeightEditValue = stl::max(0, stl::min(kMaximumHeight, g_terrainHeightEditValue));
    areaMode = g_savedTerrainBrushSize;
    previousTerrainHeights = new unsigned char[kTerrainCellCount];
    BeginTerrainHeightEdit(&terrainHeightValues, &brushCellCodes);
    stl::copy(terrainHeightValues, terrainHeightValues + kTerrainCellCount, previousTerrainHeights);
    smoothingEnabled = initialSmoothingEnabled;
    heightAdjustmentMode = initialHeightAdjustmentMode;
    brushRadius = 1;
    TerrainHeightToolWindow::UpdateStatus();
}

int TerrainHeightToolWindow::GetPlacementGridSize()
{
    return kTerrainCellSize;
}

void TerrainHeightToolWindow::FinishToolAction(int x, int y)
{
    CBrowser::GetNodePath(x, y);
}

void TerrainHeightToolWindow::UpdateStatus()
{
    char modeName[512];
    char valueName[512];
    char status[512];
    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);

    switch (heightAdjustmentMode)
    {
    case RaiseLowerHeight:
        CopyString(modeName, "Raise/lower");
        CopyString(valueName, "amount");
        TranslateFormat(g_gameLocalization, status, "Mode: %s1, Size: %d2, %s3: %d4",
            modeName, areaMode, valueName, g_terrainHeightEditValue);
        break;
    case SmoothHeight:
        CopyString(modeName, "Smooth");
        TranslateFormat(g_gameLocalization, status, "Mode: %s1, Size: %d2", modeName, areaMode);
        break;
    case SetTerrainHeight:
        CopyString(modeName, "Set height");
        CopyString(valueName, "level");
        TranslateFormat(g_gameLocalization, status, "Mode: %s1, Size: %d2, %s3: %d4",
            modeName, areaMode, valueName, g_terrainHeightEditValue);
        break;
    }

    game->editorSelection->SetText(status);
    BrushToolWindow::UpdateStatus();
}

TerrainHeightToolWindow::~TerrainHeightToolWindow()
{
    g_savedTerrainBrushSize = brushArea;
    delete[] previousTerrainHeights;
}

void TerrainHeightToolWindow::InitializeTool()
{
    CVXToolWnd::InitializeTool();
    WriteOptionsToDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void TerrainHeightToolWindow::OnMouseMove(int x, int y)
{
    ReadOptionsFromDialog(g_toolOptionsDialog);
    BrushToolWindow::OnMouseMove(x, y);
}

void TerrainHeightToolWindow::RefreshTerrainAfterHeightChange()
{
    BrushToolWindow::RefreshTerrainAfterHeightChange();
    const int left = static_cast<short>(g_undoSystem->affectedBounds.left) / kTerrainCellSize;
    const int right = static_cast<short>(g_undoSystem->affectedBounds.right) / kTerrainCellSize;
    const int top = static_cast<short>(g_undoSystem->affectedBounds.top) / kTerrainCellSize;
    const int bottom = static_cast<short>(g_undoSystem->affectedBounds.bottom) / kTerrainCellSize;

    unsigned int worldX = static_cast<unsigned int>(left) * kTerrainCellSize;
    for (int x = left; x <= right; ++x, worldX += kTerrainCellSize)
    {
        const unsigned int wordX = worldX >> 7;
        const unsigned int shift = ((worldX >> 5) & 3u) * 8u;
        unsigned int worldY = static_cast<unsigned int>(top) * kTerrainCellSize;
        for (int y = top; y <= bottom; ++y, worldY += kTerrainCellSize)
        {
            const PackedGrid32x8& heights = g_world->terrainView->heightGrid;
            const unsigned int wordIndex = (worldY >> 5) * heights.rowStrideWords + wordX;
            const int index = y * kTerrainGridSize + x;
            terrainHeightValues[index] = static_cast<unsigned char>(heights.data[wordIndex] >> shift);
            previousTerrainHeights[index] = terrainHeightValues[index];
        }
    }
}

void TerrainHeightToolWindow::ReadOptionsFromDialog(CUIControl* dialog)
{
    CUIDialog* optionsDialog = static_cast<CUIDialog*>(static_cast<CWindow*>(dialog));
    CUITextW* heightControl = static_cast<CUITextW*>(
        optionsDialog->FindChildOfClass(kHeightValueControlId, g_cUITextWClassName));
    ImageStripSelector* areaControl = static_cast<ImageStripSelector*>(
        optionsDialog->FindChildOfClass(kBrushAreaControlId, g_uiControlClassName));
    if (areaControl)
        areaMode = areaControl->selectedIndex;
    if (heightControl)
        g_terrainHeightEditValue = heightControl->ClampNumericValue();
}

void TerrainHeightToolWindow::WriteOptionsToDialog(CUIControl* dialog)
{
    char buffer[128];
    CUIDialog* optionsDialog = static_cast<CUIDialog*>(static_cast<CWindow*>(dialog));
    CUITextW* heightControl = static_cast<CUITextW*>(
        optionsDialog->FindChildOfClass(kHeightValueControlId, g_cUITextWClassName));
    ImageStripSelector* areaControl = static_cast<ImageStripSelector*>(
        optionsDialog->FindChildOfClass(kBrushAreaControlId, g_uiControlClassName));
    if (areaControl)
    {
        int selection = areaMode;
        if (selection < 0)
            selection = 0;
        else if (selection > areaControl->frameCount - 1)
            selection = areaControl->frameCount - 1;
        areaControl->selectedIndex = selection;
        areaControl->Invalidate(areaControl->bounds, 1);
    }
    if (heightControl)
    {
        sprintf(buffer, "%d", g_terrainHeightEditValue);
        heightControl->minNumber = heightAdjustmentMode == kSetHeightMode ? 0 : -100;
        heightControl->maxNumber = 100;
        heightControl->SetText(buffer, 1);
    }
}

void TerrainHeightToolWindow::SetTerrainToolOptionAndRefreshStatus(int option)
{
    smoothingEnabled = option;
    UpdateStatus();
}

void TerrainHeightToolWindow::RemapTerrainBrushCellCodes()
{
    if (heightAdjustmentMode == 1)
    {
        for (int index = 0; index < kTerrainCellCount; ++index)
        {
            const unsigned char code = brushCellCodes[index];
            if (code != 0 && code <= 8)
                brushCellCodes[index] = code + 1;
        }
    }
    else if (heightAdjustmentMode == 4)
    {
        for (int index = 0; index < kTerrainCellCount; ++index)
        {
            if (brushCellCodes[index] == 1)
                brushCellCodes[index] = 6;
        }
    }
}

void TerrainHeightToolWindow::ApplyTerrainHeightChanges(Rect32* area, int updateValue)
{
    ClipTerrainRectangle(*area, g_world->bounds);
    PropagateTerrainHeightChangesInRect(area);
    ClipTerrainRectangle(*area, g_world->bounds);
    g_undoSystem->RecordRegion(
        area->left, area->top, area->right, area->bottom, updateValue, kHeightEditSnapshotFlags);
    ApplyTerrainHeightEdits(area, 1);

    for (int x = area->left / kTerrainCellSize; x <= area->right / kTerrainCellSize; ++x)
    {
        for (int y = area->top / kTerrainCellSize; y <= area->bottom / kTerrainCellSize; ++y)
        {
            PackedGrid32x8& heights = g_world->terrainView->heightGrid;
            const unsigned char height = terrainHeightValues[static_cast<unsigned int>(y) * kHeightEditRowSize + x];
            StoreTerrainHeight(heights, x, y, height);
        }
    }

    ExpandTerrainRectangle(*area, kShadingMargin);
    ClipTerrainRectangle(*area, g_world->bounds);
    UpdateTerrainShadingInRect(
        &g_world->terrainView->heightGrid, &g_world->terrainView->lightingGrid,
        area->left, area->top, area->right, area->bottom);
    PlaceNearbySettlementTemplates(area, g_game->terrainSettlementLibrary);

    ExpandTerrainRectangle(*area, kTerrainRefreshMargin);
    ClipTerrainRectangle(*area, g_world->bounds);
    Rect32 screenArea;
    ProjectTerrainRectangle(&screenArea, area->left, area->top, area->right, area->bottom);
    screenArea.top -= kTerrainHeightScreenMargin;
    ClipTerrainRectangle(screenArea, g_mapView->projectedMapBounds);
    RebuildVisibleDecor();
    RebuildTerrainBlockingInRect(area->left, area->top, area->right, area->bottom);
    g_world->terrainView->RedrawArea(screenArea);
    g_mapView->InvalidateRectangle(&screenArea);
}

void TerrainHeightToolWindow::OnClick(int x, int y)
{
    CBrowser::GetNodePath(x, y);
    ReadOptionsFromDialog(g_toolOptionsDialog);
    Point32 position;
    const Point32* terrainPosition = UnprojectTerrainPoint(&position, x, y);
    Point32 cell(terrainPosition->x / kTerrainCellSize, terrainPosition->y / kTerrainCellSize);
    Rect32 area(cell.x * kTerrainCellSize, cell.y * kTerrainCellSize,
        cell.x * kTerrainCellSize - 1, cell.y * kTerrainCellSize - 1);

    stl::fill_n(brushCellCodes, static_cast<int>(kHeightToolTerrainCellCount), static_cast<unsigned char>(0));
    stl::copy(terrainHeightValues, terrainHeightValues + kHeightToolTerrainCellCount, previousTerrainHeights);
    ApplyBrush(&cell, &area);
    ApplyTerrainHeightChanges(&area, 1);
    previousBrushCell = cell;
    MarkEditorModified();
}

void TerrainHeightToolWindow::ContinueToolAction(int x, int y)
{
    ReadOptionsFromDialog(g_toolOptionsDialog);
    CBrowser::GetNodePath(x, y);
    Point32 position;
    const Point32* terrainPosition = UnprojectTerrainPoint(&position, x, y);
    Point32 cell(terrainPosition->x / kTerrainCellSize, terrainPosition->y / kTerrainCellSize);
    Rect32 area(cell.x * kTerrainCellSize, cell.y * kTerrainCellSize,
        cell.x * kTerrainCellSize - 1, cell.y * kTerrainCellSize - 1);
    RemapTerrainBrushCellCodes();

    // Every cell on the line from the previous brush cell gets the brush, so a fast drag leaves no gaps.
    const Point32 previous = previousBrushCell;
    const double deltaX = cell.x - previous.x;
    const float deltaY = static_cast<float>(cell.y - previous.y);
    previousBrushCell = cell;
    float currentX = static_cast<float>(previous.x);
    float currentY = static_cast<float>(previous.y);
    if (deltaX == 0.0 && deltaY == 0.0)
    {
        ApplyBrush(&cell, &area);
    }
    else
    {
        const double distanceX = deltaX < 0.0 ? -deltaX : deltaX;
        const float distanceY = deltaY < 0.0 ? -deltaY : deltaY;
        float stepX;
        float stepY;
        double steps;
        if (distanceX > distanceY)
        {
            stepX = deltaX > 0.0 ? 1.0f : -1.0f;
            stepY = static_cast<float>(deltaY / distanceX);
            steps = distanceX;
        }
        else
        {
            stepY = deltaY > 0.0 ? 1.0f : -1.0f;
            stepX = static_cast<float>(deltaX / distanceY);
            steps = distanceY;
        }
        for (int step = static_cast<int>(steps); step >= 0; --step)
        {
            cell.x = static_cast<int>(currentX);
            cell.y = static_cast<int>(currentY);
            currentX += stepX;
            currentY += stepY;
            ApplyBrush(&cell, &area);
        }
    }

    g_undoSystem->RecordRegion(area.left, area.top, area.right, area.bottom, 0, kTerrainHeightUndoKind);
    ApplyTerrainHeightChanges(&area, 0);
}

void TerrainHeightToolWindow::CycleSelection(int x, int y)
{
    heightSamplePosition = Point32(x, y);
    CBrowser::GetNodePath(x, y);
    Point32 position(x, y);
    UnprojectTerrainPoint(&position, x, y);
    if (heightAdjustmentMode == kSetHeightMode)
    {
        const PackedGrid32x8& heights = g_world->terrainView->heightGrid;
        const unsigned int worldX = static_cast<unsigned int>(position.x);
        const unsigned int worldY = static_cast<unsigned int>(position.y);
        const unsigned int word = heights.data[
            (worldY >> 5) * heights.rowStrideWords + (worldX >> 7)];
        const unsigned int height = (word >> (((worldX >> 5) & 3) * 8)) & kMaximumTerrainHeight;
        g_terrainHeightEditValue = static_cast<int>(height * 101) / 256;
    }
    WriteOptionsToDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void TerrainHeightToolWindow::ContinueToolValueAdjustment(int x, int y)
{
    if (heightAdjustmentMode == SetTerrainHeightAdjustment || heightAdjustmentMode == RaiseLowerHeightAdjustment)
    {
        int dragDistance = (x - heightSamplePosition.x) + (y - heightSamplePosition.y);
        int minimum = heightAdjustmentMode == SetTerrainHeightAdjustment ? 0 : -HeightDragAdjustmentLimit;
        g_terrainHeightEditValue =
            ClampHeightValue(g_terrainHeightEditValue - dragDistance / 2, minimum, HeightDragAdjustmentLimit);
    }

    BrushToolWindow::ContinueToolValueAdjustment(x, y);
    heightSamplePosition = Point32(x, y);
    UpdateStatus();
    WriteOptionsToDialog(g_toolOptionsDialog);
}

void TerrainHeightToolWindow::FinishToolValueAdjustment(int x, int y)
{
    heightSamplePosition = Point32(-1, -1);
    BrushToolWindow::FinishToolValueAdjustment(x, y);
    WriteOptionsToDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void TerrainHeightToolWindow::SmoothTerrainHeightCell(int x, int y)
{
    if (!smoothingEnabled)
        return;

    const unsigned int index = static_cast<unsigned int>(y) * kTerrainGridSize + static_cast<unsigned int>(x);
    int sum = terrainHeightValues[index];
    int count = 1;
    if (x > 0)
    {
        sum += terrainHeightValues[index - 1];
        ++count;
    }
    if (x < kTerrainGridSize - 1)
    {
        sum += terrainHeightValues[index + 1];
        ++count;
    }
    if (y > 0)
    {
        sum += terrainHeightValues[index - kTerrainGridSize];
        ++count;
    }
    if (y < kTerrainGridSize - 1)
    {
        sum += terrainHeightValues[index + kTerrainGridSize];
        ++count;
    }
    terrainHeightValues[index] = static_cast<unsigned char>(sum / count);
}

void TerrainHeightToolWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == HeightAdjustmentKeyMessage)
    {
        if ((key & 0xffff) == '*')
        {
            unsigned int increased = static_cast<unsigned int>(g_terrainHeightEditValue) + HeightKeyStep;
            g_terrainHeightEditValue = HeightKeyLimit;
            if (static_cast<int>(increased) <= HeightKeyLimit)
            {
                g_terrainHeightEditValue = static_cast<int>(increased);
            }
        }
        else if ((key & 0xffff) == '/')
        {
            unsigned int decreased = static_cast<unsigned int>(g_terrainHeightEditValue) - HeightKeyStep;
            g_terrainHeightEditValue = static_cast<int>(decreased) < 0 ? 0 : static_cast<int>(decreased);
        }
    }
    BrushToolWindow::HandleKeyEvent(message, key, keyData);
    UpdateStatus();
    WriteOptionsToDialog(g_toolOptionsDialog);
}

void TerrainHeightPaintingToolWindow::ApplyBrush(const Point32* center, Rect32* bounds)
{
    InitializeBrushBounds(*bounds, center->x, center->y);
    const int centerX = center->x;
    const int centerY = center->y;
    const int radius = GetBrushRadius();
    for (int dx = -radius; dx <= radius; ++dx)
    {
        const int x = centerX + dx;
        const int worldX = x * kTerrainCellSize;
        if (worldX < 0)
            continue;
        if (worldX >= kTerrainWorldSize)
            return;
        for (int dy = -radius; dy <= radius; ++dy)
        {
            const int y = centerY + dy;
            if (y < 0 || y >= kTerrainGridSize)
                continue;
            if (g_decorBrushDistances[dx * kBrushDistanceRowSize + dy] > radius)
                continue;
            IncludeBrushCell(*bounds, x, y);
            const int index = y * kTerrainGridSize + x;
            terrainHeightValues[index] = static_cast<unsigned char>(GetHeightBrushStrength(heightAdjustmentMode));
            brushCellCodes[index] = kHeightAdjusted;
            SmoothTerrainHeightCell(x, y);
        }
    }
}

void TerrainHeightAdjustmentToolWindow::ApplyBrush(const Point32* cell, Rect32* bounds)
{
    // Starts out empty, so a brush that touches no cell reports no changed area.
    const int worldX = cell->x * kTerrainCellSize;
    const int worldY = cell->y * kTerrainCellSize;
    *bounds = Rect32(worldX, worldY, worldX - 1, worldY - 1);

    const Point32 center = *cell;
    const int radius = GetBrushRadius();
    for (int dx = -radius; dx <= radius; ++dx)
    {
        const int x = center.x + dx;
        if (x < 0)
            continue;
        if (x >= kTerrainGridSize)
            return;

        for (int dy = -radius; dy <= radius; ++dy)
        {
            const int y = center.y + dy;
            if (y < 0 || y >= kTerrainGridSize)
                continue;
            if (g_decorBrushDistances[dx * kBrushDistanceStride + dy] > radius)
                continue;

            const int cellIndex = y * kTerrainGridSize + x;
            if (IsCellAlreadyProcessed(brushCellCodes[cellIndex]))
                continue;

            ExtendBounds(bounds, x * kTerrainCellSize, y * kTerrainCellSize);

            const int height = previousTerrainHeights[cellIndex] + GetHeightAdjustment(heightAdjustmentMode);
            terrainHeightValues[cellIndex] = static_cast<unsigned char>(Clamp(height, 0, kMaxHeight));
            brushCellCodes[cellIndex] = kBrushedCell;
            SmoothTerrainHeightCell(x, y);
            previousTerrainHeights[cellIndex] = terrainHeightValues[cellIndex];
        }
    }
}

void TerrainHeightSmoothingToolWindow::ApplyBrush(const Point32* center, Rect32* bounds)
{
    const int centerX = center->x;
    const int centerY = center->y;
    InitializeBrushBounds(*bounds, centerX, centerY);
    const int radius = GetBrushRadius();
    const int neighborWeight = GetHeightBrushStrength(heightAdjustmentMode) / 2 + 1;
    for (int dx = -radius; dx <= radius; ++dx)
    {
        const int x = centerX + dx;
        if (x < 0)
            continue;
        if (x >= kTerrainGridSize)
            return;
        for (int dy = -radius; dy <= radius; ++dy)
        {
            const int y = centerY + dy;
            if (y < 0 || y >= kTerrainGridSize)
                continue;
            if (g_decorBrushDistances[dx * kBrushDistanceRowSize + dy] > radius)
                continue;
            const int index = y * kTerrainGridSize + x;
            int sum = terrainHeightValues[index] * kSmoothingCenterWeight;
            int weight = kSmoothingCenterWeight;
            if (x > 0)
            {
                sum += terrainHeightValues[index - 1] * neighborWeight;
                weight += neighborWeight;
            }
            if (x < kTerrainGridSize - 1)
            {
                sum += terrainHeightValues[index + 1] * neighborWeight;
                weight += neighborWeight;
            }
            if (y > 0)
            {
                sum += terrainHeightValues[index - kTerrainGridSize] * neighborWeight;
                weight += neighborWeight;
            }
            if (y < kTerrainGridSize - 1)
            {
                sum += terrainHeightValues[index + kTerrainGridSize] * neighborWeight;
                weight += neighborWeight;
            }
            terrainHeightValues[index] = static_cast<unsigned char>(sum / weight);
            brushCellCodes[index] = kHeightSmoothed;
        }
    }
}

int TerrainHeightToolWindow::GetBrushRadius()
{
    const unsigned int extraCells = brushArea <= 4 ? 1u : 3u;
    return static_cast<int>(static_cast<unsigned int>(brushArea) * 2u + extraCells);
}

void RefreshEditorToolInterface()
{
    UpdateCurrentToolStatus();
}

void CVXToolWnd::RefreshSelectedToolInterface()
{
    BrowseableTreeLinks* node = g_selectedEditorToolEntry ? &g_selectedEditorToolEntry->treeLinks : nullptr;
    static_cast<EditorToolBrowser*>(g_editorToolsTree)->SelectNode(node);

    if (g_currentEditorTool)
    {
        g_currentEditorTool->UpdateStatus();
        return;
    }

    CVXBasicGame* game = g_game;
    char buffer[512];
    BuildBrowseableNameChain(buffer);
    game->placementStatusText->SetText(buffer);
}

const char* CVXToolWnd::GetClassName()
{
    return kToolWindowClassName;
}

void* CVXToolWnd::CastTo(const char* className)
{
    if (className == kToolWindowClassName)
    {
        return this;
    }
    return CWindow::CastTo(className);
}

void SwitchEditorTool(CWindow* optionsDialog, CVXToolWnd* replacement)
{
    g_toolOptionsDialog = static_cast<CUIControl*>(optionsDialog);
    replacement->InitializeTool();
    if (g_currentEditorTool)
    {
        g_currentEditorTool->OnToolSwitch(replacement);
        if (g_currentEditorTool)
        {
            if (static_cast<CDesktop*>(g_uiRootWindow)->focusedWindow == g_currentEditorTool)
            {
                static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(nullptr);
            }
            delete g_currentEditorTool;
        }
    }
    g_currentEditorTool = replacement;
}

__declspec(noinline) CVXToolWnd::CVXToolWnd()
    : CWindow(g_mapViewport, g_mapViewport->bounds, kToolWindowFlags),
      leftButtonDown(0), rightButtonDown(0), toolCursorPosition{0, 0}, previousMouseCapture(nullptr)
{
}

CVXToolWnd::~CVXToolWnd() = default;

void CVXToolWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    g_mapViewport->HandleKeyEvent(message, key, keyData);
}

void CVXToolWnd::MoveToolCursor(int dx, int dy)
{
    toolCursorPosition.x += dx;
    toolCursorPosition.y += dy;
    ClampToolPosition(toolCursorPosition, g_mapView->projectedMapBounds);
    if (leftButtonDown)
        ContinueToolAction(toolCursorPosition.x, toolCursorPosition.y);
    else if (rightButtonDown)
        ContinueToolValueAdjustment(toolCursorPosition.x, toolCursorPosition.y);
    else
        OnMouseMove(toolCursorPosition.x, toolCursorPosition.y);
}

void CVXToolWnd::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const int inputFrame = g_mapViewport->viewportUpdateState;
    if (inputFrame == g_lastToolInputFrame && message == kToolMouseMove)
        return;

    g_lastToolInputFrame = inputFrame;
    const Point16& position = *reinterpret_cast<const Point16*>(argument);
    Point32 mapPoint;
    g_mapView->ScreenToProjectedMapPoint(&mapPoint, position.x, position.y);
    CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);

    switch (message)
    {
    case kToolMouseMove:
        ClampToolPosition(mapPoint, g_mapView->projectedMapBounds);
        toolCursorPosition = mapPoint;
        if (leftButtonDown)
            ContinueToolAction(mapPoint.x, mapPoint.y);
        else if (rightButtonDown)
            ContinueToolValueAdjustment(mapPoint.x, mapPoint.y);
        else
            OnMouseMove(mapPoint.x, mapPoint.y);
        break;

    case kToolLeftDown:
    case kToolLeftDoubleClick:
    case kToolRightDown:
    case kToolRightDoubleClick:
        if (message == kToolLeftDown || message == kToolLeftDoubleClick)
            leftButtonDown = 1;
        else
            rightButtonDown = 1;

        previousMouseCapture = root->GetMouseCapture();
        root->SetMouseCapture(this);
        root->SetFocus(this);

        if (message == kToolLeftDown)
            OnClick(mapPoint.x, mapPoint.y);
        else if (message == kToolLeftDoubleClick)
            SelectObjectsOfClassAtPoint(mapPoint.x, mapPoint.y);
        else if (message == kToolRightDown)
            CycleSelection(mapPoint.x, mapPoint.y);
        else
            ForwardSelectionCycle(mapPoint.x, mapPoint.y);
        break;

    case kToolLeftUp:
    case kToolRightUp:
        if (message == kToolLeftUp)
            leftButtonDown = 0;
        else
            rightButtonDown = 0;

        root->SetMouseCapture(previousMouseCapture);
        previousMouseCapture = nullptr;

        if (message == kToolLeftUp)
            FinishToolAction(mapPoint.x, mapPoint.y);
        else
            FinishToolValueAdjustment(mapPoint.x, mapPoint.y);
        break;

    default:
        break;
    }
}

void CVXToolWnd::Draw(void* renderer, Rect16* clip)
{
    CDC* context = static_cast<CDC*>(renderer);
    const int offsetX = bounds[0] - g_mapView->viewport.left;
    const int offsetY = bounds[1] - g_mapView->viewport.top;
    context->OffsetOrigin(offsetX, offsetY);
    DrawToolOverlay(context);
    context->OffsetOrigin(-offsetX, -offsetY);
}

void __stdcall InvalidateMapRectangle(const Rect32* rectangle)
{
    Rect32 copy = *rectangle;
    g_mapView->InvalidateRectangle(&copy);
}

BrushToolWindow::BrushToolWindow()
    : CVXToolWnd(), areaMode(0), lastBrushPosition{kUnsetBrushCoordinate, kUnsetBrushCoordinate}, brushMovementState(0), brushRadius(0)
{
}

int BrushToolWindow::GetBrushRadius()
{
    return areaMode;
}

void BrushToolWindow::OnMouseMove(int x, int y)
{
    Point32 start;
    UnprojectTerrainPoint(&start, x, y);

    Point32 clampedPosition = lastBrushPosition;
    ClampToolPosition(clampedPosition, g_world->bounds);

    Point32 projectedPosition(x, y);
    ProjectWorldPosition(&projectedPosition, clampedPosition.x, clampedPosition.y);
    const unsigned int dx = static_cast<unsigned int>(projectedPosition.x) - static_cast<unsigned int>(start.x);
    const unsigned int dy = static_cast<unsigned int>(projectedPosition.y) - static_cast<unsigned int>(start.y);
    const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
    if (static_cast<unsigned int>(GetPlacementGridSize()) < distance)
        InvalidateBrushBounds();

    ReadOptionsFromDialog(g_toolOptionsDialog);
    UpdateStatus();
}

void BrushToolWindow::DrawToolOverlay(void* target)
{
    if (lastBrushPosition.x == kInactiveBrushPosition)
    {
        return;
    }

    const unsigned int gridSize = GetPlacementGridSize();
    Point32 terrainPosition;
    UnprojectTerrainPoint(&terrainPosition, toolCursorPosition.x, toolCursorPosition.y);

    const unsigned int centeredX = static_cast<unsigned int>(terrainPosition.x) + (gridSize >> 1);
    const unsigned int centeredY = static_cast<unsigned int>(terrainPosition.y) + (gridSize >> 1);
    const int centerX = static_cast<int>(centeredX - centeredX % gridSize);
    const int centerY = static_cast<int>(centeredY - centeredY % gridSize);
    const int radiusInCells = GetBrushRadius();
    const int worldRadius = static_cast<int>(static_cast<long long>(
        (radiusInCells + kProjectedGeometryHalfUnit) * static_cast<double>(gridSize)));

    DrawProjectedWorldCircleOutline(target, centerX, centerY, worldRadius, kBrushOutlineColor);
}

void BrushToolWindow::UpdateStatus()
{
    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    int size = areaMode;
    char text[64];
    sprintf(text, "%s: %d",
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(g_brushSizeLabel, kEmptyTextLiteral)), size);
    game->brushStatusText->SetText(text);
}

void CVXToolWnd::InitializeTool()
{
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    const CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);
    const unsigned int position = static_cast<unsigned short>(root->mousePosition[0])
        | (static_cast<unsigned int>(static_cast<unsigned short>(root->mousePosition[1])) << 16);
    PostNotification(this, kToolMouseMove, position, 0, 0);
}

void BrushToolWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (leftButtonDown || rightButtonDown)
        return;

    switch (g_actionShortcuts.FindActionForKeyEvent(message, key, keyData))
    {
    case UndoBrush:
        if (brushRadius)
        {
            if (g_undoSystem->Undo(1))
                RefreshTerrainAndDecorPreview();
            UpdateStatus();
        }
        break;
    case RedoBrush:
        if (brushRadius)
        {
            if (g_undoSystem->Redo(1))
                RefreshTerrainAfterHeightChange();
            UpdateStatus();
        }
        break;
    case DecreaseBrushArea:
        if (areaMode)
        {
            --areaMode;
            InvalidateBrushBounds();
            BrushToolWindow::UpdateStatus();
        }
        break;
    case IncreaseBrushArea:
        if (areaMode != kLargestAreaMode)
        {
            ++areaMode;
            InvalidateBrushBounds();
            BrushToolWindow::UpdateStatus();
        }
        break;
    }
    g_mapViewport->HandleKeyEvent(message, key, keyData);
}

void BrushToolWindow::InvalidateBrushBounds()
{
    const unsigned int spacing = GetPlacementGridSize();
    if (lastBrushPosition.x != -1)
    {
        Point32 position;
        UnprojectTerrainPoint(&position, lastBrushPosition.x, lastBrushPosition.y);
        unsigned int x = static_cast<unsigned int>(position.x) + (spacing >> 1);
        unsigned int y = static_cast<unsigned int>(position.y) + (spacing >> 1);
        x -= x % spacing;
        y -= y % spacing;
        const int extent = static_cast<int>(
            (brushMovementState + kProjectedGeometryHalfUnit) * static_cast<double>(spacing));
        Rect32 projectedBounds;
        ComputeProjectedRadiusBounds(&projectedBounds, x, y, extent);
        Rect32 bounds = projectedBounds;
        g_mapView->InvalidateRectangle(&bounds);
    }
    lastBrushPosition = toolCursorPosition;
    brushMovementState = GetBrushRadius();
    Point32 position;
    UnprojectTerrainPoint(&position, lastBrushPosition.x, lastBrushPosition.y);
    unsigned int x = static_cast<unsigned int>(position.x) + (spacing >> 1);
    unsigned int y = static_cast<unsigned int>(position.y) + (spacing >> 1);
    x -= x % spacing;
    y -= y % spacing;
    const int extent = static_cast<int>(
        (brushMovementState + kProjectedGeometryHalfUnit) * static_cast<double>(spacing));
    Rect32 projectedBounds;
    ComputeProjectedRadiusBounds(&projectedBounds, x, y, extent);
    Rect32 bounds = projectedBounds;
    g_mapView->InvalidateRectangle(&bounds);
}

void BrushToolWindow::RefreshTerrainAfterHeightChange()
{
    CVXDecorToolWnd::InvalidateVisibleEntities();
    RebuildVisibleDecor();

    const Rect32 bounds = g_undoSystem->affectedBounds;
    Point32 upperLeft{bounds.left, bounds.top};
    const unsigned int height = g_world->SampleHeight(&upperLeft);
    int top = static_cast<int>(static_cast<unsigned int>(upperLeft.y) * kWorldProjectionScale)
        >> kWorldProjectionShift;
    top = static_cast<int>(static_cast<unsigned int>(top) - height);

    Point32 projectedUpperRight;
    const Point32 upperRight = *ProjectWorldPosition(&projectedUpperRight, bounds.right, bounds.top);
    Point32 projectionScratch;
    const Point32 lowerLeft = *ProjectWorldPosition(&projectionScratch, bounds.left, bounds.bottom);
    const Point32 lowerRight = *ProjectWorldPosition(&projectionScratch, bounds.right, bounds.bottom);
    top = stl::min(top, upperRight.y);
    const int bottom = stl::max(lowerRight.y, lowerLeft.y);
    Rect32 redrawBounds(
        bounds.left + kTerrainRedrawOffsetX,
        top + kTerrainRedrawOffsetY,
        bounds.right + kTerrainRedrawOffsetX,
        bottom + kTerrainRedrawOffsetY);

    g_world->terrainView->RedrawArea(redrawBounds);
    g_mapView->InvalidateRectangle(&redrawBounds);
}
