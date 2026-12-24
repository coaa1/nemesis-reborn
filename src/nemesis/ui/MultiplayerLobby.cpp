#include "ui/MultiplayerLobby.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardString.h"
#include "base/StringUtilities.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "editor/PlayerDiplomacy.h"
#include "game/AI.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerBonus.h"
#include "game/PlayerSetup.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptObjectLists.h"
#include "graphics/VXImage.h"
#include "network/GameLocator.h"
#include "network/GameShell.h"
#include "network/NetAddr.h"
#include "network/NetShell.h"
#include "resource/HPFileSystem.h"
#include "resource/IniConfiguration.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/GameSettingsDialog.h"
#include "ui/GameSpyServerList.h"
#include "ui/List.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerChat.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapMetadata.h"
#include "world/MapResourceData.h"
#include "world/RandomMapSettings.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum
{
    DirectJoinDiscoveryTimeout = 2500,
    SessionClosedNotification = 0x1a000001,
    SessionClosedDelay = 2000,
    NoPlayerId = -1
};

enum MultiplayerGameEvent
{
    PlayerSelectionChanged = 1,
    PlayerCountsChanged = 2,
    SessionClosed = 3,
    PlayerKicked = 4,
    ChatReceived = 5,
    CountsUpdated = 6,
    LocalColorChanged = 7,
    PlayersSwapped = 8,
    SlotUpdated = 10,
    MapChanged = 11,
    GameStarting = 12,
    ReadyChanged = 13,
};

enum DirectJoinLocatorEvent
{
    RetryDiscovery = 1,
    CheckDiscoveryConnection = 2,
    RestartJoinRequest = 3,
    EnterGameMenu = 4,
};

enum LobbyNetworkMode
{
    kLobbyJoin = 0,
    kLobbyHost = 1
};

const int kDiscoveryTimeout = 2500;
const int kMessageTextControl = 0x1002;
const unsigned int kPlayerNameCapacity = 24;
const unsigned int kMaximumPlayers = 8;
const int kDefaultMapSize = 2;

void RestartDiscovery(CTCPGameLocator* locator, const char* host)
{
    locator->StopFindingGames();
    locator->FindGames(host, kDiscoveryTimeout);
}

bool HasMatchingProtocol(const DiscoveredLobbyGame& game)
{
    return CalculateGameSettingsChecksum(&game.settingsChecksum) == game.settingsChecksum;
}

void ShowProtocolMismatch()
{
    stl::string message = g_gameLocalization->TranslateNoteText("Cannot join game - different protocol version", "");
    RunModalTextDialog(g_keyboardInput, "menuini/okmsgbox.ini", message.c_str(), kMessageTextControl, nullptr,
        kSharedDialogArgumentBlock, nullptr);
}

void ClearPlayerOptions(GameSettings& settings)
{
    for (unsigned int slot = 0; slot < kMaximumPlayers; ++slot)
    {
        settings.indexMap[slot] = static_cast<unsigned char>(slot);
        settings.lastRaces[slot] = 0;
        settings.control[slot] = 0;
        settings.difficulties[slot] = 0;
        settings.profileSelections[slot] = 0;
    }
    settings.mapSize = kDefaultMapSize;
    settings.noBonus = 0;
    settings.noFog = 0;
    settings.noExploration = 0;
    settings.sharedControl = 0;
    settings.sharedSupport = 0;
    settings.disabledFeatures = 0;
    settings.playerCountPadding = 0;
}

enum
{
    kLobbyPlayerCount = 8,
    kPlayerColorCount = 12,
    kMaxAIProfileLabels = 256,
    kSlotOpen = 0,
    kSlotClosed = 2,
    kSlotLocalPlayer = 3,
    kProfileRace = 5,
    kFirstTeamComboId = 0x1032,
    kTeamComboIdEnd = 0x9032,
    kPlayerControlStride = 0x1000,
    kRaceComboOffset = 0x10,
    kBonusComboOffset = 0x10,
    kStartButtonId = 0x9006,
    kOtherNetworkButtonId = 0x9005,
    kFirstNetworkControlId = 0x10000,
    kNetworkControlCount = 10,
    kControlVisible = 2,
    kControlDisabled = 0x200,
    kOfflineButtonFlag = 0x100
};

bool IsSelectableAIProfile(const stl::string& profile)
{
    return profile[0] != '_' && _stricmp(profile.c_str(), "default") != 0;
}

int CountSelectableAIProfiles()
{
    int count = 0;
    for (unsigned int index = 0;
        index < static_cast<unsigned int>(g_aiProfileNamesEnd - g_aiProfileNamesBegin); ++index)
    {
        if (IsSelectableAIProfile(g_aiProfileNamesBegin[index]))
            ++count;
    }
    return count;
}

void TranslatePlayerSetupLabels()
{
    if (g_playerSetupLabelsTranslated)
        return;

    for (char (*race)[32] = g_playerRaceNames; (*race)[0]; ++race)
        g_gameLocalization->TranslateInPlace(*race, sizeof(*race), "race");
    for (char (*team)[32] = g_playerTeamNames; (*team)[0]; ++team)
        g_gameLocalization->TranslateInPlace(*team, sizeof(*team), "team");
    g_playerSetupLabelsTranslated = 1;
}

void AppendListItem(CUISList* list, const char* text, unsigned int data)
{
    list->InsertItem(text, nullptr, data, 0, -1, 1);
}

unsigned int FindLocalPlayerSlot(const CVXUIMultiplayerGame& lobby)
{
    for (unsigned int slot = 0; slot < kLobbyPlayerCount; ++slot)
    {
        if (lobby.playerIds[slot] == (lobby.networkShell ? lobby.networkShell->localPeerIndex : 0))
            return slot;
    }
    return 0;
}

unsigned int ChooseLocalRace(const CVXUIMultiplayerGame& lobby)
{
    if (lobby.useProfileRace || lobby.playerRaces[FindLocalPlayerSlot(lobby)] == kProfileRace)
        return g_currentProfile->race;
    return lobby.playerRaces[FindLocalPlayerSlot(lobby)];
}

void ModifyControlFlags(CVXUIMultiplayerGame& lobby, unsigned int id, const char* className,
    unsigned int setBits, unsigned int clearBits)
{
    CWindow* control = static_cast<CWindow*>(lobby.FindChildOfClass(id, className));
    if (control)
        control->ModifyFlags(setBits, clearBits, 1);
}

void HideNetworkControls(CVXUIMultiplayerGame& lobby)
{
    ModifyControlFlags(lobby, kStartButtonId, g_classNameCUIImgButton, kOfflineButtonFlag, kControlVisible);
    ModifyControlFlags(lobby, kOtherNetworkButtonId, g_classNameCUIImgButton, kOfflineButtonFlag, kControlVisible);
    for (unsigned int index = 0; index < kNetworkControlCount; ++index)
    {
        ModifyControlFlags(lobby, kFirstNetworkControlId + index, g_uiControlClassName,
            0, kOfflineButtonFlag | kControlVisible);
    }
}

void ShowLocalAddress(CVXUIMultiplayerGame& lobby)
{
    CUITextW* text = static_cast<CUITextW*>(lobby.FindChildOfClass(kFirstNetworkControlId, g_cUITextWClassName));
    unsigned int address = 0;
    if (ReadSocketShellSettingsByte())
    {
        const unsigned int raw = static_cast<CSockShell*>(g_socketCallbackShell)->localAddresses[0];
        address = ((raw & 0x00ff0000) | (raw >> 16)) >> 8
            | ((raw << 16) | (raw & 0x0000ff00)) << 8;
    }

    char buffer[264];
    sprintf(buffer, "%d.%d.%d.%d", address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255);
    text->SetText(buffer, 1);
}

void ClearOfflineControlFlags(CVXUIMultiplayerGame& lobby)
{
    const int controlIds[] =
    {
        0x10000, 0x9001, 0x9003, 0x9002, 0x9100, 0x9100, 0x9101, 0x9102, 0x9103, 0x9104, 0x10001
    };
    for (int id : controlIds)
    {
        CWindow* control = static_cast<CWindow*>(lobby.FindChildOfClass(id, g_uiControlClassName));
        if (control)
            control->SetFlags(0, 2);
    }
}

void OffsetByParentOrigin(CWindow& child, const CWindow& parent)
{
    Rect16 bounds;
    bounds.left = child.bounds[0] + parent.bounds[0];
    bounds.top = child.bounds[1] + parent.bounds[1];
    bounds.right = child.bounds[2] + parent.bounds[0];
    bounds.bottom = child.bounds[3] + parent.bounds[1];
    child.SetBounds(&bounds, 1, 1);
}

const unsigned int kLobbyInputPlayerCount = 8;
const unsigned int kPlayerColorCycleLength = 12;
const unsigned int kStartButtonLookupId = 0x9006;
const unsigned int kControlInputDisabled = 0x100;
const unsigned int kControlActive = 2;
const unsigned int kStartUnavailable = 0x200;
const unsigned int kAppendItem = static_cast<unsigned int>(-1);

stl::string MakeProfileKey(const stl::string& profile)
{
    stl::string key(profile);
    for (unsigned int position = 1; position < key.size(); ++position)
        key[position] = static_cast<char>(tolower(key[position]));
    return key;
}

enum LobbySlotKind : unsigned int
{
    kEmptySlot = 0,
    kAIPlayerSlot = 1,
    kOpenSlot = 2,
    kHumanPlayerSlot = 3,
    kUnavailableSlot = 4
};

enum LobbyControlId : unsigned int
{
    kSlotControlStride = 0x1000,
    kReadyControl = 0x01,
    kPlayerControl = 0x02,
    kStatusControl = 0x12,
    kRaceControl = 0x22,
    kTeamControl = 0x32,
    kBonusControl = 0x42
};

enum LobbyControlFlags : unsigned int
{
    kVisible = 0x2,
    kDisabled = 0x100,
    kNotClickable = 0x200,
    kComboLocked = 0x800000
};

const unsigned int kLobbySlotCount = 8;
const unsigned int kFallbackRace = 4;
const unsigned int kOfflineImageOffset = 5;

struct PlayerSlotInfo
{
    const char* name;
    unsigned int kind;
    unsigned int color;
    int ready;
    unsigned int race;
    unsigned int team;
    unsigned int bonus;
};

struct PlayerSlotControls
{
    CUIBkgnd* background;
    CUIButton* readyButton;
    CVXUIPlayerComboBox* playerCombo;
    CVXUIPlayerComboBox* raceCombo;
    CUIImgButton* statusImage;
    CVXUIPlayerComboBox* teamCombo;
    CVXUIPlayerComboBox* bonusCombo;
};

template <class Control>
static Control* FindSlotControl(CVXUIMultiplayerGame& lobby, unsigned int slot, unsigned int control,
    const char* className)
{
    return static_cast<Control*>(lobby.FindChildOfClass((slot + 1) * kSlotControlStride + control, className));
}

void HideControl(CWindow* control)
{
    control->ModifyFlags(kDisabled, kVisible, 1);
}

void ShowControl(CWindow* control, bool enabled)
{
    if (enabled)
        control->ModifyFlags(kVisible, kDisabled, 1);
    else
        control->ModifyFlags(kVisible | kDisabled, 0, 1);
}

void ShowStatusImage(CUIImgButton* image, bool clickable)
{
    if (clickable)
        image->ModifyFlags(kVisible, kDisabled | kNotClickable, 1);
    else
        image->ModifyFlags(kVisible | kNotClickable, 0, 1);
}

void ShowPlayerCombo(CVXUIPlayerComboBox* combo, bool selectable)
{
    if (selectable)
        combo->ModifyFlags(kVisible, kDisabled | kComboLocked, 1);
    else
        combo->ModifyFlags(kVisible | kDisabled | kComboLocked, 0, 1);
}

unsigned int FindLocalSlot(const CVXUIMultiplayerGame& lobby)
{
    const int localPlayerId = lobby.networkShell ? lobby.networkShell->localPeerIndex : 0;
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        if (lobby.playerIds[slot] == localPlayerId)
            return slot;
    }
    return 0;
}

const GameSettings& GetActiveSettings(CVXUIMultiplayerGame& lobby)
{
    if (!lobby.networkShell)
        return lobby.GetLobbySettings();
    return reinterpret_cast<const LobbySessionData*>(lobby.networkShell->sessionDescription)->lobbySettings;
}

void ShowEditableSlot(CVXUIMultiplayerGame& lobby, const PlayerSlotControls& controls, unsigned int slot,
    unsigned int kind)
{
    if (lobby.networkShell)
        ShowControl(controls.readyButton, kind != kAIPlayerSlot);
    else
        HideControl(controls.readyButton);
    controls.readyButton->Invalidate(nullptr, 1);

    const bool settingsOpen = !lobby.localPlayerReady;
    ShowStatusImage(controls.statusImage, lobby.networkMode && slot != FindLocalSlot(lobby) && settingsOpen);

    const CVXUIPlayerComboBox* playerCombo = controls.playerCombo;
    ShowPlayerCombo(controls.playerCombo, (lobby.networkMode || kind == kAIPlayerSlot) && settingsOpen &&
        playerCombo->listControl && playerCombo->listControl->itemCount);

    ShowControl(controls.background, settingsOpen);
    if (settingsOpen)
    {
        const GameSettings& settings = GetActiveSettings(lobby);
        ShowControl(controls.raceCombo, settings.randomMap || settings.lastRaces[slot] == kProfileRace);
    }
    else
    {
        ShowControl(controls.raceCombo, false);
    }
    ShowControl(controls.teamCombo, settingsOpen);
    ShowControl(controls.bonusCombo, settingsOpen && (!lobby.noBonus || !lobby.networkShell));
}

