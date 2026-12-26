#include "ui/GameSettingsDialog.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/ObjectProperties.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/PlayerSetup.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/RandomMapSetupDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapMetadata.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapTemplate.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const char* const kMapSizeNames[] = {"Small", "Normal", "Huge"};
const char* const kPopulationNames[] = {"Low", "Normal", "High"};

const char* const kRandomMapFeatureNames[] =
{
    "Caves", "Teuton tents", "Stonehenges", "Ruins", "Outposts",
    "Additional villages", "Additional strongholds", "Wildlife"
};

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

void AppendRandomMapFeatures(char* features, unsigned int disabledFeatures)
{
    char line[256];
    for (unsigned int index = 0; index < 8; ++index)
    {
        TranslateFormat(g_gameLocalization, line, "%s1: %s2\n", kRandomMapFeatureNames[index],
            disabledFeatures & (1u << (index + 1)) ? "Disabled" : "Enabled");
        strcat(features, line);
    }
}

void AppendRule(char* rules, const char* format, bool enabled)
{
    char line[256];
    TranslateFormat(g_gameLocalization, line, format, enabled ? "Yes" : "No");
    strcat(rules, line);
    strcat(rules, kDumpLineBreak);
}

const char* FindSpeedName(int speed)
{
    if (speed == kDefaultSetting)
        return g_speedSettingNames[kDefaultSpeedIndex];

    int index = 0;
    for (; g_speedSettingNames[index][0]; ++index)
    {
        stl::string speedName(g_speedSettingNames[index]);
        stl::string entry = speedName + "Speed";
        int configuredSpeed;
        g_gameplayConfiguration->ReadInteger("GamePlay", entry.c_str(), &configuredSpeed);
        if (speed <= configuredSpeed)
            break;
    }
    return g_speedSettingNames[index];
}

stl::string FormatSettingLine(const char* format, const char* value)
{
    char line[1024];
    TranslateFormat(g_gameLocalization, line, format, value);
    return stl::string(line) + kDumpLineBreak;
}

const char* GetPopulationLevelName(int population)
{
    return kPopulationNames[static_cast<unsigned int>(population) / kPopulationLevelStep - 1];
}

stl::string GetMapSizeName(int width)
{
    stl::string name;
    switch (width)
    {
    case kSmallMapWidth:
        name = kMapSizeNames[0];
        break;
    case kNormalMapWidth:
        name = kMapSizeNames[1];
        break;
    case kHugeMapWidth:
        name = kMapSizeNames[2];
        break;
    }
    return name;
}

enum
{
    AnyScenarioCategory = -1
};

enum
{
    RandomMapSecondValue = 0x1000022,
    RandomMapSecondLabel = 0x1000023,
    RandomMapFirstValue = 0x1000020,
    RandomMapFirstLabel = 0x1000021,
    ScenarioSecondValue = 0x2000022,
    ScenarioSecondLabel = 0x2000023,
    ScenarioFirstValue = 0x2000020,
    ScenarioFirstLabel = 0x2000021,
    GameTypeControl = 0x1000,
    GoldControl = 0x1005,
    PopulationControl = 0x1004,
    SeasonControl = 0x1001,
    SpeedControl = 0x1006,
    GameScriptControl = 0x1002,
    RandomMapSizeControl = 0x1000008,
    MapSizeFilterControl = 0x2000006,
    RandomMapTemplateControl = 0x1000009,
    ScenarioListControl = 0x2000002,
    NetworkOptionControl = 0x10a7,
    NetworkOptionLabel = 0x10a8,
    DefaultGoldIndex = 5,
    DefaultPopulationIndex = 1,
    DefaultSeasonIndex = 1,
    DefaultSpeedIndex = 4,
    DefaultMapSizeIndex = 1,
    DefaultMapSizeFilterIndex = 3,
    EndOfChoices = -1,
    AllScenarioCategories = -1,
    SettingsVisibleFlag = 2,
    SettingsDisabledFlag = 0x200,
    SettingsChangedNotification = 0x1a001000,
    LabelValueSpacing = 5,
    SettingsValueWidth = 20,
    SettingsNameCapacity = 32
};

CUITextW* FindSettingsText(GameSettingsDialog& dialog, unsigned int id)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
}

CVXUIPlayerComboBox* FindSettingsCombo(GameSettingsDialog& dialog, unsigned int id)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog.FindChildOfClass(id, g_itemSelectionComboClassName));
}

void AlignSettingsValue(GameSettingsDialog& dialog, unsigned int valueId, unsigned int labelId, int& labelWidth)
{
    CUITextW* value = FindSettingsText(dialog, valueId);
    CUITextW* label = FindSettingsText(dialog, labelId);
    label->GetTextPositionMetrics(label->textLength, &labelWidth, nullptr, nullptr, nullptr, nullptr);
    Rect16 rectangle;
    rectangle.left = label->bounds[0];
    rectangle.top = label->bounds[1];
    rectangle.right = label->bounds[2];
    rectangle.bottom = label->bounds[3];
    rectangle.left = static_cast<short>(rectangle.left + labelWidth + LabelValueSpacing);
    rectangle.right = static_cast<short>(rectangle.left + SettingsValueWidth);
    value->SetBounds(&rectangle, 1, 0);
}

void TranslateSettingsNames(char names[][SettingsNameCapacity], const char* suffix)
{
    for (int index = 0; names[index][0]; ++index)
    {
        if (!isdigit(static_cast<signed char>(names[index][0])))
        {
            g_gameLocalization->TranslateInPlace(names[index], SettingsNameCapacity, suffix);
        }
    }
}

void FillSettingsCombo(CVXUIPlayerComboBox* control, char names[][SettingsNameCapacity])
{
    CUISList* list = control->listControl;
    list->RemoveItems(0, list->itemCount, 1);
    for (int index = 0; names[index][0]; ++index)
    {
        list = control->listControl;
        list->InsertItem(names[index], nullptr, 0, 0, list->itemCount, 1);
    }
}

void LockSettingsCombo(CVXUIPlayerComboBox* control)
{
    control->listControl->SelectOnlyItem(1, 1, 1);
    control->ModifyFlags(SettingsDisabledFlag, 0, 1);
}

enum SettingsControlId
{
    ScriptVariantControl = 0x1003,
    FirstMapOptionControl = 0x1007,
    SecondMapOptionControl = 0x1008,
    RandomMapFirstOptionValue = 0x1000022,
    RandomMapFirstOptionLabel = 0x1000023,
    RandomMapSecondOptionValue = 0x1000020,
    RandomMapSecondOptionLabel = 0x1000021,
    ScenarioFirstOptionValue = 0x2000022,
    ScenarioFirstMapOptionLabel = 0x2000023,
    ScenarioSecondMapOptionValue = 0x2000020,
    ScenarioSecondMapOptionLabel = 0x2000021
};

const int MapDefaultValue = -1;
const unsigned int MapDefaultGoldIndex = 4;

