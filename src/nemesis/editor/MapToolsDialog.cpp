#include "editor/MapToolsDialog.h"

#include "base/Geometry.h"
#include "base/StandardString.h"
#include "base/Strings.h"
#include "editor/AreaTool.h"
#include "editor/BuildingImportDialog.h"
#include "editor/DecorationTool.h"
#include "editor/DefaultTool.h"
#include "editor/ExplorerState.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectPlacementTool.h"
#include "editor/TerrainPaintTool.h"
#include "editor/ToolWindow.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "resource/Browseable.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/ImageStripSelector.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"
#include "world/DecorObject.h"
#include "world/MapResourceData.h"
#include "world/TerrainDefinition.h"

#include "stl/string.h"

namespace
{
enum
{
    ToolEntryCapacity = 80,
    TerrainCategoryCount = 7,
    EditorFactionCount = 4,
    EditorLabelCapacity = 64,
    FactionNameCapacity = 16,
    PlaceUnderSection = 2,
    PlaceUnderGroup = 3,
    CompactDialogBottomOffset = 172,
    CompactFrameInsetAdjustment = 10,
    WindowVisibleFlag = 2,
    CompactControlFlag = 0x200,
    FirstCompactControlId = 0x4002,
    SecondCompactControlId = 0x4003,
    ThirdCompactControlId = 0x4004,
    CompactToggleControlId = 0x1000a,
    AdditionalCompactControlId = 0x100bb,
    CompactFrameId = 0x5001
};

void AppendDecorationType(DecorationToolEntry* entry, unsigned int decorationType)
{
    if (entry->decorationTypeCount < ToolEntryCapacity)
    {
        entry->decorationTypes[entry->decorationTypeCount] = decorationType;
        ++entry->decorationTypeCount;
    }
}

void AppendTerrainType(TerrainPaintingEntry* entry, int terrainId)
{
    if (entry->terrainTypeCount < ToolEntryCapacity)
    {
        entry->terrainTypes[entry->terrainTypeCount] = terrainId;
        ++entry->terrainTypeCount;
    }
}

void AddLoadedDecorations(DecorationToolEntry* decorations)
{
    for (unsigned int index = 0; index < g_maxDecorType; ++index)
    {
        unsigned int decorationType = g_loadedDecorTypes[index];
        const stl::string& categoryName = g_decorGroups[decorationType];
        if (categoryName.empty())
        {
            continue;
        }

        const char* subgroupName = g_decorSubgroups[decorationType].c_str();
        const char* decorationName = g_decorNames[decorationType].c_str();
        DecorationToolEntry* category =
            static_cast<DecorationToolEntry*>(decorations->FindLocalizedChild(categoryName.c_str()));
        if (!category)
        {
            category = decorations->CreateGroup(categoryName.c_str());
            g_editorToolsTree->InsertNode(category, decorations, PlaceUnderGroup);
        }
        AppendDecorationType(category, decorationType);

        if (*subgroupName)
        {
            DecorationToolEntry* subgroup =
                static_cast<DecorationToolEntry*>(category->FindLocalizedChild(subgroupName));
            if (!subgroup)
            {
                subgroup = category->CreateGroup(subgroupName);
                g_editorToolsTree->InsertNode(subgroup, category, PlaceUnderGroup);
            }
            subgroup->AddDecorationType(decorationType);
            category = subgroup;
        }
        DecorationToolEntry* leaf = category->CreateAndRegisterChild(decorationName);
        leaf->AddDecorationType(decorationType);
    }
}

void AddLoadedTerrains(TerrainPaintingEntry* terrains)
{
    const char* categoryNames[] = { "Invalid", "Grass", "Ground", "Sand", "Water", "Rocks", "Roads" };
    char categoryLabel[EditorLabelCapacity] = "";
    for (unsigned int type = 0; type < TerrainCategoryCount; ++type)
    {
        CopyString(categoryLabel, categoryNames[type]);
        for (int terrainId = 0; terrainId < static_cast<int>(g_game->terrainLayerCount); ++terrainId)
        {
            const TerrainDefinition& terrain = g_game->terrainLayers[terrainId];
            if (terrain.terrainType != type || (type == 0 && !g_invalidTerrainsOption))
            {
                continue;
            }

            const char* terrainName = terrain.display.c_str();
            TerrainPaintingEntry* category =
                static_cast<TerrainPaintingEntry*>(terrains->FindLocalizedChild(categoryLabel));
            if (!category)
            {
                category = terrains->CreateTerrainToolEntry(categoryLabel);
                g_editorToolsTree->InsertNode(category, terrains, PlaceUnderGroup);
            }
            AppendTerrainType(category, terrainId);

            TerrainPaintingEntry* leaf = category->CreateTerrainToolEntry(terrainName);
            g_editorToolsTree->InsertNode(leaf, category, PlaceUnderGroup);
            AppendTerrainType(leaf, terrainId);
        }
    }
}

CUITreeBrowseable* FindStructuresEntry(CUITreeBrowseable* root)
{
    char label[EditorLabelCapacity] = "Structures";
    g_gameLocalization->TranslateInPlace(label, sizeof(label), "editor");
    for (CBrowseable* entry = root->GetFirstChildBrowseable(); entry; entry = entry->GetNextSiblingBrowseable())
    {
        CUITreeBrowseable* treeEntry = static_cast<CUITreeBrowseable*>(entry);
        if (CompareStrings(reinterpret_cast<const unsigned char*>(treeEntry->text),
                           reinterpret_cast<const unsigned char*>(label)) == 0)
        {
            return treeEntry;
        }
    }
    return nullptr;
}

void AddStrongholdDefences(CUITreeBrowseable* structures)
{
    char labels[EditorFactionCount][EditorLabelCapacity] =
    {
        "Stronghold (Gaul)", "Stronghold (Roman)", "Stronghold (Carthage)", "Stronghold (Iberia)"
    };
    char factions[EditorFactionCount][FactionNameCapacity] = { "Gaul", "Roman", "Carthaginian", "Iberian" };
    for (unsigned int faction = 0; faction < EditorFactionCount; ++faction)
    {
        g_gameLocalization->TranslateInPlace(labels[faction], sizeof(labels[faction]), "editor");
    }
    for (CBrowseable* entry = structures->GetFirstChildBrowseable(); entry; entry = entry->GetNextSiblingBrowseable())
    {
        CUITreeBrowseable* treeEntry = static_cast<CUITreeBrowseable*>(entry);
        for (unsigned int faction = 0; faction < EditorFactionCount; ++faction)
        {
            if (CompareStrings(reinterpret_cast<const unsigned char*>(treeEntry->text),
                               reinterpret_cast<const unsigned char*>(labels[faction])) == 0)
            {
                PopulateEditorDefencePlacementEntries(treeEntry, factions[faction]);
                break;
            }
        }
    }
}

void ExpandAndSelect(CUITreeBrowseable* root)
{
    static_cast<CUITreeBrowser*>(g_editorToolsTree)->ExpandBrowseable(root, 0, 0);
    static_cast<CUITreeBrowser*>(g_editorToolsTree)->SelectBrowseable(root);
}

enum MapToolControlId
{
    ToolControlFirst = 0x4002,
    ToolControlSecond = 0x4003,
    ToolControlThird = 0x4004,
    ToolControlToggle = 0x1000a,
    ToolControlLast = 0x100bb,
    ToolFrame = 0x5001,
    TerrainSelection = 0x10,
    ExpandToolsCommand = 0x5000,
    FirstToolCommand = 0x10080,
    LastToolCommand = 0x100ff
};

const unsigned int HiddenWindowFlag = 1;
const unsigned int ToolPanelFlag = 2;
const unsigned int ToggleWindowFlag = 0x200;
const int ExpandedFrameInset = 10;
constexpr unsigned int kWindowCommandNotification = 0x12345604;
constexpr unsigned int kToolPanelVisibilityFlag = 2;
constexpr unsigned int kToggleExpansionCommand = 0x5000;
constexpr unsigned int kFirstToolCommand = 0x10080;
constexpr unsigned int kLastToolCommand = 0x100ff;
constexpr unsigned int kTerrainSelectionControlId = 0x10;

enum
{
    DecorationSelectionControlId = 0x10,
    SavedDecorationSelection = 4,
    RestoredDecorationSelection = 5,
    InsertAsChild = 3,
    InsertAsCategory = 2,
    MaximumToolTypes = 80,
    MapToolsInitialPosition = 0x0064000a,
    MapToolsInitialSize = 0x028a0138
};

enum HeightToolMode
{
    HeightToolAdjust = 1,
    HeightToolSmooth = 3,
    HeightToolPaint = 4
};

enum ToolOptionsControlId
{
    TerrainTypeSelectorId = 0x10,
    HeightValueTextId = 0x6662
};

// The saved selection skips index 4: picking that picture is remembered as 5.
const int SkippedTerrainSelection = 4;

const int ReplacementTerrainSelection = 5;
}

