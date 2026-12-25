#include "editor/AreaTool.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "editor/AreaProperties.h"
#include "editor/MapEditorGame.h"
#include "editor/ToolWindow.h"
#include "game/AdventureArea.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "ui/Browser.h"
#include "ui/MapOutlineRenderer.h"
#include "ui/MapView.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Tree.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
const int kAreaPlacementRadius = 300;
const int kAreaPlacementExtent = 399;
const int kAreaPlacementHalfExtent = 199;
const unsigned int kAreaPreviewColor = 0x7fe0;
const unsigned int kAreaPlacedNotification = 0x1923254d;
const int kSpatialCellSize = 256;
const int kSpatialRowCells = 128;
const unsigned int kAllAreaFlags = ~0u;
const unsigned int kProjectedYScale = 181u;
const int kProjectedYShift = 8;

enum CellOverlap
{
    kCheckObjectPositions = 1,
    kIncludeEntireCell = 2
};

void ClampAreaToWorld(Rect32& area)
{
    if (area.left < g_world->bounds.left)
        area.left = g_world->bounds.left;
    if (area.top < g_world->bounds.top)
        area.top = g_world->bounds.top;
    if (area.right > g_world->bounds.right)
        area.right = g_world->bounds.right;
    if (area.bottom > g_world->bounds.bottom)
        area.bottom = g_world->bounds.bottom;
}

void SelectAreaForEditing(CVXEditAreaToolWnd* tool, CVXAdvArea* area)
{
    if (tool->hasSelection && tool->selectedArea)
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, tool->selectedArea, 1);

    tool->hasSelection = 1;
    tool->isMovingArea = 0;
    tool->isResizingArea = 0;
    tool->selectedArea = area;

    Point32 centerStorage;
    Point32 center = *area->GetCenter(&centerStorage);
    unsigned int height = g_world->SampleHeight(&center);
    center.y = static_cast<int>(static_cast<unsigned int>(center.y) * kProjectedYScale) >> kProjectedYShift;
    center.y = static_cast<int>(static_cast<unsigned int>(center.y) - height);
    tool->UpdateEditHandles(center, 1);
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, tool->selectedArea, 1);
}

