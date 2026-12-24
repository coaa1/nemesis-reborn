#include "editor/DefaultTool.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/ItemHolderProperties.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectPlacementTool.h"
#include "editor/ObjectProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/Building.h"
#include "game/Game.h"
#include "game/ItemHolder.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Teleport.h"
#include "game/TownHall.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/TerrainPassability.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kObjectSelectionFlag = 0x10000;

ScriptClassDefinition* GetObjectDefinition(CVXMapObj& object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object.definition);
}

void HighlightSelection(ScriptObjectList& objects)
{
    for (unsigned short objectId : objects.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        if (!object)
        {
            continue;
        }

        object->dwFlags |= kObjectSelectionFlag;
        if (object->spatialCell)
        {
            object->spatialCell->objectFlags |= kObjectSelectionFlag;
        }
        object->RefreshVisibleObject();
    }
}

const unsigned int ObjectSelectionFlag = 0x10000;

CVXMapObj* ResolveMapObject(unsigned short handle)
{
    return static_cast<CVXMapObj*>(ResolveHandle(handle));
}

void ClearSelectionAndRecalculateCells(ScriptObjectList& objects)
{
    for (stl::deque<unsigned short>::iterator id = objects.objectIds.begin();
         id != objects.objectIds.end(); ++id)
    {
        CVXMapObj* object = ResolveMapObject(*id);
        if (!object)
        {
            continue;
        }
        object->dwFlags &= ~ObjectSelectionFlag;
        if (object->spatialCell)
        {
            RecalculateSpatialCellFlags(object->spatialCell);
        }
        object->RefreshVisibleObject();
    }
    objects.objectIds.clear();
}

void HighlightSelectedMapObjects(ScriptObjectList& objects)
{
    for (stl::deque<unsigned short>::iterator id = objects.objectIds.begin();
         id != objects.objectIds.end(); ++id)
    {
        CVXMapObj* object = ResolveMapObject(*id);
        if (!object)
        {
            continue;
        }
        object->dwFlags |= ObjectSelectionFlag;
        if (object->spatialCell)
        {
            object->spatialCell->objectFlags |= ObjectSelectionFlag;
        }
        object->RefreshVisibleObject();
    }
}

void TranslateInPlace(stl::string& text, const stl::string& suffix)
{
    text = g_gameLocalization->TranslateNoteText(text, suffix);
}

const unsigned int kEditorSelected = 0x10000;
const int kProjectionYScale = 181;
const int kProjectionYShift = 8;

void ClearSelectionFlagsInline(ScriptObjectList& selection)
{
    for (unsigned short handle : selection.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (!object)
        {
            continue;
        }

        object->dwFlags &= ~kEditorSelected;
        if (object->spatialCell)
        {
            RecalculateSpatialCellFlags(object->spatialCell);
        }
        object->RefreshVisibleObject();
    }
    selection.objectIds.clear();
}

void ClearSelectionFlags(ScriptObjectList& selection)
{
    for (unsigned short handle : selection.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (object)
        {
            object->ClearSpatialQueryFlags(kEditorSelected);
            object->RefreshVisibleObject();
        }
    }
    selection.objectIds.clear();
}

void AddCloneToGroups(CVXMapObj* source, CVXMapObj* clone)
{
    CObject* scriptObject = source;
    if (!scriptObject || !scriptObject->CastTo(g_scriptObjClassName))
    {
        return;
    }

    stl::list<CVXGroupQuery*> queries;
    GroupQueryNameRegistry* registry = g_groupQueryNameRegistry;
    queries.clear();
    const stl::multimap<stl::string, CVXGroupQuery*>& registeredQueries =
        registry->registryMode ? registry->queries : registry->secondaryQueries;
    for (const auto& entry : registeredQueries)
    {
        queries.push_back(entry.second);
    }
    queries.sort();
    queries.unique();

    for (CVXGroupQuery* query : queries)
    {
        if (query->ContainsResultObject(source))
        {
            query->AddObject(clone);
        }
    }
}

