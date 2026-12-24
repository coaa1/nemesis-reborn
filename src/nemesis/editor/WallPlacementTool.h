#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/ToolWindow.h"
#include "game/ScriptClass.h"
#include "game/Settlement.h"
#include "ui/Control.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"

class CUIControl;
class CVXMapObj;
class CVXSettlement;
class Point32;
class ScriptClassDefinition;
struct WallPlacementSegment;

#pragma pack(push, 2)
// Wall or gate definition paired with connection points and reference offset.
struct WallPlacementSegment
{

    Point32 connectionPoints[2];
    Point32 referenceOffset;
    ScriptClassDefinition* objectDefinition;
};

class CVXWallPlaceTool : public CVXToolWnd, public CVXObjectFeedback, virtual public CObject
{
public:
    virtual ~CVXWallPlaceTool();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void UpdateStatus();
    virtual void InitializeTool();
    virtual void ReadOptionsFromDialog(CUIControl* dialog);
    virtual void WriteOptionsToDialog(CUIControl* dialog);
    virtual void OnMouseMove(int x, int y);
    virtual void FinishToolAction(int x, int y);
    virtual void FinishToolValueAdjustment(int x, int y);
    virtual void SelectObjectsOfClassAtPoint(int x, int y);
    virtual void ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXWallPlaceTool(stl::string name);
    void UpdateTowerPlacement(Point32 position);
    virtual int CanPlaceObject(CVXMapObj* object);
    void DrawToolOverlay(void* target)
    {
    }
    void OnClick(int x, int y)
    {
    }
    void ContinueToolAction(int x, int y)
    {
    }
    void CycleSelection(int x, int y)
    {
    }
    void ContinueToolValueAdjustment(int x, int y)
    {
    }
    stl::vector<WallPlacementSegment>& GetSegments(int gates)
    {
        // The wall segments and the gate segments are stored back to back.
        return (&wallSegments)[gates];
    }

    stl::vector<WallPlacementSegment> wallSegments;
    stl::vector<WallPlacementSegment> gateSegments;
    stl::vector<ScriptClassDefinition*> towerDefinitions;
    CVXSettlement* placementSettlement;
    int placementChainStarted;
    Point32 connectionAnchor;
    ScriptClassDefinition* selectedTowerDefinition;
    CVXMapObj* wallPreviewObject;
    CVXMapObj* towerPreviewObject;
    CVXMapObj* highlightedTower;
    WallPlacementSegment* selectedSegment;
    Point32 lastMousePosition;
    int placementPlayer;
    int shiftPressed;
    unsigned int selectedEndpoint;
    stl::string placementStatus;
};
#pragma pack(pop)

void __stdcall BuildWallPlacementSegment(ScriptClassDefinition* objectDefinition, WallPlacementSegment* result);

extern const char* g_cVXWallPlaceToolClassName;
extern int g_controlPressed;