void AlignSettingsValue(GameSettingsDialog& dialog, unsigned int valueId, unsigned int labelId)
{
    CUITextW* value = static_cast<CUITextW*>(dialog.FindChildOfClass(valueId, g_cUITextWClassName));
    CUITextW* label = static_cast<CUITextW*>(dialog.FindChildOfClass(labelId, g_cUITextWClassName));
    int textWidth;
    label->GetTextPositionMetrics(label->textLength, &textWidth, nullptr, nullptr, nullptr, nullptr);
    Rect16 rectangle = {label->bounds[0], label->bounds[1], label->bounds[2], label->bounds[3]};
    rectangle.left = static_cast<short>(rectangle.left + textWidth + 5);
    rectangle.right = static_cast<short>(rectangle.left + 20);
    value->SetBounds(&rectangle, 1, 0);
}

int FindSettingsChoice(const int* choices, int value)
{
    int index = 0;
    while (choices[index] != MapDefaultValue && value > choices[index])
    {
        ++index;
    }
    return index;
}

enum
{
    SettingsControlDisabled = 0x200,
    ScriptNameCapacity = 512,
    SettingValueCapacity = 1024,
    DescriptionCapacity = 512
};

struct GameScriptEntry
{
    char* displayName;
    char* scriptName;
};

bool IsScriptEntryLess(const GameScriptEntry& left, const GameScriptEntry& right)
{
    return IsGameScriptSortKeyLess(reinterpret_cast<unsigned int>(left.displayName), left.scriptName,
        reinterpret_cast<unsigned int>(right.displayName), right.scriptName);
}

Logger* GetSettingsLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void LogSettingsConfigurationError()
{
    if (GetSettingsLogger()->reportInvalidThread)
    {
        LogFormatted(GetSettingsLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSettingsLogger(), "Can't open game Config file: data/Const.ini");
    }
}

void NormalizeScriptFilename(char* filename)
{
    char* letter = filename;
    while (isdigit(*letter) || *letter == ' ')
    {
        ++letter;
    }
    if (*letter++)
    {
        do
        {
            *letter = static_cast<char>(tolower(*letter));
        }
        while (*letter++);
    }
}

enum
{
    MapSourceControl = 0x1000,
    VictoryConditionControl = 0x1002,
    VictoryLimitControl = 0x1003,
    PopulationLimitControl = 0x1004,
    StartingGoldControl = 0x1005,
    GameSpeedControl = 0x1006,
    NoFogControl = 0x1007,
    NoExplorationControl = 0x1008,
    SharedSupportControl = 0x1009,
    SharedControlControl = 0x100a,
    NoBonusControl = 0x10a7,
    OptionalRandomMapControl = 0x1000000,
    MapSizeControl = 0x1000008,
    MapTemplateControl = 0x1000009,
    MapListControl = 0x2000002
};

enum SlotOccupant
{
    OpenSlot = 0,
    ComputerOccupant = 1,
    HumanOccupant = 3,
    ClosedSlot = 4
};

enum SlotType
{
    HumanOnlySlot = 0,
    ComputerOnlySlot = 1,
    AnyPlayerSlot = 2
};

const unsigned int PlayerSlotCount = 8;
const unsigned int NoSelection = 0xffffffff;
const unsigned int RandomMapSourceIndex = 0;
const unsigned int RandomChoiceIndex = 4;
const int RandomChoice = -1;
const unsigned int UnknownMapSize = 0x2000;
const unsigned int ControlDisabledFlag = 0x200;
const unsigned int SeedMultiplier = 0x12345678;

// Random map option buttons are numbered from 1 and each drives the flag bit of its number; one drives a second bit.
const unsigned int RandomMapOptionControlBase = 0x1000000;

const unsigned int FirstRandomMapOption = 1;
const unsigned int LastRandomMapOption = 7;
const unsigned int PairedRandomMapOption = 4;
const unsigned int PairedRandomMapOptionBit = 9;
const unsigned int OptionalRandomMapOptionBit = 8;

CUIButton* FindButton(GameSettingsDialog& dialog, unsigned int controlId)
{
    return static_cast<CUIButton*>(dialog.FindChildOfClass(controlId, g_cUIButtonClassName));
}

CUIComboBox* FindComboBox(GameSettingsDialog& dialog, unsigned int controlId)
{
    return static_cast<CUIComboBox*>(dialog.FindChildOfClass(controlId, g_itemSelectionComboClassName));
}

bool IsButtonSet(GameSettingsDialog& dialog, unsigned int controlId)
{
    return FindButton(dialog, controlId)->value != 0;
}

// The lists of this dialog keep the untranslated value of a row in its item data.
const char* GetItemValue(const CUISList& list, unsigned int index)
{
    return reinterpret_cast<const char*>(list.items[index].dataString);
}

const char* GetSelectedValue(CUIComboBox& comboBox)
{
    unsigned int index = comboBox.GetSelectedIndex();
    return GetItemValue(*comboBox.listControl, index);
}

bool GetOccupant(CVXUIMultiplayerGame& lobby, unsigned int slot, unsigned int* occupant)
{
    return lobby.GetPlayerSlotInfo(slot, nullptr, occupant, nullptr, nullptr, nullptr, nullptr, nullptr);
}

void SetOccupant(CVXUIMultiplayerGame& lobby, unsigned int slot, unsigned int occupant,
    const unsigned int* race = nullptr)
{
    lobby.SetPlayerSlotInfo(slot, nullptr, &occupant, nullptr, nullptr, race, nullptr, nullptr);
}

bool AcceptsHuman(unsigned int slotType)
{
    return slotType == AnyPlayerSlot || slotType == HumanOnlySlot;
}

bool AcceptsComputer(unsigned int slotType)
{
    return slotType == AnyPlayerSlot || slotType == ComputerOnlySlot;
}

void ReadGameplayOptions(GameSettingsDialog& dialog, MultiplayerGameSettings& settings)
{
    settings.noFog = IsButtonSet(dialog, NoFogControl);
    settings.noExploration = IsButtonSet(dialog, NoExplorationControl);
    settings.sharedControl = IsButtonSet(dialog, SharedControlControl);
    settings.sharedSupport = IsButtonSet(dialog, SharedSupportControl);
    settings.noBonus = IsButtonSet(dialog, NoBonusControl);
    settings.randomMap = FindComboBox(dialog, MapSourceControl)->GetSelectedIndex() == RandomMapSourceIndex;

    CUIComboBox* startingGold = FindComboBox(dialog, StartingGoldControl);
    char goldText[128];
    startingGold->textControl->CopyText(goldText, sizeof(goldText));
    settings.startingGold =
        startingGold->GetSelectedIndex() == RandomChoiceIndex ? RandomChoice : atol(goldText);

    settings.populationLimit =
        g_populationLimitChoices[FindComboBox(dialog, PopulationLimitControl)->GetSelectedIndex()];

    CUIComboBox* gameSpeed = FindComboBox(dialog, GameSpeedControl);
    settings.gameSpeed = gameSpeed->GetSelectedIndex() == RandomChoiceIndex
        ? RandomChoice
        : g_gameSpeedChoices[gameSpeed->GetSelectedIndex()];
}