void ShowReadOnlySlot(const CVXUIMultiplayerGame& lobby, const PlayerSlotControls& controls, unsigned int kind)
{
    ShowControl(controls.background, false);
    if (kind == kAIPlayerSlot)
        controls.background->ModifyFlags(0, kDisabled, 1);

    if (lobby.networkShell)
        ShowControl(controls.readyButton, false);
    else
        HideControl(controls.readyButton);
    controls.readyButton->Invalidate(nullptr, 1);

    ShowControl(controls.raceCombo, false);
    ShowControl(controls.teamCombo, false);
    ShowControl(controls.bonusCombo, false);

    if (lobby.networkMode && !lobby.localPlayerReady)
    {
        ShowStatusImage(controls.statusImage, true);
        const CUISList* players = controls.playerCombo->listControl;
        ShowPlayerCombo(controls.playerCombo, players || players->itemCount);
    }
    else
    {
        controls.statusImage->ModifyFlags(kVisible | kDisabled | kNotClickable, 0, 1);
        ShowPlayerCombo(controls.playerCombo, false);
    }
}

constexpr int kPlayerSlotCount = 8;
constexpr unsigned int kAllSessionPeers = 0xffff;
constexpr unsigned int kMapDescriptionControlId = 0x9000;
constexpr int kMessageTextControlId = 0x1002;

enum PlayerSlotKind
{
    kOccupiedSlotKind1 = 1,
    kOccupiedSlotKind2 = 2,
    kHumanPlayerSlotKind = 3
};

struct LobbySettingsAdvertisement : ShellSessionData
{
    GameSettings configuration;
};

GameSettings& SessionLobbySettings(CNGameShell& shell)
{
    return static_cast<LobbySettingsAdvertisement*>(shell.sessionDescription)->configuration;
}

GameSettings ReadLocalLobbySettings(const CVXUIMultiplayerGame& menu)
{
    GameSettings configuration;
    configuration.checksum = menu.settings;
    configuration.noBonus = menu.noBonus;
    configuration.noFog = menu.fogDisabled;
    configuration.noExploration = menu.explorationDisabled;
    configuration.sharedControl = menu.allianceRelationFlag32;
    configuration.sharedSupport = menu.allianceRelationFlag4;
    configuration.randomMap = menu.useProfileRace;
    configuration.disabledFeatures = menu.randomMapFlags;
    configuration.randomSeed = menu.syncSeed;
    configuration.mapSize = menu.mapSizeShift;
    configuration.startingGold = menu.startingGold;
    configuration.worldPopulation = menu.worldPopulation;
    configuration.playerCount = menu.configuredPlayerCount;
    configuration.playerCountPadding = menu.humanPlayerCount | (menu.humanPlayerCapacity << 8);
    configuration.speed = menu.gameSpeed;
    configuration.season = menu.season;
    stl::copy(menu.playerIds, menu.playerIds + 8, configuration.indexMap);
    stl::copy(menu.playerRaces, menu.playerRaces + 8, configuration.lastRaces);
    stl::copy(menu.playerControls, menu.playerControls + 8, configuration.control);
    stl::copy(menu.profileSelectionOffsets, menu.profileSelectionOffsets + 8, configuration.difficulties);
    stl::copy(menu.selectedAIProfiles, menu.selectedAIProfiles + 8, configuration.profileSelections);
    stl::copy(menu.victoryCondition, menu.victoryCondition + 32, configuration.victoryCondition);
    stl::copy(menu.victoryThreshold, menu.victoryThreshold + 16, configuration.victoryLimits);
    stl::copy(menu.mapName, menu.mapName + 92, configuration.mapPath);
    return configuration;
}

void StoreLocalLobbySettings(CVXUIMultiplayerGame& menu, const GameSettings& configuration)
{
    menu.settings = configuration.checksum;
    menu.noBonus = configuration.noBonus;
    menu.fogDisabled = configuration.noFog;
    menu.explorationDisabled = configuration.noExploration;
    menu.allianceRelationFlag32 = configuration.sharedControl;
    menu.allianceRelationFlag4 = configuration.sharedSupport;
    menu.useProfileRace = configuration.randomMap;
    menu.randomMapFlags = configuration.disabledFeatures;
    menu.syncSeed = configuration.randomSeed;
    menu.mapSizeShift = configuration.mapSize;
    menu.startingGold = configuration.startingGold;
    menu.worldPopulation = configuration.worldPopulation;
    menu.configuredPlayerCount = configuration.playerCount;
    menu.humanPlayerCount = static_cast<unsigned char>(configuration.playerCountPadding);
    menu.humanPlayerCapacity = static_cast<unsigned char>(configuration.playerCountPadding >> 8);
    menu.gameSpeed = configuration.speed;
    menu.season = configuration.season;
    stl::copy(configuration.indexMap, configuration.indexMap + 8, menu.playerIds);
    stl::copy(configuration.lastRaces, configuration.lastRaces + 8, menu.playerRaces);
    stl::copy(configuration.control, configuration.control + 8, menu.playerControls);
    stl::copy(configuration.difficulties, configuration.difficulties + 8, menu.profileSelectionOffsets);
    stl::copy(configuration.profileSelections, configuration.profileSelections + 8, menu.selectedAIProfiles);
    stl::copy(configuration.victoryCondition, configuration.victoryCondition + 32, menu.victoryCondition);
    stl::copy(configuration.victoryLimits, configuration.victoryLimits + 16, menu.victoryThreshold);
    stl::copy(configuration.mapPath, configuration.mapPath + 92, menu.mapName);
}

void UpdateLobbySettingsChecksum(GameSettings& configuration)
{
    unsigned int sum = static_cast<unsigned int>(configuration.sharedControl)
        + static_cast<unsigned int>(configuration.sharedSupport) * 2u;
    sum = static_cast<unsigned int>(configuration.randomMap) + sum * 2u;
    sum = static_cast<unsigned int>(configuration.noFog) + sum * 2u;
    sum = static_cast<unsigned int>(configuration.noExploration) + sum * 2u;
    sum = configuration.playerCount + sum * 2u;
    sum += static_cast<unsigned int>(configuration.speed)
        + static_cast<unsigned int>(configuration.worldPopulation)
        + static_cast<unsigned int>(configuration.startingGold)
        + static_cast<unsigned int>(configuration.mapSize)
        + configuration.randomSeed + configuration.disabledFeatures
        + static_cast<unsigned int>(configuration.noBonus);
    configuration.checksum = (sum << 16) + g_buildNumber;
}

void CommitLobbySettings(CVXUIMultiplayerGame& menu, GameSettings& configuration)
{
    UpdateLobbySettingsChecksum(configuration);
    if (menu.networkShell)
    {
        SessionLobbySettings(*menu.networkShell) = configuration;
        menu.networkShell->SendSessionInfo(kAllSessionPeers);
    }
    StoreLocalLobbySettings(menu, configuration);
}

void RecountLobbyPlayers(CVXUIMultiplayerGame& menu)
{
    if (!menu.networkMode)
        return;

    unsigned int humanCount = 0;
    unsigned int humanCapacity = menu.networkShell
        ? SessionLobbySettings(*menu.networkShell).playerCount : menu.configuredPlayerCount;

    unsigned int kind;
    for (int slot = 0; slot < kPlayerSlotCount; ++slot)
    {
        if (!menu.GetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr))
            continue;

        if (kind == kHumanPlayerSlotKind)
            ++humanCount;
        else if (kind == kOccupiedSlotKind1 || kind == kOccupiedSlotKind2)
            --humanCapacity;
    }

    if (humanCount == menu.humanPlayerCount && humanCapacity == menu.humanPlayerCapacity)
        return;

    GameSettings localConfiguration;
    GameSettings* configuration;
    if (menu.networkShell)
    {
        configuration = &SessionLobbySettings(*menu.networkShell);
    }
    else
    {
        localConfiguration = ReadLocalLobbySettings(menu);
        configuration = &localConfiguration;
    }
    configuration->playerCountPadding = static_cast<unsigned char>(humanCount)
        | (static_cast<unsigned char>(humanCapacity) << 8);
    CommitLobbySettings(menu, *configuration);
}

__forceinline bool IsMapFileMissing(const char* mapName)
{
    const stl::string filename = stl::string(mapName) + ".bfhp";
    return !g_fileExists(filename.c_str());
}

__forceinline void LoadMapPlayerRaces(GameSettings& settings, bool networkGame)
{
    TVXBasicGameSettings* map = nullptr;
    MapMetadata metadata;
    if (!CreateGameSettingsFromArchive(settings.mapPath, &map, networkGame, &metadata))
    {
        for (int slot = 0; slot < kLobbyPlayerCount; ++slot)
        {
            settings.lastRaces[slot] = static_cast<unsigned char>(map->players[slot].race);
        }
        delete static_cast<CVXPersistent*>(map);
    }
}

enum
{
    kVisibleControl = 2,
    kDisabledControl = 0x100,
    kHiddenControl = 0x200,
    kReadOnlyControl = kVisibleControl | kDisabledControl,
    kHiddenVisibleControl = kVisibleControl | kHiddenControl,
    kHiddenDisabledControl = kHiddenControl | kDisabledControl,
    kPlayerComboClearFlags = 0x800100,
    kPlayerComboSetFlags = 0x800102,
    kPlayerSlotControlStride = 0x1000,
    kPlayerReadyControl = 1,
    kPlayerNameControl = 2,
    kPlayerStatusControl = 0x12,
    kPlayerRaceControl = 0x22,
    kPlayerTeamControl = 0x32,
    kPlayerBonusControl = 0x42
};

struct PlayerSlotWidgets
{
    CUIBkgnd* background;
    CUIButton* ready;
    CVXUIPlayerComboBox* player;
    CVXUIPlayerComboBox* race;
    CUIImgButton* status;
    CVXUIPlayerComboBox* team;
    CVXUIPlayerComboBox* bonus;
};

PlayerSlotWidgets FindSlotControls(CVXUIMultiplayerGame& lobby, unsigned int slot)
{
    const unsigned int baseId = (slot + 1) * kPlayerSlotControlStride;
    PlayerSlotWidgets controls;
    controls.background = static_cast<CUIBkgnd*>(lobby.FindChildOfClass(baseId, g_cUIBkgndClassName));
    controls.ready = static_cast<CUIButton*>(lobby.FindChildOfClass(baseId + kPlayerReadyControl, g_cUIButtonClassName));
    controls.player = static_cast<CVXUIPlayerComboBox*>(
        lobby.FindChildOfClass(baseId + kPlayerNameControl, g_itemSelectionComboClassName));
    controls.race = static_cast<CVXUIPlayerComboBox*>(
        lobby.FindChildOfClass(baseId + kPlayerRaceControl, g_itemSelectionComboClassName));
    controls.status = static_cast<CUIImgButton*>(
        lobby.FindChildOfClass(baseId + kPlayerStatusControl, g_classNameCUIImgButton));
    controls.team = static_cast<CVXUIPlayerComboBox*>(
        lobby.FindChildOfClass(baseId + kPlayerTeamControl, g_itemSelectionComboClassName));
    controls.bonus = static_cast<CVXUIPlayerComboBox*>(
        lobby.FindChildOfClass(baseId + kPlayerBonusControl, g_itemSelectionComboClassName));
    return controls;
}

void SetSlotFlags(CWindow* control, unsigned int setBits, unsigned int clearBits)
{
    control->ModifyFlags(setBits, clearBits, 1);
}

void ShowEditableSlot(CVXUIMultiplayerGame& lobby, const PlayerSlotWidgets& controls,
    unsigned int slot, unsigned int kind)
{
    if (!lobby.networkShell)
    {
        SetSlotFlags(controls.ready, kDisabledControl, kVisibleControl);
    }
    else if (kind == kAIPlayerSlot)
    {
        SetSlotFlags(controls.ready, kReadOnlyControl, 0);
    }
    else
    {
        SetSlotFlags(controls.ready, kVisibleControl, kDisabledControl);
    }
    controls.ready->Invalidate(nullptr, 1);

    if (lobby.networkMode && slot != FindLocalSlot(lobby) && !lobby.localPlayerReady)
    {
        SetSlotFlags(controls.status, kVisibleControl, kHiddenDisabledControl);
    }
    else
    {
        SetSlotFlags(controls.status, kHiddenVisibleControl, 0);
    }

    if ((lobby.networkMode || kind == kAIPlayerSlot) && !lobby.localPlayerReady &&
        controls.player->listControl && controls.player->listControl->itemCount)
    {
        SetSlotFlags(controls.player, kVisibleControl, kPlayerComboClearFlags);
    }
    else
    {
        SetSlotFlags(controls.player, kPlayerComboSetFlags, 0);
    }

    if (lobby.localPlayerReady)
    {
        SetSlotFlags(controls.background, kReadOnlyControl, 0);
        SetSlotFlags(controls.race, kReadOnlyControl, 0);
        SetSlotFlags(controls.team, kReadOnlyControl, 0);
        SetSlotFlags(controls.bonus, kReadOnlyControl, 0);
        return;
    }

    SetSlotFlags(controls.background, kVisibleControl, kDisabledControl);
    const GameSettings& settings = lobby.networkShell
        ? lobby.networkShell->sessionDescription->GetLobbySettings() : lobby.GetLobbySettings();
    if (!settings.randomMap && settings.lastRaces[slot] != kProfileRace)
    {
        SetSlotFlags(controls.race, kReadOnlyControl, 0);
    }
    else
    {
        SetSlotFlags(controls.race, kVisibleControl, kDisabledControl);
    }
    SetSlotFlags(controls.team, kVisibleControl, kDisabledControl);
    if (!lobby.noBonus || !lobby.networkShell)
    {
        SetSlotFlags(controls.bonus, kVisibleControl, kDisabledControl);
    }
    else
    {
        SetSlotFlags(controls.bonus, kReadOnlyControl, 0);
    }
}

