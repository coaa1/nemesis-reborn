#pragma once
#include "base/Strings.h"
#include "editor/DecorationTool.h"
#include "ui/Browser.h"
#include "ui/Dialog.h"
#include "ui/PropertyDialog.h"
#include "ui/Window.h"

class CUITreeBrowseable;
class CWindow;
class DecorationToolEntry;
class DefaultEditorToolEntry;
class EditorTreeEntry;
class InterfaceDialog;

#pragma pack(push, 2)
class DefaultEditorToolEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateDefaultToolBrowseable(const char* label);
    DefaultEditorToolEntry(const char* label) : EditorTreeEntry(label), entryCount(0)
    {
        CopyString(dialogIniPath, "EditorIni/DefaultTool.ini");
    }

    int entryCount;
    unsigned char reserved[320];   // allocated by the original, never read or written
};

class TerrainPaintingEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual TerrainPaintingEntry* CreateTerrainToolEntry(const char* label);
    TerrainPaintingEntry(const char* label) : EditorTreeEntry(label), terrainTypeCount(0)
    {
        CopyString(dialogIniPath, "EditorIni/TerrainSettings.ini");
    }

    int terrainTypeCount;
    int terrainTypes[80];
};

class TerrainHeightAdjustmentEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateRegisteredEntryWithSharedSource(const char* label);
    TerrainHeightAdjustmentEntry() : EditorTreeEntry("Set height"), heightMode(4), settingsFile("EditorIni/HeightSetSettings.ini")
    {
        CopyString(dialogIniPath, "EditorIni/HeightSetSettings.ini");
    }

    int heightMode;
    unsigned char reserved[4];   // allocated by the original, never read or written
    const char* settingsFile;
};

class TerrainHeightSmoothingEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateRegisteredEntryWithSharedSource(unsigned int argument);
    TerrainHeightSmoothingEntry() : EditorTreeEntry("Smooth"), heightMode(3), settingsFile("EditorIni/HeightBlurSettings.ini")
    {
        CopyString(dialogIniPath, "EditorIni/HeightBlurSettings.ini");
    }

    int heightMode;
    unsigned char reserved[4];   // allocated by the original, never read or written
    const char* settingsFile;
};

class TerrainHeightPaintingEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual CUITreeBrowseable* CreateRegisteredEntryWithSharedSource(unsigned int argument);
    TerrainHeightPaintingEntry() : EditorTreeEntry("Raise/lower"), heightMode(1), settingsFile("EditorIni/HeightPaintSettings.ini")
    {
        CopyString(dialogIniPath, "EditorIni/HeightPaintSettings.ini");
    }

    int heightMode;
    unsigned char reserved[4];   // allocated by the original, never read or written
    const char* settingsFile;
};

class DecorationPaletteEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual DecorationToolEntry* CreateGroup(const char* label);
    DecorationPaletteEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label), decorationTypeCount(0)
    {
        CopyString(dialogIniPath, settingsPath);
    }

    int decorationTypeCount;
    unsigned char reserved[320];   // allocated by the original, never read or written
};

class MapToolsDialog : public InterfaceDialog
{
public:
    virtual ~MapToolsDialog();
    virtual int HandleEvent(void* event);
    void InitializeCompactLayout();
    void Collapse();
    MapToolsDialog(CWindow* parent) : InterfaceDialog(parent), expanded(0)
    {
    }

    int expanded;
    unsigned short collapsedHeight;
};

class ObjectPlacementEntry : public EditorTreeEntry
{
public:
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual ObjectPlacementEntry* CreatePlaceObjectToolEntry(const char* label);
    ObjectPlacementEntry(const char* label) : EditorTreeEntry(label), placementMode(0)
    {
        CopyString(dialogIniPath, "");
    }
    ObjectPlacementEntry(const char* label, const char* settingsPath) : EditorTreeEntry(label), placementMode(nullptr)
    {
        CopyString(dialogIniPath, settingsPath);
    }

    void* placementMode;
};
#pragma pack(pop)

void InitializeEditorTools();

extern DefaultEditorToolEntry* g_selectedEditorToolEntry;
extern int g_invalidTerrainsOption;
