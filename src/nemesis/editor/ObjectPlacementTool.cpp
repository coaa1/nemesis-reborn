#include "editor/ObjectPlacementTool.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DefaultTool.h"
#include "editor/ItemHolderProperties.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/ToolWindow.h"
#include "editor/WallPlacementTool.h"
#include "engine/ScriptInterpreter.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Teleport.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "ui/Browser.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/TerrainPassability.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int UnitPlacementFlag = 0x00400000;
constexpr unsigned int BuildingPlacementFlag = 0x00800000;
constexpr unsigned int EnabledControlFlag = 2;
constexpr unsigned int PlayerControlId = 0x6000;
constexpr unsigned int FirstPlayerOptionId = 0x6660;
constexpr unsigned int LastPlayerOptionId = 0x6669;
constexpr unsigned int HorizontalGapControlId = 0x6662;
constexpr unsigned int VerticalGapControlId = 0x6663;
constexpr int ShipyardEdgeClearance = 1024;
constexpr int NoPlacementPlayer = -1;
constexpr unsigned int PlacementTextCapacity = 128;

void SetPlacementControlEnabled(CWindow* control, bool enabled)
{
    control->ModifyFlags(enabled ? EnabledControlFlag : 0, enabled ? 0 : EnabledControlFlag, 1);
}

CUIDialog* GetPlacementDialog(CUIControl* control)
{
    return static_cast<CUIDialog*>(static_cast<CWindow*>(control));
}

void SetPlayerOptionControls(CUIDialog* dialog, bool enabled)
{
    for (unsigned int id = FirstPlayerOptionId; id <= LastPlayerOptionId; ++id)
    {
        auto* control = static_cast<CUIControl*>(dialog->FindChildOfClass(id, g_uiControlClassName));
        if (control)
        {
            SetPlacementControlEnabled(control, enabled);
        }
    }
}

const unsigned int kBuildingObjectFlag = 1u << 23;
const int kTowerPlacementSeparation = 700;
const int kBuildingPlacementSeparation = 500;
const int kPlacementSearchPadding = 512;
const int kSpatialCellSize = 256;
const int kSpatialGridColumns = 128;
const int kCircleIntersects = 1;
const int kCircleContains = 2;

Point32 ClampPlacementPoint(int x, int y)
{
    const Rect32& viewport = g_mapView->viewport;
    if (x < viewport.left)
        x = viewport.left;
    else if (x > viewport.right)
        x = viewport.right;
    if (y < viewport.top)
        y = viewport.top;
    else if (y > viewport.bottom)
        y = viewport.bottom;
    return Point32(x, y);
}

ScriptClassDefinition* GetPlacementScriptDefinition(CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

stl::vector<ScriptClassDefinition*> GetRegisteredPlacementDefinitions()
{
    stl::vector<ScriptClassDefinition*> definitions;
    for (const auto& entry : g_objectClassRegistry->classes)
    {
        if (entry.first == entry.second->className.c_str())
        {
            definitions.push_back(entry.second);
        }
    }
    stl::sort(definitions.begin(), definitions.end(),
        [](const ScriptClassDefinition* left, const ScriptClassDefinition* right)
        {
            return left->className < right->className;
        });
    return definitions;
}

void SortPlacementEntries(stl::vector<stl::pair<stl::string, void*>>& entries)
{
    stl::sort(entries.begin(), entries.end(),
        [](const stl::pair<stl::string, void*>& left, const stl::pair<stl::string, void*>& right)
        {
            return left.first < right.first;
        });
}

const unsigned int kNamedScriptObject = 0x400000;
const unsigned int kRepeatedPlacement = 1u << 22;
const unsigned int kBuildingPlacement = 1u << 23;

Point32 ClampPlacementActionPoint(int x, int y)
{
    const Rect32& viewport = g_mapView->viewport;
    if (x < viewport.left)
        x = viewport.left;
    else if (x > viewport.right)
        x = viewport.right;
    if (y < viewport.top)
        y = viewport.top;
    else if (y > viewport.bottom)
        y = viewport.bottom;
    return Point32{x, y};
}

void InvalidatePlacementPreview(CVXMapObj* object)
{
    if (object->visibleObject)
        static_cast<CVXVisibleEntity*>(object->visibleObject)->InvalidateView();
}

// Set on objects that belong to a player and register with a settlement.
const unsigned int kSettlementObjectFlag = 0x800000;

const int kFindTemplateByName = -1;
const unsigned int kUseDefinitionDefault = 0xffffffff;

int ClampToRange(int value, int low, int high)
{
    if (value < low)
        return low;
    return value > high ? high : value;
}

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

void RegisterIfItemHolder(CVXMapObj* object)
{
    CHandleObject* holder = static_cast<CHandleObject*>(CastObject(object, g_cvxItemHolderClassName));
    if (holder)
        RegisterMapItemHolder(holder);
}

void FoundSettlement(CVXBuilding* building)
{
    int settlementIndex = FindFirstEmptyTerrainObjectSlot();
    CVXSettlement* settlement = g_world->GetOrCreateSettlementFromString(
        settlementIndex, g_objectPlacementPlayer, building->GetSelectionClass(),
        kUseDefinitionDefault, kUseDefinitionDefault, kUseDefinitionDefault, kUseDefinitionDefault,
        kUseDefinitionDefault, kUseDefinitionDefault, kUseDefinitionDefault, kUseDefinitionDefault, "");
    building->RegisterWithSettlement(settlement->settlementNumber);
}

void JoinNearbySettlement(CVXBuilding* building)
{
    CVXBuilding* neighbour = FindNearbySettlementBuilding(building);
    if (!neighbour)
        return;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(neighbour->settlementId));
    building->RegisterWithSettlement(settlement->settlementNumber);
}