void CloneSelectedObjects(CVXDefaultToolWnd& tool)
{
    for (unsigned short handle : tool.selectedObjects.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (!object || !object->definition->editorCloneEnabled)
        {
            continue;
        }

        CVXMapObj* clone;
        clone = object->Clone(&clone);
        if (!clone)
        {
            continue;
        }

        tool.selectionCandidates.objectIds.push_back(clone->Handle);
        if (object == tool.dragAnchorObject)
        {
            tool.dragAnchorObject = clone;
        }
        AddCloneToGroups(object, clone);

        CObject* clonedObject = clone;
        CVXBuilding* building = clonedObject
            ? static_cast<CVXBuilding*>(clonedObject->CastTo(g_buildingClassName)) : nullptr;
        if (building)
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
            settlement->maxPopulation += building->definition->settlementPopulationContribution;
        }
    }
}

void PrepareSelectedObjectsForMove(ScriptObjectList& selection)
{
    for (unsigned short handle : selection.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (!object)
        {
            continue;
        }

        Point32 savedPosition = object->position;
        object->SetPosition(&g_invalidPosition, 1, 1);
        RebuildTerrainBlockingForObject(object->GetDefinitionData(), savedPosition.x, savedPosition.y);
        object->SetPosition(&savedPosition, 1, 1);
    }
}

void BeginObjectDrag(CVXDefaultToolWnd& tool, CVXMapObj* anchor, int x, int y)
{
    tool.dragAnchorObject = anchor;
    tool.dragging = 1;

    Point32 position = anchor->position;
    int height = g_world->SampleHeight(&position);
    tool.dragOffset.x = x - position.x;
    tool.dragPosition.x = x;
    tool.dragOffset.y = y - ((position.y * kProjectionYScale >> kProjectionYShift) - height);
    tool.dragPosition.y = y;

    if (g_keyboardInput->IsKeyDown(VK_CONTROL))
    {
        tool.copying = 1;
        ClearSelectionFlags(tool.selectionCandidates);
        CloneSelectedObjects(tool);
        ClearSelectionFlagsInline(tool.selectedObjects);
        tool.MergeSelectionCandidates();
        ClearSelectionFlagsInline(tool.selectionCandidates);
    }
    else
    {
        tool.copying = 0;
        PrepareSelectedObjectsForMove(tool.selectedObjects);
    }

    for (unsigned short handle : tool.selectedObjects.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (object)
        {
            object->SetDirection(object->direction.x, object->direction.y);
            tool.objectFeedback.AddFeedbackObject(object);
        }
    }
}

const int kNoRectangleSelection = -1;

void ClearEditorSelectionFlag(CVXMapObj* object)
{
    object->dwFlags &= ~kEditorSelected;
    if (object->spatialCell)
    {
        RecalculateSpatialCellFlags(object->spatialCell);
    }
    object->RefreshVisibleObject();
}

int ClampEditorCoordinate(int coordinate, int lower, int upper)
{
    if (coordinate < lower)
    {
        coordinate = lower;
    }
    if (coordinate > upper)
    {
        coordinate = upper;
    }
    return coordinate;
}

const unsigned int selectionHighlightFlag = 0x10000;

void SetSelectionHighlight(CVXMapObj* object, bool highlighted)
{
    if (highlighted)
    {
        object->dwFlags |= selectionHighlightFlag;
        if (object->spatialCell)
            object->spatialCell->objectFlags |= selectionHighlightFlag;
    }
    else
    {
        object->dwFlags &= ~selectionHighlightFlag;
        if (object->spatialCell)
            RecalculateSpatialCellFlags(object->spatialCell);
    }
    object->RefreshVisibleObject();
}

void ClearSelectionHighlights(ScriptObjectList& objects)
{
    for (auto handle = objects.objectIds.begin(); handle != objects.objectIds.end(); ++handle)
    {
        CVXMapObj* object = ResolveMapObject(*handle);
        if (object)
            SetSelectionHighlight(object, false);
    }
    objects.objectIds.clear();
}

void RestoreSelectionHighlights(ScriptObjectList& objects)
{
    for (auto handle = objects.objectIds.begin(); handle != objects.objectIds.end(); ++handle)
    {
        CVXMapObj* object = ResolveMapObject(*handle);
        if (object)
            SetSelectionHighlight(object, true);
    }
}

