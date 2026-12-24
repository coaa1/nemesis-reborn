#include "editor/WallPlacementTool.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectPlacementTool.h"
#include "editor/ToolWindow.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    WallConnectionPoint = 7,
    WallReferencePoint = 8,
    TowerChoiceControlId = 0xa0004,
    WallQueryRadius = 35,
    InitialPlacementDistance = 2000000000
};

constexpr int UnreachableDistance = 2000000000;
constexpr int ExistingWallSearchRadius = 35;

int Clamp(int value, int lowest, int highest)
{
    if (value < lowest)
    {
        return lowest;
    }
    return value > highest ? highest : value;
}

int GetDistance(Point32 from, Point32 to)
{
    int dx = from.x - to.x;
    int dy = from.y - to.y;
    return IntegerSquareRoot(dx * dx + dy * dy);
}

bool Contains(const Rect32& bounds, Point32 point)
{
    return point.x >= bounds.left && point.x <= bounds.right && point.y >= bounds.top && point.y <= bounds.bottom;
}

// Where a segment lies when its given endpoint is attached to the anchor.
Point32 GetSegmentOrigin(const WallPlacementSegment& segment, unsigned int endpoint, Point32 anchor)
{
    const Point32& attached = segment.connectionPoints[endpoint];
    return Point32(anchor.x - attached.x, anchor.y - attached.y);
}

// Where the other end of a segment lies when its given endpoint is attached to the anchor.
Point32 GetFreeEnd(const WallPlacementSegment& segment, unsigned int endpoint, Point32 anchor)
{
    const Point32& attached = segment.connectionPoints[endpoint];
    const Point32& opposite = segment.connectionPoints[endpoint ^ 1];
    return Point32(anchor.x + opposite.x - attached.x, anchor.y + opposite.y - attached.y);
}

Point32 GetCentralBuildingPosition(const CVXSettlement& settlement)
{
    return static_cast<CVXMapObj*>(ResolveHandle(settlement.centralBuildingId))->position;
}

int GetSquaredDistanceToCenter(const CVXSettlement& settlement, Point32 point)
{
    return (point.x - GetCentralBuildingPosition(settlement).x) * (point.x - GetCentralBuildingPosition(settlement).x) +
        (point.y - GetCentralBuildingPosition(settlement).y) * (point.y - GetCentralBuildingPosition(settlement).y);
}

bool HasWallNear(Point32 position)
{
    stl::deque<CVXMapObj*> walls;
    g_world->CollectObjectsInCircle(&walls, &position, ExistingWallSearchRadius, ~0u, IsWallObject, 0, 0);
    return !walls.empty();
}

const int kTowerSearchRadius = 35;
const int kTowerConnectionPointKind = 8;
const int kInitialTowerDistance = 200000000;
const unsigned int kTowerSelectionControlId = 0xa0004;
const unsigned int kPlacementStatusControlId = 0xb001;
const unsigned int kToolKeyPressed = 0x201;
const unsigned int kToolKeyReleased = 0x202;

CUIDialog* GetPlacementDialog(CUIControl* dialog)
{
    return reinterpret_cast<CUIDialog*>(dialog);
}

CVXBuilding* GetPlacementBuilding(CVXMapObj* object)
{
    CObject* base = object;
    if (!base)
        return nullptr;
    return static_cast<CVXBuilding*>(base->CastTo(g_buildingClassName));
}

int ClampPlacementCoordinate(int coordinate, int minimum, int maximum)
{
    if (coordinate < minimum)
        return minimum;
    if (coordinate > maximum)
        return maximum;
    return coordinate;
}
}

const char* CVXWallPlaceTool::GetClassName()
{
    return g_cVXWallPlaceToolClassName;
}

void* CVXWallPlaceTool::CastTo(const char* className)
{
    if (className == g_cVXWallPlaceToolClassName)
    {
        return this;
    }

    void* cast = CVXToolWnd::CastTo(className);
    if (!cast)
    {
        cast = CVXObjectFeedback::CastTo(className);
    }
    return cast;
}