void CollectAreasInWorldInline(World* world, RectangleArea& query)
{
    Rect32 bounds;
    query.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);

    int firstColumn = bounds.left / kSpatialCellSize;
    unsigned int lastRow = bounds.bottom / kSpatialCellSize;
    int columnCount = bounds.right / kSpatialCellSize - firstColumn + 1;
    unsigned int firstRow = bounds.top / kSpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
            (firstColumn + 1) * kSpatialCellSize, row * kSpatialCellSize + kSpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowCells + firstColumn + column];
            if (cell.objectFlags)
            {
                int relation = query.ClassifyRectangleOverlap(&cellBounds);
                if (relation == kCheckObjectPositions || relation == kIncludeEntireCell)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == kCheckObjectPositions && !object->position.IsInside(&query.bounds))
                            continue;
                        if (object->dwFlags && !CollectEditorArea(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

enum AreaHandleKind
{
    MoveAreaHandle = 1,
    ResizeAreaHandle = 2
};

const unsigned int kHighlightedAreaColor = 0x7fe0;
const unsigned int kSelectedAreaColor = 0x7fff;
const unsigned int kSolidHandlePattern = 0xffff;
const int kHandleCircleRadius = 7;
const int kHandleBoxHalfSize = 6;
const int kHandleBoxSize = 13;
const int kHandleInvalidationSize = 16;
const int kMinimumRectangleExtent = 32;
const int kMinimumCircleRadius = 16;
const unsigned int kLastRectangleResizeHandle = 8;
const double kHandlePickRadius = 8.0;
const unsigned int kAllAreaTypes = ~0u;

double AreaPointDistance(int x, int y, int otherX, int otherY)
{
    unsigned int deltaX = static_cast<unsigned int>(x) - static_cast<unsigned int>(otherX);
    unsigned int deltaY = static_cast<unsigned int>(y) - static_cast<unsigned int>(otherY);
    int squaredDistance = static_cast<int>(deltaX * deltaX + deltaY * deltaY);
    return sqrt(static_cast<double>(squaredDistance));
}

bool AreaContainsPoint(const CVXArea& area, const Point32& point)
{
    if (area.isCircular)
    {
        return AreaPointDistance(point.x, point.y, area.circle.center.x, area.circle.center.y) <= area.circle.radius;
    }

    const Rect32& bounds = area.rectangle.bounds;
    return point.x >= bounds.left && point.x <= bounds.right &&
           point.y >= bounds.top && point.y <= bounds.bottom;
}

void BuildAreaOutline(const CVXArea& area, stl::vector<Point32>& points)
{
    if (area.isCircular)
    {
        BuildProjectedWorldCircleOutline(area.circle.center.x, area.circle.center.y, area.circle.radius, &points);
        return;
    }

    const Rect32& bounds = area.rectangle.bounds;
    BuildProjectedWorldRectangleOutline(bounds.left, bounds.top, bounds.right, bounds.bottom, &points);
}

void InvalidateAreaHandlePosition(const AreaEditHandle& handle)
{
    Rect32 bounds;
    bounds.SetPositionAndSize(0, 0, kHandleInvalidationSize, kHandleInvalidationSize);
    bounds.MoveCenterTo(&handle.position);
    Rect32 invalidatedBounds = bounds;
    InvalidateMapRectangle(&invalidatedBounds);
}

void ClampAreaToMinimumSize(CVXArea& area)
{
    if (area.isCircular)
    {
        if (area.circle.radius <= kMinimumCircleRadius)
        {
            area.circle.radius = kMinimumCircleRadius;
        }
        return;
    }

    Rect32& bounds = area.rectangle.bounds;
    int height = static_cast<int>(static_cast<unsigned int>(bounds.bottom) -
                                  static_cast<unsigned int>(bounds.top) + 1u);
    if (height <= kMinimumRectangleExtent)
    {
        height = kMinimumRectangleExtent;
    }
    int width = static_cast<int>(static_cast<unsigned int>(bounds.right) -
                                 static_cast<unsigned int>(bounds.left) + 1u);
    if (width <= kMinimumRectangleExtent)
    {
        width = kMinimumRectangleExtent;
    }
    bounds.right = static_cast<int>(static_cast<unsigned int>(bounds.left) +
                                    static_cast<unsigned int>(width) - 1u);
    bounds.bottom = static_cast<int>(static_cast<unsigned int>(bounds.top) +
                                     static_cast<unsigned int>(height) - 1u);
}

const unsigned int kInsertAreaCategory = 3;
const unsigned int kInsertAreaTool = 2;
const unsigned int kAreaOutlineColor = 0x6318;
const int kHandleInset = 7;
const int kHandleExtent = 15;

void VisitProjectedShapeBounds(
    AreaBoundsVisitor* visitor, CVXArea* area, int wholeBounds, stl::vector<Rect32>& edges)
{
    if (wholeBounds)
    {
        Rect32 projectedBounds;
        if (area->isCircular)
        {
            projectedBounds = *ComputeProjectedRadiusBounds(
                &projectedBounds, area->circle.center.x, area->circle.center.y, area->circle.radius);
        }
        else
        {
            const Rect32& rectangle = area->rectangle.bounds;
            projectedBounds = *ComputeProjectedWorldRectangleBounds(
                &projectedBounds, rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
        }
        visitor->ForwardRectangleInvalidationToBoundWindow(&projectedBounds);
        return;
    }

    if (area->isCircular)
    {
        BuildProjectedWorldCircleEdgeBounds(
            area->circle.center.x, area->circle.center.y, area->circle.radius, &edges);
    }
    else
    {
        const Rect32& rectangle = area->rectangle.bounds;
        BuildProjectedWorldRectangleEdgeBounds(
            rectangle.left, rectangle.top, rectangle.right, rectangle.bottom, &edges);
    }

    for (unsigned int index = 0; index < edges.size(); ++index)
    {
        visitor->ForwardRectangleInvalidationToBoundWindow(&edges[index]);
    }
}

enum
{
    kInitialRectangleMaximum = 399,
    kInitialRectangleCenterOffset = 199
};

const unsigned int kAllAreaFilter = ~0u;

class AreaToolTreeBrowser : public CBrowser, public CCommonTreeBox
{
public:
    const char* GetClassName() override;
    void* CastTo(const char* className) override;
};

enum
{
    kProjectedYFractionBits = 8,
    kPropertyDialogControlId = 0x1007f,
    kPropertyDialogFlags = 3
};

void SelectPlacedArea(CVXEditAreaToolWnd& tool, CVXAdvArea* area)
{
    if (tool.hasSelection && tool.selectedArea)
    {
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, tool.selectedArea, 1);
    }
    tool.hasSelection = 1;
    tool.isMovingArea = 0;
    tool.isResizingArea = 0;
    tool.selectedArea = area;

    Point32 center;
    Point32 position = *area->GetCenter(&center);
    int height = g_world->SampleHeight(&position);
    position.y = static_cast<int>(static_cast<unsigned int>(position.y) * kProjectedYScale)
        >> kProjectedYFractionBits;
    position.y -= height;
    tool.UpdateEditHandles(position, 1);
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, tool.selectedArea, 1);
}

#pragma intrinsic(sqrt)

#pragma float_control(precise, off)

enum RectangleResizeHandle
{
    NoResizeHandle = 0,
    TopLeftHandle = 1,
    TopRightHandle = 2,
    BottomRightHandle = 3,
    BottomLeftHandle = 4,
    TopHandle = 5,
    RightHandle = 6,
    BottomHandle = 7,
    LeftHandle = 8
};

const int kHandleInvalidationExtent = kHandleInvalidationSize - 1;

void ResizeCircleToPoint(Circle& circle, const Point32& position)
{
    const int deltaX = position.x - circle.center.x;
    const int deltaY = position.y - circle.center.y;
    const unsigned int squaredDistance = static_cast<unsigned int>(deltaX) * static_cast<unsigned int>(deltaX)
        + static_cast<unsigned int>(deltaY) * static_cast<unsigned int>(deltaY);
    circle.radius = static_cast<int>(sqrt(static_cast<double>(static_cast<int>(squaredDistance))));
}

union AreaActionScratch
{
    Rect32 handleBounds;
    Point32 resizePosition;

    AreaActionScratch() : handleBounds()
    {
    }
};

void InvalidateAreaEditHandles(const stl::vector<AreaEditHandle>& handles, Rect32& bounds, bool moving)
{
    for (unsigned int index = 0; index < handles.size(); ++index)
    {
        if (moving)
        {
            bounds.SetPositionAndSize(0, 0, kHandleInvalidationSize, kHandleInvalidationSize);
        }
        else
        {
            bounds = Rect32(0, 0, kHandleInvalidationExtent, kHandleInvalidationExtent);
        }
        bounds.MoveCenterTo(&handles[index].position);
        Rect32 invalidBounds = bounds;
        InvalidateMapRectangle(&invalidBounds);
    }
}

void MoveAreaBoundsToPoint(CVXArea& area, const Point32& center)
{
    if (area.isCircular)
    {
        area.circle.center.x = center.x;
        area.circle.center.y = center.y;
    }
    else
    {
        Rect32& bounds = area.rectangle.bounds;
        int deltaX = center.x - (bounds.right + bounds.left) / 2;
        int deltaY = center.y - (bounds.bottom + bounds.top) / 2;
        bounds.right += deltaX;
        bounds.left += deltaX;
        bounds.top += deltaY;
        bounds.bottom += deltaY;
    }
}

constexpr int kAreaHandleSize = 16;
constexpr int kMinimumAreaRadius = 16;
constexpr int kMinimumAreaExtent = 32;
constexpr unsigned int kAreaHandleColor = 0x7fff;
constexpr int kTerrainProjectionScale = 181;
constexpr int kTerrainProjectionShift = 8;
constexpr unsigned int kDeleteAreaAction = 0x14;
constexpr unsigned int kShowAreaAction = 0x15;

Point32 ClampAreaPoint(Point32 point, const Rect32& bounds)
{
    if (point.x < bounds.left)
        point.x = bounds.left;
    if (point.x > bounds.right)
        point.x = bounds.right;
    if (point.y < bounds.top)
        point.y = bounds.top;
    if (point.y > bounds.bottom)
        point.y = bounds.bottom;
    return point;
}

void ProjectAreaHandle(AreaEditHandle& handle, Point32& position)
{
    int height = g_world->SampleHeight(&position);
    handle.position.x = position.x;
    handle.position.y = (position.y * kTerrainProjectionScale >> kTerrainProjectionShift) - height;
}

void AppendAreaResizeHandle(stl::vector<AreaEditHandle>& handles, Point32 position)
{
    position = ClampAreaPoint(position, g_world->bounds);
    AreaEditHandle handle;
    handle.color = kAreaHandleColor;
    ProjectAreaHandle(handle, position);
    handle.kind = ResizeAreaHandle;
    handles.push_back(handle);
}

bool AreaContainsPoint(const CVXAdvArea* area, const Point32& point)
{
    if (!area)
        return false;
    if (area->isCircular)
    {
        unsigned int horizontalDistance = static_cast<unsigned int>(point.x) - area->circle.center.x;
        unsigned int verticalDistance = static_cast<unsigned int>(point.y) - area->circle.center.y;
        int distanceSquared = static_cast<int>(
            horizontalDistance * horizontalDistance + verticalDistance * verticalDistance);
        return area->circle.radius >= sqrt(static_cast<double>(distanceSquared));
    }
    const Rect32& bounds = area->rectangle.bounds;
    return point.x >= bounds.left && point.x <= bounds.right &&
           point.y >= bounds.top && point.y <= bounds.bottom;
}

enum
{
    kSpatialCellsPerRow = 128,
    kPartialCellOverlap = 1,
    kWholeCellOverlap = 2,
    kCircleEditHandle = 1,
    kSquareEditHandle = 2,
    kHandleRadius = 7,
    kHandleHalfSize = 6,
    kHandleSize = 13,
    kHoveredAreaColor = 0x7fe0,
    kInitialAreaRadius = 300,
    kInitialAreaRadiusSquared = 90000,
    kInitialRectangleEdge = 399,
    kInitialRectangleHalfEdge = 199,
    kAreaCreatedNotification = 0x1923254d,
    kPropertyDialogResource = 0x1007f,
    kPropertyDialogWindowProperty = 3
};

void InvalidateAreaEditHandles(const stl::vector<AreaEditHandle>& handles, bool moving)
{
    for (unsigned int index = 0; index < handles.size(); ++index)
    {
        Rect32 bounds;
        if (moving)
        {
            bounds.SetPositionAndSize(0, 0, 16, 16);
        }
        else
        {
            bounds = Rect32(0, 0, 15, 15);
        }
        bounds.MoveCenterTo(&handles[index].position);
        Rect32 invalidBounds = bounds;
        InvalidateMapRectangle(&invalidBounds);
    }
}
}

