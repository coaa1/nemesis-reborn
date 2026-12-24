#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "ui/Control.h"
#include "ui/PropertyDialog.h"
#include "world/MapObject.h"
#include "world/Visible.h"

class CUIControl;
class CVXMapObj;
class CVXVisibleDecorObj;
class EditorTreeEntry;
class MapResourceData;
class Point32;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXDecorToolWnd : public BrushToolWindow, virtual public CObject
{
public:
    virtual ~CVXDecorToolWnd();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void DrawToolOverlay(void* target);
    virtual void UpdateStatus();
    virtual void InitializeTool();
    virtual void ReadOptionsFromDialog(CUIControl* dialog);
    virtual void WriteOptionsToDialog(CUIControl* dialog);
    virtual void OnMouseMove(int x, int y);
    virtual void OnClick(int x, int y);
    virtual void ContinueToolAction(int x, int y);
    virtual void CycleSelection(int x, int y);
    virtual void ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument);
    virtual int GetPlacementGridSize();
    virtual void InvalidateBrushBounds();
    virtual void RefreshTerrainAfterHeightChange();
    virtual void RefreshTerrainAndDecorPreview();
    virtual int GetBrushRadius();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    static void InvalidateVisibleEntities();
    CVXDecorToolWnd(unsigned int* entries, int entryCount);
    void InvalidateToolOverlay(int x, int y);
    void PaintDecor(int x, int y);
    void EraseDecor(int centerX, int centerY);
    void UpdateDecorPreview(int screenX, int screenY);
    CVXVisibleDecorObj* FindDecorAtPlacementCell();
    void CollectDecorInBrush();
    void UpdateDecorBrushHighlights();
    int GetPlacementWorldX() const { return placementWorldPosition.x; }
    void SetPlacementWorldX(int value) { placementWorldPosition.x = value; }
    int GetPlacementWorldY() const { return placementWorldPosition.y; }
    void SetPlacementWorldY(int value) { placementWorldPosition.y = value; }
    __declspec(property(get=GetPlacementWorldX, put=SetPlacementWorldX)) int placementWorldX;
    __declspec(property(get=GetPlacementWorldY, put=SetPlacementWorldY)) int placementWorldY;
    void FinishToolAction(int x, int y)
    {
    }
    void ContinueToolValueAdjustment(int x, int y)
    {
    }
    void FinishToolValueAdjustment(int x, int y)
    {
    }
    void SelectObjectsOfClassAtPoint(int x, int y)
    {
    }

    int placementProbability;
    unsigned int* decorationChoices;
    int decorationChoiceCount;
    CVXVisibleDecorObj* previewDecor;
    CVXVisibleDecorObj* hoveredDecor;
    unsigned short selectedDecorationId;
    int placementScreenX;
    int placementScreenY;
    Point32 placementWorldPosition;
    unsigned short decorOffsetIndex;
    int deleteMode;
    stl::list<CVXVisibleDecorObj*> brushDecorations;
    stl::list<CVXVisibleDecorObj*> previousBrushDecorations;
};

class DecorationPlacementPreview : public CVXVisibleDecorObj
{
public:
    virtual ~DecorationPlacementPreview() { *ownerSlot = nullptr; }
    DecorationPlacementPreview(const Point32* origin, unsigned int encoded, CVXVisibleDecorObj** owner) : CVXVisibleDecorObj(origin, encoded), ownerSlot(owner) {}

    CVXVisibleDecorObj** ownerSlot;
};

class DecorationToolEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual DecorationToolEntry* CreateGroup(const char* label);
    DecorationToolEntry* CreateAndRegisterChild(const char* label);
    void AddDecorationType(unsigned int decorationType);
    DecorationToolEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label) { CopyString(dialogIniPath, settingsPath); decorationTypeCount = 0; }

    int decorationTypeCount;
    unsigned int decorationTypes[80];
};

// Shared decoration brush mode and placement probability.
struct DecorationDialogSettings
{

    int selectedMode;
    int placementProbability;
};

// Spatial visitor collecting the identifiers of visited units.
struct UnitIdCollector
{
    bool AppendUnitIdentifier(CVXMapObj* object);

    unsigned int objectMask;
    ScriptObjectList unitIds;
};
#pragma pack(pop)

int GetDecorPlacementCoordinates(int screenX, int screenY, Point32* tileOrigin, unsigned short* offsetIndex);
bool IsWithinDecorBrush(int x1, int y1, int x2, int y2, int radius);

extern const double kDecorPlacementFraction;
extern const char* g_cvxVisibleDecorObjClassName;
extern const char* g_decorToolWndClassName;
extern Point32 g_decorPositionOffsets[];
extern const int kDecorPlacementOffsetY[];
extern MapResourceData* g_decorEntityResourceIds[];
extern int* g_decorationDialogSettings;
extern unsigned char g_decorBrushDistances[];