void ShowReadOnlySlot(CVXUIMultiplayerGame& lobby, const PlayerSlotWidgets& controls,
    unsigned int kind)
{
    SetSlotFlags(controls.background, kReadOnlyControl, 0);
    if (kind == kAIPlayerSlot)
    {
        SetSlotFlags(controls.background, 0, kDisabledControl);
    }
    if (lobby.networkShell)
    {
        SetSlotFlags(controls.ready, kReadOnlyControl, 0);
    }
    else
    {
        SetSlotFlags(controls.ready, kDisabledControl, kVisibleControl);
    }
    controls.ready->Invalidate(nullptr, 1);
    SetSlotFlags(controls.race, kReadOnlyControl, 0);
    SetSlotFlags(controls.team, kReadOnlyControl, 0);
    SetSlotFlags(controls.bonus, kReadOnlyControl, 0);
    if (lobby.networkMode && !lobby.localPlayerReady)
    {
        SetSlotFlags(controls.status, kVisibleControl, kHiddenDisabledControl);
        if (controls.player->listControl)
        {
            SetSlotFlags(controls.player, kVisibleControl, kPlayerComboClearFlags);
        }
        else
        {
            SetSlotFlags(controls.player, kPlayerComboSetFlags, 0);
        }
    }
    else
    {
        SetSlotFlags(controls.status, kHiddenVisibleControl | kDisabledControl, 0);
        SetSlotFlags(controls.player, kPlayerComboSetFlags, 0);
    }
}

struct LobbyGameSessionDescription : ShellSessionData
{
    GameSettings lobbySettings;
};

enum
{
    kReadyButton = 0x9001,
    kSettingsButton = 0x9005,
    kStartButton = 0x9006,
    kBackButton = 0x9007,
    kControlPartMask = 0xfff,
    kPlayerSelectionControl = 2,
    kSlotStateControl = 0x12,
    kOptionControl = 0x32,
    kExtraOptionControl = 0x42
};

enum LobbyEventCode
{
    kCountdownEvent = 0x17000021,
    kButtonEvent = 0x12345604,
    kSessionClosedEvent = 0x1a000001,
    kSelectionEvent = 0x1a000004
};

enum PlayerKind
{
    EmptyPlayer = 0,
    ComputerPlayer = 1,
    ClosedPlayer = 2,
    HumanPlayer = 3
};

const unsigned int kHiddenButtonFlag = 0x200;
const unsigned int kEventPlayerSlotCount = 8;
const unsigned int kEventPlayerColorCount = 12;
const unsigned int kProfileSelectionMultiplier = 0x87654321;
const int kEventProfileRace = 5;
const unsigned char kComputerSlotControl = 2;

void PublishLobbySettings(CVXUIMultiplayerGame& menu)
{
    unsigned int checksum = menu.allianceRelationFlag32 + 2u * menu.allianceRelationFlag4;
    checksum = menu.useProfileRace + 2u * checksum;
    checksum = menu.fogDisabled + 2u * checksum;
    checksum = menu.explorationDisabled + 2u * checksum;
    checksum = menu.configuredPlayerCount + 2u * checksum;
    checksum += menu.gameSpeed + menu.worldPopulation + menu.startingGold + menu.mapSizeShift
        + menu.syncSeed + menu.randomMapFlags + menu.noBonus;
    menu.settings = (checksum << 16) + g_buildNumber;
    if (menu.networkShell)
    {
        static_cast<LobbyGameSessionDescription*>(menu.networkShell->sessionDescription)->lobbySettings
            = menu.GetLobbySettings();
        menu.networkShell->SendSessionInfo(kAllSessionPeers);
    }
}

void UpdateLocalPlayerReadiness(CVXUIMultiplayerGame& menu)
{
    unsigned int slot = 0;
    const unsigned int playerId = menu.networkShell ? menu.networkShell->localPeerIndex : 0;
    while (slot < kEventPlayerSlotCount && static_cast<int>(menu.playerIds[slot]) != playerId)
        ++slot;
    if (slot == kEventPlayerSlotCount)
        slot = 0;
    menu.SetPlayerSlotInfo(slot, nullptr, nullptr, nullptr, &menu.localPlayerReady, nullptr, nullptr, nullptr);
    CWindow* button = static_cast<CWindow*>(menu.FindChildOfClass(kSettingsButton, g_cUIButtonClassName));
    if (menu.networkMode)
    {
        if (menu.localPlayerReady)
            button->ModifyFlags(kHiddenButtonFlag, 0, 1);
        else
            button->ModifyFlags(0, kHiddenButtonFlag, 1);
    }
    menu.UpdateStartButton();
    for (unsigned int playerSlot = 0; playerSlot < kEventPlayerSlotCount; ++playerSlot)
        menu.RefreshPlayerSlot(playerSlot);
}

unsigned int FindAvailablePlayerColor(CVXUIMultiplayerGame& menu)
{
    unsigned int availableColor = 0;
    for (int slot = 0; slot < kEventPlayerSlotCount; ++slot)
    {
        unsigned int kind;
        unsigned int color;
        if (menu.GetPlayerSlotInfo(slot, nullptr, &kind, &color, nullptr, nullptr, nullptr, nullptr)
            && kind != EmptyPlayer && kind != ClosedPlayer && color == availableColor)
        {
            slot = -1;
            availableColor = (availableColor + kEventPlayerColorCount + 1u) % kEventPlayerColorCount;
        }
    }
    return availableColor;
}

void SelectRandomAIProfile(CVXUIMultiplayerGame& menu, int slot)
{
    const unsigned int randomValue = g_keyboardInput->GetEventStamp();
    int remaining = static_cast<signed char>(
        (randomValue * kProfileSelectionMultiplier) % menu.aiProfileCount);
    for (stl::string* profile = g_aiProfileNamesBegin; profile != g_aiProfileNamesEnd; ++profile)
    {
        const char* name = profile->c_str();
        if (name[0] != '_' && _stricmp(name, "default") != 0 && remaining-- == 0)
        {
            menu.selectedAIProfiles[slot] = static_cast<signed char>(profile - g_aiProfileNamesBegin);
            break;
        }
    }
}

enum LobbyConstants
{
    LobbySlotCount = 8,
    EmptyLobbyPlayer = 0,
    ComputerLobbyPlayer = 1,
    ClosedLobbyPlayer = 2,
    NetworkPlayer = 3,
    InactivePlayer = 4,
    ProfileRace = 5,
    AllLobbyPeers = 0xffff,
    MaxPlayerNameLength = 63,
    RaceControlId = 0x1022,
    SlotControlStride = 0x1000,
    MessageTextControlId = 0x1002
};

GameSettings& GetSessionSettings(CNGameShell* shell)
{
    return reinterpret_cast<LobbySessionData*>(shell->sessionDescription)->lobbySettings;
}

GameSettings& GetCurrentSettings(CVXUIMultiplayerGame& lobby)
{
    return lobby.networkShell ? GetSessionSettings(lobby.networkShell) : lobby.GetLobbySettings();
}

void UpdateSettingsChecksum(GameSettings& settings)
{
    unsigned int checksum = settings.sharedControl + 2u * settings.sharedSupport;
    checksum = settings.randomMap + 2u * checksum;
    checksum = settings.noFog + 2u * checksum;
    checksum = settings.noExploration + 2u * checksum;
    checksum = settings.playerCount + 2u * checksum;
    checksum += static_cast<unsigned int>(settings.speed) + settings.worldPopulation + settings.startingGold + settings.mapSize
        + settings.randomSeed + settings.disabledFeatures + settings.noBonus;
    settings.checksum = (checksum << 16) + g_buildNumber;
}

enum
{
    kSelectableColorCount = 12,
    kEmptyPlayerKind = 0,
    kUnavailablePlayerKind = 2,
    kUsePlayerRace = 5,
    kChatTextControlId = 0x9002
};

enum
{
    kNetworkByteBits = 8,
    kNetworkByteMask = 255,
    kPlayerCount = 16,
    kPreservedPlayerControl = 1,
    kHumanPlayerControl = 0,
    kClosedPlayerControl = 4,
    kAIPlayerKind = 1,
    kHumanPlayerKind = 3,
    kDefaultRace = 4,
    kLastSpecificRace = 3,
    kUnsetRace = 255,
    kNoTeam = -1,
    kUnassignedTeam = 0,
    kMaximumColorIndex = 12,
    kColorComponentBits = 5,
    kColorComponentShift = 3,
    kBaseRandomMapSize = 0x2000,
    kMapSizeShiftMask = 31,
    kExcludeOutposts = 0x20,
    kExcludeRuins = 0x10,
    kExcludeStonehenge = 8,
    kExcludeStrongholds = 0x80,
    kExcludeTeleports = 2,
    kExcludeTeutonTents = 4,
    kExcludeVillages = 0x40,
    kExcludeWildlife = 0x100,
    kExcludeItemHolders = 0x200,
    kAllianceBaseRelations = 0x11,
    kAllianceOptionalRelation32 = 0x20,
    kAllianceOptionalRelation4 = 4
};

const char* const kRandomMapPack = "Packs/RandomMap";

enum
{
    kBaseMapSize = 0x2000,
    kNoSelection = 0xff,
    kNoBonus = -1
};

enum PlayerRace
{
    kLastSpecificPlayerRace = 3,
    kDefaultPlayerRace = 4,
    kProfilePlayerRace = 5
};

enum PlayerControl
{
    kHumanControl = 0,
    kComputerControl = 1,
    kClosedControl = 4
};

enum
{
    kComputerSlot = 1,
    kClosedSlot = 2,
    kHumanSlot = 3
};

// Map features the host can switch off, as stored in the lobby's flag word.
enum DisabledMapFeature
{
    kDisabledTeleports = 0x2,
    kDisabledTeutonTents = 0x4,
    kDisabledStonehenge = 0x8,
    kDisabledRuins = 0x10,
    kDisabledOutposts = 0x20,
    kDisabledVillages = 0x40,
    kDisabledStrongholds = 0x80,
    kDisabledWildlife = 0x100,
    kDisabledItemHolders = 0x200
};

enum AllianceRelation
{
    kAlliedRelation = 0x11,
    kSharedSupportRelation = 0x4,
    kSharedControlRelation = 0x20
};

// The archive decides the class of the settings it creates, so they are first seen only as a cloneable object.
struct CloneableSettings : virtual public CObject
{
    virtual void* Clone() = 0;
};

template <class Settings>
static Settings* CastSettings(TVXBasicGameSettings* loaded, const char* className)
{
    if (!loaded)
        return nullptr;
    return static_cast<Settings*>(reinterpret_cast<CloneableSettings*>(loaded)->CastTo(className));
}

// A network game uses the options published by the host, an offline game those of the menu itself.
const LobbyConfiguration& GetActiveLobby(CVXUIMultiplayerGame& menu)
{
    if (menu.networkShell)
        return reinterpret_cast<const MultiplayerSessionData*>(menu.networkShell->sessionDescription)->lobby;
    return reinterpret_cast<const LobbyConfiguration&>(menu.GetLobbySettings());
}

void ApplyScenarioOptions(TVXGameSettings& game, const LobbyConfiguration& lobby)
{
    game.fogOfWar = !lobby.fogDisabled;
    game.exploration = !lobby.explorationDisabled;
    game.gameSpeed = lobby.gameSpeed;
    game.animateDecors = true;
    game.colorize = false;
    game.normalSeed = 0;
    game.syncSeed = lobby.syncSeed;

    game.scenario.adventure = false;
    game.scenario.singleOnly = true;
    game.scenario.season = lobby.season;
    game.scenario.victoryCondition = lobby.victoryCondition;
    game.scenario.victoryThreshold = lobby.victoryThreshold;
    game.worldPopulation = lobby.worldPopulation;
    game.startingGold = lobby.startingGold;
}

void ApplyMapOptions(TVXGameSettings& game, const LobbyConfiguration& lobby)
{
    RandomMapSettings& map = game.randomMap;
    const unsigned int disabled = lobby.randomMapFlags;
    map.noOutposts = disabled & kDisabledOutposts;
    map.noRuins = disabled & kDisabledRuins;
    map.noStonehenge = disabled & kDisabledStonehenge;
    map.noStrongholds = disabled & kDisabledStrongholds;
    map.noTeleports = disabled & kDisabledTeleports;
    map.noTeutonTents = disabled & kDisabledTeutonTents;
    map.noVillages = disabled & kDisabledVillages;
    map.noWildlife = disabled & kDisabledWildlife;
    map.noItemHolders = disabled & kDisabledItemHolders;
    map.noDecorations = false;
    map.noShipyards = false;
    map.noTrees = false;
    map.mapSize = kBaseMapSize << lobby.mapSizeShift;

    game.random = lobby.randomMap != 0;
    if (lobby.randomMap)
    {
        map.randomMapXml = lobby.mapName;
        game.text = kRandomMapPack;
    }
    else
    {
        game.text = lobby.mapName;
    }
}

