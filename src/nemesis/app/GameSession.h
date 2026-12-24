#pragma once
#include "stl/string.h"

struct LaunchOptions;
class TVXBasicGameSettings;

void RequestSaveGame(stl::string filename);
void RequestLoadGame(stl::string filename);
void RequestLoadSavedGame(stl::string filename);
void RequestMapChange(stl::string mapName);
void RequestGameSwitch();
const char* InitializeGameFromSettings();
const char* CreateGameForSettings();
const char* StartEditorMapTest();
const char* RunDefaultGame();
void WriteGameStatistics();
bool RunMainMenu(TVXBasicGameSettings** destination);
bool LoadEditorGameSettings(TVXBasicGameSettings** destination);
bool RunDirectMultiplayerMenu(TVXBasicGameSettings** destination, LaunchOptions* options);
const char* RunGameSession();

extern const int kSessionGameSubobjectVirtualBaseOffsets[2];
extern const int kSessionRootVirtualBaseOffsets[3];
extern unsigned int g_menuButtonFlagOverrideEnabled;
extern stl::string g_testSvgFilename;
extern char* g_testSvgFilenameEnd;
extern char* g_sessionOutputPrefixEnd;
extern int g_saveGameRequested;
extern int g_loadGameRequested;
extern int g_loadSavedGameRequested;
extern int g_mapChangeRequested;
extern int g_deferredSessionActionActive;
extern TVXBasicGameSettings* g_editableGameSettings;
extern TVXBasicGameSettings* g_savedEditorGameSettings;
extern unsigned char g_mapScrollCallbackRegistered;