void ReadRandomMap(GameSettingsDialog& dialog, MultiplayerGameSettings& settings)
{
    CUIComboBox* mapSize = FindComboBox(dialog, MapSizeControl);
    CUIComboBox* mapTemplate = FindComboBox(dialog, MapTemplateControl);
    settings.mapType = mapSize->GetSelectedIndex();
    strcpy(settings.mapPath, "Packs/RandomMap");
    strcpy(settings.mapPath, GetSelectedValue(*mapTemplate));
    settings.playerCount =
        static_cast<unsigned short>(GetRandomMapTemplateSize(stl::string(settings.mapPath), settings.mapType));

    CVXUIMultiplayerGame& lobby = *dialog.settingsOwner;
    for (unsigned int slot = 0; slot < settings.playerCount; ++slot)
    {
        settings.playerSlotTypes[slot] = AnyPlayerSlot;
        unsigned int occupant;
        if (!GetOccupant(lobby, slot, &occupant) || occupant == ClosedSlot)
        {
            SetOccupant(lobby, slot, OpenSlot);
        }
    }
    for (unsigned int slot = settings.playerCount; slot < PlayerSlotCount; ++slot)
    {
        settings.playerSlotTypes[slot] = ComputerOnlySlot;
        unsigned int occupant = ClosedSlot;
        if (!GetOccupant(lobby, slot, &occupant) || occupant != HumanOccupant)
        {
            SetOccupant(lobby, slot, occupant);
        }
    }
}

void ReadScenarioMap(GameSettingsDialog& dialog, MultiplayerGameSettings& settings)
{
    settings.mapType = UnknownMapSize;
    CUISList* mapList = static_cast<CUISList*>(dialog.FindChildOfClass(MapListControl, g_cUISListClassName));
    unsigned int selectedMap = mapList->FindFirstSelectedItem();
    strcpy(settings.mapPath, GetItemValue(*mapList, selectedMap));

    MapMetadata metadata;
    TVXBasicGameSettings* map;
    CreateGameSettingsFromArchive(settings.mapPath, &map, 0, &metadata);
    settings.mapType = metadata.width;
    for (unsigned int player = 0; player < PlayerSlotCount; ++player)
    {
        settings.playerRaces[player] = static_cast<signed char>(map->players[player].race);
    }

    CVXUIMultiplayerGame& lobby = *dialog.settingsOwner;
    unsigned int slot = 0;
    for (unsigned int player = 0; player < PlayerSlotCount; ++player)
    {
        if (!AcceptsHuman(map->players[player].control))
        {
            continue;
        }
        unsigned int race = settings.playerRaces[slot];
        unsigned int occupant;
        if (!GetOccupant(lobby, slot, &occupant) || occupant == ClosedSlot)
        {
            occupant = OpenSlot;
        }
        SetOccupant(lobby, slot, occupant, &race);
        settings.playerSlotTypes[slot] = static_cast<unsigned char>(map->players[player].control);
        ++slot;
    }

    settings.playerCount = static_cast<unsigned short>(slot);
    for (; slot < PlayerSlotCount; ++slot)
    {
        settings.playerSlotTypes[slot] = ComputerOnlySlot;
        unsigned int occupant = ClosedSlot;
        if (!GetOccupant(lobby, slot, &occupant) || occupant != HumanOccupant)
        {
            unsigned int race = settings.playerRaces[slot];
            SetOccupant(lobby, slot, occupant, &race);
        }
    }
    delete map;
}

void ReadVictoryRules(GameSettingsDialog& dialog, MultiplayerGameSettings& settings)
{
    CUIComboBox* condition = FindComboBox(dialog, VictoryConditionControl);
    bool hasCondition =
        condition->GetSelectedIndex() != NoSelection && !(condition->GetFlags() & ControlDisabledFlag);
    strcpy(settings.victoryCondition, hasCondition ? GetSelectedValue(*condition) : g_defaultMapName);

    CUIComboBox* limit = FindComboBox(dialog, VictoryLimitControl);
    if (limit->GetSelectedIndex() == NoSelection)
    {
        settings.victoryLimit[0] = '\0';
    }
    else
    {
        strcpy(settings.victoryLimit, GetSelectedValue(*limit));
    }
}

// Both slot passes below read and write one occupant variable: opening a slot stores OpenSlot in it, and the
// value stays there for the next query that the lobby leaves unanswered.
void OpenLobbySlot(CVXUIMultiplayerGame& lobby, unsigned int slot, unsigned int& occupant)
{
    occupant = OpenSlot;
    lobby.SetPlayerSlotInfo(slot, nullptr, &occupant, nullptr, nullptr, nullptr, nullptr, nullptr);
}

void MoveHumanToSuitableSlot(CVXUIMultiplayerGame& lobby, MultiplayerGameSettings& settings,
    unsigned int humanSlot, unsigned int& occupant)
{
    for (unsigned int slot = 0; slot < PlayerSlotCount; ++slot)
    {
        bool heldByHuman = GetOccupant(lobby, slot, &occupant) && occupant == HumanOccupant;
        if (!heldByHuman && AcceptsHuman(settings.playerSlotTypes[slot]))
        {
            OpenLobbySlot(lobby, slot, occupant);
            stl::swap(settings.playerIds[humanSlot], settings.playerIds[slot]);
            return;
        }
    }
}

void ReconcilePlayerSlots(CVXUIMultiplayerGame& lobby, MultiplayerGameSettings& settings)
{
    unsigned int occupant;
    for (unsigned int slot = 0; slot < PlayerSlotCount; ++slot)
    {
        if (!GetOccupant(lobby, slot, &occupant))
        {
            continue;
        }
        unsigned int slotType = settings.playerSlotTypes[slot];
        if (occupant == ComputerOccupant && (!AcceptsComputer(slotType) || slot >= settings.playerCount))
        {
            OpenLobbySlot(lobby, slot, occupant);
        }
        else if (occupant == HumanOccupant && !AcceptsHuman(slotType))
        {
            MoveHumanToSuitableSlot(lobby, settings, slot, occupant);
        }
    }
}

unsigned int ReadRandomMapFlags(GameSettingsDialog& dialog)
{
    unsigned int flags = 0;
    for (unsigned int option = FirstRandomMapOption; option <= LastRandomMapOption; ++option)
    {
        int value = FindButton(dialog, RandomMapOptionControlBase + option)->value;
        flags |= value << option;
        if (option == PairedRandomMapOption)
        {
            flags |= value << PairedRandomMapOptionBit;
        }
    }
    if (CUIButton* optionalButton = FindButton(dialog, OptionalRandomMapControl))
    {
        flags |= optionalButton->value << OptionalRandomMapOptionBit;
    }
    return flags;
}