unsigned int GetLocalPlayerId(const CVXUIMultiplayerGame& menu)
{
    return menu.networkShell ? menu.networkShell->localPeerIndex : 0;
}

unsigned int FindLobbySlotByLocalPlayerId(const CVXUIMultiplayerGame& menu)
{
    const int localId = GetLocalPlayerId(menu);
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        if (menu.playerIds[slot] == localId)
            return slot;
    }
    return 0;
}

unsigned int PackColor555(const IniColor& color)
{
    return (color.red >> 3) << 10 | (color.green >> 3) << 5 | color.blue >> 3;
}

unsigned int NetworkToHostOrder(unsigned int address)
{
    return address << 24 | (address & 0xff00) << 8 | (address >> 8 & 0xff00) | address >> 24;
}

unsigned int GetLocalAddress()
{
    const bool hasLocalAddress = static_cast<unsigned char>(ReadSocketShellSettingsByte()) != 0;
    if (!hasLocalAddress)
        return 0;
    return NetworkToHostOrder(static_cast<CSockShell*>(g_socketCallbackShell)->localAddresses[0]);
}

unsigned int GetPlayerAddress(const CVXUIMultiplayerGame& menu, int playerId)
{
    if (playerId == static_cast<int>(GetLocalPlayerId(menu)))
        return GetLocalAddress();
    const ShellPeerSlot& peer = menu.networkShell->peerSlots[playerId];
    return NetworkToHostOrder(reinterpret_cast<const LobbyPeerData*>(peer.data)->ipv4Address);
}

void LogAddedPlayer(unsigned int address)
{
    if (!g_logger)
        g_logger = new Logger;
    LogFormatted(g_logger, "\nAdded player: %d.%d.%d.%d\n", address >> 24, (address >> 16) & 0xff,
        (address >> 8) & 0xff, address & 0xff);
}

void ClearMapSlot(RandomMapSettings& map, unsigned int slot)
{
    map.teams[slot] = static_cast<unsigned char>(kNoTeam);
    map.races[slot] = kNoSelection;
}

bool AreTeammates(const signed char* teams, int first, int second)
{
    return first < kLobbySlotCount && second < kLobbySlotCount && teams[first] != kNoTeam
        && teams[first] != kUnassignedTeam && teams[first] == teams[second];
}

void ApplyAlliances(PlayerData* players, const signed char* teams, const LobbyConfiguration& lobby)
{
    const unsigned int allied = kAlliedRelation + (lobby.allianceRelationFlag32 ? kSharedControlRelation : 0)
        + (lobby.allianceRelationFlag4 ? kSharedSupportRelation : 0);
    for (int first = 0; first < kPlayerCount - 1; ++first)
    {
        for (int second = first + 1; second < kPlayerCount; ++second)
        {
            const bool teammates = AreTeammates(teams, first, second);
            players[first].relations[second] = teammates ? allied : 0;
            players[second].relations[first] = teammates ? allied : 0;
            if (teammates)
            {
                players[first].configurationFlags = true;
                players[second].configurationFlags = true;
            }
        }
    }
}

enum
{
    kDefaultSetting = -1,
    kSessionMessageControlId = 0x1002,
    kSessionDescriptionControlId = 0x1007,
    kDefaultSpeedIndex = 4,
    kPopulationLevelStep = 50,
    kSmallMapWidth = 8192,
    kNormalMapWidth = 16384,
    kHugeMapWidth = 32768
};

void ShowTranslatedSessionMessage(const char* message)
{
    RunModalTextDialog(g_keyboardInput, "menuini/okmsgbox.ini",
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral)),
        kSessionMessageControlId, nullptr, kSharedDialogArgumentBlock, nullptr);
}

const unsigned int kSessionNameCapacity = 24;

enum LobbyNotification
{
    DiscoveryUpdated = 1,
    DiscoveryListChanged = 2,
    JoiningFailed = 3,
    JoiningSucceeded = 4
};

enum
{
    ArcadeButton = 0x1001,
    JoinButton = 0x1002,
    HostButton = 0x1003,
    SearchButton = 0x1004,
    BackButton = 0x1005,
    GameList = 0x1006,
    GameDescription = 0x1007,
    HostCombo = 0x2000,
    OverrideButton = 0xca10
};

enum
{
    SelectionChanged = 0xe,
    ItemActivated = 0x10,
    CommandActivated = 0x12345604,
    DiscoveryRefresh = 0x1a000005
};

const int HostHistoryLimit = 10;
const int LobbyDiscoveryTimeout = 2500;

unsigned int FindSelectedLobbyGame(CUISList* list)
{
    unsigned int index = 0;
    for (; index < list->itemCount; ++index)
    {
        if (list->IsItemSelected(index))
            break;
    }
    return index;
}

bool HasRoomForLobbyPlayer(const DiscoveredLobbyGame& game)
{
    return game.currentPlayers < game.maximumPlayers;
}

static_assert(sizeof(DiscoveredLobbyGame) == 333, "Advertisement size");

const unsigned int kHostComboId = 0x2000;
const unsigned int kGameListId = 0x1006;
const unsigned int kHostSeedMultiplier = 0x87654321u;

enum
{
    kHostHistoryLimit = 10,
    kHostNetworkMode = 1
};

enum
{
    ClientNetworkMode = 0
};

constexpr unsigned int kRandomSeedMultiplier = 0x87654321;
}

const char* CVXUIMultiplayerGame::GetClassName()
{
    return g_cVXUIMultiplayerGameClassName;
}

void* CVXUIMultiplayerGame::CastTo(const char* className)
{
    if (className == g_cVXUIMultiplayerGameClassName)
        return this;
    return CVXUIMenu::CastTo(className);
}

CVXUIMultiplayerGame::CVXUIMultiplayerGame(unsigned int networkMode)
    : networkMode(networkMode), localPlayerReady(0), gameStarted(0), wasKicked(0), aiProfileCount(0),
      chatDialog(nullptr), networkShell(nullptr), initialized(0)
{
    GetLobbySettings().ResetOptions();
    LoadPlayerColors();
    offlinePlayers.resize(kMaximumPlayers, PlayerSetupEntry());
}

CVXUIMultiplayerGame::~CVXUIMultiplayerGame()
{
    delete networkShell;
    networkShell = nullptr;
    delete chatDialog;
    chatDialog = nullptr;
    ClearGameSettingsDialogOwnerIfMatching(this);
}

int CVXUIMultiplayerGame::Initialize()
{
    aiProfileCount = CountSelectableAIProfiles();
    TranslatePlayerSetupLabels();
    EnumerateBonusScripts(&pendingPlayers);

    for (int teamComboId = kFirstTeamComboId; teamComboId < kTeamComboIdEnd; teamComboId += kPlayerControlStride)
    {
        CUIComboBox* raceCombo = static_cast<CUIComboBox*>(
            FindChildOfClass(teamComboId - kRaceComboOffset, g_itemSelectionComboClassName));
        for (const char (*race)[32] = g_playerRaceNames; (*race)[0]; ++race)
        {
            if (*race != kExcludedRaceNameEntry)
                AppendListItem(raceCombo->listControl, *race, 0);
        }

        CUIComboBox* teamCombo = static_cast<CUIComboBox*>(
            FindChildOfClass(teamComboId, g_itemSelectionComboClassName));
        for (const char (*team)[32] = g_playerTeamNames; (*team)[0]; ++team)
            AppendListItem(teamCombo->listControl, *team, 0);

        CUIComboBox* bonusCombo = static_cast<CUIComboBox*>(
            FindChildOfClass(teamComboId + kBonusComboOffset, g_itemSelectionComboClassName));
        for (const FixedStringPair& bonus : pendingPlayers)
        {
            AppendListItem(bonusCombo->listControl, bonus.displayName,
                reinterpret_cast<unsigned int>(bonus.scriptPath));
        }
    }

    localPlayerReady = 0;
    unsigned int color = g_currentProfile->color;
    unsigned int otherKind;
    unsigned int otherColor;
    for (int slot = 0; slot < kLobbyPlayerCount; ++slot)
    {
        if (GetPlayerSlotInfo(slot, nullptr, &otherKind, &otherColor, nullptr, nullptr, nullptr, nullptr)
            && otherKind != kSlotOpen && otherKind != kSlotClosed && otherColor == color)
        {
            slot = -1;
            color = (color + kPlayerColorCount + 1) % kPlayerColorCount;
        }
    }

    const unsigned int race = ChooseLocalRace(*this);
    const char* name = g_currentProfile->name.c_str();
    color = stl::min(stl::max(static_cast<int>(color), 0), kPlayerColorCount - 1);
    const unsigned int kind = kSlotLocalPlayer;
    const int ready = 0;
    const unsigned int option = 0;
    const unsigned int extraOption = 0;
    if (networkShell)
    {
        SetPlayerSlotInfo(FindLocalPlayerSlot(*this), name, &kind, &color, &ready, &race, &option, &extraOption);
    }
    else
    {
        g_currentProfile->GetPlayers(&offlinePlayers);
        SetPlayerSlotInfo(FindLocalPlayerSlot(*this), name, &kind, &color, &ready, nullptr, nullptr, nullptr);
    }

    initialized = 1;
    RefreshPlayerSelectionLists();
    for (unsigned int slot = 0; slot < kLobbyPlayerCount; ++slot)
        RefreshPlayerSlot(slot);

    if (networkMode)
    {
        ShowLocalAddress(*this);
        ModifyControlFlags(*this, kStartButtonId, g_classNameCUIImgButton,
            networkShell ? kControlDisabled | kControlVisible : kControlVisible, 0);
    }
    else
    {
        HideNetworkControls(*this);
    }
    RefreshMapDescription();

    if (!networkShell)
    {
        ClearOfflineControlFlags(*this);
        if (!networkShell)
        {
            chatDialog = nullptr;
            return InterfaceDialog::Initialize();
        }
    }

    chatDialog = new MultiplayerChatDialog(g_uiRootWindow, networkShell);
    chatDialog->Initialize();
    if (chatDialog)
        OffsetByParentOrigin(*chatDialog, *this);
    return InterfaceDialog::Initialize();
}

void CVXUIMultiplayerGame::UpdateStartButton()
{
    if (!networkMode)
    {
        return;
    }
    bool allReady = true;
    int ready;
    for (unsigned int slot = 0; slot < kLobbyInputPlayerCount; ++slot)
    {
        if (GetPlayerSlotInfo(slot, nullptr, nullptr, nullptr, &ready, nullptr, nullptr, nullptr) && !ready)
        {
            allReady = false;
            break;
        }
    }
    CWindow* button = static_cast<CWindow*>(FindChildOfClass(kStartButtonLookupId, g_classNameCUIImgButton));
    if (button)
    {
        if (allReady && networkShell)
        {
            button->ModifyFlags(kControlActive, kStartUnavailable, 1);
        }
        else
        {
            button->ModifyFlags(kControlActive | kStartUnavailable, 0, 1);
        }
    }
}

void CVXUIMultiplayerGame::HandleInputMessage(unsigned int message, unsigned int argument)
{
    int direction = 1;
    switch (message)
    {
    case 0x8121:
    case 0x8123:
        direction = -1;
        break;
    case 0x8111:
    case 0x8113:
        break;
    default:
        return;
    }

    for (unsigned int slot = 0; slot < kLobbyInputPlayerCount; ++slot)
    {
        CWindow* control = static_cast<CWindow*>(FindChildOfClass((slot + 1) * 0x1000, g_cUIBkgndClassName));
        if (!control->HitTest(reinterpret_cast<const void*>(argument)) || control->HasFlags(kControlInputDisabled))
        {
            continue;
        }
        GetPlayerSlotInfo(slot, nullptr, nullptr, &message, nullptr, nullptr, nullptr, nullptr);
        unsigned int color = (message + direction + kPlayerColorCycleLength) % kPlayerColorCycleLength;
        for (int otherSlot = 0; otherSlot < kLobbyInputPlayerCount; ++otherSlot)
        {
            unsigned int kind;
            unsigned int otherColor;
            if (GetPlayerSlotInfo(otherSlot, nullptr, &kind, &otherColor, nullptr, nullptr, nullptr, nullptr)
                && kind != 0 && kind != 2 && otherColor == color)
            {
                color = (color + direction + kPlayerColorCycleLength) % kPlayerColorCycleLength;
                otherSlot = -1;
            }
        }
        message = color;
        SetPlayerSlotInfo(slot, nullptr, nullptr, &message, nullptr, nullptr, nullptr, nullptr);
        RefreshPlayerSlot(slot);
    }
}