void MapToolsDialog::InitializeCompactLayout()
{
    if (expanded)
    {
        return;
    }
    Rect16 compactBounds = { bounds[0], bounds[1], bounds[2], bounds[3] };
    collapsedHeight = static_cast<unsigned short>(bounds[3] - bounds[1] + 1);
    compactBounds.bottom = static_cast<short>(compactBounds.top + CompactDialogBottomOffset);
    static_cast<CUIControl*>(FindChildOfClass(FirstCompactControlId, g_uiControlClassName))
        ->ModifyFlags(0, WindowVisibleFlag, 1);
    static_cast<CUIControl*>(FindChildOfClass(SecondCompactControlId, g_uiControlClassName))
        ->ModifyFlags(0, WindowVisibleFlag, 1);
    static_cast<CUIControl*>(FindChildOfClass(ThirdCompactControlId, g_uiControlClassName))
        ->ModifyFlags(0, WindowVisibleFlag, 1);
    static_cast<CUIControl*>(FindChildOfClass(CompactToggleControlId, g_uiControlClassName))
        ->ModifyFlags(CompactControlFlag, WindowVisibleFlag, 1);
    static_cast<CUIControl*>(FindChildOfClass(AdditionalCompactControlId, g_uiControlClassName))
        ->ModifyFlags(0, WindowVisibleFlag, 1);
    CUIFrame* frame = static_cast<CUIFrame*>(FindChildOfClass(CompactFrameId, g_cuiFrameClassName));
    frame->bottomInset = static_cast<short>(frame->bottomInset + CompactFrameInsetAdjustment);
    SetBounds(&compactBounds, 1, 1);
    expanded = 1;
}