CVXWallPlaceTool::CVXWallPlaceTool(stl::string name) : CVXToolWnd(), CVXObjectFeedback()
{
    selectedTowerDefinition = nullptr;
    g_controlPressed = 0;
    wallPreviewObject = nullptr;
    placementPlayer = 0;
    placementChainStarted = 0;
    towerPreviewObject = nullptr;
    highlightedTower = nullptr;
    shiftPressed = g_keyboardInput->IsKeyDown(VK_SHIFT);
    placementSettlement = nullptr;

    stl::vector<stl::pair<stl::string, void*>> entries;
    EditorPlacementEntryCollector collector;
    collector.entries = &entries;
    stl::vector<ScriptClassDefinition*> definitions;
    for (const auto& entry : g_objectClassRegistry->classes)
    {
        if (entry.first == entry.second->className)
        {
            definitions.push_back(entry.second);
        }
    }
    stl::sort(definitions.begin(), definitions.end(),
        [](ScriptClassDefinition* first, ScriptClassDefinition* second)
        {
            return first->className < second->className;
        });
    for (ScriptClassDefinition* definition : definitions)
    {
        collector.CollectDefenceEntry(definition->className, definition);
    }
    stl::sort(entries.begin(), entries.end(),
        [](const stl::pair<stl::string, void*>& first, const stl::pair<stl::string, void*>& second)
        {
            return first.first < second.first;
        });

    for (const auto& entry : entries)
    {
        ScriptClassDefinition* definition = static_cast<ScriptClassDefinition*>(entry.second);
        if (name != definition->defenceGroup)
        {
            continue;
        }
        if (definition->IsDerivedFromName("Tower"))
        {
            towerDefinitions.push_back(definition);
        }
        else if (definition->IsDerivedFromName("Wall"))
        {
            WallPlacementSegment segment;
            BuildWallPlacementSegment(definition, &segment);
            wallSegments.push_back(segment);
        }
        else if (definition->IsDerivedFromName("Gate"))
        {
            WallPlacementSegment segment;
            BuildWallPlacementSegment(definition, &segment);
            gateSegments.push_back(segment);
        }
    }
}

void __stdcall BuildWallPlacementSegment(ScriptClassDefinition* objectDefinition, WallPlacementSegment* result)
{
    result->objectDefinition = objectDefinition;
    result->connectionPoints[0] = Point32(0, 0);
    result->connectionPoints[1] = Point32(0, 0);
    result->referenceOffset = Point32(0, 0);

    EntityResource* resource = objectDefinition->GetEntityResource();
    if (!resource)
    {
        return;
    }

    unsigned int connectionIndex = 0;
    for (int index = 0; index < resource->pointCount; ++index)
    {
        const EntityPoint& point = resource->points[index];
        if (point.kind == WallConnectionPoint)
        {
            result->connectionPoints[connectionIndex++] = point.position;
        }
        if (point.kind == WallReferencePoint)
        {
            result->referenceOffset = point.position;
        }
    }
}

void CVXWallPlaceTool::OnMouseMove(int x, int y)
{
    lastMousePosition = Point32(x, y);
    const Rect32& viewport = g_mapView->viewport;
    x = Clamp(x, viewport.left, viewport.right);
    y = Clamp(y, viewport.top, viewport.bottom);

    WriteOptionsToDialog(g_toolOptionsDialog);

    Point32 cursor;
    UnprojectTerrainPoint(&cursor, x, y);
    if (!placementChainStarted)
    {
        UpdateTowerPlacement(cursor);
        ReadOptionsFromDialog(g_toolOptionsDialog);
        return;
    }

    int bestDistance = UnreachableDistance;
    int bestCenterDistance = UnreachableDistance;
    stl::vector<WallPlacementSegment>& candidates = GetSegments(g_controlPressed);
    for (unsigned int index = 0; index < candidates.size(); ++index)
    {
        WallPlacementSegment& segment = candidates[index];
        Point32 forwardEnd = GetFreeEnd(segment, 0, connectionAnchor);
        Point32 backwardEnd = GetFreeEnd(segment, 1, connectionAnchor);
        int forwardDistance = GetDistance(forwardEnd, cursor);
        int backwardDistance = GetDistance(backwardEnd, cursor);

        bool isForward = forwardDistance < backwardDistance;
        Point32 freeEnd = isForward ? forwardEnd : backwardEnd;
        int distance = isForward ? forwardDistance : backwardDistance;

        // Equally close segments are told apart by their distance to the settlement; Shift prefers the outer one.
        int centerDistance = UnreachableDistance;
        if (placementSettlement)
        {
            Point32 reference(freeEnd.x + segment.referenceOffset.x, freeEnd.y + segment.referenceOffset.y);
            centerDistance = GetSquaredDistanceToCenter(*placementSettlement, reference);
        }
        if (shiftPressed)
        {
            centerDistance = -centerDistance;
        }

        bool isBetter = distance < bestDistance || (distance == bestDistance && centerDistance < bestCenterDistance);
        if (isBetter && Contains(g_world->bounds, freeEnd))
        {
            bestDistance = distance;
            bestCenterDistance = centerDistance;
            selectedSegment = &segment;
            selectedEndpoint = isForward ? 0 : 1;
        }
    }

    if (wallPreviewObject)
    {
        if (wallPreviewObject->GetSelectionClass() == selectedSegment->objectDefinition)
        {
            return;
        }
        wallPreviewObject->RefreshVisibleObject();
        RemoveObject(wallPreviewObject, 1);
        wallPreviewObject = nullptr;
    }

    Point32 origin = GetSegmentOrigin(*selectedSegment, selectedEndpoint, connectionAnchor);
    if (!HasWallNear(origin))
    {
        wallPreviewObject = CreateFeedbackObject(&origin, selectedSegment->objectDefinition, placementPlayer);
    }

    UpdateTowerPlacement(GetFreeEnd(*selectedSegment, selectedEndpoint, connectionAnchor));
    ReadOptionsFromDialog(g_toolOptionsDialog);
}