enum DialogNotification
{
    SelectionChanged = 0x0e,
    SelectionActivated = 0x10,
    CommandInvoked = 0x12345604,
    ControlValueChanged = 0x1a000004,
    DialogActivated = 0x1a001000
};

enum DialogControl
{
    SettingsTabs = 0x1000,
    SettingName = 0x1002,
    SettingValue = 0x1003,
    AcceptSettings = 0x1100,
    CancelSettings = 0x1101,
    FirstMapOption = 0x1000000,
    LastMapOption = 0x1000007,
    RandomMapSize = 0x1000008,
    RandomMapTemplate = 0x1000009,
    ClearMapOptions = 0x100000a,
    TemplateAvailablePlayers = 0x1000020,
    TemplateRequiredPlayers = 0x1000022,
    ScenarioList = 0x2000002,
    ScenarioDescription = 0x2000004,
    ScenarioCategory = 0x2000006,
    ScenarioAvailablePlayers = 0x2000020,
    ScenarioRequiredPlayers = 0x2000022
};

enum WindowFlag
{
    VisibleWindow = 0x2,
    DisabledWindow = 0x200
};

const unsigned int ScenarioTab = 2;
const unsigned int LargestRandomMapSize = 2;
const int MapPlayerSlots = 8;
const int MaxSettingValueLength = 512;
const int MaxScenarioPathLength = 128;
const unsigned int SufficientPlayersColor = 0xffffff;
const unsigned int InsufficientPlayersColor = 0xff0000;

CUISList* FindList(GameSettingsDialog& dialog, unsigned int controlId)
{
    return static_cast<CUISList*>(dialog.FindChildOfClass(controlId, g_cUISListClassName));
}

const char* GetItemKey(const CUISList* list, unsigned int index)
{
    return reinterpret_cast<const char*>(list->items[index].dataString);
}

void SetFocusedWindow(CWindow* window)
{
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(window);
}

void SetButtonEnabled(CUIButton* button, bool enabled)
{
    button->ModifyFlags(enabled ? 0 : DisabledWindow, enabled ? DisabledWindow : 0, 1);
}

unsigned int GetRequiredPlayerCount(GameSettingsDialog& dialog)
{
    return static_cast<MultiplayerGameSettings*>(dialog.settingsOwner->GetGameSettings())->humanPlayerCount;
}

void ShowNumber(CUITextW* label, unsigned int number)
{
    char text[16];
    sprintf(text, "%d", number);
    label->SetText(text, 1);
}

void ShowPlayerCapacity(CUITextW* requiredLabel, CUITextW* availableLabel, CUIButton* acceptButton,
    unsigned int requiredPlayers, unsigned int availablePlayers)
{
    const bool sufficient = availablePlayers >= requiredPlayers;
    const unsigned int textColor = sufficient ? SufficientPlayersColor : InsufficientPlayersColor;
    requiredLabel->UpdateOptionalTextSettings(&textColor, nullptr, nullptr);
    SetButtonEnabled(acceptButton, sufficient);
    ShowNumber(requiredLabel, requiredPlayers);
    ShowNumber(availableLabel, availablePlayers);
}

unsigned int CountAvailablePlayers(const TVXBasicGameSettings& map)
{
    unsigned int availablePlayers = 0;
    for (int slot = 0; slot < MapPlayerSlots; ++slot)
    {
        const unsigned int control = map.players[slot].control;
        if (control == 0 || control == 2)
            ++availablePlayers;
    }
    return availablePlayers;
}

void ShowSelectedScenario(GameSettingsDialog& dialog)
{
    CUITextW* descriptionLabel = FindSettingsText(dialog, ScenarioDescription);
    CUIButton* acceptButton = FindButton(dialog, AcceptSettings);
    CUISList* scenarios = FindList(dialog, ScenarioList);

    MapMetadata metadata;
    TVXBasicGameSettings* map = nullptr;
    const unsigned int selectedIndex = scenarios->FindFirstSelectedItem();
    CreateGameSettingsFromArchive(GetItemKey(scenarios, selectedIndex), &map, 0, &metadata);

    if (dialog.interfaceState == ScenarioTab && dialog.settingsState)
    {
        dialog.PopulateMapSettings(map, &metadata);
    }

    char description[1024];
    TranslateFormat(g_gameLocalization, description, "Description: %s1", map->scenario.description.c_str());
    descriptionLabel->SetText(description, 1);

    const unsigned int availablePlayers = CountAvailablePlayers(*map);
    CUITextW* requiredLabel = FindSettingsText(dialog, ScenarioRequiredPlayers);
    CUITextW* availableLabel = FindSettingsText(dialog, ScenarioAvailablePlayers);
    ShowPlayerCapacity(requiredLabel, availableLabel, acceptButton, GetRequiredPlayerCount(dialog), availablePlayers);

    delete static_cast<CVXPersistent*>(map);
}

void SelectSettingsTab(GameSettingsDialog& dialog, unsigned int tabId)
{
    dialog.SelectTab(tabId);
    if (tabId != ScenarioTab)
        return;

    // Selecting the current scenario again refreshes its details.
    CUISList* scenarios = FindList(dialog, ScenarioList);
    scenarios->SelectOnlyItem(scenarios->FindFirstSelectedItem(), 1, 1);
}

void RefreshSettingValues(GameSettingsDialog& dialog)
{
    CVXUIPlayerComboBox* names = FindSettingsCombo(dialog, SettingName);
    CVXUIPlayerComboBox* values = FindSettingsCombo(dialog, SettingValue);
    if (names->GetSelectedIndex() == NoSelection)
        return;

    // Repopulating the control frees its item keys, so the selected one is copied first.
    char previousValue[MaxSettingValueLength] = "";
    if (values->GetSelectedIndex() != NoSelection)
        strcpy(previousValue, GetItemKey(values->listControl, values->GetSelectedIndex()));

    PopulateGameSettingOptions(GetItemKey(names->listControl, names->GetSelectedIndex()), values);

    const int restoredIndex = SelectListItemByDataString(values->listControl, previousValue, 1, 1);
    values->SetSelectedIndex(restoredIndex == -1 ? 0 : restoredIndex, 1);
}

