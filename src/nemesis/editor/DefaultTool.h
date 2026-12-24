#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptClass.h"
#include "ui/Control.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"

class CUIControl;
class CVXDefaultToolWnd;
class CVXMapObj;
class CVXObjectFeedback;
class CVXSettlement;
class Point32;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXDefaultToolWnd : public CVXToolWnd, virtual public CObject
{
public:
    virtual ~CVXDefaultToolWnd();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void UpdateStatus();
    virtual void OnMouseMove(int x, int y);
    virtual void OnClick(int x, int y);
    virtual void ContinueToolAction(int x, int y);
    virtual void FinishToolAction(int x, int y);
    virtual void CycleSelection(int x, int y);
    virtual void ContinueToolValueAdjustment(int x, int y);
    virtual void FinishToolValueAdjustment(int x, int y);
    virtual void SelectObjectsOfClassAtPoint(int x, int y);
    virtual void ForwardSelectionCycle(unsigned int firstArgument, unsigned int secondArgument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXDefaultToolWnd();
    void MoveSelectedObjects(int x, int y);
    void UpdateRectangleSelection(int left, int top, int right, int bottom);
    void DeleteSelectedObjects();
    void MergeSelectionCandidates();
    void SelectObject(CVXMapObj* object);
    void CenterViewOnSelection();
    void DrawToolOverlay(void* target)
    {
    }
    void ReadOptionsFromDialog(CUIControl* dialog)
    {
    }
    void WriteOptionsToDialog(CUIControl* dialog)
    {
    }

    Point32 dragOffset;
    Point32 rectangleSelectionStart;
    Point32 dragPosition;
    ScriptObjectList selectedObjects;
    ScriptObjectList selectionCandidates;
    int holderSelectionMode;
    int selectionToggleEnabled;
    int forceCandidateSelection;
    int dragging;
    int copying;
    CVXMapObj* dragAnchorObject;
    CVXObjectFeedback objectFeedback;
};

// Spatial selection visitor containing an object mask, receiving tool, and class filter.
class ClassSelectionVisitor
{
public:
    ClassSelectionVisitor(CVXDefaultToolWnd* tool, stl::string className);
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    CVXDefaultToolWnd* tool;
    ScriptClassDefinition* classFilter;
};
#pragma pack(pop)

void __stdcall ClearObjectListSelection(ScriptObjectList* objectList);
void DestroySettlementAndBuildings(CVXSettlement* settlement);
void __stdcall HighlightObjectListSelection(ScriptObjectList* objectList);

extern const char* g_cvxItemHolderClassName;
extern const char* g_defaultToolWndClassName;
