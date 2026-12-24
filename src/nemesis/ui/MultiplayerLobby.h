#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/GameSettings.h"
#include "game/PlayerBonus.h"
#include "game/PlayerSetup.h"
#include "network/GameLocator.h"
#include "network/GameShell.h"
#include "ui/List.h"
#include "ui/Menu.h"
#include "ui/MultiplayerChat.h"

class CNGameLocator;
class CNGameShell;
class CTCPGameLocator;
class CUISList;
class CVXUIMenuFrame;
class CVXUIMultiplayerGame;
struct DiscoveredLobbyGame;
class FixedStringPair;
class GameSettings;
struct LobbyConfiguration;
class MultiplayerChatDialog;
class PlayerProfile;
struct PlayerSetupEntry;
struct ShellSessionData;
class TranslationTable;

#pragma pack(push, 2)
class CVXUIMultiplayerGame : public CVXUIMenu, virtual public CObject
{
public:
    virtual ~CVXUIMultiplayerGame();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIMultiplayerGame(unsigned int networkMode);
    void UpdateStartButton();
    void PopulateAIProfileList(CUISList* list);
    void RefreshPlayerSelectionLists();
    void* GetGameSettings();
    void RefreshPlayerSlot(unsigned int slot);
    unsigned int FindPlayerSlot(int playerId);
    void RefreshPlayerSlots();
    void SaveSettingsToProfile();
    void SetPlayerSlotInfo(int slot, const char* name, const unsigned int* kind, const unsigned int* color, const int* ready, const unsigned int* race, const unsigned int* option, const unsigned int* extraOption);
    bool GetPlayerSlotInfo(int slot, const char** name, unsigned int* kind, unsigned int* color, int* ready, unsigned int* race, unsigned int* option, unsigned int* extraOption);
    void EnsureUniqueLocalPlayerColor();
    void StartGame();
    void RefreshPlayerSlotAndStartButton(unsigned int slot);
    void AppendPlayerChatMessage(int slot, const char* message);
    void BuildGameSettings(void** result);
    void ApplyLobbySettings(GameSettings* configuration);
    void SwapPlayerSlots(int firstSlot, int secondSlot);
    void HandlePlayerKicked(unsigned int slot);
    void UpdatePlayerCounts(int unused);
    void RefreshPlayerSlotListsAndStartButton(unsigned int slot);
    void UpdatePlayerCountsAndRefreshSlot(unsigned int slot);
    void RefreshMapDescription();
    void HandleSessionClosed();
    __declspec(property(get=GetSettingsChecksumAndBuild, put=SetSettingsChecksumAndBuild)) unsigned int settingsChecksumAndBuild;
    unsigned int GetSettingsChecksumAndBuild() const { return settings; }
    void SetSettingsChecksumAndBuild(unsigned int value) { settings = value; }
    __declspec(property(get=GetSettingsChecksumAndBuild)) unsigned int& settingsChecksumAndBuild;
    unsigned int& GetSettingsChecksumAndBuild() { return settings; }
    GameSettings& GetLobbySettings()
    {
        return *reinterpret_cast<GameSettings*>(&settings);
    }

    stl::vector<FixedStringPair> pendingPlayers;
    unsigned int networkMode;
    int localPlayerReady;
    int gameStarted;
    unsigned int wasKicked;
    unsigned int settings;
    int noBonus;
    int fogDisabled;
    int explorationDisabled;
    int allianceRelationFlag32;
    int allianceRelationFlag4;
    int useProfileRace;
    signed char playerIds[8];
    signed char playerRaces[8];
    unsigned char playerControls[8];
    unsigned int randomMapFlags;
    int syncSeed;
    unsigned int mapSizeShift;
    unsigned int startingGold;
    unsigned int worldPopulation;
    unsigned short configuredPlayerCount;
    unsigned char humanPlayerCount;
    unsigned char humanPlayerCapacity;
    signed char profileSelectionOffsets[8];
    signed char selectedAIProfiles[8];
    unsigned int gameSpeed;
    char victoryCondition[32];
    char victoryThreshold[16];
    char mapName[92];
    unsigned int season;
    stl::vector<PlayerSetupEntry> offlinePlayers;
    int aiProfileCount;
    char aiProfileLabels[256][128];
    MultiplayerChatDialog* chatDialog;
    CNGameShell* networkShell;
    unsigned char initialized;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};

class CVXUIMultiplayerLobby : public CVXUIMenu, virtual public CObject
{
public:
    virtual ~CVXUIMultiplayerLobby();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIMultiplayerLobby();
    void PopulateHostComboBox();
    void UpdateGameDescription(int gameIndex);
    void SearchGames();
    void RebuildGameList();
    void RefreshGameDiscovery(int rebuildGameList);
    void HostGame();
    void JoinGame(int gameIndex, const char* playerName, const char* password);