void ShowTemplateCapacity(GameSettingsDialog& dialog, unsigned int mapSize)
{
    CVXUIPlayerComboBox* templates = FindSettingsCombo(dialog, RandomMapTemplate);
    CUITextW* requiredLabel = FindSettingsText(dialog, TemplateRequiredPlayers);
    CUITextW* availableLabel = FindSettingsText(dialog, TemplateAvailablePlayers);
    CUIButton* acceptButton = FindButton(dialog, AcceptSettings);
    const char* templatePath = GetItemKey(templates->listControl, templates->GetSelectedIndex());
    const unsigned int requiredPlayers = GetRequiredPlayerCount(dialog);

    if (mapSize == NoSelection)
    {
        // A newly chosen template may need a larger map to hold every player.
        CVXUIPlayerComboBox* sizes = FindSettingsCombo(dialog, RandomMapSize);
        mapSize = sizes->GetSelectedIndex();
        while (GetRandomMapTemplateSize(templatePath, mapSize) < requiredPlayers && mapSize < LargestRandomMapSize)
            ++mapSize;
        sizes->SetSelectedIndex(mapSize, 0);
    }

    const unsigned int availablePlayers = GetRandomMapTemplateSize(templatePath, mapSize);
    ShowPlayerCapacity(requiredLabel, availableLabel, acceptButton, requiredPlayers, availablePlayers);
}

void ChangeRandomMapSize(GameSettingsDialog& dialog)
{
    const unsigned int mapSize = FindSettingsCombo(dialog, RandomMapSize)->GetSelectedIndex();
    if (dialog.settingsState)
        FindButton(dialog, FirstMapOption)->SetValue(mapSize == LargestRandomMapSize, 1);

    CVXUIPlayerComboBox* templates = FindSettingsCombo(dialog, RandomMapTemplate);
    const stl::string previousTemplate = GetItemKey(templates->listControl, templates->GetSelectedIndex());
    PopulateRandomMapTemplateList(templates, &dialog.ownedStrings, mapSize, true);

    const int restoredIndex = SelectListItemByDataString(templates->listControl, previousTemplate.c_str(), 0, 0);
    if (templates->listControl->itemCount != 0)
        templates->SetSelectedIndex(restoredIndex == -1 ? 0 : restoredIndex, 1);

    ShowTemplateCapacity(dialog, mapSize);
}

unsigned int FindItemByKey(const CUISList* list, const char* key, unsigned int defaultIndex)
{
    const int itemCount = list->itemCount;
    for (int index = 0; index < itemCount; ++index)
    {
        if (strcmp(GetItemKey(list, index), key) == 0)
            return index;
    }
    return defaultIndex;
}

void RefreshScenarios(GameSettingsDialog& dialog)
{
    CVXUIPlayerComboBox* categories = FindSettingsCombo(dialog, ScenarioCategory);
    CUISList* scenarios = FindList(dialog, ScenarioList);

    // Repopulating the list frees its item keys, so the selected one is copied first.
    char previousScenario[MaxScenarioPathLength] = "";
    if (scenarios->FindFirstSelectedItem() != NoSelection)
        strcpy(previousScenario, GetItemKey(scenarios, scenarios->FindFirstSelectedItem()));

    PopulateScenarioList(scenarios, 0, kScenarioCategoryFilterMasks[categories->GetSelectedIndex()]);

    const bool hasScenarios = scenarios->itemCount != 0;
    SetButtonEnabled(FindButton(dialog, AcceptSettings), hasScenarios);

    if (scenarios->itemCount != 0)
        scenarios->SelectOnlyItem(FindItemByKey(scenarios, previousScenario, 0), dialog.settingsState, 1);
}

void HandleControlChange(GameSettingsDialog& dialog, const WindowEvent& notification)
{
    switch (notification.source->GetId())
    {
    case SettingsTabs:
        SelectSettingsTab(dialog, notification.firstParameter + 1);
        break;
    case SettingName:
        RefreshSettingValues(dialog);
        break;
    case RandomMapSize:
        ChangeRandomMapSize(dialog);
        break;
    case RandomMapTemplate:
        ShowTemplateCapacity(dialog, NoSelection);
        break;
    case ScenarioCategory:
        RefreshScenarios(dialog);
        break;
    }
}

void ClearOptions(GameSettingsDialog& dialog)
{
    for (unsigned int controlId = FirstMapOption; controlId <= LastMapOption; ++controlId)
    {
        CUIButton* option = FindButton(dialog, controlId);
        if (option)
            option->SetValue(0, 1);
    }
}

void ShowDialog(GameSettingsDialog& dialog)
{
    CVXUIMultiplayerGame* owner = dialog.settingsOwner;
    owner->ModifyFlags(0, VisibleWindow, 1);
    dialog.settingsState = 1;
    dialog.ModifyFlags(VisibleWindow, 0, 1);
    g_uiRootWindow->BringChildToFront(owner->chatDialog, 1);
    if (!owner->networkShell)
        SetFocusedWindow(&dialog);
}

void ShowOwner(CVXUIMultiplayerGame* owner)
{
    owner->ModifyFlags(VisibleWindow, 0, 1);
    if (!owner->networkShell)
        SetFocusedWindow(owner);
}

void ApplySettings(GameSettingsDialog& dialog)
{
    CVXUIMultiplayerGame* owner = dialog.settingsOwner;
    GameSettings settings;
    settings.ResetOptions();
    dialog.ReadGameSettings(reinterpret_cast<MultiplayerGameSettings*>(&settings));
    owner->ApplyLobbySettings(&settings);
    owner->ModifyFlags(VisibleWindow, 0, 1);
    owner->RefreshMapDescription();
    if (!owner->networkShell)
        SetFocusedWindow(owner);
}

bool IsScenarioAccepted(GameSettingsDialog& dialog, const WindowEvent& notification)
{
    if (notification.source->GetId() != ScenarioList)
        return false;

    CUIButton* acceptButton = FindButton(dialog, AcceptSettings);
    return acceptButton && !(acceptButton->GetFlags() & DisabledWindow);
}

const unsigned int kSettingsSectionIndexSize = 32;
const unsigned int kSettingsEntryIndexSize = 128;
const unsigned int kUnboundedIniStringCapacity = static_cast<unsigned int>(-1);
const unsigned int kEmptySettingsControlFlag = 0x200;
const unsigned int kSettingDescriptionTranslationCapacity = 512;

char* SplitGameSettingOption(char* option)
{
    char* description = strchr(option, ',');
    if (!description)
    {
        return nullptr;
    }
    *description = 0;
    do
    {
        ++description;
    } while (*description == ' ' || *description == 0);
    return description;
}
}