void CVXWallPlaceTool::UpdateTowerPlacement(Point32 position)
{
    stl::deque<CVXMapObj*> nearbyTowers;
    g_world->CollectObjectsInCircle(
        &nearbyTowers, &position, kTowerSearchRadius, ~0u, IsTowerObject, 0, 0);

    if (!placementSettlement)
        placementSettlement = feedbackStatus;

    unsigned int candidateIndex = 0;
    if (nearbyTowers.size() != 0 && nearbyTowers.front() == towerPreviewObject)
        candidateIndex = 1;

    if (candidateIndex < nearbyTowers.size())
    {
        if (towerPreviewObject)
        {
            RemoveObject(towerPreviewObject, 1);
            towerPreviewObject = nullptr;
        }

        if (highlightedTower != nearbyTowers[candidateIndex])
        {
            if (highlightedTower)
                RemoveObject(highlightedTower, 0);
            AddFeedbackObject(nearbyTowers[candidateIndex]);
            highlightedTower = nearbyTowers[candidateIndex];
        }
        return;
    }

    if (highlightedTower)
    {
        RemoveObject(highlightedTower, 0);
        highlightedTower = nullptr;
    }

    ScriptClassDefinition* towerDefinition = selectedTowerDefinition;
    if (!towerDefinition)
    {
        if (!placementSettlement)
        {
            towerDefinition = towerDefinitions.front();
        }
        else
        {
            int bestDistance = kInitialTowerDistance;
            for (stl::vector<ScriptClassDefinition*>::iterator definitionIterator = towerDefinitions.begin();
                 definitionIterator != towerDefinitions.end(); ++definitionIterator)
            {
                ScriptClassDefinition*& definition = *definitionIterator;
                Point32 offset(0, 0);
                if (definition->GetEntityResource()->pointCount > 0)
                {
                    int pointIndex = 0;
                    do
                    {
                        if (definition->GetEntityResource()->points[pointIndex].kind == kTowerConnectionPointKind)
                        {
                            EntityResource* resource = definition->GetEntityResource();
                            offset = resource->points[pointIndex].position;
                            break;
                        }
                        ++pointIndex;
                    }
                    while (pointIndex < definition->GetEntityResource()->pointCount);
                }
                int towerX = position.x + offset.x;
                int towerY = position.y + offset.y;
                Point32 settlementPosition;
                Point32* reference = placementSettlement->GetPosition(&settlementPosition);
                unsigned int deltaX = static_cast<unsigned int>(towerX) - static_cast<unsigned int>(reference->x);
                unsigned int deltaY = static_cast<unsigned int>(towerY) - static_cast<unsigned int>(reference->y);
                int distance = static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY));
                if (distance < bestDistance)
                {
                    towerDefinition = definition;
                    bestDistance = distance;
                }
            }
        }
    }

    if (towerPreviewObject && towerPreviewObject->definition == towerDefinition)
    {
        UpdateObjectPlacement(towerPreviewObject, &position);
        return;
    }

    if (towerPreviewObject)
        RemoveObject(towerPreviewObject, 1);
    towerPreviewObject = CreateFeedbackObject(&position, towerDefinition, placementPlayer);
}