void PlaceBuilding(CVXBuilding* building)
{
    ApplyObjectOccupancyToTerrain(building);
    if (building->definition->requiresGroupedDeletion)
        FoundSettlement(building);
    else
        JoinNearbySettlement(building);

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    settlement->maxPopulation += building->definition->settlementPopulationContribution;
}

void PlaceLinkedTeleports(CVXTeleport* teleport, CVXTeleport*& pendingTeleport)
{
    // A teleport only works in pairs: the first one waits until its destination is placed.
    if (!pendingTeleport)
    {
        pendingTeleport = teleport;
        teleport->RefreshVisibleObject();
        return;
    }

    teleport->LinkDestination(pendingTeleport);
    FoundSettlement(teleport);
    FoundSettlement(pendingTeleport);
    teleport->RefreshVisibleObject();

    CVXTeleport* firstTeleport = pendingTeleport;
    pendingTeleport = nullptr;
    firstTeleport->RefreshVisibleObject();
    ApplyObjectOccupancyToTerrain(teleport);
    ApplyObjectOccupancyToTerrain(firstTeleport);
}

bool PlaceAsSettlementTemplate(CVXBuilding* building)
{
    RandomMapSettlementLibrary* library = g_game->terrainSettlementLibrary;
    if (!library || building->definition->settlementTemplateName.empty())
        return false;

    library->BeginTerrainHeightEditWithStoredBounds();
    ReportScriptError(library->PlaceSettlementTemplate(kFindTemplateByName,
        building->definition->settlementTemplateName.c_str(), building->position.x, building->position.y,
        building->player->playerIndex + 1, true, true));
    return true;
}
}

int SettlementPlacementSearch::ConsiderBuilding(CVXBuilding* candidate)
{
    if (!candidate || !(candidate->dwFlags & BuildingPlacementFlag))
    {
        candidate = nullptr;
    }
    if (candidate == sourceBuilding)
    {
        return 1;
    }

    const int separation = sourceBuilding->GetSeparationDistance(candidate);
    if (separation > maximumSeparation)
    {
        return 1;
    }

    if (!firstBuilding || sourceBuilding->GetSeparationDistance(firstBuilding) > separation)
    {
        if (!ResolveHandle(candidate->settlementId)
            || ResolveHandle(static_cast<CVXSettlement*>(ResolveHandle(candidate->settlementId))->centralBuildingId)
                == candidate)
        {
            firstBuilding = candidate;
        }
    }

    if (ResolveHandle(candidate->settlementId)
        && ResolveHandle(static_cast<CVXSettlement*>(ResolveHandle(candidate->settlementId))->centralBuildingId)
        && static_cast<CVXBuilding*>(ResolveHandle(
            static_cast<CVXSettlement*>(ResolveHandle(candidate->settlementId))->centralBuildingId))
                ->definition->deleteWithoutConfirmation == 0)
    {
        if (!selectedBuilding || sourceBuilding->GetSeparationDistance(selectedBuilding) > separation)
        {
            selectedBuilding = candidate;
        }
    }
    return 1;
}