stl::string __cdecl BuildGameSettingsDescription(GameSettings* settings, unsigned char loadFlag)
{
    char features[1024] = "";
    if (settings->randomMap)
        AppendRandomMapFeatures(features, settings->disabledFeatures);

    char rules[1024] = "";
    AppendRule(rules, "Exploration: %s1", !settings->noExploration);
    AppendRule(rules, "Fog of war: %s1", !settings->noFog);
    AppendRule(rules, "Shared control: %s1", settings->sharedControl != 0);
    AppendRule(rules, "Shared support: %s1", settings->sharedSupport != 0);

    const char* separator = strchr(settings->victoryCondition, ' ');
    const char* victoryName = separator ? separator + 1 : settings->victoryCondition;
    char startingGold[64];
    if (settings->startingGold == kDefaultSetting)
        strcpy(startingGold, "Default");
    else
        sprintf(startingGold, "%d", settings->startingGold);
    const char* speedName = FindSpeedName(settings->speed);

    char limit[1024] = "";
    const char* limitValue = GetGameSettingValueDescription(victoryName, settings->victoryLimits);
    if (*limitValue)
        TranslateFormat(g_gameLocalization, limit, "Limit: %s1\n", limitValue);

    if (settings->randomMap)
    {
        stl::string description;
        char templateLine[1024];
        TranslateFormat(g_gameLocalization, templateLine, "Random map: %s1",
                        RandomMapTemplateMetadata::GetDisplayName(stl::string(settings->mapPath)).c_str());
        description += stl::string(templateLine) + kDumpLineBreak;
        stl::string mapSize = g_gameLocalization->TranslateNoteText(kMapSizeNames[settings->mapSize], "mapsize");
        description += FormatSettingLine("Map size: %s1", mapSize.c_str());
        description += FormatSettingLine("Victory: %s1", victoryName);
        description += g_gameLocalization->TranslateNoteText(limit, "") + kDumpLineBreak;
        stl::string population =
            g_gameLocalization->TranslateNoteText(GetPopulationLevelName(settings->worldPopulation), "population");
        description += FormatSettingLine("World pop: %s1", population.c_str());
        description += FormatSettingLine("Starting gold: %s1", startingGold);
        description += FormatSettingLine("Game speed: %s1", speedName);
        description += g_gameLocalization->TranslateNoteText(rules, "") + kDumpLineBreak;
        description += g_gameLocalization->TranslateNoteText(features, "");
        return description;
    }

    MapMetadata metadata;
    TVXBasicGameSettings* mapSettings;
    if (CreateGameSettingsFromArchive(settings->mapPath, &mapSettings, loadFlag != 0, &metadata))
        return "";

    const stl::string mapName = mapSettings->scenario.name;
    const stl::string mapSize = GetMapSizeName(metadata.width);
    stl::string description = "";
    description += FormatSettingLine("Map: %s1", mapName.c_str());
    description += FormatSettingLine("Map size: %s1", mapSize.c_str());
    description += FormatSettingLine("Victory: %s1", victoryName);
    description += g_gameLocalization->TranslateNoteText(limit, "") + kDumpLineBreak;
    description += FormatSettingLine("World pop: %s1", GetPopulationLevelName(settings->worldPopulation));
    description += FormatSettingLine("Starting gold: %s1", startingGold);
    description += FormatSettingLine("Game speed: %s1", speedName);
    description += g_gameLocalization->TranslateNoteText(rules, "");
    description += stl::string(kDumpLineBreak)
        + FormatSettingLine("Map description: %s1", mapSettings->scenario.description.c_str());
    delete mapSettings;
    return description;
}

GameSettingsDialog::GameSettingsDialog(CWindow* owner)
    : InterfaceDialog(g_uiRootWindow),
      settingsOwner(static_cast<CVXUIMultiplayerGame*>(owner)),
      settingsState(0)
{
    flags = 0;
    g_gameSettingsDialog = this;
}

int GameSettingsDialog::Initialize()
{
    int labelWidth;
    AlignSettingsValue(*this, RandomMapSecondValue, RandomMapSecondLabel, labelWidth);
    AlignSettingsValue(*this, RandomMapFirstValue, RandomMapFirstLabel, labelWidth);
    AlignSettingsValue(*this, ScenarioSecondValue, ScenarioSecondLabel, labelWidth);
    AlignSettingsValue(*this, ScenarioFirstValue, ScenarioFirstLabel, labelWidth);

    int initialized = InterfaceDialog::Initialize();
    int configuredValue;
    if (!g_gameSettingsEntryListsInitialized)
    {
        for (int level = 0; g_populationLevelNames[level][0]; ++level)
        {
            stl::string name = g_populationLevelNames[level];
            stl::string key = name + "Pop";
            int populationLimit;
            g_gameplayConfiguration->ReadInteger("GamePlay", key.c_str(), &populationLimit);
            g_populationLimitChoices[level] = populationLimit;
        }

        int speedCount = 0;
        for (; g_gameSpeedNames[speedCount][0]; ++speedCount)
        {
            stl::string name = g_gameSpeedNames[speedCount];
            stl::string key = name + "Speed";
            g_gameplayConfiguration->ReadInteger("GamePlay", key.c_str(), &configuredValue);
            g_gameSpeedChoices[speedCount] = configuredValue;
        }

        // The population list terminator uses the number of speed choices.
        g_populationLimitChoices[speedCount] = EndOfChoices;

        TranslateSettingsNames(g_gameTypeNames, "gametype");
        TranslateSettingsNames(g_startingGoldNames, "gold");
        TranslateSettingsNames(g_populationLevelNames, "population");
        TranslateSettingsNames(g_seasonChoiceNames, "season");
        TranslateSettingsNames(g_gameSpeedNames, "speed");
        TranslateSettingsNames(g_mapSizeFilterNames, "sizefilter");
        TranslateSettingsNames(g_mapSizeNames, "mapsize");
        g_gameSettingsEntryListsInitialized = 1;
    }

    CVXUIPlayerComboBox* gameTypeCombo = FindSettingsCombo(*this, GameTypeControl);
    FillSettingsCombo(gameTypeCombo, g_gameTypeNames);

    CVXUIPlayerComboBox* goldCombo = FindSettingsCombo(*this, GoldControl);
    FillSettingsCombo(goldCombo, g_startingGoldNames);
    goldCombo->SetSelectedIndex(DefaultGoldIndex, 1);

    CVXUIPlayerComboBox* populationCombo = FindSettingsCombo(*this, PopulationControl);
    FillSettingsCombo(populationCombo, g_populationLevelNames);
    populationCombo->SetSelectedIndex(DefaultPopulationIndex, 1);

    CVXUIPlayerComboBox* seasonCombo = FindSettingsCombo(*this, SeasonControl);
    FillSettingsCombo(seasonCombo, g_seasonChoiceNames);
    seasonCombo->SetSelectedIndex(DefaultSeasonIndex, 1);

    CVXUIPlayerComboBox* speedCombo = FindSettingsCombo(*this, SpeedControl);
    FillSettingsCombo(speedCombo, g_gameSpeedNames);
    speedCombo->SetSelectedIndex(DefaultSpeedIndex, 1);

    PopulateGameScriptList(FindSettingsCombo(*this, GameScriptControl));

    CVXUIPlayerComboBox* mapSizeCombo = FindSettingsCombo(*this, RandomMapSizeControl);
    FillSettingsCombo(mapSizeCombo, g_mapSizeNames);
    mapSizeCombo->SetSelectedIndex(DefaultMapSizeIndex, 1);

    CVXUIPlayerComboBox* sizeFilterCombo = FindSettingsCombo(*this, MapSizeFilterControl);
    FillSettingsCombo(sizeFilterCombo, g_mapSizeFilterNames);
    sizeFilterCombo->SetSelectedIndex(DefaultMapSizeFilterIndex, 1);

    CVXUIPlayerComboBox* templateCombo = FindSettingsCombo(*this, RandomMapTemplateControl);
    PopulateRandomMapTemplateList(templateCombo, &ownedStrings, DefaultMapSizeIndex, 1);

    CUISList* scenarioList = static_cast<CUISList*>(FindChildOfClass(ScenarioListControl, g_cUISListClassName));
    PopulateScenarioList(scenarioList, 0, AllScenarioCategories);

    if (!settingsOwner->networkShell)
    {
        CUIButton* networkButton = static_cast<CUIButton*>(
            FindChildOfClass(NetworkOptionControl, g_cUIButtonClassName));
        networkButton->ModifyFlags(0, SettingsVisibleFlag, 1);
        FindSettingsText(*this, NetworkOptionLabel)->ModifyFlags(0, SettingsVisibleFlag, 1);
    }

    PopulateGameSettings(static_cast<MultiplayerGameSettings*>(settingsOwner->GetGameSettings()));
    PostNotification(this, SettingsChangedNotification, 0, 0, 0);

    g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &configuredValue);
    if (configuredValue)
    {
        LockSettingsCombo(gameTypeCombo);
        LockSettingsCombo(seasonCombo);
    }
    return initialized;
}