void MapToolsDialog::Collapse()
{
    if (!expanded)
        return;

    Rect16 compactBounds = {bounds[0], bounds[1], bounds[2], bounds[3]};
    compactBounds.bottom = static_cast<short>(compactBounds.top + collapsedHeight - 1);
    static_cast<CUIControl*>(FindChildOfClass(ToolControlFirst, g_uiControlClassName))
        ->ModifyFlags(ToolPanelFlag, 0, HiddenWindowFlag);
    static_cast<CUIControl*>(FindChildOfClass(ToolControlSecond, g_uiControlClassName))
        ->ModifyFlags(ToolPanelFlag, 0, HiddenWindowFlag);
    static_cast<CUIControl*>(FindChildOfClass(ToolControlThird, g_uiControlClassName))
        ->ModifyFlags(ToolPanelFlag, 0, HiddenWindowFlag);
    static_cast<CUIControl*>(FindChildOfClass(ToolControlToggle, g_uiControlClassName))
        ->ModifyFlags(ToolPanelFlag, ToggleWindowFlag, HiddenWindowFlag);
    static_cast<CUIControl*>(FindChildOfClass(ToolControlLast, g_uiControlClassName))
        ->ModifyFlags(ToolPanelFlag, 0, HiddenWindowFlag);

    CUIFrame* frame = static_cast<CUIFrame*>(FindChildOfClass(ToolFrame, g_cuiFrameClassName));
    frame->bottomInset = static_cast<short>(frame->bottomInset - ExpandedFrameInset);
    SetBounds(&compactBounds, 1, 1);
    expanded = 0;
}