CVXBuilding* FindNearbySettlementBuilding(CVXBuilding* source)
{
    int separation = source->GetSelectionClass()->IsDerivedFromName("Tower")
        ? kTowerPlacementSeparation : kBuildingPlacementSeparation;
    SettlementPlacementSearch query;
    ObjectPlayerQueryMasks masks;
    masks.Initialize(0, kBuildingObjectFlag);
    query.objectMask = masks.spatialMask;
    query.playerMask = masks.playerMask;
    query.sourceBuilding = source;
    query.maximumSeparation = separation;
    query.firstBuilding = nullptr;
    query.selectedBuilding = nullptr;

    Circle circle;
    circle.radius = source->definition->stepLength + separation + kPlacementSearchPadding;
    circle.center.x = source->position.x;
    circle.center.y = source->position.y;
    World* world = g_world;
    circle.radiusSquared = circle.radius * circle.radius;

    Rect32 search(circle.center.x - circle.radius, circle.center.y - circle.radius,
        circle.center.x + circle.radius, circle.center.y + circle.radius);
    search.Intersect(&world->bounds);
    unsigned int objectMask = query.objectMask;
    int firstColumn = search.left / kSpatialCellSize;
    unsigned int lastRow = search.bottom / kSpatialCellSize;
    int columnCount = search.right / kSpatialCellSize - firstColumn + 1;
    unsigned int row = search.top / kSpatialCellSize;
    int cellY = row * kSpatialCellSize;

    for (; row <= lastRow; ++row, cellY += kSpatialCellSize)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, cellY,
            (firstColumn + 1) * kSpatialCellSize, cellY + kSpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialGridColumns + firstColumn + column];
            if (cell.objectFlags & objectMask)
            {
                int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == kCircleIntersects || relation == kCircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == kCircleIntersects &&
                            circle.ClassifyPoint(&object->position) != kCircleContains)
                        {
                            continue;
                        }
                        if ((object->dwFlags & objectMask) && masks.MatchesPlayerMask(object) &&
                            query.ConsiderBuilding(static_cast<CVXBuilding*>(object)) == 0)
                        {
                            return query.selectedBuilding;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
    return query.selectedBuilding;
}

void DefencePlacementEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    SwitchEditorTool(propertyDialog, new CVXWallPlaceTool(groupName));
}

void PopulateEditorObjectPlacementTree()
{
    CUITreeBrowseable* root = static_cast<CUITreeBrowseable*>(g_editorToolsTree->GetFirstNode());
    stl::vector<stl::pair<stl::string, void*>> entries;
    EditorPlacementEntryCollector collector;
    collector.entries = &entries;
    const auto definitions = GetRegisteredPlacementDefinitions();
    for (ScriptClassDefinition* definition : definitions)
    {
        collector.CollectObjectEntry(definition->className, definition);
    }
    SortPlacementEntries(entries);
    for (const auto& entry : entries)
    {
        stl::string path = entry.first;
        stl::string::size_type start = !path.empty() && path[0] == '/' ? 1 : 0;
        CUITreeBrowseable* parent = root;
        for (auto slash = path.find('/', start); slash != stl::string::npos; slash = path.find('/', start))
        {
            const stl::string component = path.substr(start, slash - start);
            parent = parent->FindOrCreateLocalizedChild(component.c_str());
            start = slash + 1;
        }
        CUITreeBrowseable* node = parent->FindOrCreateLocalizedChild(path.c_str() + start);
        static_cast<ObjectPlacementEntry*>(node)->placementMode = entry.second;
    }
}

void EditorPlacementEntryCollector::CollectObjectEntry(stl::string path, void* definition)
{
    auto* objectDefinition = static_cast<ScriptClassDefinition*>(definition);
    if (objectDefinition->placementName != "**Invalid**")
    {
        entries->push_back(stl::make_pair(stl::string(GetTranslatedStringData(objectDefinition->placementName)), definition));
    }
}