void GameSettingsDialog::PopulateMapSettings(TVXBasicGameSettings* mapSettings, MapMetadata* metadata)
{
    CVXUIPlayerComboBox* gold = FindSettingsCombo(*this, GoldControl);
    CVXUIPlayerComboBox* population = FindSettingsCombo(*this, PopulationControl);
    CVXUIPlayerComboBox* speed = FindSettingsCombo(*this, SpeedControl);

    if (mapSettings->startingGold == MapDefaultValue)
    {
        gold->SetSelectedIndex(MapDefaultGoldIndex, 1);
    }
    else
    {
        char number[128];
        sprintf(number, "%d", mapSettings->startingGold);
        gold->textControl->SetText(number, 1);
    }

    population->SetSelectedIndex(FindSettingsChoice(g_populationLimitChoices, mapSettings->worldPopulation), 1);
    int speedIndex = DefaultSpeedIndex;
    if (mapSettings->gameSpeed != MapDefaultValue)
    {
        speedIndex = FindSettingsChoice(g_gameSpeedChoices, mapSettings->gameSpeed);
    }
    speed->SetSelectedIndex(speedIndex, 1);

    CVXUIPlayerComboBox* season = FindSettingsCombo(*this, SeasonControl);
    season->SetSelectedIndex(mapSettings->season - 1, 1);

    CVXUIPlayerComboBox* script = FindSettingsCombo(*this, GameScriptControl);
    if (mapSettings->scenario.victoryCondition == "Map Default")
    {
        script->ModifyFlags(SettingsDisabledFlag, 0, 1);
        const stl::string translated = g_gameLocalization->TranslateNoteText("Map Default", "");
        script->textControl->SetText(GetTranslatedStringData(translated), 1);
    }
    else
    {
        script->ModifyFlags(0, SettingsDisabledFlag, 1);
        int scriptIndex = SelectListItemByDataString(script->listControl, mapSettings->scenario.victoryCondition.c_str(), 1, 1);
        script->SetSelectedIndex(scriptIndex == -1 ? 0 : scriptIndex, 1);
    }

    CVXUIPlayerComboBox* variant = FindSettingsCombo(*this, ScriptVariantControl);
    PopulateGameSettingOptions(stl::string(GetTranslatedStringData(mapSettings->scenario.victoryCondition)), variant);
    int variantIndex = SelectListItemByDataString(variant->listControl, mapSettings->scenario.victoryThreshold.c_str(), 1, 1);
    if (variantIndex != -1)
    {
        variant->SetSelectedIndex(variantIndex, 0);
    }

    CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(FirstMapOptionControl, g_cUIButtonClassName));
    button->SetValue(static_cast<short>(metadata->noFog), 1);
    button = static_cast<CUIButton*>(FindChildOfClass(SecondMapOptionControl, g_cUIButtonClassName));
    button->SetValue(static_cast<short>(metadata->noExplore), 1);
}

void ShowGameSettingsDialog(CWindow* owner)
{
    if (g_gameSettingsDialog)
    {
        return;
    }
    GameSettingsDialog* dialog = new GameSettingsDialog(owner);
    dialog->LoadFromFile("menuini/Settings.ini", 0, 0,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    dialog->Initialize();
    dialog->SetBounds(owner->bounds, 1, 1);
}

void GameSettingsDialog::ReadGameSettings(MultiplayerGameSettings* settings)
{
    *settings = *static_cast<MultiplayerGameSettings*>(settingsOwner->GetGameSettings());
    ReadGameplayOptions(*this, *settings);
    if (settings->randomMap)
    {
        ReadRandomMap(*this, *settings);
    }
    else
    {
        ReadScenarioMap(*this, *settings);
    }
    settings->season = FindComboBox(*this, SeasonControl)->GetSelectedIndex() + 1;
    ReadVictoryRules(*this, *settings);
    settings->randomSeed = g_keyboardInput->GetEventStamp() * SeedMultiplier;
    settings->buildNumber = g_buildNumber;

    ReconcilePlayerSlots(*settingsOwner, *settings);
    settingsOwner->RefreshPlayerSlots();
    settings->randomMapFlags = ReadRandomMapFlags(*this);
}

int GameSettingsDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    bool accepted = false;
    bool cancelled = false;

    switch (notification.notificationCode)
    {
    case SelectionActivated:
        accepted = IsScenarioAccepted(*this, notification);
        break;
    case SelectionChanged:
        if (notification.source->GetId() == ScenarioList)
            ShowSelectedScenario(*this);
        break;
    case CommandInvoked:
        accepted = notification.firstParameter == AcceptSettings;
        cancelled = notification.firstParameter == CancelSettings;
        if (notification.firstParameter == ClearMapOptions)
            ClearOptions(*this);
        break;
    case DialogActivated:
        ShowDialog(*this);
        break;
    case ControlValueChanged:
        HandleControlChange(*this, notification);
        break;
    }

    if (!accepted && !cancelled)
        return InterfaceDialog::HandleEvent(event);

    CVXUIMultiplayerGame* owner = settingsOwner;
    if (accepted)
        ApplySettings(*this);
    else
        ShowOwner(owner);

    delete this;
    owner->ModifyFlags(VisibleWindow, 0, 1);
    return 0;
}

void ClearGameSettingsDialogOwnerIfMatching(CVXUIMultiplayerGame* owner)
{
    if (g_gameSettingsDialog && g_gameSettingsDialog->settingsOwner == owner)
    {
        g_gameSettingsDialog->settingsOwner = 0;
    }
}