int MapToolsDialog::HandleEvent(void* event)
{
    const auto& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode != kWindowCommandNotification)
    {
        return InterfaceDialog::HandleEvent(event);
    }

    const unsigned int command = notification.firstParameter;
    if (command >= kFirstToolCommand && command <= kLastToolCommand)
    {
        if (HasFlags(kToolPanelVisibilityFlag))
        {
            ModifyFlags(0, kToolPanelVisibilityFlag, 1);
        }
        else
        {
            ModifyFlags(kToolPanelVisibilityFlag, 0, 1);
        }

        static_cast<CUITreeBrowser*>(g_editorToolsTree)->SelectNode(
            g_selectedEditorToolEntry ? &g_selectedEditorToolEntry->treeLinks : nullptr);
        if (g_currentEditorTool)
        {
            g_currentEditorTool->UpdateStatus();
        }
        else
        {
            CVXBasicGame* game = g_game;
            char nameChain[512];
            BuildBrowseableNameChain(nameChain);
            game->placementStatusText->SetText(nameChain);
        }
        return 0;
    }

    if (command == kToggleExpansionCommand)
    {
        if (expanded)
        {
            Collapse();
        }
        else
        {
            InitializeCompactLayout();
        }
        return 0;
    }
    return InterfaceDialog::HandleEvent(event);
}

// Compiler gap: not proven equal to the original (different: 251 of 254 trials agree. First difference: call #33 to 00000000: ecx is 0x9 in the original, 0x2 in the rebuilt). The game runs the original machine code for this function.
void InitializeEditorTools()
{
    ObjectPlacementEntry* root = new ObjectPlacementEntry("Tools", kEmptyTextLiteral);
    RegisterEditorObject(root);

    const Rect16 dialogBounds = { 10, 100, 312, 650 };
    g_explorerWindow = CreateConfiguredExplorerTreeBrowser(new MapToolsDialog(g_uiRootWindow), dialogBounds,
                                                         &g_editorToolsTree, "EditorIni/MapToolsDlg.ini", root);

    DecorationToolEntry* decorations = new DecorationToolEntry("Decorations", "EditorIni/DecorSettings.ini");
    RegisterEditorObject(decorations);
    g_editorToolsTree->InsertNode(decorations, root, PlaceUnderSection);
    AddLoadedDecorations(decorations);
    DecorationPaletteEntry* deleteDecorations =
        new DecorationPaletteEntry("Delete decorations", "EditorIni/DecorDelete.ini");
    g_editorToolsTree->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(deleteDecorations)),
                                 decorations, PlaceUnderGroup);

    EditorTreeEntry* height = new EditorTreeEntry("Height", kEmptyTextLiteral);
    RegisterEditorObject(height);
    g_editorToolsTree->InsertNode(height, root, PlaceUnderSection);
    TerrainHeightPaintingEntry* raiseLower = new TerrainHeightPaintingEntry;
    g_editorToolsTree->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(raiseLower)),
                                 height, PlaceUnderSection);
    TerrainHeightSmoothingEntry* smooth = new TerrainHeightSmoothingEntry;
    g_editorToolsTree->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(smooth)),
                                 height, PlaceUnderSection);
    TerrainHeightAdjustmentEntry* setHeight = new TerrainHeightAdjustmentEntry;
    g_editorToolsTree->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(setHeight)),
                                 height, PlaceUnderSection);

    TerrainPaintingEntry* terrains = new TerrainPaintingEntry("Terrains");
    RegisterEditorObject(terrains);
    g_terrainBrowserRoot = terrains;
    g_editorToolsTree->InsertNode(terrains, root, PlaceUnderSection);
    AddLoadedTerrains(terrains);

    PopulateEditorObjectPlacementTree(root);
    if (CUITreeBrowseable* structures = FindStructuresEntry(root))
    {
        AddStrongholdDefences(structures);
    }
    RegisterAreaTools(root);

    g_selectedEditorToolEntry = new DefaultEditorToolEntry("Edit objects");
    RegisterEditorObject(g_selectedEditorToolEntry);
    g_editorToolsTree->InsertNode(g_selectedEditorToolEntry, root, PlaceUnderGroup);

    ExpandAndSelect(root);
}

ObjectPlacementEntry* ObjectPlacementEntry::CreatePlaceObjectToolEntry(const char* label)
{
    return static_cast<ObjectPlacementEntry*>(
        RegisterEditorObject(new ObjectPlacementEntry(label, "EditorIni/PlaceObj.ini")));
}

void DecorationPaletteEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    SwitchEditorTool(propertyDialog, new CVXDecorToolWnd(nullptr, 0));
    ImageStripSelector* control = static_cast<ImageStripSelector*>(
        propertyDialog->FindChildOfClass(DecorationSelectionControlId, g_uiControlClassName));
    if (!control)
    {
        return;
    }
    int selectedIndex = *g_decorationDialogSettings;
    if (selectedIndex < 0)
    {
        selectedIndex = 0;
    }
    else if (selectedIndex > control->frameCount - 1)
    {
        selectedIndex = control->frameCount - 1;
    }
    control->selectedIndex = selectedIndex;
    control->Invalidate(control->bounds, 1);
}