void CVXWallPlaceTool::FinishToolAction(int x, int y)
{
    if (!towerPreviewObject && !highlightedTower)
        return;

    int clampedX = ClampPlacementCoordinate(x, g_mapView->viewport.left, g_mapView->viewport.right);
    int clampedY = ClampPlacementCoordinate(y, g_mapView->viewport.top, g_mapView->viewport.bottom);
    if (!CanPlaceAllObjects())
        return;

    Point32 inputPosition;
    Point32* position;
    if (highlightedTower)
    {
        inputPosition = highlightedTower->position;
        position = &inputPosition;
    }
    else
    {
        position = UnprojectTerrainPoint(&inputPosition, clampedX, clampedY);
    }
    Point32 connectionPosition = *position;

    if (!placementChainStarted)
    {
        CVXMapObj* tower = highlightedTower ? highlightedTower : towerPreviewObject;
        CVXBuilding* nearbyBuilding = FindNearbySettlementBuilding(static_cast<CVXBuilding*>(tower));
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(nearbyBuilding->settlementId));
        connectionAnchor.x = connectionPosition.x;
        placementSettlement = settlement;
        connectionAnchor.y = connectionPosition.y;
        placementChainStarted = 1;
    }
    else
    {
        const Point32& start = selectedSegment->connectionPoints[selectedEndpoint];
        const Point32& end = selectedSegment->connectionPoints[selectedEndpoint ^ 1u];
        int deltaX = end.x - start.x;
        int deltaY = end.y - start.y;
        connectionAnchor.x += deltaX;
        connectionAnchor.y += deltaY;
        if (wallPreviewObject)
        {
            ApplyObjectOccupancyToTerrain(wallPreviewObject);
            CVXBuilding* building = GetPlacementBuilding(wallPreviewObject);
            if (building)
                building->RegisterWithSettlement(placementSettlement->settlementNumber);
            RemoveObject(wallPreviewObject, 0);
        }
    }

    if (highlightedTower)
        towerPreviewObject = highlightedTower;
    if (towerPreviewObject)
    {
        CVXBuilding* building = GetPlacementBuilding(towerPreviewObject);
        if (building)
            building->RegisterWithSettlement(placementSettlement->settlementNumber);
    }
    RemoveObject(towerPreviewObject, 0);
    ApplyObjectOccupancyToTerrain(towerPreviewObject);
    highlightedTower = nullptr;
    towerPreviewObject = nullptr;
    MarkEditorModified();
}

int CVXWallPlaceTool::CanPlaceObject(CVXMapObj* object)
{
    if (highlightedTower != object)
    {
        if (!object->definition->IsDerivedFromName("Wall") && !placementChainStarted)
            return CVXObjectFeedback::CanPlaceObject(object);
    }

    if (!placementSettlement)
        return 1;
    CObject* base = object;
    if (base && base->CastTo(g_scriptObjClassName))
    {
        CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(object);
        scriptObject->SetPlayer(placementSettlement->player->playerIndex);
    }
    return 1;
}

void CVXWallPlaceTool::FinishToolValueAdjustment(int x, int y)
{
    lastMousePosition = Point32(x, y);
    placementChainStarted = 0;
    placementSettlement = nullptr;

    if (highlightedTower)
        RemoveObject(highlightedTower, 0);

    if (wallPreviewObject)
    {
        wallPreviewObject->RefreshVisibleObject();
        RemoveObject(wallPreviewObject, 1);
        wallPreviewObject = nullptr;
    }
    else
    {
        CVXToolWnd::RefreshSelectedToolInterface();
    }
}

void CVXWallPlaceTool::ReadOptionsFromDialog(CUIControl* dialog)
{
    CUIComboBox* combo = static_cast<CUIComboBox*>(
        GetPlacementDialog(g_toolOptionsDialog)->FindChildOfClass(kTowerSelectionControlId, g_itemSelectionComboClassName));
    if (!combo)
        return;

    unsigned int selectedIndex = combo->GetSelectedIndex();
    ScriptClassDefinition* definition = selectedIndex ? towerDefinitions[selectedIndex - 1] : nullptr;
    if (selectedTowerDefinition == definition)
        return;

    selectedTowerDefinition = definition;
    if (definition && towerPreviewObject)
    {
        Point32 position = towerPreviewObject->position;
        CVXMapObj* replacement = CreateFeedbackObject(&position, definition, placementPlayer);
        RemoveObject(towerPreviewObject, 1);
        towerPreviewObject = replacement;
    }
}

void CVXWallPlaceTool::WriteOptionsToDialog(CUIControl* dialog)
{
    char text[128];
    CUITextW* label = static_cast<CUITextW*>(
        GetPlacementDialog(g_toolOptionsDialog)->FindChildOfClass(kPlacementStatusControlId, g_cUITextWClassName));

    if (CanPlaceAllObjects())
    {
        if (CVXObjectFeedback::placementPlayer != -1)
            placementPlayer = CVXObjectFeedback::placementPlayer;
        TranslateFormat(g_gameLocalization, text, "Player %d1", static_cast<unsigned int>(placementPlayer) + 1u);
    }
    else
    {
        TranslateFormat(g_gameLocalization, text, "Can't place");
    }
    label->SetText(text, 1);
}

void CVXWallPlaceTool::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (static_cast<unsigned short>(key) == VK_SHIFT)
    {
        if (message == kToolKeyPressed)
            shiftPressed = 1;
        else if (message == kToolKeyReleased)
            shiftPressed = 0;
        else
            return;
    }
    else if (static_cast<unsigned short>(key) == VK_CONTROL)
    {
        if (message == kToolKeyPressed)
            g_controlPressed = 1;
        else if (message == kToolKeyReleased)
            g_controlPressed = 0;
        else
            return;
    }
    else
    {
        CVXToolWnd::HandleKeyEvent(message, key, keyData);
        return;
    }

    OnMouseMove(lastMousePosition.x, lastMousePosition.y);
}