constexpr unsigned int deleteSelectionAction = 20;
constexpr unsigned int showSelectionPropertiesAction = 21;
constexpr unsigned int selectionPropertiesDialogMode = 1;
typedef stl::deque<unsigned short>::iterator ObjectIdIterator;
const unsigned int kSelectedObjectFlag = 0x10000;
const unsigned int kHolderObjectFlag = 0x800000;

ObjectIdIterator FindObjectId(stl::deque<unsigned short>& objectIds, unsigned short objectId)
{
    ObjectIdIterator id = objectIds.begin();
    for (int remaining = objectIds.end() - objectIds.begin(); remaining > 0; --remaining, ++id)
    {
        if (*id == objectId)
        {
            return id;
        }
    }
    return objectIds.end();
}

bool IsInstanceOf(CObject* object, const char* className)
{
    return object && object->CastTo(className);
}

void HighlightObject(CVXMapObj* object)
{
    object->dwFlags |= kSelectedObjectFlag;
    if (object->spatialCell)
    {
        object->spatialCell->objectFlags |= kSelectedObjectFlag;
    }
    object->RefreshVisibleObject();
}

void HighlightEachSelectedObject(ScriptObjectList& selection)
{
    for (ObjectIdIterator id = selection.objectIds.begin(); id != selection.objectIds.end(); ++id)
    {
        CVXMapObj* object = ResolveMapObject(*id);
        if (object)
        {
            HighlightObject(object);
        }
    }
}

void ClearSelectionByEditorFlag(ScriptObjectList& selection)
{
    for (ObjectIdIterator id = selection.objectIds.begin(); id != selection.objectIds.end(); ++id)
    {
        CVXMapObj* object = ResolveMapObject(*id);
        if (object)
        {
            ClearEditorSelectionFlag(object);
        }
    }
    selection.objectIds.clear();
}

void ReleaseSelection(ScriptObjectList& selection)
{
    for (ObjectIdIterator id = selection.objectIds.begin(); id != selection.objectIds.end(); ++id)
    {
        CVXMapObj* object = ResolveMapObject(*id);
        if (object)
        {
            object->ClearSpatialQueryFlags(kSelectedObjectFlag);
            object->RefreshVisibleObject();
        }
    }
    selection.objectIds.clear();
}

const int kSpatialCellSize = 256;
const unsigned int kSpatialRowCellCount = 128;
const int kPartialRectangleOverlap = 1;
const int kFullRectangleOverlap = 2;
const unsigned int kOpenPropertiesOnSelectionCycle = 0x10000;
const unsigned int kSelectionPropertiesMode = 1;

CVXItemHolder* GetItemHolder(CObject* object)
{
    if (!object)
    {
        return nullptr;
    }
    return static_cast<CVXItemHolder*>(object->CastTo(g_cvxItemHolderClassName));
}

ScriptClassDefinition* GetObjectClassDefinition(const CVXMapObj& object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object.definition);
}

void SelectMatchingObjects(World* world, RectangleArea& area, ClassSelectionVisitor& visitor)
{
    Rect32 bounds;
    area.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);

    const unsigned int mask = visitor.objectMask;
    const int firstColumn = bounds.left / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    const unsigned int firstRow = bounds.top / kSpatialCellSize;
    const unsigned int lastRow = bounds.bottom / kSpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        SpatialObjectCell* cells = world->cells;
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);

        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = cells[row * kSpatialRowCellCount + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialRectangleOverlap || overlap == kFullRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialRectangleOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !visitor.VisitObject(object))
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

const unsigned int kBuildingObjectFlag = 1u << 23;
const int kDeleteConfirmationTextControl = 0x1002;
const int kDeleteConfirmed = 0x1000;

bool Contains(const stl::deque<unsigned short>& objectIds, unsigned short objectId)
{
    auto current = objectIds.begin();
    for (int remaining = static_cast<int>(objectIds.size()); remaining > 0; --remaining, ++current)
    {
        if (*current == objectId)
        {
            return true;
        }
    }
    return false;
}

const int kMapProjectionScale = 181;
const int kMapProjectionShift = 8;
}

