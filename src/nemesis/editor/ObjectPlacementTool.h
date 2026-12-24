#pragma once
#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/ToolWindow.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "game/Teleport.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/PropertyDialog.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"

class CUIControl;
class CUITreeBrowseable;
class CVXBuilding;
class CVXMapObj;
class CVXTeleport;
class CVXToolWnd;
class EditorTreeEntry;
class Point32;
class Rect32;
class ScriptClassDefinition;

#pragma pack(push, 2)
class CVXObjPlaceTool : public CVXToolWnd, public CVXObjectFeedback, virtual public CObject
{
public:
    virtual ~CVXObjPlaceTool();
    virtual void DrawToolOverlay(void* target);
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
    virtual void SelectObjectsOfClassAtPoint(int x, int y);
    virtual void ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument);
    virtual void OnToolSwitch(CVXToolWnd* nextTool);
    virtual void RefreshPlacementPreview();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXObjPlaceTool(void* objectDefinition);
    virtual int CanPlaceObject(CVXMapObj* object);
    void SaveAndRemovePlacementPreviews();
    void RestorePlacementPreviews();

    ScriptClassDefinition* objectDefinition;
    CVXMapObj* previewObject;
    stl::vector<CVXMapObj*> placementPreviews;
    stl::vector<Point32> placementPoints;
    Point32 savedPreviewPosition;
    Point32 dragOrigin;
    int placementActionState;
    CVXTeleport* pendingTeleport;
    int pendingTeleportTransferred;
};

class DefencePlacementEntry : public EditorTreeEntry
{
public:
    virtual ~DefencePlacementEntry();
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateRegisteredEntryWithOwnedText(const char* text);
    DefencePlacementEntry(const char* label) : EditorTreeEntry(label, "EditorIni/PlaceDefence.ini", 1), groupName(label) {}
    DefencePlacementEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label), groupName() { CopyString(dialogIniPath, settingsPath); groupName = label; }

    unsigned char reserved[4];   // allocated by the original (operator new 0xbc in 0063bb70), never read or written
    stl::string groupName;
};

// Callback context referencing a vector of placement-name and object-definition pairs.
class EditorPlacementEntryCollector
{
public:
    void CollectObjectEntry(stl::string path, void* definition);
    void CollectDefenceEntry(stl::string path, void* definition);

    stl::vector<stl::pair<stl::string, void*>>* entries;
};

// Spatial search filters, two selected buildings, source building, and separation limit.
class SettlementPlacementSearch
{
public:
    int ConsiderBuilding(CVXBuilding* candidate);

    unsigned int objectMask;
    unsigned int playerMask;
    CVXBuilding* firstBuilding;
    CVXBuilding* selectedBuilding;
    CVXBuilding* sourceBuilding;
    int maximumSeparation;
};
#pragma pack(pop)

CVXBuilding* FindNearbySettlementBuilding(CVXBuilding* source);
void PopulateEditorObjectPlacementTree(CUITreeBrowseable* root);
void PopulateEditorDefencePlacementEntries(CUITreeBrowseable* parent, const char* prefix);
CVXMapObj* CreateAndPlaceEditorObject(const Point32* position, ScriptClassDefinition* definition, unsigned int playerIndex, unsigned int option);
void DeleteEditorObject(CVXMapObj* object);
int IsTowerObject(CVXMapObj* object, unsigned int context);
int IsWallObject(CVXMapObj* object, unsigned int context);
Rect32 ApplyObjectOccupancyToTerrain(CVXMapObj* object);

extern const char* g_cvxObjPlaceToolClassName;
extern int g_objectPlacementHorizontalGap;
extern int g_objectPlacementVerticalGap;
extern char g_objectPlacementStatusText[256];
extern int g_objectPlacementPlayer;