void DecorationPaletteEntry::ClosePropertyDialog()
{
    ImageStripSelector* control = static_cast<ImageStripSelector*>(
        propertyDialog->FindChildOfClass(DecorationSelectionControlId, g_uiControlClassName));
    if (control)
    {
        *g_decorationDialogSettings = control->selectedIndex;
        if (*g_decorationDialogSettings == SavedDecorationSelection)
        {
            *g_decorationDialogSettings = RestoredDecorationSelection;
        }
    }
    EditorTreeEntry::ClosePropertyDialog();
}

TerrainPaintingEntry* TerrainPaintingEntry::CreateTerrainToolEntry(const char* label)
{
    TerrainPaintingEntry* entry = new TerrainPaintingEntry(label);
    RegisterEditorObject(entry);
    return entry;
}

void TerrainPaintingEntry::CreatePropertyDialog()
{
    if (terrainTypeCount <= 0)
    {
        return;
    }

    EditorTreeEntry::CreatePropertyDialog();
    auto* tool = new TerrainPaintTool(terrainTypes, terrainTypeCount);
    SwitchEditorTool(propertyDialog, tool);

    auto* selection = static_cast<ImageStripSelector*>(
        propertyDialog->FindChildOfClass(kTerrainSelectionControlId, g_uiControlClassName));
    if (!selection)
    {
        return;
    }

    int selectedIndex = *g_savedTerrainPaintSelectionIndex;
    if (selectedIndex < 0)
    {
        selectedIndex = 0;
    }
    else if (selectedIndex > selection->frameCount - 1)
    {
        selectedIndex = selection->frameCount - 1;
    }
    selection->selectedIndex = selectedIndex;
    selection->Invalidate(selection->bounds, 1);
}

void TerrainPaintingEntry::ClosePropertyDialog()
{
    if (terrainTypeCount <= 0)
        return;

    if (propertyDialog)
    {
        ImageStripSelector* terrainSelector = static_cast<ImageStripSelector*>(
            propertyDialog->FindChildOfClass(TerrainTypeSelectorId, g_uiControlClassName));
        if (terrainSelector)
        {
            *g_savedTerrainPaintSelectionIndex = terrainSelector->selectedIndex;
            if (*g_savedTerrainPaintSelectionIndex == SkippedTerrainSelection)
                *g_savedTerrainPaintSelectionIndex = ReplacementTerrainSelection;
        }
    }
    EditorTreeEntry::ClosePropertyDialog();
}

CUITreeBrowseable* DefaultEditorToolEntry::CreateDefaultToolBrowseable(const char* label)
{
    DefaultEditorToolEntry* entry = new DefaultEditorToolEntry(label);
    RegisterEditorObject(entry);
    return entry;
}

void DefaultEditorToolEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    SwitchEditorTool(propertyDialog, new CVXDefaultToolWnd());
}

CUITreeBrowseable* TerrainHeightAdjustmentEntry::CreateRegisteredEntryWithSharedSource(const char* label)
{
    SharedSourceToolEntry* entry = new SharedSourceToolEntry(label, settingsFile);
    RegisterEditorObject(entry);
    return entry;
}

void TerrainHeightAdjustmentEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();

    CVXToolWnd* heightTool;
    switch (heightMode)
    {
    case HeightToolAdjust:
        heightTool = new TerrainHeightAdjustmentToolWindow(heightMode);
        break;
    case HeightToolSmooth:
        heightTool = new TerrainHeightSmoothingToolWindow();
        break;
    case HeightToolPaint:
        heightTool = new TerrainHeightPaintingToolWindow();
        break;
    }
    SwitchEditorTool(propertyDialog, heightTool);

    CWindow* optionsWindow = g_toolOptionsDialog;
    static_cast<CUIDialog*>(optionsWindow)->FindChildOfClass(HeightValueTextId, g_cUITextWClassName);
}

void ObjectPlacementEntry::CreatePropertyDialog()
{
    EditorTreeEntry::CreatePropertyDialog();
    if (placementMode)
        SwitchEditorTool(propertyDialog, new CVXObjPlaceTool(placementMode));
}
