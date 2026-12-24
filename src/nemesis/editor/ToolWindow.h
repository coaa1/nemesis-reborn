#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CUIControl;
class CVXToolWnd;
class CWindow;
class Point32;
class Rect16;
class Rect32;
class TerrainEditHistory;
class TerrainHeightToolWindow;

#pragma pack(push, 2)
class CVXToolWnd : public CWindow, virtual public CObject
{
public:
    virtual ~CVXToolWnd();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void DrawToolOverlay(void* target) = 0;
    virtual void UpdateStatus() = 0;
    virtual void InitializeTool();
    virtual void ReadOptionsFromDialog(CUIControl* dialog) = 0;
    virtual void WriteOptionsToDialog(CUIControl* dialog) = 0;
    virtual void OnMouseMove(int x, int y) = 0;
    virtual void OnClick(int x, int y) = 0;
    virtual void ContinueToolAction(int x, int y) = 0;
    virtual void FinishToolAction(int x, int y) = 0;
    virtual void CycleSelection(int x, int y) = 0;
    virtual void ContinueToolValueAdjustment(int x, int y) = 0;
    virtual void FinishToolValueAdjustment(int x, int y) = 0;
    virtual void SelectObjectsOfClassAtPoint(int x, int y) = 0;
    virtual void ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument) = 0;
    virtual void MoveToolCursor(int dx, int dy);
    virtual void OnToolSwitch(CVXToolWnd* nextTool);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    static void RefreshSelectedToolInterface();
    CVXToolWnd();
    int HandleEvent(void* event) override
    {
        return 0;
    }

    int leftButtonDown;
    int rightButtonDown;
    Point32 toolCursorPosition;
    CWindow* previousMouseCapture;
};

class BrushToolWindow : public CVXToolWnd
{
public:
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void DrawToolOverlay(void* target);
    virtual void UpdateStatus();
    virtual void ReadOptionsFromDialog(CUIControl* dialog);
    virtual void WriteOptionsToDialog(CUIControl* dialog);
    virtual void OnMouseMove(int x, int y);
    virtual int GetPlacementGridSize();
    virtual void InvalidateBrushBounds();
    virtual void RefreshTerrainAfterHeightChange();
    virtual void RefreshTerrainAndDecorPreview();
    virtual int GetBrushRadius();
    BrushToolWindow();
    void ContinueToolValueAdjustment(int x, int y) override
    {
    }
    void FinishToolValueAdjustment(int x, int y) override
    {
    }

    int areaMode;
    Point32 lastBrushPosition;
    int brushMovementState;
    int brushRadius;
};

class TerrainHeightToolWindow : public BrushToolWindow
{
public:
    virtual ~TerrainHeightToolWindow();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void UpdateStatus();
    virtual void InitializeTool();
    virtual void ReadOptionsFromDialog(CUIControl* dialog);
    virtual void WriteOptionsToDialog(CUIControl* dialog);
    virtual void OnMouseMove(int x, int y);
    virtual void OnClick(int x, int y);
    virtual void ContinueToolAction(int x, int y);
    virtual void FinishToolAction(int x, int y);
    virtual void CycleSelection(int x, int y);
    virtual void ContinueToolValueAdjustment(int x, int y);
    virtual void FinishToolValueAdjustment(int x, int y);
    virtual int GetPlacementGridSize();
    virtual void RefreshTerrainAfterHeightChange();
    virtual void RefreshTerrainAndDecorPreview();
    virtual int GetBrushRadius();
    virtual void SetTerrainToolOptionAndRefreshStatus(int option);
    virtual void ApplyBrush(const Point32* cell, Rect32* bounds) = 0;
    virtual void SmoothTerrainHeightCell(int x, int y);
    virtual void RemapTerrainBrushCellCodes();
    TerrainHeightToolWindow(int initialHeightAdjustmentMode, int initialSmoothingEnabled);
    void ApplyTerrainHeightChanges(Rect32* area, int updateValue);
    int& GetBrushArea() { return areaMode; }
    void SetBrushArea(int value) { areaMode = value; }
    __declspec(property(get=GetBrushArea, put=SetBrushArea)) int brushArea;
    void SelectObjectsOfClassAtPoint(int, int) override
    {
    }
    void ForwardSelectionCycle(unsigned int, unsigned int) override
    {
    }

    int heightAdjustmentMode;
    int smoothingEnabled;
    unsigned char* brushCellCodes;
    unsigned char* terrainHeightValues;
    unsigned char* previousTerrainHeights;
    stl::deque<unsigned int> pendingHeightCells;
    Point32 heightSamplePosition;
    Point32 previousBrushCell;
};

class TerrainHeightAdjustmentToolWindow : public TerrainHeightToolWindow
{
public:
    virtual ~TerrainHeightAdjustmentToolWindow();
    virtual void ApplyBrush(const Point32* cell, Rect32* bounds);
    TerrainHeightAdjustmentToolWindow(int adjustmentMode) : TerrainHeightToolWindow(adjustmentMode, 0)
    {
    }
};

class TerrainHeightSmoothingToolWindow : public TerrainHeightToolWindow
{
public:
    virtual ~TerrainHeightSmoothingToolWindow();
    virtual void ApplyBrush(const Point32* cell, Rect32* bounds);
    TerrainHeightSmoothingToolWindow() : TerrainHeightToolWindow(3, 1)
    {
    }
};

class TerrainHeightPaintingToolWindow : public TerrainHeightToolWindow
{
public:
    virtual ~TerrainHeightPaintingToolWindow();
    virtual void ApplyBrush(const Point32* cell, Rect32* bounds);
    TerrainHeightPaintingToolWindow() : TerrainHeightToolWindow(4, 0)
    {
    }
};

// One queued editor edit record.
struct EditorEditRecord
{

    stl::string title;
    stl::string wizard;
    stl::string filename;
    stl::string description;
    int enabled;
};
#pragma pack(pop)

void RefreshEditorToolInterface();
void SwitchEditorTool(CWindow* optionsDialog, CVXToolWnd* replacement);
void __stdcall InvalidateMapRectangle(const Rect32* rectangle);

extern const double kProjectedGeometryHalfUnit;
extern const char* const kToolWindowClassName;
extern int g_lastToolInputFrame;
extern const char g_brushSizeLabel[5];
extern int g_savedTerrainBrushSize;
extern int g_terrainHeightEditValue;
extern CUIControl* g_toolOptionsDialog;
extern TerrainEditHistory* g_undoSystem;