const char* CVXDefaultToolWnd::GetClassName()
{
    return g_defaultToolWndClassName;
}

void* CVXDefaultToolWnd::CastTo(const char* className)
{
    if (className == g_defaultToolWndClassName)
    {
        return this;
    }
    return CVXToolWnd::CastTo(className);
}

CVXDefaultToolWnd::CVXDefaultToolWnd()
    : CVXToolWnd(), selectedObjects(), selectionCandidates(), objectFeedback()
{
    dragging = 0;
    forceCandidateSelection = 0;
    rectangleSelectionStart.x = -1;
    rectangleSelectionStart.y = -1;
    dragOffset.x = 0;
    dragOffset.y = 0;
    holderSelectionMode = 0;
    selectionToggleEnabled = g_keyboardInput->IsKeyDown(VK_SHIFT);
    objectFeedback.StartFeedbackUpdates();
    g_game->placementStatusText->SetText(kEmptyTextLiteral);
    g_game->brushStatusText->SetText(kEmptyTextLiteral);
}

void CVXDefaultToolWnd::OnMouseMove(int x, int y)
{
    UpdateStatus();
}

// Compiler gap: not proven equal to the original (different: 222 of 223 trials agree. First difference: memory at this+0x60 or 0x10040060: original leaves 0x00737750, rebuilt leaves 0x00738de4). The game runs the original machine code for this function.
CVXDefaultToolWnd::~CVXDefaultToolWnd()
{
    stl::deque<unsigned short>::iterator objectId;
    if (dragging)
    {
        MoveSelectedObjects(dragPosition.x, dragPosition.y);
        for (objectId = selectedObjects.objectIds.begin(); objectId != selectedObjects.objectIds.end(); ++objectId)
        {
            CVXMapObj* object = ResolveMapObject(*objectId);
            if (object)
            {
                object->ApplyPlacementEntityOccupancy();
            }
        }
    }

    ClearSelectionAndRecalculateCells(selectionCandidates);
    HighlightSelectedMapObjects(selectedObjects);
    for (objectId = selectedObjects.objectIds.begin(); objectId != selectedObjects.objectIds.end(); ++objectId)
    {
        CVXMapObj* object = ResolveMapObject(*objectId);
        if (object)
        {
            objectFeedback.RemoveObject(object, 0);
        }
    }
    ClearSelectionAndRecalculateCells(selectedObjects);
}

void CVXDefaultToolWnd::UpdateStatus()
{
    char text[1000];
    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    if (dragging)
    {
        CopyString(text, objectFeedback.placementMessage);
        g_gameLocalization->TranslateInPlace(text, sizeof(text), kEmptyTextLiteral);
    }
    else if (forceCandidateSelection)
    {
        CopyString(text, "Selecting object(s)");
        g_gameLocalization->TranslateInPlace(text, sizeof(text), "editor");
    }
    else
    {
        CVXMapObj* object = g_mapView->FindObjectNearProjectedPoint(&toolCursorPosition, nullptr);
        if (object)
        {
            TranslateFormat(g_gameLocalization, text, "Object: [ %s1 ]", GetObjectDefinition(*object)->mapName);
        }
        else
        {
            CopyString(text, "Object: [ None ]");
            g_gameLocalization->TranslateInPlace(text, sizeof(text), "editor");
        }
    }
    game->editorSelection->SetText(text);
}

void CVXDefaultToolWnd::OnClick(int x, int y)
{
    Point32 click(x, y);
    CVXMapObj* hit = g_mapView->FindObjectNearProjectedPoint(&click, nullptr);
    x = click.x;
    y = click.y;

    if (!hit)
    {
        if (!selectionToggleEnabled)
        {
            ClearSelectionFlagsInline(selectedObjects);
        }

        g_mapView->selectionOutline = Rect32(x, y, x, y);
        rectangleSelectionStart = Point32(x, y);
        g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
        UpdateStatus();
        return;
    }

    rectangleSelectionStart = Point32(-1, -1);
    if (!selectionToggleEnabled && !(hit->dwFlags & kEditorSelected))
    {
        ClearSelectionFlags(selectedObjects);
    }

    SelectObject(hit);
    MergeSelectionCandidates();

    if ((hit->dwFlags & kEditorSelected) && hit->definition->settlementTemplateName == "")
    {
        BeginObjectDrag(*this, hit, x, y);
    }
    UpdateStatus();
}