const char* CVXPlaceAreaToolWnd::GetClassName()
{
    return g_cvxPlaceAreaToolWndClassName;
}

void* CVXPlaceAreaToolWnd::CastTo(const char* className)
{
    if (className == g_cvxPlaceAreaToolWndClassName)
        return this;
    return CVXToolWnd::CastTo(className);
}

const char* CVXEditAreaToolWnd::GetClassName()
{
    return g_cvxEditAreaToolWndClassName;
}

void* CVXEditAreaToolWnd::CastTo(const char* className)
{
    if (className == g_cvxEditAreaToolWndClassName)
    {
        return this;
    }
    return CVXToolWnd::CastTo(className);
}

void InitializePlaceAreaBoundsVisitor()
{
    new (&g_placeAreaBoundsVisitor) AreaBoundsVisitor;
}

void AreaBoundsVisitor::ForwardRectangleInvalidationToBoundWindow(Rect32* rectangle)
{
    if (window)
    {
        InvalidateMapRectangle(rectangle);
    }
}

void InitializeEditAreaBoundsVisitor()
{
    new (&g_editAreaBoundsVisitor) AreaBoundsVisitor;
}

int InitializeAreaQueryResultsStorage()
{
    new (&g_areaQueryResults) stl::vector<CVXArea*>;
    return atexit(ReleaseAreaQueryResultsStorage);
}

void ReleaseAreaQueryResultsStorage()
{
    g_areaQueryResults.~vector();
}

void RegisterAreaTools(CUITreeBrowseable* parent)
{
    EditorTreeEntry* category = new EditorTreeEntry("Area", kEmptyTextLiteral);
    RegisterEditorObject(category);
    g_editorToolsTree->InsertNode(category, parent, kInsertAreaCategory);

    AreaPlacementEntry* circular = new AreaPlacementEntry("Place circular area", 1, kEmptyTextLiteral);
    CUITreeBrowseable* registeredCircular = static_cast<CUITreeBrowseable*>(RegisterEditorObject(circular));
    g_editorToolsTree->InsertNode(registeredCircular, category, kInsertAreaTool);

    AreaPlacementEntry* rectangular = new AreaPlacementEntry("Place rectangular area", 0, kEmptyTextLiteral);
    CUITreeBrowseable* registeredRectangular = static_cast<CUITreeBrowseable*>(RegisterEditorObject(rectangular));
    g_editorToolsTree->InsertNode(registeredRectangular, category, kInsertAreaTool);

    g_editAreasToolItem = new AreaEditingEntry("Edit areas", kEmptyTextLiteral);
    g_editorToolsTree->InsertNode(g_editAreasToolItem, category, kInsertAreaTool);
    RegisterEditorObject(g_editAreasToolItem);
}

void AreaPlacementEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    CVXPlaceAreaToolWnd* placementTool = new CVXPlaceAreaToolWnd(isCircular);
    SwitchEditorTool(propertyDialog, placementTool);
}

void AreaEditingEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    SwitchEditorTool(propertyDialog, new CVXEditAreaToolWnd);
}

CVXPlaceAreaToolWnd::CVXPlaceAreaToolWnd(int isCircular) : CVXToolWnd(), isCircular(isCircular)
{
    g_placeAreaToolWindow = this;
    previewPosition.x = 0;
    previewPosition.y = 0;
    g_areaQueryResults.clear();
    unsigned int filter = kAllAreaFlags;
    RectangleArea query(g_world->bounds);
    g_world->CollectAreasInRectangle(&query, &filter);
}

void CVXPlaceAreaToolWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
}