// Compiler gap: not proven equal to the original (different: 101 of 134 trials agree. First difference: call #114 to 004a0320: stack argument 6 is 0x7377581d in the original, 0x7377581e in the rebuilt). The game runs the original machine code for this function.
void CVXUIMultiplayerGame::PopulateAIProfileList(CUISList* list)
{
    const unsigned int profileCount = g_aiProfileNamesEnd - g_aiProfileNamesBegin;
    unsigned int labelCount = 0;
    for (unsigned int index = 0; index < profileCount && labelCount < kMaxAIProfileLabels; ++index)
    {
        const stl::string& profile = g_aiProfileNamesBegin[index];
        if (!IsSelectableAIProfile(profile))
            continue;

        const stl::string profileKey = MakeProfileKey(profile);
        TranslateFormat(g_gameLocalization, aiProfileLabels[labelCount], "%s1(%s2)",
            g_gameLocalization->TranslateNoteText(profileKey, "AIProfile").c_str(),
            g_gameLocalization->TranslateNoteText("easy", "ai").c_str());
        list->InsertItem(aiProfileLabels[labelCount++], nullptr, index, 0, kAppendItem, 1);
        TranslateFormat(g_gameLocalization, aiProfileLabels[labelCount], "%s1(%s2)",
            g_gameLocalization->TranslateNoteText(profileKey, "AIProfile").c_str(),
            g_gameLocalization->TranslateNoteText("medium", "ai").c_str());
        list->InsertItem(aiProfileLabels[labelCount++], nullptr, index, 0, kAppendItem, 1);
        TranslateFormat(g_gameLocalization, aiProfileLabels[labelCount], "%s1(%s2)",
            g_gameLocalization->TranslateNoteText(profileKey, "AIProfile").c_str(),
            g_gameLocalization->TranslateNoteText("hard", "ai").c_str());
        list->InsertItem(aiProfileLabels[labelCount++], nullptr, index, 0, kAppendItem, 1);
    }
}

void CVXUIMultiplayerGame::RefreshPlayerSelectionLists()
{
    for (int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        CVXUIPlayerComboBox* combo =
            FindSlotControl<CVXUIPlayerComboBox>(*this, slot, kPlayerControl, g_itemSelectionComboClassName);
        if (!combo)
            continue;

        CUISList* list = combo->listControl;
        list->RemoveItems(0, list->itemCount, 1);

        unsigned int kind;
        if (!GetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr))
            kind = kEmptySlot;

        if (kind == kAIPlayerSlot)
        {
            PopulateAIProfileList(combo->listControl);
            list = combo->listControl;
            const int profileCount = list->itemCount;
            for (int row = 0; row < profileCount; ++row)
            {
                if (list->items[row].dataString == selectedAIProfiles[slot])
                {
                    combo->SetSelectedIndex(profileSelectionOffsets[slot] + row, 0);
                    break;
                }
            }
            continue;
        }

        for (int candidate = 0; candidate < kLobbySlotCount; ++candidate)
        {
            const char* candidateName;
            unsigned int candidateKind;
            if (GetPlayerSlotInfo(candidate, &candidateName, &candidateKind, nullptr, nullptr, nullptr, nullptr,
                    nullptr) &&
                candidateKind == kHumanPlayerSlot && candidate != slot)
            {
                combo->listControl->InsertItem(candidateName, nullptr, candidate, 0, -1, 1);
            }
        }
    }
}

void* CVXUIMultiplayerGame::GetGameSettings()
{
    if (!networkShell)
        return &settings;
    return &SessionLobbySettings(*networkShell);
}

// Compiler gap: not proven equal to the original (different: 237 of 272 trials agree. First difference: call #22 to 00000000: stack argument 1 is 0x10010001 in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
void CVXUIMultiplayerGame::RefreshPlayerSlot(unsigned int slot)
{
    if (!initialized)
    {
        return;
    }

    PlayerSlotInfo player;
    if (slot >= configuredPlayerCount)
    {
        player.kind = kUnavailableSlot;
    }
    else if (!GetPlayerSlotInfo(slot, &player.name, &player.kind, &player.color, &player.ready, &player.race,
        &player.team, &player.bonus))
    {
        player.kind = kEmptySlot;
    }

    const PlayerSlotWidgets controls = FindSlotControls(*this, slot);
    if (player.kind == kUnavailableSlot)
    {
        SetSlotFlags(controls.background, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.ready, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.player, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.status, kDisabledControl, kHiddenVisibleControl);
        SetSlotFlags(controls.race, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.team, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.bonus, kDisabledControl, kVisibleControl);
    }
    else if (player.kind == kOpenSlot || player.kind == kEmptySlot)
    {
        SetSlotFlags(controls.background, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.ready, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.bonus, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.race, kDisabledControl, kVisibleControl);
        SetSlotFlags(controls.team, kDisabledControl, kVisibleControl);
        char label[32] = "Empty";
        const char* translated = g_gameLocalization->TranslateInPlace(label, sizeof(label), kEmptyTextLiteral);
        controls.player->textControl->SetText(translated, 1);
        if (networkMode && !localPlayerReady)
        {
            SetSlotFlags(controls.status, kVisibleControl, kHiddenDisabledControl);
            SetSlotFlags(controls.player, kVisibleControl, kPlayerComboClearFlags);
        }
        else
        {
            SetSlotFlags(controls.status, kHiddenVisibleControl, 0);
            SetSlotFlags(controls.player, kPlayerComboSetFlags, 0);
        }
    }
    else
    {
        if (slot == FindLocalSlot(*this) || (networkMode && player.kind == kAIPlayerSlot))
        {
            ShowEditableSlot(*this, controls, slot, player.kind);
        }
        else
        {
            ShowReadOnlySlot(*this, controls, player.kind);
        }

        controls.bonus->SetSelectedIndex(noBonus && networkShell ? 0 : player.bonus, 0);
        if (player.race == kProfileRace)
        {
            player.race = g_currentProfile->race;
            if (player.race == kProfileRace)
            {
                player.race = kFallbackRace;
            }
        }
        controls.race->SetSelectedIndex(player.race, 0);
        controls.team->SetSelectedIndex(player.team, 0);
        controls.ready->SetValue(player.ready > 0, 1);
        controls.background->SetColors(reinterpret_cast<const unsigned int*>(&g_playerColors[player.color]),
            nullptr, nullptr, nullptr, nullptr);
        controls.background->Invalidate(nullptr, 1);
        if (player.kind == kHumanPlayerSlot)
        {
            controls.player->textControl->SetText(player.name, 1);
        }
        offlinePlayers[slot].nation = player.race;
    }

    if (slot == FindLocalSlot(*this))
    {
        controls.status->SetValue(kCurrentPlayerSlotImageIndex, 1);
    }
    else
    {
        controls.status->SetValue(
            kPlayerSlotImageIndices[(networkMode ? 0 : kOfflineImageOffset) + player.kind], 1);
    }
    controls.status->Invalidate(nullptr, 1);
}

unsigned int CVXUIMultiplayerGame::FindPlayerSlot(int playerId)
{
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        if (playerIds[slot] == playerId)
            return slot;
    }
    return 0;
}

void CVXUIMultiplayerGame::RefreshPlayerSlots()
{
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
        RefreshPlayerSlot(slot);
}

int CVXUIMultiplayerGame::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == kCountdownEvent)
    {
        const int previousCountdown = g_multiplayerStartCountdown;
        g_multiplayerStartCountdown = static_cast<unsigned int>(previousCountdown) - 1u;
        if (previousCountdown == 0)
        {
            SaveSettingsToProfile();
            StartGame();
        }
        else
        {
            if (networkMode && networkShell)
                networkShell->StartGame();
            PostNotification(this, kCountdownEvent, 0, 0, 50);
        }
    }
    else if (notification.notificationCode == kButtonEvent)
    {
        switch (notification.firstParameter)
        {
        case kReadyButton:
        {
            CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(kReadyButton, g_cUIButtonClassName));
            localPlayerReady = button->value;
            UpdateLocalPlayerReadiness(*this);
            break;
        }
        case kSettingsButton:
            ShowGameSettingsDialog(this);
            break;
        case kStartButton:
        {
            CWindow* startButton = static_cast<CWindow*>(FindChildOfClass(kStartButton, g_cUIButtonClassName));
            CWindow* readyButton = static_cast<CWindow*>(FindChildOfClass(kReadyButton, g_cUIButtonClassName));
            CWindow* backButton = static_cast<CWindow*>(FindChildOfClass(kBackButton, g_cUIButtonClassName));
            CWindow* settingsButton = static_cast<CWindow*>(FindChildOfClass(kSettingsButton, g_cUIButtonClassName));
            if (startButton)
                startButton->ModifyFlags(kHiddenButtonFlag, 0, 1);
            if (readyButton)
                readyButton->ModifyFlags(kHiddenButtonFlag, 0, 1);
            if (backButton)
                backButton->ModifyFlags(kHiddenButtonFlag, 0, 1);
            if (settingsButton)
                settingsButton->ModifyFlags(kHiddenButtonFlag, 0, 1);
            g_multiplayerStartCountdown = 10;
            PostNotification(this, kCountdownEvent, 0, 0, 0);
            break;
        }
        case kBackButton:
        {
            SaveSettingsToProfile();
            if (networkMode && networkShell)
            {
                delete networkShell;
                networkShell = nullptr;
            }
            CVXUIMenu* nextMenu;
            if (!networkShell)
                nextMenu = new CVXUIMainMenu;
            else
                nextMenu = new CVXUIMultiplayerLobby;
            g_menuFrame->RequestMenuChange(nextMenu);
            break;
        }
        }

        const unsigned int controlId = notification.source->GetId();
        switch (controlId & kControlPartMask)
        {
        case kReadyControl:
        {
            CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(controlId, g_cUIButtonClassName));
            localPlayerReady = button->value;
            CUIButton* readyButton = static_cast<CUIButton*>(FindChildOfClass(kReadyButton, g_cUIButtonClassName));
            readyButton->value = static_cast<short>(localPlayerReady);
            readyButton->Invalidate(nullptr, 1);
            UpdateLocalPlayerReadiness(*this);
            break;
        }
        case kSlotStateControl:
        {
            const int slot = (controlId >> 12) - 1;
            unsigned int kind;
            int ready = 0;
            if (!GetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr))
                kind = EmptyPlayer;
            if (!networkMode)
                break;

            switch (kind)
            {
            case EmptyPlayer:
                if (playerControls[slot] == kComputerSlotControl)
                {
                    kind = ComputerPlayer;
                    ready = 1;
                    unsigned int color = 0;
                    unsigned int option = 0;
                    unsigned int extraOption = 0;
                    unsigned int race = !useProfileRace && playerRaces[slot] != kEventProfileRace
                        ? playerRaces[slot] : kFallbackRace;
                    const unsigned int availableColor = FindAvailablePlayerColor(*this);
                    profileSelectionOffsets[slot] = 1;
                    color = availableColor;
                    SelectRandomAIProfile(*this, slot);
                    PublishLobbySettings(*this);
                    SetPlayerSlotInfo(slot, kEmptyTextLiteral, &kind, &color, &ready, &race, &option, &extraOption);
                    RefreshPlayerSelectionLists();
                }
                else
                {
                    kind = ClosedPlayer;
                    SetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr);
                }
                break;
            case HumanPlayer:
                networkShell->DisconnectPeer(playerIds[slot]);
            case ComputerPlayer:
                kind = networkShell ? ClosedPlayer : EmptyPlayer;
                SetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr);
                RefreshPlayerSelectionLists();
                break;
            case ClosedPlayer:
                kind = EmptyPlayer;
                SetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr);
                RefreshPlayerSelectionLists();
                break;
            }
            RefreshPlayerSlot(slot);
            break;
        }
        }
    }
    else if (notification.notificationCode == kSessionClosedEvent)
    {
        HandleSessionClosed();
    }
    else if (notification.notificationCode == kSelectionEvent)
    {
        const unsigned int controlId = notification.source->GetId();
        switch (controlId & kControlPartMask)
        {
        case kPlayerSelectionControl:
        {
            const int slot = (controlId >> 12) - 1;
            CUIComboBox* combo = static_cast<CUIComboBox*>(
                FindChildOfClass(controlId, g_itemSelectionComboClassName));
            unsigned int kind;
            GetPlayerSlotInfo(slot, nullptr, &kind, nullptr, nullptr, nullptr, nullptr, nullptr);
            if (kind == ComputerPlayer)
            {
                profileSelectionOffsets[slot] = static_cast<signed char>(notification.firstParameter % 3u);
                selectedAIProfiles[slot] = static_cast<signed char>(
                    combo->listControl->items[notification.firstParameter].dataString);
                PublishLobbySettings(*this);
            }
            else
            {
                const unsigned int selectedSlot = combo->listControl->items[notification.firstParameter].dataString;
                SwapPlayerSlots(slot, selectedSlot);
            }
            break;
        }
        case kRaceControl:
        {
            CUIComboBox* combo = static_cast<CUIComboBox*>(
                FindChildOfClass(controlId, g_itemSelectionComboClassName));
            const unsigned int race = combo->GetSelectedIndex();
            const int slot = (controlId >> 12) - 1;
            SetPlayerSlotInfo(slot, nullptr, nullptr, nullptr, nullptr, &race, nullptr, nullptr);
            RefreshPlayerSlot(slot);
            break;
        }
        case kOptionControl:
        {
            CUIComboBox* combo = static_cast<CUIComboBox*>(
                FindChildOfClass(controlId, g_itemSelectionComboClassName));
            const unsigned int option = combo->GetSelectedIndex();
            const int slot = (controlId >> 12) - 1;
            SetPlayerSlotInfo(slot, nullptr, nullptr, nullptr, nullptr, nullptr, &option, nullptr);
            RefreshPlayerSlot(slot);
            break;
        }
        case kExtraOptionControl:
        {
            CUIComboBox* combo = static_cast<CUIComboBox*>(
                FindChildOfClass(controlId, g_itemSelectionComboClassName));
            const unsigned int extraOption = combo->GetSelectedIndex();
            const int slot = (controlId >> 12) - 1;
            SetPlayerSlotInfo(slot, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &extraOption);
            RefreshPlayerSlot(slot);
            break;
        }
        }
    }
    return CVXUIMenu::HandleEvent(event);
}