void CVXDefaultToolWnd::MoveSelectedObjects(int x, int y)
{
    const Point32 anchor = dragAnchorObject->position;
    x -= dragOffset.x;
    y -= dragOffset.y;
    const Rect32& projectedBounds = g_mapView->projectedMapBounds;
    x = ClampEditorCoordinate(x, projectedBounds.left, projectedBounds.right);
    y = ClampEditorCoordinate(y, projectedBounds.top, projectedBounds.bottom);

    Point32 destination;
    UnprojectTerrainPoint(&destination, x, y);
    for (auto iterator = selectedObjects.objectIds.begin(); iterator != selectedObjects.objectIds.end(); ++iterator)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*iterator));
        if (!object)
        {
            continue;
        }

        Point32 position =
        {
            object->position.x + destination.x - anchor.x,
            object->position.y + destination.y - anchor.y
        };
        const Rect32& worldBounds = g_world->bounds;
        position.x = ClampEditorCoordinate(position.x, worldBounds.left, worldBounds.right);
        position.y = ClampEditorCoordinate(position.y, worldBounds.top, worldBounds.bottom);
        objectFeedback.UpdateObjectPlacement(object, &position);
    }
    MarkEditorModified();
}

void CVXDefaultToolWnd::ContinueToolAction(int x, int y)
{
    forceCandidateSelection = 1;
    UpdateStatus();
    if (dragging)
    {
        MoveSelectedObjects(x, y);
        return;
    }
    if (rectangleSelectionStart.x == kNoRectangleSelection)
    {
        return;
    }

    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    g_mapView->selectionOutline =
        Rect32(rectangleSelectionStart.x, rectangleSelectionStart.y, x, y);
    Rect32& outline = g_mapView->selectionOutline;
    if (outline.left > outline.right)
    {
        stl::swap(outline.left, outline.right);
    }
    if (outline.top > outline.bottom)
    {
        stl::swap(outline.top, outline.bottom);
    }
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    UpdateRectangleSelection(g_mapView->selectionOutline.left, g_mapView->selectionOutline.top,
                             g_mapView->selectionOutline.right, g_mapView->selectionOutline.bottom);
}

void CVXDefaultToolWnd::FinishToolAction(int x, int y)
{
    if (dragging)
    {
        if (!objectFeedback.CanPlaceAllObjects())
        {
            if (copying)
            {
                for (auto handle = selectedObjects.objectIds.begin(); handle != selectedObjects.objectIds.end(); ++handle)
                {
                    CVXMapObj* object = ResolveMapObject(*handle);
                    if (object)
                        objectFeedback.RemoveObject(object, 0);
                }
                DeleteSelectedObjects();
            }
            else
            {
                MoveSelectedObjects(dragPosition.x, dragPosition.y);
            }
        }

        for (auto handle = selectedObjects.objectIds.begin(); handle != selectedObjects.objectIds.end(); ++handle)
        {
            CVXMapObj* object = ResolveMapObject(*handle);
            if (object)
                object->ApplyPlacementEntityOccupancy();
        }
    }
    else
    {
        MergeSelectionCandidates();
        ClearSelectionHighlights(selectionCandidates);
        RestoreSelectionHighlights(selectedObjects);
        g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
        g_mapView->selectionOutline = Rect32(0, 0, -1, -1);
    }

    ClearSelectionHighlights(selectionCandidates);

    for (auto handle = selectedObjects.objectIds.begin(); handle != selectedObjects.objectIds.end(); ++handle)
    {
        CVXMapObj* object = ResolveMapObject(*handle);
        if (!object)
            continue;

        object->AddFlags(selectionHighlightFlag);
        object->RefreshVisibleObject();
    }

    for (auto handle = selectedObjects.objectIds.begin(); handle != selectedObjects.objectIds.end(); ++handle)
    {
        CVXMapObj* object = ResolveMapObject(*handle);
        if (object)
            objectFeedback.RemoveObject(object, 0);
    }

    forceCandidateSelection = 0;
    dragging = 0;
    UpdateStatus();
}

void CVXDefaultToolWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    selectionToggleEnabled = g_keyboardInput->IsKeyDown(VK_SHIFT);
    if (leftButtonDown || rightButtonDown)
        return;

    unsigned int action = g_actionShortcuts.FindActionForKeyEvent(message, key, keyData);
    if (action == deleteSelectionAction)
    {
        DeleteSelectedObjects();
        return;
    }
    if (action != showSelectionPropertiesAction)
    {
        CVXToolWnd::HandleKeyEvent(message, key, keyData);
        return;
    }

    if (selectedObjects.objectIds.size() != 0)
    {
        CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(selectedObjects.objectIds[0]));
        if (object)
        {
            CObject* scriptObject = object;
            CVXItemHolder* holder = scriptObject
                ? static_cast<CVXItemHolder*>(scriptObject->CastTo(g_cvxItemHolderClassName))
                : nullptr;
            if (holder)
            {
                ShowItemHolderInAdventureExplorer(holder);
                return;
            }
        }
    }
    ShowAdventureObjectProperties(&selectedObjects, nullptr, selectionPropertiesDialogMode);
}

// Compiler gap: not proven equal to the original (different: 215 of 218 trials agree. First difference: call #13 to 00634dd0: stack argument 3 is 0x9 in the original, 0x8 in the rebuilt). The game runs the original machine code for this function.
void CVXDefaultToolWnd::UpdateRectangleSelection(int left, int top, int right, int bottom)
{
    ClearSelectionByEditorFlag(selectionCandidates);
    HighlightEachSelectedObject(selectedObjects);

    ClassSelectionVisitor visitor(this, "Object");
    Rect32 terrainBounds;
    RectangleArea area(g_mapView->UnprojectTerrainBounds(&terrainBounds, left, top, right, bottom));
    g_world->SelectObjectsInRectangle(&area, &visitor);
}

ClassSelectionVisitor::ClassSelectionVisitor(CVXDefaultToolWnd* receivingTool, stl::string className)
    : objectMask(~0u), tool(receivingTool)
{
    const auto found = g_objectClassRegistry->classes.find(stl::string(className.c_str()));
    classFilter = found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

void __stdcall ClearObjectListSelection(ScriptObjectList* objectList)
{
    ClearSelectionAndRecalculateCells(*objectList);
}

void DestroySettlementAndBuildings(CVXSettlement* settlement)
{
    while (settlement->areaObjectIds.size() != 0)
    {
        const unsigned short& buildingId = settlement->areaObjectIds.front();
        settlement->RemoveBuilding(buildingId);
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(buildingId));
        DeleteEditorObject(building);
    }
    g_world->DestroySettlement(settlement->settlementNumber);
}