void ReleaseSettingsListItemStrings(CUISList* list, ListEntry* item)
{
    if (item->text)
    {
        GetMemoryPool()->Free(item->text);
        item->text = nullptr;
    }
    if (item->dataString)
    {
        GetMemoryPool()->Free(reinterpret_cast<void*>(item->dataString));
    }
}

bool IsGameScriptSortKeyLess(unsigned int unusedLeftDisplayName, const char* left, unsigned int unusedRightDisplayName, const char* right)
{
    return strcmp(left, right) < 0;
}

void PopulateGameScriptList(CVXUIPlayerComboBox* control)
{
    stl::vector<GameScriptEntry> scripts;
    control->listControl->RemoveItems(0, control->listControl->itemCount, 1);
    control->listControl->destroyItemCallback = ReleaseSettingsListItemStrings;

    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, "data/GameScripts"); !error; error = g_findNext(&search))
    {
        char filename[ScriptNameCapacity];
        strcpy(filename, search.filename);
        NormalizeScriptFilename(filename);
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }

        char* extension = strchr(filename, '.');
        if (!extension || _stricmp(extension + 1, "vs"))
        {
            continue;
        }

        char displayName[ScriptNameCapacity];
        stl::string stem(filename, extension);
        strcpy(displayName, stem.c_str());
        char scriptName[ScriptNameCapacity];
        strcpy(scriptName, displayName);
        if (char* space = strchr(displayName, ' '))
        {
            memmove(displayName, space + 1, strlen(space + 1) + 1);
        }

        g_gameLocalization->TranslateInPlace(displayName, ScriptNameCapacity, "");
        GameScriptEntry entry;
        entry.scriptName = AllocateStringCopy(scriptName);
        entry.displayName = AllocateStringCopy(displayName);
        scripts.push_back(entry);
    }

    stl::sort(scripts.begin(), scripts.end(), IsScriptEntryLess);

    for (const GameScriptEntry& entry : scripts)
    {
        control->listControl->InsertItem(entry.displayName, 0, reinterpret_cast<unsigned int>(entry.scriptName), 0, -1, 1);
    }
    control->SetSelectedIndex(0, 1);
}

void PopulateGameSettingOptions(stl::string settingName, CVXUIPlayerComboBox* control)
{
    IniFile* config = new IniFile(kSettingsSectionIndexSize, kSettingsEntryIndexSize, g_memoryPointerPool, 0);
    if (config->LoadFromFile("data/const.ini"))
    {
        LogSettingsConfigurationError();
    }

    for (char& character : settingName)
    {
        if (character == ' ')
        {
            character = '_';
        }
    }
    control->listControl->RemoveItems(0, control->listControl->itemCount, 1);
    control->listControl->destroyItemCallback = ReleaseSettingsListItemStrings;

    int optionIndex = 0;
    for (;; ++optionIndex)
    {
        char numberBuffer[256];
        char option[1024];
        const char* number = FormatLong(optionIndex, numberBuffer);
        const stl::string key = settingName + number;
        if (config->GetConfiguration()->ReadString("GamePlay", key.c_str(), option, kUnboundedIniStringCapacity))
        {
            break;
        }

        g_gameLocalization->TranslateInPlace(option, sizeof(option), kEmptyTextLiteral);
        char* description = SplitGameSettingOption(option);
        if (!description)
        {
            continue;
        }

        char* valueCopy = AllocateStringCopy(option);
        char* descriptionCopy = AllocateStringCopy(description);
        control->listControl->InsertItem(descriptionCopy, nullptr, reinterpret_cast<unsigned int>(valueCopy), 0,
            control->listControl->itemCount, 1);
    }

    control->SetSelectedIndex(0, 1);
    if (optionIndex == 0)
    {
        control->textControl->SetText(kEmptyTextLiteral, 1);
        control->ModifyFlags(kEmptySettingsControlFlag, 0, 1);
    }
    else
    {
        control->ModifyFlags(0, kEmptySettingsControlFlag, 1);
    }
    delete config;
}

char* GetGameSettingValueDescription(const char* settingName, const char* value)
{
    IniFile* config = new IniFile(kSettingsSectionIndexSize, kSettingsEntryIndexSize, g_memoryPointerPool, 0);
    stl::string prefix(settingName);
    const stl::string::size_type firstSpace = prefix.find(' ');
    if (firstSpace != stl::string::npos)
    {
        prefix = prefix.substr(firstSpace + 1);
    }

    if (config->LoadFromFile("data/Const.ini"))
    {
        LogSettingsConfigurationError();
    }

    for (char& character : prefix)
    {
        if (character == ' ')
        {
            character = '_';
        }
    }
    g_gameSettingDescriptionBuffer[0] = 0;

    char* descriptionResult = g_gameSettingDescriptionBuffer;
    for (int optionIndex = 0;; ++optionIndex)
    {
        char numberBuffer[256];
        const char* number = FormatLong(optionIndex, numberBuffer);
        const stl::string key = prefix + number;
        if (config->GetConfiguration()->ReadString("GamePlay", key.c_str(),
            g_gameSettingDescriptionBuffer, kUnboundedIniStringCapacity))
        {
            break;
        }

        char* description = SplitGameSettingOption(g_gameSettingDescriptionBuffer);
        if (!description)
        {
            continue;
        }

        g_gameLocalization->TranslateInPlace(description, kSettingDescriptionTranslationCapacity, kEmptyTextLiteral);
        if (strcmp(g_gameSettingDescriptionBuffer, value) == 0)
        {
            descriptionResult = description;
            break;
        }
    }
    delete config;
    return descriptionResult;
}

void PopulateScenarioList(CUISList* list, int loadMode, int category)
{
    list->RemoveItems(0, list->itemCount, 1);
    list->destroyItemCallback = ReleaseSettingsListItemStrings;

    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, "Scenarios"); error == nullptr; error = g_findNext(&search))
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }

        char* extension = strchr(search.filename, '.');
        if (extension == nullptr || _stricmp(extension + 1, "bfhp") != 0)
        {
            continue;
        }
        *extension = '\0';

        MapMetadata metadata;
        stl::string path = stl::string("scenarios/") + search.filename;
        TVXBasicGameSettings* settings;
        if (CreateGameSettingsFromArchive(&path[0], &settings, loadMode, &metadata) != nullptr ||
            settings->scenario.adventure != 0 ||
            (category != AnyScenarioCategory && metadata.width != category))
        {
            continue;
        }

        {
            stl::string itemPath = stl::string("scenarios/") + search.filename;
            char* storedPath = AllocateStringCopy(itemPath.c_str());
            char* caption = AllocateStringCopy(settings->scenario.name.c_str());
            list->InsertItem(caption, nullptr, reinterpret_cast<unsigned int>(storedPath), 0, list->itemCount, 1);
        }
        delete settings;
    }
    list->SelectOnlyItem(0, 0, 1);
}
