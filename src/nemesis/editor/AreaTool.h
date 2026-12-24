#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/DecorationTool.h"
#include "editor/ToolWindow.h"
#include "game/AdventureArea.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/PropertyDialog.h"
#include "ui/Window.h"

class AreaBoundsVisitor;
class AreaEditHandle;
class CDC;
class CUIControl;
class CUITreeBrowseable;
class CVXAdvArea;
class CVXArea;
class CVXEditAreaToolWnd;
class CVXMapObj;
class CVXPlaceAreaToolWnd;
class CWindow;
class DecorationToolEntry;
class EditorTreeEntry;
class Point32;
class Rect32;

#pragma pack(push, 2)
// Area editing handle containing kind, projected position, and drawing color.
class AreaEditHandle
{
public:
    Rect32* GetBounds(Rect32* bounds);

    int kind;
    Point32 position;
    unsigned int color;
};

class CVXEditAreaToolWnd : public CVXToolWnd, virtual public CObject
{
public:
    virtual ~CVXEditAreaToolWnd();
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void DrawToolOverlay(void* target);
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
    CVXEditAreaToolWnd();
    CVXAdvArea* PickAreaAtPoint(int x, int y);
    void UpdateEditHandles(Point32 cursorPosition, int forceRadiusHandleUpdate);
    void DeleteSelectedArea();
    void SelectArea(CVXAdvArea* area);
    void ReadOptionsFromDialog(CUIControl* dialog) override
    {
    }
    void WriteOptionsToDialog(CUIControl* dialog) override
    {
    }

    CVXAdvArea* hoveredArea;
    CVXAdvArea* selectedArea;
    int hasSelection;
    int isMovingArea;
    int isResizingArea;
    unsigned int resizeHandleIndex;
    stl::vector<AreaEditHandle> editHandles;
};

class CVXPlaceAreaToolWnd : public CVXToolWnd, virtual public CObject
{
public:
    virtual ~CVXPlaceAreaToolWnd();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void DrawToolOverlay(void* target);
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
    CVXPlaceAreaToolWnd(int isCircular);
    void ReadOptionsFromDialog(CUIControl* dialog) override
    {
    }
    void WriteOptionsToDialog(CUIControl* dialog) override
    {
    }

    int isCircular;
    Point32 previewPosition;
};

class AreaEditingEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    explicit AreaEditingEntry(const char* label) : EditorTreeEntry(label)
    {
    }
    AreaEditingEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label, settingsPath)
    {
    }
};

class AreaPlacementEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    AreaPlacementEntry(const char* label, int circular) : EditorTreeEntry(label), isCircular(circular)
    {
    }
    AreaPlacementEntry(const char* label, int circular, const char* settingsPath) : EditorTreeEntry(label, settingsPath), isCircular(circular)
    {
    }

    int isCircular;
};

class DecorationGroupEntry : public EditorTreeEntry
{
public:
    virtual DecorationToolEntry* CreateGroup(const char* label);
    DecorationGroupEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label) { CopyString(dialogIniPath, settingsPath); decorationTypeCount = 0; }

    int decorationTypeCount;
    unsigned int decorationTypes[80];
};

class SharedSourceToolEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateRegisteredEntryWithSharedSource(unsigned int argument);
    SharedSourceToolEntry(const char* label, const char* source) : EditorTreeEntry(label), heightMode(1), settingsFile(source)
    {
        CopyString(dialogIniPath, source);
    }

    int heightMode;
    unsigned char reserved[4];   // allocated by the original, never read or written
    const char* settingsFile;
};

// Visitor context used to invalidate the projected bounds of an edited area.
class AreaBoundsVisitor
{
public:
    virtual void ForwardRectangleInvalidationToBoundWindow(Rect32* rectangle);
    AreaBoundsVisitor() : window(nullptr)
    {
    }

    CWindow* window;
};

// Window notification carrying the newly placed area.
struct AreaEditNotification
{

    unsigned short sourceKind;
    unsigned int sourceId;
    unsigned short type;
    CWindow* source;
    unsigned int notificationCode;
    CVXAdvArea* area;
};
#pragma pack(pop)

void InitializePlaceAreaBoundsVisitor();
void InitializeEditAreaBoundsVisitor();
int InitializeAreaQueryResultsStorage();
void ReleaseAreaQueryResultsStorage();
void RegisterAreaTools(CUITreeBrowseable* parent);
void VisitAreaProjectedBounds(AreaBoundsVisitor* visitor, CVXArea* area, int wholeBounds);
void VisitCollectedAreaProjectedBounds(AreaBoundsVisitor* visitor, int wholeBounds);
void DrawCollectedAreaOverlays(CDC* context);
bool __stdcall CollectEditorArea(CVXMapObj* object);
void CollectEditorAreas();

extern const double kAreaMarkerPickRadius;
extern const char* g_cvxPlaceAreaToolWndClassName;
extern AreaBoundsVisitor g_placeAreaBoundsVisitor;
extern CVXPlaceAreaToolWnd* g_placeAreaToolWindow;
extern stl::vector<CVXArea*> g_areaQueryResults;
extern CVXArea** g_areaQueryResultsEnd;
extern CVXArea** g_areaQueryResultsCapacityEnd;
extern AreaBoundsVisitor g_editAreaBoundsVisitor;
extern CVXEditAreaToolWnd* g_editAreaToolWindow;
extern CUITreeBrowseable* g_editAreasToolItem;