void PopulateEditorDefencePlacementEntries(CUITreeBrowseable* parent, const char* prefix)
{
    stl::map<stl::string, DefencePlacementEntry*> selected;
    stl::vector<stl::pair<stl::string, void*>> entries;
    EditorPlacementEntryCollector collector;
    collector.entries = &entries;
    const auto definitions = GetRegisteredPlacementDefinitions();
    for (ScriptClassDefinition* definition : definitions)
    {
        collector.CollectDefenceEntry(definition->className, definition);
    }
    SortPlacementEntries(entries);
    for (const auto& entry : entries)
    {
        ScriptClassDefinition* definition = static_cast<ScriptClassDefinition*>(entry.second);
        const stl::string& name = definition->defenceGroup;
        if (name.empty() || name.compare(0, stl::string(prefix).size(), prefix) != 0 ||
            selected.find(name) != selected.end())
        {
            continue;
        }
        DefencePlacementEntry* defence = new DefencePlacementEntry(name.c_str());
        RegisterEditorObject(defence);
        g_editorToolsTree->InsertNode(defence, parent, 2);
        selected[name] = defence;
    }
}

CUITreeBrowseable* DefencePlacementEntry::CreateRegisteredEntryWithOwnedText(const char* text)
{
    auto* entry = new DefencePlacementEntry(text, dialogIniPath);
    RegisterEditorObject(entry);
    return entry;
}

void EditorPlacementEntryCollector::CollectDefenceEntry(stl::string path, void* definition)
{
    auto* objectDefinition = static_cast<ScriptClassDefinition*>(definition);
    if (objectDefinition->defenceGroup != "**Invalid**")
    {
        entries->push_back(stl::make_pair(stl::string(GetTranslatedStringData(objectDefinition->defenceGroup)), definition));
    }
}

CVXMapObj* CreateAndPlaceEditorObject(const Point32* position, void* definition, unsigned int value)
{
    CVXMapObj* object = static_cast<CVXMapObj*>(definition);
    g_objectClassRegistry->CreateObject(static_cast<ScriptClassDefinition*>(definition), &object);
    CObject* base = object;
    if (base)
    {
        CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
        if (scriptObject)
        {
            scriptObject->SetPlayer(value);
        }
    }
    object->SetPosition(const_cast<Point32*>(position), 1, 1);
    return object;
}

void DeleteEditorObject(CVXMapObj* object)
{
    if (!object)
    {
        return;
    }
    if (object->visibleObject)
    {
        object->visibleObject->SetHiddenState(1);
    }
    if ((object->dwFlags & kNamedScriptObject) && static_cast<CVXScriptObj*>(object)->GetName())
    {
        RemoveNumberedPropertyBrowserEntry("CurMap/NamedUnits", object->Handle, 1);
    }
    const Point32 position = object->position;
    Point32 detachedPosition = {-1, -1};
    object->SetPosition(&detachedPosition, 1, 1);
    EntityResource* resource = GetPlacementScriptDefinition(object)->GetEntityResource();
    RebuildTerrainBlockingForObject(resource, position.x, position.y);
    delete object;
}

int IsTowerObject(CVXMapObj* object)
{
    return GetPlacementScriptDefinition(object)->IsDerivedFromName("Tower");
}

int IsWallObject(CVXMapObj* object)
{
    return GetPlacementScriptDefinition(object)->IsDerivedFromName("Wall");
}

const char* CVXObjPlaceTool::GetClassName()
{
    return g_cvxObjPlaceToolClassName;
}