const char* CVXUIMultiplayerGame::LoadMenu()
{
    return InterfaceDialog::LoadFromFile("menuini/MPGameMenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

void CVXUIMultiplayerGame::SaveSettingsToProfile()
{
    unsigned int slot = FindLocalSlot(*this);
    const char* playerName;
    unsigned int color;
    unsigned int race;
    if (!GetPlayerSlotInfo(slot, &playerName, nullptr, &color, nullptr, &race, nullptr, nullptr))
        return;

    g_currentProfile->color = color;
    if (race == ProfileRace)
    {
        slot = FindLocalSlot(*this);
        auto* raceList = static_cast<CUIComboBox*>(
            FindChildOfClass(slot * SlotControlStride + RaceControlId, g_itemSelectionComboClassName));
        race = raceList->GetSelectedIndex();
    }
    g_currentProfile->race = race;
    g_currentProfile->StoreGameSettings(&GetLobbySettings());
    if (!networkShell)
        g_currentProfile->SetPlayers(&offlinePlayers);
    g_currentProfile->Save(nullptr);
}

void CVXUIMultiplayerGame::SetPlayerSlotInfo(int slot, const char* name, const unsigned int* kind,
    const unsigned int* color, const int* ready, const unsigned int* race, const unsigned int* team,
    const unsigned int* bonus)
{
    int playerIndex = playerIds[slot];
    if (!networkShell)
    {
        PlayerSetupEntry& player = offlinePlayers[playerIndex];
        if (name)
            player.name = name;
        if (kind)
            player.type = *kind;
        if (color)
            player.color = *color;
        if (ready)
            player.ready = *ready;
        if (race)
            player.nation = *race;
        if (team)
            player.team = *team;
        if (bonus)
            player.bonus = *bonus;
    }
    else
    {
        networkShell->peerSlots[playerIndex].ready = true;
        LobbyPeerData* player = reinterpret_cast<LobbyPeerData*>(networkShell->peerSlots[playerIndex].data);
        if (name)
            CopyUtf8StringTruncated(player->description, name, MaxPlayerNameLength);
        if (kind)
        {
            if (player->kind == NetworkPlayer && *kind != NetworkPlayer)
                networkShell->DisconnectPeer(static_cast<unsigned short>(*kind));
            networkShell->peerSlots[playerIndex].present = *kind != EmptyLobbyPlayer && *kind != InactivePlayer;
            networkShell->peerSlots[playerIndex].ready = *kind == NetworkPlayer || *kind == ComputerLobbyPlayer;
            if (*kind == ComputerLobbyPlayer)
            {
                CNetAddr* localAddress;
                networkShell->serverConnection->GetLocalAddress(&localAddress);
                localAddress->GetAddress(&networkShell->peerSlots[playerIndex].data->address);
                delete localAddress;
            }
            player->kind = *kind;
        }
        if (color)
            player->color = *color;
        if (ready)
            player->ready = *ready;
        if (race)
            player->race = *race;
        if (team)
            player->team = *team;
        if (bonus)
            player->bonus = *bonus;
        networkShell->SendPeerState(playerIndex, AllLobbyPeers, false);
    }
    if (!networkMode)
        return;

    unsigned int humanCount = 0;
    unsigned int humanCapacity = GetCurrentSettings(*this).playerCount;
    for (int otherSlot = 0; otherSlot < LobbySlotCount; ++otherSlot)
    {
        unsigned int otherKind;
        if (!GetPlayerSlotInfo(otherSlot, nullptr, &otherKind, nullptr, nullptr, nullptr, nullptr, nullptr))
            continue;
        if (otherKind == NetworkPlayer)
            ++humanCount;
        else if (otherKind == ComputerLobbyPlayer || otherKind == ClosedLobbyPlayer)
            --humanCapacity;
    }
    if (humanCount == humanPlayerCount && humanCapacity == humanPlayerCapacity)
        return;

    GameSettings& settings = GetCurrentSettings(*this);
    settings.playerCountPadding = MAKEWORD(humanCount, humanCapacity);
    UpdateSettingsChecksum(settings);
    if (networkShell)
    {
        GetSessionSettings(networkShell) = settings;
        networkShell->SendSessionInfo(AllLobbyPeers);
    }
    GetLobbySettings() = settings;
}

__declspec(noinline) bool CVXUIMultiplayerGame::GetPlayerSlotInfo(
    int slot, const char** name, unsigned int* kind, unsigned int* color, int* ready,
    unsigned int* race, unsigned int* option, unsigned int* extraOption)
{
    const int playerId = playerIds[slot];
    if (!networkShell)
    {
        const PlayerSetupEntry& player = offlinePlayers[playerId];
        if (name) *name = player.name.c_str();
        if (kind) *kind = player.type;
        if (color) *color = player.color;
        if (ready) *ready = player.ready;
        if (race) *race = player.nation;
        if (option) *option = player.team;
        if (extraOption) *extraOption = player.bonus;
        return true;
    }

    const ShellPeerSlot& peer = networkShell->peerSlots[playerId];
    if (!peer.present)
        return false;

    const LobbyPeerData& player = *reinterpret_cast<const LobbyPeerData*>(peer.data);
    if (name) *name = player.description;
    if (kind) *kind = networkShell->peerSlots[playerId].ready ? player.kind : kUnavailablePlayerKind;
    if (color) *color = player.color;
    if (ready) *ready = player.ready;
    if (race)
    {
        const int selectedRace = playerRaces[slot];
        *race = useProfileRace || selectedRace == kUsePlayerRace ? player.race : selectedRace;
    }
    if (option) *option = player.team;
    if (extraOption) *extraOption = player.bonus;
    return true;
}

void CVXUIMultiplayerGame::EnsureUniqueLocalPlayerColor()
{
    unsigned int originalColor;
    GetPlayerSlotInfo(FindLocalSlot(*this), nullptr, nullptr, &originalColor,
        nullptr, nullptr, nullptr, nullptr);
    unsigned int chosenColor = originalColor;
    for (int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        unsigned int kind;
        unsigned int color;
        if (GetPlayerSlotInfo(slot, nullptr, &kind, &color, nullptr, nullptr, nullptr, nullptr)
            && kind != kEmptyPlayerKind && kind != kUnavailablePlayerKind && color == chosenColor)
        {
            slot = -1;
            chosenColor = (chosenColor + kSelectableColorCount + 1u) % kSelectableColorCount;
        }
    }

    if (chosenColor != originalColor)
    {
        SetPlayerSlotInfo(FindLocalSlot(*this), nullptr, nullptr, &chosenColor,
            nullptr, nullptr, nullptr, nullptr);
    }
    RefreshPlayerSelectionLists();
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
        RefreshPlayerSlot(slot);
    UpdateStartButton();
}

// Compiler gap: not proven equal to the original (different: 249 of 257 trials agree. First difference: memory at 0x1002e104: original leaves 0x0000fa70, rebuilt leaves 0x00000070). The game runs the original machine code for this function.
void CVXUIMultiplayerGame::StartGame()
{
    bool missingMap = false;
    if (!useProfileRace)
    {
        const stl::string name(mapName);
        const stl::string filename = name + ".bfhp";
        missingMap = !g_fileExists(filename.c_str());
    }
    if (missingMap)
    {
        char message[2048];
        const char* text = TranslateFormat(g_gameLocalization, message,
            "You don't have the map file '%s1.bfhp' and can't participate in this game.", mapName);
        RunModalTextDialog(g_keyboardInput, "menuini/okmsgbox.ini", text, kMessageTextControlId, nullptr,
            kSharedDialogArgumentBlock, nullptr);
        g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
        return;
    }

    void* gameSettings;
    BuildGameSettings(&gameSettings);
    g_menuFrame->AcceptResult(static_cast<TVXBasicGameSettings*>(gameSettings));
    g_editorMode = 0;
    gameStarted = 1;
}

void CVXUIMultiplayerGame::RefreshPlayerSlotAndStartButton(unsigned int slot)
{
    RefreshPlayerSlot(slot);
    UpdateStartButton();
}

void CVXUIMultiplayerGame::AppendPlayerChatMessage(int slot, const char* message)
{
    const char* name;
    if (!GetPlayerSlotInfo(slot, &name, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr))
        return;

    CUITextW* text = static_cast<CUITextW*>(chatDialog->FindChildOfClass(
        kChatTextControlId, g_cUITextWClassName));
    char formattedMessage[512];
    sprintf(formattedMessage, text->textLength ? "\n%s: %s" : "%s: %s", name, message);
    if (networkShell)
        chatDialog->AppendChatMessage(formattedMessage, 1);
}

void CVXUIMultiplayerGame::BuildGameSettings(void** result)
{
    const LobbyConfiguration& lobby = GetActiveLobby(*this);
    TVXBasicGameSettings* loaded;
    CreateGameSettingsFromArchive(lobby.randomMap ? kRandomMapPack : lobby.mapName, &loaded, networkShell != nullptr,
        nullptr);
    TVXGameMultiSettings* multiplayer = CastSettings<TVXGameMultiSettings>(loaded, kMultiplayerSettingsClassToken);
    TVXGameSettings* game = CastSettings<TVXGameSettings>(loaded, kExtendedConfigurationTypeToken);

    ApplyScenarioOptions(*game, lobby);
    ApplyMapOptions(*game, lobby);

    signed char teams[kLobbySlotCount];
    unsigned int lobbySlot = 0;
    for (unsigned int slot = 0; slot < kLobbySlotCount; ++slot)
    {
        PlayerData& player = game->players[slot];
        // Computer players placed by the map itself take no lobby slot.
        if (player.control == kComputerControl)
        {
            ClearMapSlot(game->randomMap, slot);
            teams[slot] = kNoTeam;
            player.configurationMode = kNoBonus;
            if (player.race == kProfilePlayerRace)
                player.race = kDefaultPlayerRace;
            continue;
        }

        if (FindLobbySlotByLocalPlayerId(*this) == lobbySlot)
            game->scenario.startPlayer = slot;

        const char* name = kEmptyTextLiteral;
        unsigned int kind = 0;
        unsigned int color = 0;
        unsigned int race = kNoSelection;
        unsigned int team = kNoSelection;
        unsigned int bonus = kNoBonus;
        if (!GetPlayerSlotInfo(lobbySlot, &name, &kind, &color, nullptr, &race, &team, &bonus))
            kind = kClosedSlot;

        const unsigned int colorCount = sizeof(g_playerColors) / sizeof(g_playerColors[0]);
        player.playerIndex = slot;
        player.name = name;
        player.color = PackColor555(g_playerColors[color < colorCount ? color : 0]);
        player.configurationMode = noBonus && networkShell ? kNoBonus : bonus;
        if (race <= kLastSpecificPlayerRace)
            player.race = race;
        else if (race == kDefaultPlayerRace || race == kProfilePlayerRace)
            player.race = kDefaultPlayerRace;

        if (kind == kComputerSlot)
        {
            player.control = kComputerControl;
            player.controlFlags = profileSelectionOffsets[lobbySlot] + 1;
            player.ai = g_aiProfileNamesBegin[selectedAIProfiles[lobbySlot]];
        }
        else
        {
            player.control = kind == kHumanSlot ? kHumanControl : kClosedControl;
        }

        if (player.control == kClosedControl)
        {
            ClearMapSlot(game->randomMap, slot);
            teams[slot] = kNoTeam;
            player.race = kDefaultPlayerRace;
        }
        else
        {
            if (player.race == kProfilePlayerRace)
                player.race = kDefaultPlayerRace;
            teams[slot] = static_cast<signed char>(team);
            game->randomMap.teams[slot] = static_cast<unsigned char>(team);
            game->randomMap.races[slot] = static_cast<unsigned char>(player.race);
            player.enemyFlags = true;
        }

        if (multiplayer && player.control == kHumanControl)
        {
            const unsigned int address = GetPlayerAddress(*this, playerIds[lobbySlot]);
            multiplayer->multiplayerOptions[slot] = address;
            LogAddedPlayer(address);
        }
        ++lobbySlot;
    }

    ApplyAlliances(game->players, teams, lobby);
    *result = game;
}

void CVXUIMultiplayerGame::ApplyLobbySettings(GameSettings* configuration)
{
    CommitLobbySettings(*this, *configuration);
}

void CVXUIMultiplayerGame::SwapPlayerSlots(int firstSlot, int secondSlot)
{
    signed char savedPlayerId = playerIds[firstSlot];
    if (!useProfileRace)
    {
        unsigned int firstRace = playerRaces[firstSlot];
        unsigned int secondRace = playerRaces[secondSlot];
        SetPlayerSlotInfo(firstSlot, nullptr, nullptr, nullptr, nullptr, &secondRace, nullptr, nullptr);
        SetPlayerSlotInfo(secondSlot, nullptr, nullptr, nullptr, nullptr, &firstRace, nullptr, nullptr);
    }
    playerIds[firstSlot] = playerIds[secondSlot];
    playerIds[secondSlot] = savedPlayerId;

    GameSettings configuration = ReadLocalLobbySettings(*this);
    CommitLobbySettings(*this, configuration);
    RefreshPlayerSelectionLists();
    RefreshPlayerSlot(firstSlot);
    RefreshPlayerSlot(secondSlot);
}

void CVXUIMultiplayerGame::HandlePlayerKicked(unsigned int slot)
{
    unsigned int localSlot = 0;
    while (localSlot < kPlayerSlotCount && playerIds[localSlot] != networkShell->localPeerIndex)
        ++localSlot;
    if (localSlot == kPlayerSlotCount)
        localSlot = 0;
    if (slot == localSlot)
        wasKicked = 1;
    RefreshPlayerSlot(slot);
    UpdateStartButton();
}

void CVXUIMultiplayerGame::UpdatePlayerCounts(int unused)
{
    RecountLobbyPlayers(*this);
}

void CVXUIMultiplayerGame::RefreshPlayerSlotListsAndStartButton(unsigned int slot)
{
    RefreshPlayerSlot(slot);
    RefreshPlayerSelectionLists();
    UpdateStartButton();
}

void CVXUIMultiplayerGame::UpdatePlayerCountsAndRefreshSlot(unsigned int slot)
{
    RecountLobbyPlayers(*this);
    RefreshPlayerSlot(slot);
    RefreshPlayerSelectionLists();
    UpdateStartButton();
}

// Compiler gap: not proven equal to the original (different: 148 of 247 trials agree. First difference: memory at 0x10020300: original leaves 0x10020200, rebuilt leaves 0x00000009). The game runs the original machine code for this function.
void CVXUIMultiplayerGame::RefreshMapDescription()
{
    CUITextW* description = static_cast<CUITextW*>(FindChildOfClass(kMapDescriptionControlId, g_cUITextWClassName));
    if (!description)
    {
        return;
    }

    GameSettings& lobbySettings = GetLobbySettings();
    if (networkShell)
    {
        lobbySettings = networkShell->sessionDescription->GetLobbySettings();
    }

    if (!lobbySettings.randomMap && IsMapFileMissing(lobbySettings.mapPath) && chatDialog)
    {
        char message[1024];
        TranslateFormat(g_gameLocalization, message,
            "You don't have the map file '%s1.bfhp' and can't participate in this game.", lobbySettings.mapPath);
        chatDialog->AppendChatMessage(message, 0);
    }

    if (!lobbySettings.randomMap)
    {
        LoadMapPlayerRaces(lobbySettings, networkShell != nullptr);
    }

    description->SetText(BuildGameSettingsDescription(&lobbySettings, networkShell != nullptr).begin(), 1);
    RefreshPlayerSlots();
    RefreshPlayerSelectionLists();
}

void CVXUIMultiplayerGame::HandleSessionClosed()
{
    if (gameStarted)
        return;

    ShowTranslatedSessionMessage(wasKicked ? kKickedFromGameMessage : kGameCanceledByHostMessage);
    CVXUIMenu* nextMenu;
    if (networkShell)
        nextMenu = new CVXUIMultiplayerLobby;
    else
        nextMenu = new CVXUIMainMenu;
    g_menuFrame->RequestMenuChange(nextMenu);
}

void CVXUIMultiplayerGame::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    const Rect16& rectangle = *static_cast<const Rect16*>(newBounds);
    int deltaX = rectangle.left - bounds[0];
    int deltaY = rectangle.top - bounds[1];
    CUIDialog::SetBounds(newBounds, redraw, moveChildren);

    if (!chatDialog)
        return;

    Rect16 translated;
    translated.left = static_cast<short>(chatDialog->bounds[0] + deltaX);
    translated.top = static_cast<short>(chatDialog->bounds[1] + deltaY);
    translated.right = static_cast<short>(chatDialog->bounds[2] + deltaX);
    translated.bottom = static_cast<short>(chatDialog->bounds[3] + deltaY);
    chatDialog->SetBounds(&translated, redraw, moveChildren);
}

int BuildGameSpyArcadeLaunchCommand(stl::string* output)
{
    char path[1024];
    DWORD bufferSize = sizeof(path);
    path[0] = 0;
    HKEY key;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\GameSpy\\GameSpy Arcade", 0, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS, &key))
        return 0;
    LONG status = RegQueryValueExA(key, "InstDir", nullptr, nullptr,
                                 reinterpret_cast<BYTE*>(path), &bufferSize);
    RegCloseKey(key);
    if (status)
        return 0;
    strcat(path, "\\Aphex.exe");
    int exists = g_fileExists(path);
    if (!exists)
        return exists;
    *output = stl::string(kExecutableOpeningQuote) + path + "\" + svc " + g_gameSpyServiceName;
    return 1;
}

int HandleMultiplayerLobbyEvent(int unused, int event, int value)
{
    CObject* currentMenu = g_menuFrame->currentMenu;
    if (!currentMenu)
    {
        return 0;
    }

    CVXUIMultiplayerLobby* lobby = static_cast<CVXUIMultiplayerLobby*>(
        currentMenu->CastTo("CVXUIMultiplayerLobby"));
    if (!lobby)
    {
        return 0;
    }

    switch (event)
    {
    case DiscoveryUpdated:
        lobby->RefreshGameDiscovery(0);
        break;
    case DiscoveryListChanged:
        lobby->RefreshGameDiscovery(1);
        break;
    case JoiningFailed:
        lobby->multiplayerGameMenu->networkShell = nullptr;
        delete lobby->multiplayerGameMenu;
        lobby->broadcastGameLocator->StopFindingGames();
        lobby->hostGameLocator->StopFindingGames();
        lobby->broadcastGameLocator->FindGames(nullptr, kDiscoveryTimeout);
        if (lobby->hostAddress[0])
        {
            lobby->hostGameLocator->FindGames(lobby->hostAddress, kDiscoveryTimeout);
        }
        break;
    case JoiningSucceeded:
        lobby->multiplayerGameMenu->networkShell = reinterpret_cast<CNGameShell*>(value);
        g_menuFrame->RequestMenuChange(lobby->multiplayerGameMenu);
        lobby->broadcastGameLocator->StopFindingGames();
        lobby->hostGameLocator->StopFindingGames();
        break;
    }
    return 0;
}

int HandleMultiplayerGameEvent(int unused, unsigned int event, int playerId, int eventArgument)
{
    CObject* menu = g_menuFrame->currentMenu;
    CVXUIMultiplayerGame* game = menu
        ? static_cast<CVXUIMultiplayerGame*>(menu->CastTo(g_cVXUIMultiplayerGameClassName)) : nullptr;
    if (!game)
    {
        menu = g_menuFrame->currentMenu;
        CVXUIMultiplayerLobby* lobby = menu
            ? static_cast<CVXUIMultiplayerLobby*>(menu->CastTo("CVXUIMultiplayerLobby")) : nullptr;
        game = lobby ? lobby->multiplayerGameMenu : g_pendingMultiplayerGame;
    }
    switch (event)
    {
    case PlayerSelectionChanged:
        game->RefreshPlayerSlotListsAndStartButton(game->FindPlayerSlot(playerId));
        break;
    case PlayerCountsChanged:
        game->UpdatePlayerCountsAndRefreshSlot(game->FindPlayerSlot(playerId));
        break;
    case SessionClosed:
        game->PostNotification(game, SessionClosedNotification, 0, 0, SessionClosedDelay);
        break;
    case PlayerKicked:
        game->HandlePlayerKicked(game->FindPlayerSlot(eventArgument));
        break;
    case ChatReceived:
        game->AppendPlayerChatMessage(game->FindPlayerSlot(playerId),
                                     reinterpret_cast<const char*>(eventArgument));
        break;
    case CountsUpdated:
        game->UpdatePlayerCounts(playerId);
        break;
    case LocalColorChanged:
        game->EnsureUniqueLocalPlayerColor();
        break;
    case PlayersSwapped:
        if (playerId != NoPlayerId)
            game->UpdatePlayerCountsAndRefreshSlot(game->FindPlayerSlot(playerId));
        if (eventArgument != NoPlayerId)
            game->UpdatePlayerCountsAndRefreshSlot(game->FindPlayerSlot(eventArgument));
        break;
    case SlotUpdated:
        game->UpdatePlayerCountsAndRefreshSlot(game->FindPlayerSlot(eventArgument));
        break;
    case MapChanged:
        game->RefreshMapDescription();
        break;
    case GameStarting:
        game->StartGame();
        break;
    case ReadyChanged:
        game->RefreshPlayerSlotAndStartButton(game->FindPlayerSlot(eventArgument));
        break;
    }
    return 0;
}

const char* CVXUIMultiplayerLobby::GetClassName()
{
    return g_multiplayerLobbyClassName;
}

void* CVXUIMultiplayerLobby::CastTo(const char* className)
{
    if (className == g_multiplayerLobbyClassName)
        return this;
    return CVXUIMenu::CastTo(className);
}

CVXUIMultiplayerLobby::CVXUIMultiplayerLobby()
    : CVXUIMenu()
{
    hostAddress[0] = 0;
    broadcastGameLocator = new CTCPGameLocator(HandleMultiplayerLobbyEvent, HandleMultiplayerGameEvent);
    hostGameLocator = new CTCPGameLocator(HandleMultiplayerLobbyEvent, HandleMultiplayerGameEvent);
}

const char* CVXUIMultiplayerLobby::LoadMenu()
{
    return InterfaceDialog::LoadFromFile("menuini/mpmenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CVXUIMultiplayerLobby::Initialize()
{
    CWindow* button = static_cast<CWindow*>(FindChildOfClass(OverrideButton, g_cUIButtonClassName));
    if (button && g_menuButtonFlagOverrideEnabled)
        button->ModifyFlags(0, 2, 1);

    const int initializationStatus = InterfaceDialog::Initialize();
    char hostKey[256];
    for (int index = 0; index < HostHistoryLimit; ++index)
    {
        sprintf(hostKey, "Host%d", index);
        const char* value = reinterpret_cast<IniConfiguration*>(g_menuFrame->settings)->GetString("Hosts", hostKey);
        if (!value)
            break;

        sprintf(hostHistoryText, value);
        hostHistory.push_back(stl::string(hostHistoryText));
    }

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(GameList, g_cUISListClassName));
    if (!g_lobbySearchMessageTranslated)
    {
        g_gameLocalization->TranslateInPlace("Searching for games...", 128, "lobby");
        g_lobbySearchMessageTranslated = 1;
    }
    list->InsertItem("Searching for games...", nullptr, 0, 0, -1, 1);

    stl::string launchCommand;
    button = static_cast<CWindow*>(FindChildOfClass(ArcadeButton, g_classNameCUIImgButton));
    if (button && !BuildGameSpyArcadeLaunchCommand(&launchCommand))
        button->ModifyFlags(0x200, 0, 1);
    if (!g_gameSpyButtonEnabled && button)
        button->ModifyFlags(0x200, 2, 1);

    PopulateHostComboBox();
    broadcastGameLocator->StopFindingGames();
    hostGameLocator->StopFindingGames();
    broadcastGameLocator->FindGames(nullptr, LobbyDiscoveryTimeout);
    if (hostAddress[0])
        hostGameLocator->FindGames(hostAddress, LobbyDiscoveryTimeout);

    return initializationStatus;
}

// Compiler gap: not proven equal to the original (different: 33 of 50 trials agree. First difference: call #25 to 0070aa80: stack argument 1 is 0x100142 in the original, 0x13 in the rebuilt). The game runs the original machine code for this function.
CVXUIMultiplayerLobby::~CVXUIMultiplayerLobby()
{
    char hostKey[256];
    int index = 0;
    for (const stl::string& host : hostHistory)
    {
        if (index == HostHistoryLimit)
            break;
        sprintf(hostKey, "Host%d", index++);
        if (g_menuFrame && g_menuFrame->settings)
            g_menuFrame->settings->GetConfiguration()->SetString("Hosts", hostKey, host.c_str());
    }
    delete broadcastGameLocator;
    delete hostGameLocator;
}

void CVXUIMultiplayerLobby::PopulateHostComboBox()
{
    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(HostCombo, g_itemSelectionComboClassName));
    combo->listControl->RemoveItems(0, combo->listControl->itemCount, 1);
    char* destination = hostHistoryText;
    int count = 0;
    for (const stl::string& host : hostHistory)
    {
        if (count++ == HostHistoryLimit)
            break;
        strcpy(destination, host.c_str());
        combo->listControl->InsertItem(destination, nullptr, 0, 0, -1, 1);
        destination += host.size() + 1;
    }
    combo->listControl->SetItemSelected(0, 1, 0, 1);
}

int CVXUIMultiplayerLobby::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    switch (notification.notificationCode)
    {
    case SelectionChanged:
    {
        CUISList* list = static_cast<CUISList*>(FindChildOfClass(GameList, g_cUISListClassName));
        const unsigned int index = FindSelectedLobbyGame(list);
        if (index < discoveredGames.size())
            UpdateGameDescription(index);
        else
            list->SetItemSelected(index, 0, 0, 1);
        break;
    }
    case ItemActivated:
    {
        const unsigned int index = notification.firstParameter;
        if (index < discoveredGames.size() && HasRoomForLobbyPlayer(discoveredGames[index]))
        {
            char password[128] = {};
            JoinGame(index, g_currentProfile->name.c_str(),
                password);
        }
        break;
    }
    case CommandActivated:
        switch (notification.source->GetId())
        {
        case ArcadeButton:
            if (g_gameSpyInGameEnabled)
            {
                reinterpret_cast<CVXUIMenu*>(g_menuFrame)->RequestMenuChange(CreateGameSpyServerList());
            }
            else
            {
                stl::string launchCommand;
                if (BuildGameSpyArcadeLaunchCommand(&launchCommand))
                {
                    if (WinExec(launchCommand.c_str(), SW_SHOWNORMAL) <= 31)
                    {
                        const stl::string translated =
                            g_gameLocalization->TranslateNoteText("Error when launching GameSpy", "");
                        RunModalTextDialog(g_keyboardInput, "MenuIni/TransErr.ini", GetTranslatedStringData(translated),
                            0, nullptr, nullptr, nullptr);
                    }
                    else
                    {
                        g_menuFrame->Cancel();
                    }
                }
            }
            break;
        case JoinButton:
        {
            CUISList* list = static_cast<CUISList*>(FindChildOfClass(GameList, g_cUISListClassName));
            const unsigned int index = FindSelectedLobbyGame(list);
            if (index != list->itemCount && HasRoomForLobbyPlayer(discoveredGames[index]))
            {
                char password[128] = {};
                JoinGame(index, g_currentProfile->name.c_str(),
                    password);
            }
            break;
        }
        case HostButton:
            HostGame();
            break;
        case SearchButton:
            SearchGames();
            break;
        case BackButton:
            reinterpret_cast<CVXUIMenu*>(g_menuFrame)->RequestMenuChange(new CVXUIMainMenu());
            break;
        }
        break;
    case DiscoveryRefresh:
        SearchGames();
        break;
    }
    return InterfaceDialog::HandleEvent(event);
}