void CVXDefaultToolWnd::DeleteSelectedObjects()
{
    stl::vector<CVXBuilding*> pendingBuildings;
    ScriptObjectList rejectedObjects;

    for (auto current = selectedObjects.objectIds.begin(); current != selectedObjects.objectIds.end(); ++current)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*current));
        if (!object)
        {
            continue;
        }

        ScriptClassDefinition* definition = object->GetSelectionClass();
        if ((object->dwFlags & kBuildingObjectFlag) && definition->requiresGroupedDeletion)
        {
            if (definition->deleteWithoutConfirmation)
            {
                if (definition->IsDerivedFromName("Inn"))
                {
                    CVXTownHall* townHall = static_cast<CVXTownHall*>(object->CastTo(g_townHallClassName));
                    const stl::string innKey = GetObjectInnKey(townHall);
                    if (!innKey.empty())
                    {
                        RemoveInn(innKey, townHall);
                    }
                }
                pendingBuildings.push_back((object->dwFlags & kBuildingObjectFlag)
                    ? static_cast<CVXBuilding*>(object) : nullptr);
                continue;
            }

            CVXTeleport* teleport = static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName));
            int answer;
            {
                const stl::string message = g_gameLocalization->TranslateNoteText(
                    teleport ? "Do you realy want to delete both sides of this cave?"
                        : "Do you realy want to delete this townhall and the whole settlement?",
                    teleport ? "editor" : "");
                answer = RunModalTextDialog(g_keyboardInput, "EditorIni/yesnomsgbox.ini",
                    GetTranslatedStringData(message), kDeleteConfirmationTextControl, LogPlayError,
                    kSharedDialogArgumentBlock, nullptr);
            }

            if (answer != kDeleteConfirmed)
            {
                rejectedObjects.objectIds.push_back(object->Handle);
                continue;
            }

            pendingBuildings.push_back((object->dwFlags & kBuildingObjectFlag)
                ? static_cast<CVXBuilding*>(object) : nullptr);
            if (teleport)
            {
                unsigned short destination;
                CVXMapObj* other = static_cast<CVXMapObj*>(
                    ResolveHandle(*teleport->GetDestinationHandle(&destination)));
                if (other && (other->dwFlags & kBuildingObjectFlag))
                {
                    pendingBuildings.push_back(static_cast<CVXBuilding*>(other));
                }
            }
            continue;
        }

        CVXBuilding* building = static_cast<CVXBuilding*>(object->CastTo(g_buildingClassName));
        if (building && ResolveHandle(building->settlementId))
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
            int remaining = settlement->maxPopulation - building->definition->settlementPopulationContribution;
            settlement->maxPopulation = remaining < 0 ? 0 : remaining;
            settlement->RemoveBuilding(building->Handle);
        }

        bool refreshItemsLocator = false;
        CVXItemHolder* holder = static_cast<CVXItemHolder*>(object->CastTo(g_cvxItemHolderClassName));
        if (holder)
        {
            refreshItemsLocator = holder->GetItemCount() != 0;
            UnregisterMapItemHolder(holder);
        }

        CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
        if ((unit && !unit->GetItemCount()) || refreshItemsLocator)
        {
            for (EditorDialogUpdateNode* listener = g_dialogUpdateListSentinel->next;
                listener != g_dialogUpdateListSentinel; listener = listener->next)
            {
                listener->listener->ApplyAndNotifyPropertyChange("ItemsLocator");
            }
        }
        DeleteEditorObject(object);
    }

    selectedObjects.objectIds = rejectedObjects.objectIds;
    for (unsigned int index = 0; index < pendingBuildings.size(); ++index)
    {
        CVXBuilding* building = pendingBuildings[index];
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (!settlement)
        {
            DeleteEditorObject(building);
            continue;
        }

        while (!settlement->areaObjectIds.empty())
        {
            const unsigned short& buildingId = settlement->areaObjectIds.front();
            settlement->RemoveBuilding(buildingId);
            DeleteEditorObject(static_cast<CVXMapObj*>(ResolveHandle(buildingId)));
        }
        g_world->DestroySettlement(settlement->settlementNumber);
    }

    MarkEditorModified();
    BroadcastDialogChange("Selection");
}

void __stdcall HighlightObjectListSelection(ScriptObjectList* objectList)
{
    HighlightSelection(*objectList);
}

void CVXDefaultToolWnd::MergeSelectionCandidates()
{
    for (auto candidate = selectionCandidates.objectIds.begin(); candidate != selectionCandidates.objectIds.end();
         ++candidate)
    {
        if (!Contains(selectedObjects.objectIds, *candidate))
        {
            selectedObjects.objectIds.push_back(*candidate);
        }
    }
}