void* CVXObjPlaceTool::CastTo(const char* className)
{
    if (className == g_cvxObjPlaceToolClassName)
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

Rect32 ApplyObjectOccupancyToTerrain(CVXMapObj* object)
{
    MapResourceData* resource = static_cast<MapResourceData*>(static_cast<void*>(object->GetDefinitionData()));
    if (!resource->occupiedCellMask)
        return Rect32(0, 0, -1, -1);

    int y = object->position.y;
    int x = object->position.x;
    Rect32 localBounds;
    const Rect32& bounds = *resource->GetTerrainOccupancyBounds(&localBounds);
    Rect32 translated(bounds.left + x, bounds.top + y, bounds.right + x, bounds.bottom + y);
    ApplyEntityOccupancyToTerrain(static_cast<EntityResource*>(static_cast<void*>(resource)), object->position.x, object->position.y,
        translated.left, translated.top, translated.right, translated.bottom);
    return translated;
}

CVXObjPlaceTool::CVXObjPlaceTool(void* definition)
    : CVXToolWnd(), CVXObjectFeedback(), objectDefinition(static_cast<ScriptClassDefinition*>(definition)),
      previewObject(nullptr), placementPreviews(), placementPoints(), placementActionState(0),
      pendingTeleport(nullptr), pendingTeleportTransferred(0)
{
    placementMessage = nullptr;
}

CVXObjPlaceTool::~CVXObjPlaceTool()
{
    if (previewObject)
        RemoveObject(previewObject, 1);
    if (!pendingTeleportTransferred)
    {
        DeleteEditorObject(pendingTeleport);
        pendingTeleport = nullptr;
    }
}

void CVXObjPlaceTool::OnToolSwitch(CVXToolWnd* nextTool)
{
    CObject* nextObject = nextTool;
    if (!nextObject)
        return;
    CVXObjPlaceTool* placementTool = static_cast<CVXObjPlaceTool*>(nextObject->CastTo(g_cvxObjPlaceToolClassName));
    if (placementTool && pendingTeleport && placementTool->objectDefinition->IsDerivedFromName("Teleport"))
    {
        placementTool->pendingTeleport = pendingTeleport;
        pendingTeleportTransferred = 1;
    }
}

void CVXObjPlaceTool::UpdateStatus()
{
    if (!pendingTeleport)
        return;

    char message[1024];
    CopyString(message, "Place the other side of the cave");
    g_gameLocalization->TranslateInPlace(message, sizeof(message) - 1, "editor");
    g_game->placementStatusText->SetText(message);
}

void CVXObjPlaceTool::OnClick(int x, int y)
{
    Point32 clamped = ClampPlacementActionPoint(x, y);
    placementPreviews.clear();
    Point32 position{x, y};
    UnprojectTerrainPoint(&position, clamped.x, clamped.y);
    dragOrigin = position;
}

void CVXObjPlaceTool::ContinueToolAction(int x, int y)
{
    Point32 clamped = ClampPlacementActionPoint(x, y);
    ReadOptionsFromDialog(g_toolOptionsDialog);
    Point32 position;
    UnprojectTerrainPoint(&position, clamped.x, clamped.y);
    for (unsigned int index = 0; index < placementPreviews.size(); ++index)
    {
        InvalidatePlacementPreview(placementPreviews[index]);
        RemoveObject(placementPreviews[index], 1);
    }
    if (!previewObject)
        return;
    if (previewObject->dwFlags & kRepeatedPlacement)
    {
        placementPreviews.clear();
        Point32 invalidPosition{-1, -1};
        UpdateObjectPlacement(previewObject, &invalidPosition);
        int diameter = objectDefinition->stepLength * 2;
        int stepX = g_objectPlacementHorizontalGap + diameter;
        if (position.x <= dragOrigin.x)
            stepX = -stepX;
        int stepY = g_objectPlacementVerticalGap + diameter;
        if (position.y <= dragOrigin.y)
            stepY = -stepY;
        int columns = (position.x - dragOrigin.x) / stepX + 1;
        int rowsMinusOne = (position.y - dragOrigin.y) / stepY;
        position = dragOrigin;
        do
        {
            for (int row = 0; row <= rowsMinusOne; ++row)
            {
                CVXMapObj* object = CreateFeedbackObject(&position, objectDefinition, g_objectPlacementPlayer);
                if (object)
                    placementPreviews.push_back(object);
                position.y += stepY;
            }
            position.x += stepX;
            position.y = dragOrigin.y;
        } while (--columns);
    }
    else if (previewObject->dwFlags & kBuildingPlacement)
    {
        UpdateObjectPlacement(previewObject, &position);
    }
}

void CVXObjPlaceTool::FinishToolAction(int x, int y)
{
    const Rect32& viewport = g_mapView->viewport;
    x = ClampToRange(x, viewport.left, viewport.right);
    y = ClampToRange(y, viewport.top, viewport.bottom);

    for (unsigned int index = 0; index < placementPreviews.size(); ++index)
    {
        CVXMapObj* preview = placementPreviews[index];
        if (preview->visibleObject)
            preview->visibleObject->InvalidateView();

        bool canPlacePreview = CanPlaceObject(preview) != 0;
        if (canPlacePreview)
            ApplyObjectOccupancyToTerrain(preview);
        RemoveObject(preview, !canPlacePreview);
    }
    placementPreviews.clear();

    bool canPlace = CanPlaceObject(previewObject) != 0;
    if (previewObject && !ContainsFeedbackObject(previewObject))
        RegisterIfItemHolder(previewObject);
    RemoveObject(previewObject, !canPlace);

    if (canPlace)
    {
        if (!previewObject || !(previewObject->dwFlags & kSettlementObjectFlag))
        {
            ApplyObjectOccupancyToTerrain(previewObject);
        }
        else
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(previewObject);
            if (PlaceAsSettlementTemplate(building))
            {
                // The object only marked the spot for the template, so it stays the preview.
                AddFeedbackObject(previewObject);
                return;
            }

            CVXTeleport* teleport = static_cast<CVXTeleport*>(CastObject(building, g_teleportClassName));
            if (teleport)
                PlaceLinkedTeleports(teleport, pendingTeleport);
            else
                PlaceBuilding(building);
        }
    }

    Point32 position;
    previewObject = CreateFeedbackObject(UnprojectTerrainPoint(&position, x, y), objectDefinition,
        g_objectPlacementPlayer);
    MarkEditorModified();
}

