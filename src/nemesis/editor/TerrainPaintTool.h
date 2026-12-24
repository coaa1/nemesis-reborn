#pragma once
#include "stl/deque.h"
#include "base/Geometry.h"
#include "editor/ToolWindow.h"
#include "ui/Control.h"

class CUIControl;
class Rect32;
class TerrainPaintingEntry;
class TerrainRegionSnapshot;

#pragma pack(push, 2)
class TerrainPaintTool : public BrushToolWindow
{
public:
    virtual ~TerrainPaintTool();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void UpdateStatus();
    virtual void ReadOptionsFromDialog(CUIControl* dialog);
    virtual void WriteOptionsToDialog(CUIControl* dialog);
    virtual void OnClick(int x, int y);
    virtual void ContinueToolAction(int x, int y);
    virtual void FinishToolAction(int x, int y);
    virtual void CycleSelection(int x, int y);
    virtual void ContinueToolValueAdjustment(int x, int y);
    virtual void FinishToolValueAdjustment(int x, int y);
    virtual int GetPlacementGridSize();
    virtual int GetBrushRadius();
    TerrainPaintTool(int* terrainIndices, int count);
    void SelectTerrainInBrowser();
    void SelectTerrainType();
    void PaintTerrain(int x, int y);
    void SelectObjectsOfClassAtPoint(int, int) override
    {
    }
    void ForwardSelectionCycle(unsigned int, unsigned int) override
    {
    }

    int selectedTerrainIndex;
    int selectedTerrainType;
    int lastPaintX;
    int lastPaintY;
    int terrainChoiceCount;
    int terrainChoices[256];
    unsigned char* terrainEditValues;
    unsigned char* terrainEditMask;
};

// Rectangular terrain snapshot owning selectable grid buffers for later restoration.
class TerrainRegionSnapshot
{
public:
    TerrainRegionSnapshot(int left, int top, int right, int bottom, unsigned int value, unsigned int flags);
    int GetDataSize();
    void Restore();
    ~TerrainRegionSnapshot();

    int left;
    int top;
    int right;
    int bottom;
    unsigned int layerFlags;
    unsigned int groupSequence;
    unsigned char* grid64ByteData;
    unsigned char* grid32ByteData;
    unsigned short* grid64WordData;
    unsigned char* grid16BitData;
};

// Terrain undo and redo history with snapshot deques, memory limit, and affected bounds.
class TerrainEditHistory
{
public:
    TerrainEditHistory(unsigned int retainedParameter);
    ~TerrainEditHistory();
    void RecordRegion(int left, int top, int right, int bottom, int startNewGroup, unsigned int argument6);
    void RecordRegionAroundPoint(int centerX, int centerY, int radius, unsigned int startNewGroup, unsigned int argument5);
    int Undo(int processGroup);
    int Redo(int processGroup);
    void DiscardRedoHistory(int amount);

    stl::deque<TerrainRegionSnapshot*> snapshots;
    stl::deque<TerrainRegionSnapshot*> redoSnapshots;
    unsigned int snapshotDataSize;
    unsigned int snapshotDataSizeLimit;
    int undoPosition;
    int snapshotCount;
    Rect32 affectedBounds;
};
#pragma pack(pop)

extern const char* kTreeBrowseableClassName;
extern TerrainPaintingEntry* g_terrainBrowserRoot;