    stl::vector<DiscoveredLobbyGame> discoveredGames;
    CTCPGameLocator* broadcastGameLocator;
    CTCPGameLocator* hostGameLocator;
    char gameListText[16192];
    char hostHistoryText[4096];
    char hostAddress[256];
    stl::list<GameSettings> rememberedGameSettings;
    stl::list<stl::string> hostHistory;
    CVXUIMultiplayerGame* multiplayerGameMenu;
};

// Network peer description followed by multiplayer player attributes.
struct LobbyPeerData
{

    char description[64];
    unsigned int flags;
    unsigned int maximumAverageRoundTripTime;
    short address;
    unsigned char reserved[2];   // port word of the 16-byte socket address at +0x48, copied by CNetAddr::GetAddress 004268d0, never read individually
    unsigned int ipv4Address;
    unsigned char reserved2[8];   // tail of the 16-byte socket address at +0x48, copied by CNetAddr::GetAddress 004268d0, never read individually
    int ready;
    unsigned int kind;
    unsigned int color;
    unsigned int race;
    unsigned int team;
    unsigned int bonus;
};

// Shared multiplayer lobby options, map selection, and scenario values.
struct LobbyConfiguration
{

    unsigned int checksum;
    int noBonus;
    int fogDisabled;
    int explorationDisabled;
    int allianceRelationFlag32;
    int allianceRelationFlag4;
    int randomMap;
    unsigned char indexMap[8];
    unsigned char lastRaces[8];
    unsigned char control[8];
    unsigned int randomMapFlags;
    int syncSeed;
    unsigned int mapSizeShift;
    unsigned int startingGold;
    unsigned int worldPopulation;
    unsigned short playerCount;
    unsigned short playerCountPadding;
    unsigned char difficulties[8];
    unsigned char profileSelections[8];
    unsigned int gameSpeed;
    char victoryCondition[32];
    char victoryThreshold[16];
    char mapName[92];
    unsigned int season;
};

// Network session description followed by multiplayer lobby configuration.
struct MultiplayerSessionData
{

    ShellSessionData description;
    LobbyConfiguration lobby;
};

// A session advertisement header followed by its multiplayer game settings.
struct LobbySessionData
{

    char description[64];
    unsigned short peerCount;
    unsigned short readyCount;
    unsigned int eventStamp;
    unsigned char extraPeerLength;
    unsigned char extraLength;
    GameSettings lobbySettings;
};
#pragma pack(pop)

int BuildGameSpyArcadeLaunchCommand(stl::string* output);
void HandleMultiplayerLobbyEvent(CNGameLocator* locator, unsigned int event, void* value, unsigned int unused);
void HandleMultiplayerGameEvent(CNGameShell* shell, int event, unsigned int playerId, unsigned int eventArgument);
void HandleDirectJoinLocatorEvent(CNGameLocator* locator, unsigned int eventCode, void* eventData, unsigned int eventDataSize);
int JoinMultiplayerGameByAddress(unsigned int address, int connectionAttempts, int joinRequests);
const char* HostMultiplayerGame(unsigned int* addresses, unsigned int count);

extern const char* g_itemSelectionComboClassName;
extern const char* g_classNameCUIImgButton;
extern const unsigned short kPlayerSlotLabelTail;
extern const char kExecutableOpeningQuote[2];
extern const signed char kPlayerSlotImageIndices[10];
extern const signed char kCurrentPlayerSlotImageIndex;
extern char g_playerRaceNames[][32];
extern const char kExcludedRaceNameEntry[32];
extern char g_playerTeamNames[][32];
extern const char* g_cVXUIMultiplayerGameClassName;
extern char g_speedSettingNames[][32];
extern const char kKickedFromGameMessage[30];
extern const char kGameCanceledByHostMessage[34];
extern const char* g_multiplayerLobbyClassName;
extern const unsigned char kSharedDialogArgumentBlock[];
extern unsigned int g_buildNumber;
extern int g_gameSpyButtonEnabled;
extern const unsigned char kPlayerComboClearFlagsAddress;
extern const unsigned char kPlayerComboSetFlagsAddress;
extern TranslationTable* g_gameLocalization;
extern PlayerProfile* g_currentProfile;
extern CVXUIMenuFrame* volatile g_menuFrame;
extern int g_multiplayerStartCountdown;
extern int g_playerSetupLabelsTranslated;
extern CVXUIMultiplayerGame* g_pendingMultiplayerGame;
extern unsigned char g_lobbySearchMessageTranslated;
extern bool g_directJoinRetryPending;
extern bool g_directJoinConnectionCheckPending;
extern bool g_directJoinRequestRestartPending;
extern bool g_directJoinMenuTransitionPending;
extern int g_gameSpyInGameEnabled;