void CVXUIMultiplayerLobby::UpdateGameDescription(int gameIndex)
{
    GameSettings& settings = discoveredGames[gameIndex].GetLobbySettings();
    CUITextW* description = static_cast<CUITextW*>(FindChildOfClass(kSessionDescriptionControlId, g_cUITextWClassName));
    if (!description || CalculateGameSettingsChecksum(&settings) != settings.checksum)
    {
        description->SetText(kEmptyTextLiteral, 1);
        return;
    }
    int scrollValue = description->verticalScrollBar->value;
    unsigned int firstVisibleLine = description->firstVisibleLine;
    description->SetText(BuildGameSettingsDescription(&settings, true).c_str(), 0);
    description->firstVisibleLine = firstVisibleLine;
    description->verticalScrollBar->SetValue(scrollValue, 1);
    description->Invalidate(nullptr, 1);
}

void CVXUIMultiplayerLobby::SearchGames()
{
    auto* combo = static_cast<CUIComboBox*>(FindChildOfClass(kHostComboId, g_itemSelectionComboClassName));
    combo->textControl->CopyText(hostAddress, sizeof(hostAddress));
    if (hostAddress[0])
    {
        auto existing = stl::find(hostHistory.begin(), hostHistory.end(), hostAddress);
        if (existing != hostHistory.end())
        {
            hostHistory.erase(existing);
        }
        hostHistory.push_back(hostAddress);
    }
    PopulateHostComboBox();
    broadcastGameLocator->StopFindingGames();
    hostGameLocator->StopFindingGames();
    broadcastGameLocator->FindGames(nullptr, kDiscoveryTimeout);
    if (hostAddress[0])
    {
        hostGameLocator->FindGames(hostAddress, kDiscoveryTimeout);
    }
}