void CVXObjPlaceTool::OnMouseMove(int x, int y)
{
    Point32 cursor = ClampPlacementPoint(x, y);
    ReadOptionsFromDialog(g_toolOptionsDialog);
    InvokeScriptMethodOnListedObjects(g_objectPlacementPlayer);
    Point32 position;
    UnprojectTerrainPoint(&position, cursor.x, cursor.y);
    UpdateObjectPlacement(previewObject, &position);
    if (placementMessage)
        CopyString(g_objectPlacementStatusText, placementMessage);
    g_gameLocalization->TranslateInPlace(g_objectPlacementStatusText, sizeof(g_objectPlacementStatusText), "editor");
    g_game->placementStatusText->SetText(g_objectPlacementStatusText);
}

void CVXObjPlaceTool::InitializeTool()
{
    StartFeedbackUpdates();
    CVXToolWnd::InitializeTool();
    Point32 position{-1, -1};
    previewObject = CreateFeedbackObject(&position, objectDefinition, g_objectPlacementPlayer);
    CUIDialog* dialog = GetPlacementDialog(g_toolOptionsDialog);
    auto* playerCombo = static_cast<CUIComboBox*>(dialog->FindChildOfClass(PlayerControlId, g_itemSelectionComboClassName));

    if (!previewObject || !(previewObject->dwFlags & (UnitPlacementFlag | BuildingPlacementFlag)))
    {
        SetPlayerOptionControls(dialog, false);
        SetPlacementControlEnabled(playerCombo->dropDownButton, false);
        SetPlacementControlEnabled(playerCombo->textControl, false);
        SetPlacementControlEnabled(playerCombo->layoutOptions, false);
    }

    if (playerCombo)
    {
        if (previewObject && (previewObject->dwFlags & BuildingPlacementFlag))
        {
            SetPlayerOptionControls(dialog, false);
            SetPlacementControlEnabled(playerCombo->dropDownButton, true);
            SetPlacementControlEnabled(playerCombo->textControl, true);
        }
        else
        {
            const bool enabled = previewObject && (previewObject->dwFlags & UnitPlacementFlag);
            SetPlayerOptionControls(dialog, enabled);
            SetPlacementControlEnabled(playerCombo->dropDownButton, enabled);
            SetPlacementControlEnabled(playerCombo->textControl, enabled);
        }
        if (previewObject && (previewObject->dwFlags & BuildingPlacementFlag)
            && !previewObject->definition->requiresGroupedDeletion)
        {
            SetPlacementControlEnabled(playerCombo, false);
        }
    }
    WriteOptionsToDialog(g_toolOptionsDialog);
}

int CVXObjPlaceTool::CanPlaceObject(CVXMapObj* object)
{
    ReadOptionsFromDialog(g_toolOptionsDialog);
    const int left = static_cast<int>(static_cast<unsigned int>(object->position.x) - ShipyardEdgeClearance);
    const int top = static_cast<int>(static_cast<unsigned int>(object->position.y) - ShipyardEdgeClearance);
    const int right = static_cast<int>(static_cast<unsigned int>(object->position.x) + ShipyardEdgeClearance);
    const int bottom = static_cast<int>(static_cast<unsigned int>(object->position.y) + ShipyardEdgeClearance);
    if (object->definition->IsDerivedFromName("BaseShipyard")
        && (left < g_world->bounds.left || right > g_world->bounds.right
            || top < g_world->bounds.top || bottom > g_world->bounds.bottom))
    {
        return 0;
    }

    const int canPlace = CVXObjectFeedback::CanPlaceObject(object);
    if (placementPlayer != NoPlacementPlayer)
    {
        g_objectPlacementPlayer = placementPlayer;
    }
    WriteOptionsToDialog(g_toolOptionsDialog);
    return canPlace;
}