void CVXDefaultToolWnd::SelectObject(CVXMapObj* object)
{
    const bool isHolder = (object && (object->dwFlags & kHolderObjectFlag)) ||
                          IsInstanceOf(object, g_cvxItemHolderClassName);
    if (IsInstanceOf(object, g_areaClassName))
    {
        return;
    }

    stl::deque<unsigned short>& selected = selectedObjects.objectIds;
    stl::deque<unsigned short>& candidates = selectionCandidates.objectIds;
    if (selected.size() + candidates.size() == 0)
    {
        candidates.push_back(object->Handle);
        holderSelectionMode = isHolder;
    }
    else if (isHolder)
    {
        if (!holderSelectionMode)
        {
            return;
        }
        if (selectionToggleEnabled && object->Handle == candidates[0])
        {
            candidates.clear();
            return;
        }

        ReleaseSelection(selectionCandidates);
        ReleaseSelection(selectedObjects);
        candidates.push_back(object->Handle);
    }
    else if (holderSelectionMode)
    {
        ClearSelectionByEditorFlag(selectionCandidates);
        holderSelectionMode = 0;
        candidates.push_back(object->Handle);
    }
    else if (selectionToggleEnabled && !forceCandidateSelection)
    {
        ObjectIdIterator found = FindObjectId(selected, object->Handle);
        if (found != selected.end())
        {
            selected.erase(found);
            ClearEditorSelectionFlag(object);
            return;
        }
        selected.push_back(object->Handle);
    }
    else
    {
        ObjectIdIterator found = FindObjectId(candidates, object->Handle);
        if (found != candidates.end())
        {
            if (selectionToggleEnabled)
            {
                ClearEditorSelectionFlag(object);
                candidates.erase(found);
            }
            return;
        }
        candidates.push_back(object->Handle);
    }

    HighlightObject(object);
}

void CVXDefaultToolWnd::CenterViewOnSelection()
{
    int sumX = 0;
    int sumY = 0;
    int count = 0;
    for (unsigned short handle : selectedObjects.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        sumX += object->position.x;
        sumY += object->position.y;
        ++count;
    }
    if (count == 0)
    {
        return;
    }

    Point32 center(sumX / count, sumY / count);
    int height = static_cast<int>(g_world->SampleHeight(&center));
    center.y = (center.y * kMapProjectionScale >> kMapProjectionShift) - height;
    g_mapView->CenterOn(center.x, center.y, 0);
}

void CVXDefaultToolWnd::SelectObjectsOfClassAtPoint(int x, int y)
{
    Point32 projectedPosition(x, y);
    CVXMapObj* object = g_mapView->FindObjectNearProjectedPoint(&projectedPosition, nullptr);
    if (!object)
    {
        return;
    }

    forceCandidateSelection = 1;
    ClassSelectionVisitor visitor(this, stl::string(object->definition->className.c_str()));
    Rect32 terrainBounds;
    const Rect32& viewport = g_mapView->viewport;
    Rect32* areaBounds = g_mapView->UnprojectTerrainBounds(
        &terrainBounds, viewport.left, viewport.top, viewport.right, viewport.bottom);
    {
        RectangleArea area(areaBounds);
        SelectMatchingObjects(g_world, area, visitor);
    }
    forceCandidateSelection = 0;
}

__declspec(noinline) bool ClassSelectionVisitor::VisitObject(CVXMapObj* object)
{
    if (GetObjectClassDefinition(*object)->IsDerivedFrom(classFilter))
    {
        tool->SelectObject(object);
    }
    return true;
}

void CVXDefaultToolWnd::CycleSelection(int x, int y)
{
    Point32 projectedPosition(x, y);
    CVXMapObj* target = g_mapView->FindObjectNearProjectedPoint(&projectedPosition, nullptr);
    if (target && (target->dwFlags & kOpenPropertiesOnSelectionCycle))
    {
        if (selectedObjects.objectIds.size() != 0)
        {
            CVXMapObj* selected = static_cast<CVXMapObj*>(
                ResolveHandle(selectedObjects.objectIds[0]));
            if (selected)
            {
                CVXItemHolder* holder = GetItemHolder(selected);
                if (holder)
                {
                    ShowItemHolderInAdventureExplorer(holder);
                    return;
                }
            }
        }
        ShowAdventureObjectProperties(&selectedObjects, nullptr, kSelectionPropertiesMode);
        return;
    }

    Point32 destination;
    UnprojectTerrainPoint(&destination, x, y);
    for (auto selected = selectedObjects.objectIds.begin(); selected != selectedObjects.objectIds.end(); ++selected)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*selected));
        if (!object)
        {
            continue;
        }
        if (selectionToggleEnabled)
        {
            object->SetDirection(object->position.x - destination.x, object->position.y - destination.y);
        }
        else
        {
            object->FacePoint(destination);
        }
        MarkEditorModified();
    }
}
