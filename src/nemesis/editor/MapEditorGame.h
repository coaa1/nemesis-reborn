#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "app/GameSession.h"
#include "engine/Sequence.h"
#include "game/GameSettings.h"
#include "resource/File.h"
#include "ui/ActionShortcutTable.h"
#include "ui/BasicGame.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/Window.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/TerrainEditing.h"

class ActionShortcutTable;
class CBrowseable;
class CFile;
class CObject;
class CVXMapObj;
class CVXToolWnd;
class CWindow;
class ConsoleTextLine;
class InterfaceDialog;
class MapEditorInterfaceDialog;
class MiniMapWindow;
class PlayerData;
class RandomMapSettings;
class RandomMapSettlementLibrary;
class SequenceRecord;
class TVXBasicGameSettings;
struct TerrainEditResourceLease;

#pragma pack(push, 2)
class MapEditorInterfaceDialog : public InterfaceDialog
{
public:
    virtual ~MapEditorInterfaceDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    MapEditorInterfaceDialog(CWindow* parent) : InterfaceDialog(parent)
    {
    }
};

#pragma pack(push, 1)
// Keeps shared terrain editing storage alive.
struct TerrainEditResourceLease
{
    TerrainEditResourceLease()
    {
        if (g_randomMapSharedResourceRefCount == 0)
        {
            g_terrainHeightUpdateQueue = new stl::deque<int>;
            g_terrainHeightEditMask = new unsigned char[0x100000];
            g_terrainHeightEditValues = new unsigned char[0x100000];
            g_pathCellVisitCounts = new unsigned char[0x100000]();
            InitializeLocalDistanceTable();
        }
        ++g_randomMapSharedResourceRefCount;
    }
};
#pragma pack(pop)

class MapEditorGame : public CVXBasicGame
{
public:
    virtual unsigned int ReadEditorWindowStoredWord();
    virtual int SaveCurrentMap();
    virtual const char* InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects, int unusedInterfaceOption, RandomMapSettings* randomMapSettings);
    virtual const char* MountGameArchive(char* name);
    virtual int UnmountGameArchive();
    virtual int SelectMap(char* mapName);
    virtual int UnmountCurrentMap();
    virtual const char* CreateGameInterface();
    virtual void DestroyGameInterface();
    virtual ~MapEditorGame();
    virtual const char* InitializeGameResources();
    virtual const char* DestroyGameResources();
    virtual const char* InitializeGameFromSettings(TVXBasicGameSettings* settings);
    virtual const char* EndGame();
    virtual const char* Update();
    virtual const char* ChangeMap(const stl::string* mapName);
    virtual const char* SaveGameArchive(const char* filename);
    virtual const char* ImportGameSettingsFromArchive(const char* filename);
    virtual const char* UndoEdit(int steps);
    virtual const char* RedoEdit(int steps);
    virtual void SetEditorBooleanState();
    virtual void ClearEditorBooleanState();
    virtual void InvertEditorBooleanState();
    MapEditorGame();
    void SaveCurrentGameFiles();
    PlayerData* GetPlayerSettings(int index);
    unsigned int ExportGameSettings(TVXBasicGameSettings* destination);
    ConsoleTextLine*& GetPlacementStatusLine()
    {
        return editorSelection;
    }
    void SetPlacementStatusLine(ConsoleTextLine* line)
    {
        editorSelection = line;
    }
    __declspec(property(get=GetPlacementStatusLine, put=SetPlacementStatusLine)) ConsoleTextLine* placementStatusText;
    ConsoleTextLine*& GetBrushStatusLine()
    {
        return editorState;
    }
    void SetBrushStatusLine(ConsoleTextLine* line)
    {
        editorState = line;
    }
    __declspec(property(get=GetBrushStatusLine, put=SetBrushStatusLine)) ConsoleTextLine* brushStatusText;

    CFile* archiveStream;
    PlayerData editorPlayers[16];
    MapEditorInterfaceDialog* infoBar;
    MapEditorInterfaceDialog* commandBar;
    RandomMapSettlementLibrary* settlementLibrary;
    ConsoleTextLine* editorSelection;
    ConsoleTextLine* editorState;
    TerrainEditResourceLease* terrainEditResourceLease;
    stl::deque<SequenceRecord> undoRecords;
    stl::deque<SequenceRecord> redoRecords;
    int archiveFallback;
};
#pragma pack(pop)

int InitializeEditorObjectRegistry();
void DestroyEditorObjectRegistryStorage();
CBrowseable* RegisterEditorObject(CBrowseable* object);
void DeleteRegisteredEditorObjects();
int HandleEditorShortcutEvent(void* event);
void ToggleEditorWindows(unsigned char mask, int toggleGroup);
void ShowEditorWindows(unsigned char mask, int hiddenOnly);
void CycleEditorWindowFocus();
void MarkEditorModified();
int IsEditorModified();
void CenterMapViewOnObject(const CVXMapObj* object);
void RegisterEditorExitNoOp();
void ReturnFromEditorExitCallback();
void RegisterEditorShutdownNoOp();
void ReturnFromEditorShutdownCallback();
const char* ImportMapsFromArchive(stl::string name, int adventure);
int RunEditorYesNoCancelDialog(const char* text);
int MapEditorConfirmationShortcut(int key, int keyData);
int PromptToSaveEditorChanges();

extern const char* const kCUITextRuntimeName;
extern const char kCurrentMapBrowserName[7];
extern const char g_mapTemplateSuffix[13];
extern const char kSaveChangesQuestion[33];
extern MiniMapWindow* g_miniMapWindow;
extern ActionShortcutTable g_actionShortcuts;
extern CVXToolWnd* g_currentEditorTool;
extern stl::vector<CBrowseable*> g_editorObjects;
extern CObject** g_editorObjectsEnd;
extern CObject** g_editorObjectsCapacityEnd;
extern int g_editorWindowToggleReleaseSeen;
extern unsigned int g_lastEditorWindowTogglePressTick;
extern int g_editorModified;
extern unsigned int g_hiddenEditorWindowMask;