void CVXObjPlaceTool::ReadOptionsFromDialog(CUIControl* control)
{
    CUIDialog* dialog = GetPlacementDialog(control);
    auto* playerCombo = static_cast<CUIComboBox*>(dialog->FindChildOfClass(PlayerControlId, g_itemSelectionComboClassName));
    g_objectPlacementPlayer = playerCombo->GetSelectedIndex();
    auto* horizontalGap = static_cast<CUITextW*>(dialog->FindChildOfClass(HorizontalGapControlId, g_cUITextWClassName));
    auto* verticalGap = static_cast<CUITextW*>(dialog->FindChildOfClass(VerticalGapControlId, g_cUITextWClassName));
    g_objectPlacementPlayer = playerCombo->GetSelectedIndex();
    if (horizontalGap && verticalGap)
    {
        char text[PlacementTextCapacity];
        horizontalGap->CopyText(text, sizeof(text));
        g_objectPlacementHorizontalGap = atol(text);
        verticalGap->CopyText(text, sizeof(text));
        g_objectPlacementVerticalGap = atol(text);
    }
}

void CVXObjPlaceTool::WriteOptionsToDialog(CUIControl* control)
{
    char desiredText[PlacementTextCapacity];
    char currentText[PlacementTextCapacity];
    CUIDialog* dialog = GetPlacementDialog(control);
    auto* playerCombo = static_cast<CVXUIPlayerComboBox*>(
        dialog->FindChildOfClass(PlayerControlId, g_itemSelectionComboClassName));
    if (playerCombo->GetSelectedIndex() != static_cast<unsigned int>(g_objectPlacementPlayer))
    {
        playerCombo->SetSelectedIndex(g_objectPlacementPlayer, 1);
    }
    auto* horizontalGap = static_cast<CUITextW*>(dialog->FindChildOfClass(HorizontalGapControlId, g_cUITextWClassName));
    auto* verticalGap = static_cast<CUITextW*>(dialog->FindChildOfClass(VerticalGapControlId, g_cUITextWClassName));
    if (playerCombo->GetSelectedIndex() != static_cast<unsigned int>(g_objectPlacementPlayer))
    {
        playerCombo->SetSelectedIndex(g_objectPlacementPlayer, 1);
    }
    if (horizontalGap && verticalGap)
    {
        _ltoa(g_objectPlacementHorizontalGap, desiredText, 10);
        horizontalGap->CopyText(currentText, PlacementTextCapacity);
        if (strcmp(desiredText, currentText) != 0)
        {
            horizontalGap->SetText(desiredText, PlacementTextCapacity);
        }
        _ltoa(g_objectPlacementVerticalGap, desiredText, 10);
        verticalGap->CopyText(currentText, PlacementTextCapacity);
        if (strcmp(desiredText, currentText) != 0)
        {
            verticalGap->SetText(desiredText, PlacementTextCapacity);
        }
    }
}

void CVXObjPlaceTool::SaveAndRemovePlacementPreviews()
{
    for (unsigned int index = 0; index < placementPreviews.size(); ++index)
    {
        placementPoints.push_back(placementPreviews[index]->position);
        CVXVisibleEntity* visible = placementPreviews[index]->visibleObject;
        if (visible)
            visible->InvalidateView();
        RemoveObject(placementPreviews[index], 1);
    }

    placementPreviews.clear();
    CVXMapObj* current = previewObject;
    savedPreviewPosition = current ? current->position : Point32(-1, -1);
    if (current)
    {
        if (current->visibleObject)
            current->visibleObject->InvalidateView();
        RemoveObject(previewObject, 1);
    }
}

void CVXObjPlaceTool::RestorePlacementPreviews()
{
    for (unsigned int index = 0; index < placementPoints.size(); ++index)
    {
        CVXMapObj* preview = CreateFeedbackObject(
            &placementPoints[index], objectDefinition, g_objectPlacementPlayer);
        placementPreviews.push_back(preview);
    }

    if (savedPreviewPosition.x < 0)
        previewObject = nullptr;
    else
        previewObject = CreateFeedbackObject(&savedPreviewPosition, objectDefinition, g_objectPlacementPlayer);
    placementPoints.clear();
}

void CVXObjPlaceTool::CycleSelection(int x, int y)
{
    CVXToolWnd::RefreshSelectedToolInterface();
}