void CVXUIMultiplayerLobby::RebuildGameList()
{
    auto* list = static_cast<CUISList*>(FindChildOfClass(kGameListId, g_cUISListClassName));
    unsigned int selected = 0;
    for (; selected < list->itemCount; ++selected)
    {
        if (list->IsItemSelected(selected))
        {
            break;
        }
    }
    int selectedId = selected < list->itemCount ? list->items[selected].dataString : 0;
    list->RemoveItems(0, list->itemCount, 1);
    int selectedIndex = 0;
    char* rowText = gameListText;
    for (int index = 0; index < static_cast<int>(discoveredGames.size()); ++index)
    {
        const auto& game = discoveredGames[index];
        int length;
        if (CalculateGameSettingsChecksum(&game.settingsChecksum) == game.settingsChecksum)
        {
            length = sprintf(rowText, "%s %d/%d", game.name,
                int(game.currentPlayers), int(game.maximumPlayers));
        }
        else
        {
            const stl::string message = g_gameLocalization->TranslateNoteText(
                "different game version", stl::string(kEmptyTextLiteral, kEmptyTextLiteral));
            length = sprintf(rowText, "%s (%s)", game.name, message.c_str());
        }
        if (selectedId == game.identifier)
        {
            selectedIndex = index;
        }
        list->InsertItem(rowText, nullptr, game.identifier, 0, -1, 1);
        rowText += length + 1;
    }
    list->SetItemSelected(selectedIndex, 1, 1, 1);
}

void CVXUIMultiplayerLobby::RefreshGameDiscovery(int rebuildGameList)
{
    if (rebuildGameList)
    {
        for (unsigned int index = 0; index < discoveredGames.size(); ++index)
        {
            auto& game = discoveredGames[index];
            if (game.address)
            {
                delete game.address;
                game.address = nullptr;
            }
        }
        discoveredGames.clear();
        for (unsigned int index = 0; index < broadcastGameLocator->discoveredGameCount; ++index)
        {
            discoveredGames.push_back(broadcastGameLocator->entries[index]);
        }
        for (unsigned int index = 0; index < hostGameLocator->discoveredGameCount; ++index)
        {
            discoveredGames.push_back(hostGameLocator->entries[index]);
        }
        for (unsigned int index = 0; index < discoveredGames.size(); ++index)
        {
            auto& game = discoveredGames[index];
            game.address = CloneNetAddr(game.address);
        }
        RebuildGameList();
    }
    broadcastGameLocator->StopFindingGames();
    hostGameLocator->StopFindingGames();
    broadcastGameLocator->FindGames(nullptr, kDiscoveryTimeout);
    if (hostAddress[0])
    {
        hostGameLocator->FindGames(hostAddress, kDiscoveryTimeout);
    }
}

void CVXUIMultiplayerLobby::HostGame()
{
    broadcastGameLocator->StopFindingGames();
    hostGameLocator->StopFindingGames();
    CVXUIMultiplayerGame* gameMenu = new CVXUIMultiplayerGame(kHostNetworkMode);
    multiplayerGameMenu = gameMenu;
    alignas(16) GameSettings settings;
    for (unsigned int slot = 0; slot < kPlayerSlotCount; ++slot)
    {
        settings.lastRaces[slot] = 0;
        settings.difficulties[slot] = 0;
        settings.profileSelections[slot] = 0;
        settings.indexMap[slot] = static_cast<unsigned char>(slot);
        settings.control[slot] = 0;
    }
    settings.mapSize = kDefaultMapSize;
    settings.noBonus = 0;
    settings.sharedControl = 0;
    settings.sharedSupport = 0;
    settings.noExploration = 0;
    settings.noFog = 0;
    settings.disabledFeatures = 0;
    settings.playerCountPadding = 0;
    if (g_currentProfile)
        settings = g_currentProfile->ExportProfileGameSettings();
    else
        InitializeDefaultGameSettings(&settings);
    settings.randomSeed = g_keyboardInput->GetEventStamp() * kHostSeedMultiplier;
    settings.checksum = CalculateGameSettingsChecksum(&settings);
    const char* error;
    gameMenu->networkShell = CreateTCPGameShell(HandleMultiplayerGameEvent, g_keyboardInput->GetEventStamp(),
        g_currentProfile->name.c_str(), g_currentProfile->name.c_str(), kSessionNameCapacity, sizeof(GameSettings),
        &settings, &error, kPlayerSlotCount, nullptr);
    g_menuFrame->RequestMenuChange(multiplayerGameMenu);
}

// Compiler gap: not proven equal to the original (different: 238 of 266 trials agree. First difference: call #1 to 004a0320: stack argument 3 is 0x1000e32e in the original, 0x1000e32d in the rebuilt). The game runs the original machine code for this function.
void CVXUIMultiplayerLobby::JoinGame(int gameIndex, const char* playerName, const char* password)
{
    DiscoveredLobbyGame& game = discoveredGames[gameIndex];
    if (game.settingsChecksum != CalculateGameSettingsChecksum(&game.settingsChecksum))
    {
        const stl::string& translated = g_gameLocalization->TranslateNoteText(
            "Cannot join game - different protocol version", kEmptyTextLiteral);
        RunModalTextDialog(g_keyboardInput, "menuini/okmsgbox.ini", GetTranslatedStringData(translated),
            MessageTextControlId, nullptr, kSharedDialogArgumentBlock, nullptr);
        return;
    }
    broadcastGameLocator->StopFindingGames();
    hostGameLocator->StopFindingGames();
    multiplayerGameMenu = new CVXUIMultiplayerGame(ClientNetworkMode);
    unsigned short knownGameIndex = broadcastGameLocator->AddOrUpdateDiscoveredGame(&game, game.address, 0);
    broadcastGameLocator->JoinGame(knownGameIndex, g_currentProfile->name.c_str(), nullptr);
}

int HandleDirectJoinLocatorEvent(unsigned int unused, unsigned int eventCode, unsigned int value)
{
    switch (eventCode)
    {
    case RetryDiscovery:
        g_directJoinRetryPending = 1;
        break;
    case CheckDiscoveryConnection:
        g_directJoinConnectionCheckPending = 1;
        break;
    case RestartJoinRequest:
        g_directJoinRequestRestartPending = 1;
        break;
    case EnterGameMenu:
        g_directJoinMenuTransitionPending = 1;
        g_pendingMultiplayerGame->networkShell = reinterpret_cast<CNGameShell*>(value);
        break;
    }
    return 0;
}

int JoinMultiplayerGameByAddress(unsigned int address, int connectionAttempts, int joinRequests)
{
    g_pendingMultiplayerGame = new CVXUIMultiplayerGame(kLobbyJoin);
    CTCPGameLocator* locator = new CTCPGameLocator(HandleDirectJoinLocatorEvent, HandleMultiplayerGameEvent);

    g_directJoinRetryPending = false;
    g_directJoinConnectionCheckPending = false;
    g_directJoinRequestRestartPending = false;
    g_directJoinMenuTransitionPending = false;

    char host[64];
    sprintf(host, "%d.%d.%d.%d", address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255);

    bool firstAttempt = true;
    while (g_keyboardInput->ProcessEvents() && ((connectionAttempts != 0 && joinRequests != 0) || firstAttempt))
    {
        PollGlobalSocketShellEvents();

        if (g_directJoinRetryPending || firstAttempt)
        {
            g_directJoinRetryPending = false;
            locator->FindGames(host, kDiscoveryTimeout);
            --connectionAttempts;
            firstAttempt = false;
        }
        else if (g_directJoinConnectionCheckPending || g_directJoinRequestRestartPending)
        {
            g_directJoinConnectionCheckPending = false;
            if (locator->discoveredGameCount == 0)
            {
                g_directJoinRetryPending = false;
                RestartDiscovery(locator, host);
                --connectionAttempts;
                continue;
            }
            if (!HasMatchingProtocol(locator->entries[0]))
            {
                ShowProtocolMismatch();
                break;
            }

            g_directJoinRequestRestartPending = false;
            locator->StopFindingGames();
            locator->JoinGame(0, g_currentProfile->name.c_str(), nullptr);
            --joinRequests;
        }
        else if (g_directJoinMenuTransitionPending)
        {
            g_menuFrame->RequestMenuChange(g_pendingMultiplayerGame);
            g_pendingMultiplayerGame = nullptr;
            return 0;
        }
    }

    if (g_pendingMultiplayerGame)
        g_menuFrame->completionStatus = 0;
    return 0;
}

const char* HostMultiplayerGame(unsigned int* addresses, unsigned int count)
{
    CVXUIMultiplayerGame* lobby = new CVXUIMultiplayerGame(kLobbyHost);

    GameSettings settings;
    ClearPlayerOptions(settings);
    if (g_currentProfile)
        settings = g_currentProfile->ExportProfileGameSettings();
    else
        InitializeDefaultGameSettings(&settings);
    settings.randomSeed = g_keyboardInput->GetEventStamp() * kRandomSeedMultiplier;
    settings.checksum = CalculateGameSettingsChecksum(&settings);

    const char* playerName = g_currentProfile->name.c_str();
    const char* shellError;
    lobby->networkShell = CreateTCPGameShell(HandleMultiplayerGameEvent, g_keyboardInput->GetEventStamp(), playerName,
        playerName, kPlayerNameCapacity, sizeof(settings), &settings, &shellError, kMaximumPlayers, nullptr);
    if (!lobby->networkShell)
    {
        delete lobby;
        return g_variantSelectionError;
    }

    g_menuFrame->RequestMenuChange(lobby);
    return nullptr;
}