void CVXPlaceAreaToolWnd::DrawToolOverlay(void* target)
{
    CDC* renderer = static_cast<CDC*>(target);
    DrawCollectedAreaOverlays(renderer);
    stl::vector<Point32> points;
    if (isCircular)
    {
        BuildProjectedWorldCircleOutline(previewPosition.x, previewPosition.y, kAreaPlacementRadius, &points);
        DrawClosedPolylineAndReleasePoints(renderer, points, kAreaPreviewColor);
        return;
    }

    Rect32 area(previewPosition.x - kAreaPlacementHalfExtent, previewPosition.y - kAreaPlacementHalfExtent,
        previewPosition.x - kAreaPlacementHalfExtent + kAreaPlacementExtent,
        previewPosition.y - kAreaPlacementHalfExtent + kAreaPlacementExtent);
    ClampAreaToWorld(area);
    DrawProjectedWorldRectangleOutline(target, area.left, area.top, area.right, area.bottom, kAreaPreviewColor);
}

void CVXPlaceAreaToolWnd::OnMouseMove(int x, int y)
{
    stl::vector<Rect32> edgeBounds;
    if (isCircular)
    {
        BuildProjectedWorldCircleEdgeBounds(previewPosition.x, previewPosition.y, kAreaPlacementRadius, &edgeBounds);
    }
    else
    {
        Rect32 area(0, 0, kAreaPlacementExtent, kAreaPlacementExtent);
        Point32 center;
        area.GetCenter(&center);
        area.Offset(previewPosition.x - center.x, previewPosition.y - center.y);
        ClampAreaToWorld(area);
        BuildProjectedWorldRectangleEdgeBounds(area.left, area.top, area.right, area.bottom, &edgeBounds);
    }
    for (const Rect32& bounds : edgeBounds)
        InvalidateMapRectangle(&bounds);

    Point32 positionStorage;
    Point32* position = UnprojectTerrainPoint(&positionStorage, x, y);
    previewPosition = *position;
    if (isCircular)
    {
        BuildProjectedWorldCircleEdgeBounds(position->x, position->y, kAreaPlacementRadius, &edgeBounds);
    }
    else
    {
        Rect32 area(0, 0, kAreaPlacementExtent, kAreaPlacementExtent);
        area.Offset(previewPosition.x - kAreaPlacementHalfExtent, previewPosition.y - kAreaPlacementHalfExtent);
        ClampAreaToWorld(area);
        BuildProjectedWorldRectangleEdgeBounds(area.left, area.top, area.right, area.bottom, &edgeBounds);
    }
    for (const Rect32& bounds : edgeBounds)
        InvalidateMapRectangle(&bounds);
}

void CVXPlaceAreaToolWnd::OnClick(int x, int y)
{
    Point32 positionStorage;
    Point32* position = UnprojectTerrainPoint(&positionStorage, x, y);
    const short centerX = static_cast<short>(position->x);
    const short centerY = static_cast<short>(position->y);
    // The original never initializes this pointer; it shares the stack slot x arrived in.
    CVXMapObj* object = reinterpret_cast<CVXMapObj*>(x);
    g_objectClassRegistry->CreateObjectByName("AdvArea", &object);
    CObject* interfaceObject = object;
    if (!interfaceObject)
    {
        return;
    }
    CVXAdvArea* area = static_cast<CVXAdvArea*>(interfaceObject->CastTo(kAdventureAreaClassName));
    if (!area)
    {
        return;
    }
    area->SetPlayer(g_game->currentPlayer->playerIndex);
    Point32 center(centerX, centerY);
    area->SetPosition(&center, 1, 1);
    area->isCircular = isCircular;
    if (isCircular)
    {
        area->circle.center.x = centerX;
        area->circle.center.y = centerY;
        area->circle.radius = kAreaPlacementRadius;
        area->circle.radiusSquared = kAreaPlacementRadius * kAreaPlacementRadius;
    }
    else
    {
        Rect32 bounds(0, 0, kInitialRectangleMaximum, kInitialRectangleMaximum);
        bounds.Offset(centerX - kInitialRectangleCenterOffset, centerY - kInitialRectangleCenterOffset);
        RectangleArea rectangle(bounds);
        area->rectangle = rectangle;
    }
    unsigned int filter = kAllAreaFilter;
    g_areaQueryResults.clear();
    {
        RectangleArea query(&g_world->bounds);
        g_world->CollectAreasInRectangle(&query, &filter);
    }
    VisitCollectedAreaProjectedBounds(&g_placeAreaBoundsVisitor, 1);
    AddAreaToPropertyBrowser(area);
    g_uiRootWindow->PostNotification(this, kAreaPlacedNotification, reinterpret_cast<unsigned int>(area), 0, 0);
    MarkEditorModified();
}

int CVXPlaceAreaToolWnd::HandleEvent(void* event)
{
    AreaEditNotification* notification = static_cast<AreaEditNotification*>(event);
    if (notification->notificationCode != kAreaPlacedNotification)
    {
        return CVXToolWnd::HandleEvent(event);
    }

    static_cast<AreaToolTreeBrowser*>(g_editorToolsTree)->SelectNode(
        g_editAreasToolItem ? &g_editAreasToolItem->treeLinks : nullptr);
    CObject* currentTool = g_currentEditorTool;
    if (!currentTool)
    {
        return CVXToolWnd::HandleEvent(event);
    }

    CVXEditAreaToolWnd* editTool =
        static_cast<CVXEditAreaToolWnd*>(currentTool->CastTo(g_cvxEditAreaToolWndClassName));
    if (editTool)
    {
        SelectPlacedArea(*editTool, notification->area);
    }
    return CVXToolWnd::HandleEvent(event);
}

CVXEditAreaToolWnd::CVXEditAreaToolWnd() : CVXToolWnd(), editHandles()
{
    g_editAreaToolWindow = this;
    selectedArea = nullptr;
    hoveredArea = nullptr;
    g_areaQueryResults.clear();
    RectangleArea query(g_world->bounds);
    unsigned int areaFilter = kAllAreaTypes;
    g_world->CollectAreasInRectangle(&query, &areaFilter);
    hasSelection = false;
    isMovingArea = false;
    isResizingArea = false;
    resizeHandleIndex = 0;
}

