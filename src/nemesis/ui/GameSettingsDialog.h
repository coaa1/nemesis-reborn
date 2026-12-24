#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "game/GameSettings.h"
#include "game/PlayerSetup.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/Window.h"
#include "world/MapMetadata.h"

class CUISList;
class CVXUIMultiplayerGame;
class CVXUIPlayerComboBox;
class CWindow;
class GameSettings;
class GameSettingsDialog;
struct ListEntry;
class MapMetadata;
struct MultiplayerGameSettings;
class TVXBasicGameSettings;

#pragma pack(push, 2)
class GameSettingsDialog : public InterfaceDialog
{
public:
    virtual ~GameSettingsDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    GameSettingsDialog(CWindow* owner);
    void PopulateMapSettings(TVXBasicGameSettings* mapSettings, MapMetadata* metadata);
    void PopulateGameSettings(MultiplayerGameSettings* settings);
    void ReadGameSettings(MultiplayerGameSettings* settings);

    CVXUIMultiplayerGame* settingsOwner;
    unsigned char settingsState;
    stl::vector<stl::string> ownedStrings;
};
#pragma pack(pop)

stl::string BuildGameSettingsDescription(GameSettings* settings, unsigned char loadFlag);
void ShowGameSettingsDialog(CWindow* owner);
void ClearGameSettingsDialogOwnerIfMatching(CVXUIMultiplayerGame* owner);
void ReleaseSettingsListItemStrings(CUISList* list, ListEntry* item);
bool IsGameScriptSortKeyLess(unsigned int unused1, const char* left, unsigned int unused3, const char* right);
void PopulateGameScriptList(CVXUIPlayerComboBox* control);
void PopulateGameSettingOptions(stl::string settingName, CVXUIPlayerComboBox* control);
char* GetGameSettingValueDescription(const char* settingName, const char* value);
void PopulateScenarioList(CUISList* list, int loadMode, int category);

extern const char g_defaultMapName[12];
extern char g_gameTypeNames[16][32];
extern char g_startingGoldNames[16][32];
extern char g_populationLevelNames[][32];
extern char g_seasonChoiceNames[16][32];
extern char g_gameSpeedNames[][32];
extern char g_mapSizeFilterNames[16][32];
extern char g_mapSizeNames[16][32];
extern const unsigned int kScenarioCategoryFilterMasks[4];
extern int g_populationLimitChoices[];
extern int g_gameSpeedChoices[];
extern GameSettingsDialog* g_gameSettingsDialog;
extern int g_gameSettingsEntryListsInitialized;
extern char g_gameSettingDescriptionBuffer[1024];