void CVXEditAreaToolWnd::DrawToolOverlay(void* target)
{
    CDC* renderer = static_cast<CDC*>(target);
    stl::vector<Point32> points;
    DrawCollectedAreaOverlays(renderer);

    if (hoveredArea)
    {
        BuildAreaOutline(*hoveredArea, points);
        DrawClosedPolylineAndReleasePoints(renderer, points, kHighlightedAreaColor);
    }

    if (!hasSelection)
    {
        return;
    }
    if (selectedArea)
    {
        BuildAreaOutline(*selectedArea, points);
        DrawClosedPolylineAndReleasePoints(renderer, points, kSelectedAreaColor);
    }

    for (unsigned int index = 0; index < editHandles.size(); ++index)
    {
        const AreaEditHandle& handle = editHandles[index];
        if (handle.kind == MoveAreaHandle)
        {
            renderer->DrawCircle(handle.position.x, static_cast<unsigned short>(handle.position.y),
                                 kHandleCircleRadius, handle.color);
        }
        else if (handle.kind == ResizeAreaHandle)
        {
            Rect16 bounds;
            bounds.left = static_cast<short>(handle.position.x - kHandleBoxHalfSize);
            bounds.top = static_cast<short>(handle.position.y - kHandleBoxHalfSize);
            bounds.right = static_cast<short>(bounds.left + kHandleBoxSize);
            bounds.bottom = static_cast<short>(bounds.top + kHandleBoxSize);
            renderer->DrawRect(&bounds, handle.color, kSolidHandlePattern);
        }
    }
}

CVXAdvArea* CVXEditAreaToolWnd::PickAreaAtPoint(int x, int y)
{
    Point32 worldPosition;
    UnprojectTerrainPoint(&worldPosition, x, y);
    if (hasSelection)
    {
        unsigned int index = 0;
        for (; index < editHandles.size(); ++index)
        {
            const Point32& position = editHandles[index].position;
            if (!(CalculateEuclideanDistance(x, y, position.x, position.y) > kHandlePickRadius))
            {
                break;
            }
        }
        if (index < editHandles.size())
        {
            return nullptr;
        }
    }

    CVXAdvArea* candidate = hoveredArea;
    if (candidate && AreaContainsPoint(*candidate, worldPosition) && candidate != selectedArea)
    {
        return candidate;
    }

    unsigned int areaCount = g_areaQueryResults.size();
    if (!candidate)
    {
        for (unsigned int index = 0; index < areaCount; ++index)
        {
            if (AreaContainsPoint(*g_areaQueryResults[index], worldPosition))
            {
                return static_cast<CVXAdvArea*>(g_areaQueryResults[index]);
            }
        }
        return nullptr;
    }

    unsigned int firstMatch = 0;
    while (firstMatch < areaCount && !AreaContainsPoint(*g_areaQueryResults[firstMatch], worldPosition))
    {
        ++firstMatch;
    }
    if (firstMatch == areaCount)
    {
        return nullptr;
    }

    unsigned int currentIndex = 0;
    while (currentIndex < areaCount && g_areaQueryResults[currentIndex] != candidate)
    {
        ++currentIndex;
    }
    for (unsigned int checked = 0; checked < areaCount; ++checked)
    {
        ++currentIndex;
        candidate = static_cast<CVXAdvArea*>(g_areaQueryResults[currentIndex % areaCount]);
        if (candidate && AreaContainsPoint(*candidate, worldPosition))
        {
            return candidate;
        }
    }
    return candidate;
}

void CVXEditAreaToolWnd::OnMouseMove(int x, int y)
{
    Point32 worldPosition;
    UnprojectTerrainPoint(&worldPosition, x, y);
    if (hasSelection)
    {
        for (unsigned int index = 0; index < editHandles.size(); ++index)
        {
            AreaEditHandle& handle = editHandles[index];
            Rect32 bounds;
            InvalidateMapRectangle(handle.GetBounds(&bounds));
        }

        if (selectedArea->isCircular)
        {
            Point32 cursorPosition = {x, y};
            UpdateEditHandles(cursorPosition, false);
        }
        for (unsigned int index = 0; index < editHandles.size(); ++index)
        {
            AreaEditHandle& handle = editHandles[index];
            handle.color = kSelectedAreaColor;
        }
        for (unsigned int index = 0; index < editHandles.size(); ++index)
        {
            AreaEditHandle& handle = editHandles[index];
            if (!(AreaPointDistance(x, y, handle.position.x, handle.position.y) > kAreaMarkerPickRadius))
            {
                handle.color = kHighlightedAreaColor;
                break;
            }
        }
        for (unsigned int index = 0; index < editHandles.size(); ++index)
        {
            const AreaEditHandle& handle = editHandles[index];
            InvalidateAreaHandlePosition(handle);
        }
    }

    CVXAdvArea* area = PickAreaAtPoint(x, y);
    if (!area)
    {
        if (hoveredArea)
        {
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, hoveredArea, false);
        }
        hoveredArea = nullptr;
        return;
    }
    if (area == hoveredArea)
    {
        return;
    }
    if (hoveredArea)
    {
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, hoveredArea, false);
    }
    hoveredArea = area;
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, area, false);
}

Rect32* AreaEditHandle::GetBounds(Rect32* bounds)
{
    bounds->left = position.x - kHandleInset;
    bounds->top = position.y - kHandleInset;
    bounds->right = bounds->left + kHandleExtent;
    bounds->bottom = bounds->top + kHandleExtent;
    return bounds;
}

void CVXEditAreaToolWnd::OnClick(int x, int y)
{
    if (hasSelection)
    {
        resizeHandleIndex = 0;
        unsigned int nearestHandle = 0;
        for (; nearestHandle < editHandles.size(); ++nearestHandle)
        {
            const Point32& position = editHandles[nearestHandle].position;
            if (!(CalculateEuclideanDistance(x, y, position.x, position.y) > kHandlePickRadius))
            {
                break;
            }
        }
        if (nearestHandle < editHandles.size())
        {
            if (editHandles[nearestHandle].kind == MoveAreaHandle)
            {
                isMovingArea = true;
            }
            else if (editHandles[nearestHandle].kind == ResizeAreaHandle)
            {
                isResizingArea = true;
            }
        }
        if (isResizingArea)
        {
            if (!selectedArea->isCircular)
            {
                unsigned int index = 1;
                for (; index <= kLastRectangleResizeHandle; ++index)
                {
                    const Point32& position = editHandles[index].position;
                    if (!(AreaPointDistance(x, y, position.x, position.y) > kHandlePickRadius))
                    {
                        break;
                    }
                }
                resizeHandleIndex = index;
            }
            return;
        }
        if (isMovingArea)
        {
            return;
        }
    }

    if (!hoveredArea)
    {
        if (selectedArea)
        {
            for (unsigned int index = 0; index < editHandles.size(); ++index)
            {
                AreaEditHandle& handle = editHandles[index];
                Rect32 bounds;
                InvalidateMapRectangle(handle.GetBounds(&bounds));
            }
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, true);
            selectedArea = nullptr;
            isResizingArea = false;
            isMovingArea = false;
            hasSelection = false;
        }
        return;
    }

    if (selectedArea)
    {
        ClampAreaToMinimumSize(*selectedArea);
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, true);
    }
    selectedArea = hoveredArea;
    CVXAdvArea* area = PickAreaAtPoint(x, y);
    if (!area)
    {
        if (hoveredArea)
        {
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, hoveredArea, false);
        }
        hoveredArea = nullptr;
    }
    else if (hoveredArea != area)
    {
        if (hoveredArea)
        {
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, hoveredArea, false);
        }
        hoveredArea = area;
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, area, false);
    }

    hasSelection = true;
    isMovingArea = false;
    isResizingArea = false;
    Point32 cursorPosition = {x, y};
    UpdateEditHandles(cursorPosition, false);
    for (unsigned int index = 0; index < editHandles.size(); ++index)
    {
        const AreaEditHandle& handle = editHandles[index];
        InvalidateAreaHandlePosition(handle);
    }
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, true);
}

void CVXEditAreaToolWnd::ContinueToolAction(int x, int y)
{
    if (!hasSelection)
    {
        return;
    }
    AreaActionScratch scratch;
    Point32 cursor;
    UnprojectTerrainPoint(&cursor, x, y);
    if (isMovingArea && selectedArea)
    {
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
        selectedArea->SetPosition(&cursor, 1, 1);
        MoveAreaBoundsToPoint(*selectedArea, cursor);
        for (int pass = 0; pass < 2; ++pass)
        {
            InvalidateAreaEditHandles(editHandles, scratch.handleBounds, true);
            if (pass == 0)
            {
                UpdateEditHandles(Point32(x, y), 1);
            }
        }
        VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
    }
    if (!isResizingArea || !selectedArea)
    {
        return;
    }
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
    if (selectedArea->isCircular)
    {
        UnprojectTerrainPoint(&scratch.resizePosition, x, y);
        ResizeCircleToPoint(selectedArea->circle, scratch.resizePosition);
    }
    else
    {
        UnprojectTerrainPoint(&scratch.resizePosition, x, y);
        Rect32& bounds = selectedArea->rectangle.bounds;
        switch (resizeHandleIndex)
        {
        case TopLeftHandle:
            bounds.left = scratch.resizePosition.x;
            bounds.top = scratch.resizePosition.y;
            break;
        case TopRightHandle:
            bounds.right = scratch.resizePosition.x;
            bounds.top = scratch.resizePosition.y;
            break;
        case BottomRightHandle:
            bounds.right = scratch.resizePosition.x;
            bounds.bottom = scratch.resizePosition.y;
            break;
        case BottomLeftHandle:
            bounds.left = scratch.resizePosition.x;
            bounds.bottom = scratch.resizePosition.y;
            break;
        case TopHandle:
            bounds.top = scratch.resizePosition.y;
            break;
        case RightHandle:
            bounds.right = scratch.resizePosition.x;
            break;
        case BottomHandle:
            bounds.bottom = scratch.resizePosition.y;
            break;
        case LeftHandle:
            bounds.left = scratch.resizePosition.x;
            break;
        }
        if (bounds.right <= bounds.left)
        {
            const unsigned int horizontalFlip[] =
            {
                NoResizeHandle, TopRightHandle, TopLeftHandle, BottomLeftHandle, BottomRightHandle,
                NoResizeHandle, LeftHandle, NoResizeHandle, RightHandle
            };
            resizeHandleIndex = horizontalFlip[resizeHandleIndex];
        }
        if (bounds.bottom <= bounds.top)
        {
            const unsigned int verticalFlip[] =
            {
                NoResizeHandle, BottomLeftHandle, BottomRightHandle, TopRightHandle, TopLeftHandle,
                BottomHandle, NoResizeHandle, TopHandle, NoResizeHandle
            };
            resizeHandleIndex = verticalFlip[resizeHandleIndex];
        }
        if (bounds.right < bounds.left)
        {
            stl::swap(bounds.left, bounds.right);
        }
        if (bounds.bottom < bounds.top)
        {
            stl::swap(bounds.top, bounds.bottom);
        }
    }
    for (int pass = 0; pass < 2; ++pass)
    {
        InvalidateAreaEditHandles(editHandles, scratch.handleBounds, false);
        if (pass == 0)
        {
            UpdateEditHandles(Point32(x, y), 1);
        }
    }
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
}

void CVXEditAreaToolWnd::FinishToolAction(int x, int y)
{
    isResizingArea = 0;
    isMovingArea = 0;
    if (!selectedArea)
        return;

    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
    for (unsigned int index = 0; index < editHandles.size(); ++index)
    {
        const AreaEditHandle& handle = editHandles[index];
        Rect32 rectangle;
        rectangle.SetPositionAndSize(0, 0, kAreaHandleSize, kAreaHandleSize);
        rectangle.MoveCenterTo(&handle.position);
        Rect32 boundsCopy = rectangle;
        InvalidateMapRectangle(&boundsCopy);
    }
    if (selectedArea->isCircular)
    {
        selectedArea->circle.radius = stl::max(selectedArea->circle.radius, kMinimumAreaRadius);
    }
    else
    {
        Rect32& bounds = selectedArea->rectangle.bounds;
        int height = stl::max(bounds.bottom - bounds.top + 1, kMinimumAreaExtent);
        int width = stl::max(bounds.right - bounds.left + 1, kMinimumAreaExtent);
        bounds.right = width + bounds.left - 1;
        bounds.bottom = height + bounds.top - 1;
    }

    UpdateEditHandles(Point32{x, y}, 1);
    for (unsigned int index = 0; index < editHandles.size(); ++index)
    {
        const AreaEditHandle& handle = editHandles[index];
        Rect32 rectangle;
        rectangle.SetPositionAndSize(0, 0, kAreaHandleSize, kAreaHandleSize);
        rectangle.MoveCenterTo(&handle.position);
        Rect32 boundsCopy = rectangle;
        InvalidateMapRectangle(&boundsCopy);
    }
    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
}

void CVXEditAreaToolWnd::CycleSelection(int x, int y)
{
    Point32 position;
    UnprojectTerrainPoint(&position, x, y);
    CVXAdvArea* selected = selectedArea;
    bool selectedContainsPoint = AreaContainsPoint(selected, position);
    CVXAdvArea* hovered = hoveredArea;
    bool hoveredContainsPoint = AreaContainsPoint(hovered, position);
    if (selected && selectedContainsPoint)
    {
        ShowSelectedMapAreaInExplorer(selected);
        return;
    }
    if (hovered && hoveredContainsPoint)
    {
        ShowSelectedMapAreaInExplorer(hovered);
        return;
    }
    CVXToolWnd::RefreshSelectedToolInterface();
}

void CVXEditAreaToolWnd::UpdateEditHandles(Point32 cursorPosition, int forceRadiusHandleUpdate)
{
    int cursorX = cursorPosition.x;
    if (cursorX < g_mapView->viewport.left)
        cursorX = g_mapView->viewport.left;
    else if (cursorX > g_mapView->viewport.right)
        cursorX = g_mapView->viewport.right;
    int cursorY = cursorPosition.y;
    if (cursorY < g_mapView->viewport.top)
        cursorY = g_mapView->viewport.top;
    else if (cursorY > g_mapView->viewport.bottom)
        cursorY = g_mapView->viewport.bottom;

    Point32 worldPosition;
    UnprojectTerrainPoint(&worldPosition, cursorX, cursorY);
    if (!selectedArea)
        return;

    Point32 anchor;
    selectedArea->GetCenter(&anchor);
    anchor = ClampAreaPoint(anchor, g_world->bounds);
    AreaEditHandle handle;
    AreaEditHandle radiusHandle;
    handle.kind = radiusHandle.kind = 0;
    handle.color = radiusHandle.color = kAreaHandleColor;
    if (selectedArea->isCircular)
    {
        if (editHandles.size() == 2)
            radiusHandle = editHandles[1];
        else
        {
            Point32 radiusPosition = {anchor.x, anchor.y - selectedArea->circle.radius};
            radiusPosition = ClampAreaPoint(radiusPosition, g_world->bounds);
            radiusHandle.kind = ResizeAreaHandle;
            ProjectAreaHandle(radiusHandle, radiusPosition);
        }
    }

    editHandles.clear();
    handle.kind = MoveAreaHandle;
    ProjectAreaHandle(handle, anchor);
    editHandles.push_back(handle);

    if (selectedArea->isCircular)
    {
        editHandles.push_back(radiusHandle);
        if (!forceRadiusHandleUpdate)
        {
            unsigned int horizontalDistance =
                static_cast<unsigned int>(selectedArea->circle.center.x) - worldPosition.x;
            unsigned int verticalDistance =
                static_cast<unsigned int>(selectedArea->circle.center.y) - worldPosition.y;
            int distance = static_cast<int>(IntegerSquareRoot(
                horizontalDistance * horizontalDistance + verticalDistance * verticalDistance));
            if (distance < selectedArea->circle.radius / 4)
                return;
        }

        int centerY = selectedArea->circle.center.y;
        Point32 endpoint;
        if (centerY == worldPosition.y)
        {
            int endpointX = selectedArea->circle.center.x;
            if (endpointX >= worldPosition.x)
                endpointX -= selectedArea->circle.radius;
            else
                endpointX += selectedArea->circle.radius;
            endpoint.x = endpointX;
            endpoint.y = centerY;
        }
        else
        {
            double centerX = static_cast<double>(selectedArea->circle.center.x);
            double center = static_cast<double>(centerY);
            double slope = (static_cast<double>(worldPosition.x) - centerX) /
                           (static_cast<double>(worldPosition.y) - center);
            double step = static_cast<double>(selectedArea->circle.radius) / sqrt(slope * slope + 1.0);
            double direction = worldPosition.y <= centerY ? -1.0 : 1.0;
            endpoint.x = static_cast<int>(step * slope * direction + centerX);
            endpoint.y = static_cast<int>(direction * step + center);
        }
        endpoint = ClampAreaPoint(endpoint, g_world->bounds);
        ProjectAreaHandle(editHandles[1], endpoint);
        return;
    }

    AppendAreaResizeHandle(editHandles,
        Point32{selectedArea->rectangle.bounds.left, selectedArea->rectangle.bounds.top});
    AppendAreaResizeHandle(editHandles,
        Point32{selectedArea->rectangle.bounds.right, selectedArea->rectangle.bounds.top});
    AppendAreaResizeHandle(editHandles,
        Point32{selectedArea->rectangle.bounds.right, selectedArea->rectangle.bounds.bottom});
    AppendAreaResizeHandle(editHandles,
        Point32{selectedArea->rectangle.bounds.left, selectedArea->rectangle.bounds.bottom});
    AppendAreaResizeHandle(editHandles,
        Point32{(selectedArea->rectangle.bounds.right - selectedArea->rectangle.bounds.left) / 2 +
                    selectedArea->rectangle.bounds.left,
                selectedArea->rectangle.bounds.top});
    AppendAreaResizeHandle(editHandles,
        Point32{selectedArea->rectangle.bounds.right,
                (selectedArea->rectangle.bounds.bottom - selectedArea->rectangle.bounds.top) / 2 +
                    selectedArea->rectangle.bounds.top});

    Point32 bottom = {
        (selectedArea->rectangle.bounds.right - selectedArea->rectangle.bounds.left) / 2 +
            selectedArea->rectangle.bounds.left,
        selectedArea->rectangle.bounds.bottom
    };
    bottom.ClampToRect(&g_world->bounds);
    ProjectAreaHandle(handle, bottom);
    handle.kind = ResizeAreaHandle;
    editHandles.push_back(handle);

    Point32 left = {
        selectedArea->rectangle.bounds.left,
        (selectedArea->rectangle.bounds.bottom - selectedArea->rectangle.bounds.top) / 2 +
            selectedArea->rectangle.bounds.top
    };
    left.ClampToRect(&g_world->bounds);
    Point32 projected;
    handle.position = *ProjectWorldPosition(&projected, left.x, left.y);
    handle.kind = ResizeAreaHandle;
    editHandles.push_back(handle);
}

void CVXEditAreaToolWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    unsigned int action = g_actionShortcuts.FindActionForKeyEvent(message, key, keyData);
    if (action == kDeleteAreaAction)
    {
        if (selectedArea)
        {
            VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
            CVXAdvArea* selected = selectedArea;
            CVXAdvArea* hovered = hoveredArea;
            isResizingArea = 0;
            isMovingArea = 0;
            hasSelection = 0;
            if (selected == hovered)
                hoveredArea = nullptr;
            RemoveAreaFromPropertyBrowser(selected);
            if (selectedArea)
            {
                delete selectedArea;
                selectedArea = nullptr;
            }

            unsigned int filter = kAllAreaFilter;
            g_areaQueryResults.clear();
            RectangleArea region(g_world->bounds);
            g_world->CollectAreasInRectangle(&region, &filter);
        }
    }
    else if (action == kShowAreaAction && selectedArea)
    {
        ShowSelectedMapAreaInExplorer(selectedArea);
    }
    CVXToolWnd::HandleKeyEvent(message, key, keyData);
}

void CVXEditAreaToolWnd::DeleteSelectedArea()
{
    if (!selectedArea)
        return;

    VisitAreaProjectedBounds(&g_editAreaBoundsVisitor, selectedArea, 1);
    isResizingArea = 0;
    isMovingArea = 0;
    hasSelection = 0;
    if (selectedArea == hoveredArea)
        hoveredArea = nullptr;

    RemoveAreaFromPropertyBrowser(selectedArea);
    if (selectedArea)
    {
        delete selectedArea;
        selectedArea = nullptr;
    }

    g_areaQueryResults.clear();
    RectangleArea query(g_world->bounds);
    CollectAreasInWorldInline(g_world, query);
}

void CVXEditAreaToolWnd::SelectArea(CVXAdvArea* area)
{
    SelectAreaForEditing(this, area);
}

void VisitAreaProjectedBounds(AreaBoundsVisitor* visitor, CVXArea* area, int wholeBounds)
{
    stl::vector<Rect32> edges;
    VisitProjectedShapeBounds(visitor, area, wholeBounds, edges);
}

void VisitCollectedAreaProjectedBounds(AreaBoundsVisitor* visitor, int wholeBounds)
{
    stl::vector<Rect32> edges;
    for (unsigned int index = 0; index < g_areaQueryResults.size(); ++index)
    {
        CVXArea* area = g_areaQueryResults[index];
        if (area)
        {
            VisitProjectedShapeBounds(visitor, area, wholeBounds, edges);
        }
    }
}

// Compiler gap: not proven equal to the original (different: 115 of 269 trials agree. First difference: call #7: the local passed by address starts with 0x10006000 in the original, 0x10022300 in the rebuilt). The game runs the original machine code for this function.
void DrawCollectedAreaOverlays(CDC* context)
{
    stl::vector<Point32> outline;
    for (unsigned int index = 0; index < g_areaQueryResults.size(); ++index)
    {
        CVXArea* area = g_areaQueryResults[index];
        if (!area)
        {
            continue;
        }

        Rect32 projectedBounds;
        if (area->isCircular)
        {
            projectedBounds = *ComputeProjectedRadiusBounds(
                &projectedBounds, area->circle.center.x, area->circle.center.y, area->circle.radius);
            BuildProjectedWorldCircleOutline(
                area->circle.center.x, area->circle.center.y, area->circle.radius, &outline);
        }
        else
        {
            const Rect32& rectangle = area->rectangle.bounds;
            projectedBounds = *ComputeProjectedWorldRectangleBounds(
                &projectedBounds, rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
            BuildProjectedWorldRectangleOutline(
                rectangle.left, rectangle.top, rectangle.right, rectangle.bottom, &outline);
        }

        const Rect32& viewport = g_mapView->viewport;
        if (projectedBounds.left <= viewport.right && projectedBounds.right >= viewport.left &&
            projectedBounds.top <= viewport.bottom && projectedBounds.bottom >= viewport.top)
        {
            BitmapDrawTarget target;
            target.context = context;
            target.bitmap = context->GetBackingBitmap();
            if (target.bitmap)
            {
                LockMemory(target.bitmap->pixelsHandle);
            }

            Rect32 clip(
                static_cast<short>(context->clipLeft - context->originX),
                static_cast<short>(context->clipTop - context->originY),
                static_cast<short>(context->clipRight - context->originX),
                static_cast<short>(context->clipBottom - context->originY));
            DarkenClippedPolygon(&outline, &clip, &target);
            UnlockMemory(target.bitmap->pixelsHandle);
        }

        DrawClosedPolylineAndReleasePoints(context, outline, kAreaOutlineColor);
    }
}

bool __stdcall CollectEditorArea(CVXMapObj* object)
{
    CObject* scriptObject = object;
    if (scriptObject)
    {
        CVXArea* area = static_cast<CVXArea*>(scriptObject->CastTo(g_areaClassName));
        if (area)
        {
            g_areaQueryResults.push_back(area);
        }
    }
    return true;
}

void CollectEditorAreas()
{
    g_areaQueryResults.clear();
    World* world = g_world;
    RectangleArea region(world->bounds);
    Rect32 bounds;
    region.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);
    int left = bounds.left / kSpatialCellSize;
    int right = bounds.right / kSpatialCellSize;
    unsigned int bottom = bounds.bottom / kSpatialCellSize;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * kSpatialCellSize, row * kSpatialCellSize,
            (left + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialCellsPerRow + column];
            if (cell.objectFlags)
            {
                int overlap = region.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialCellOverlap || overlap == kWholeCellOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialCellOverlap && !object->position.IsInside(&region.bounds))
                        {
                            continue;
                        }
                        if (object->dwFlags && !CollectEditorArea(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
