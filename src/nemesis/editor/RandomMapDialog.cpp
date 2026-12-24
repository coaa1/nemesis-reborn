#include "editor/RandomMapDialog.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "graphics/CursorManager.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MiniMapWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/RandomMapSetupDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapTemplate.h"

#include "stl/deque.h"
#include "stl/string.h"

namespace
{
enum RandomMapControlId
{
    GenerateMapButton = 0x1000,
    CancelMapButton = 0x1001,
    MessageTextControl = 0x1002,
    MapSizeChoice = 0x1001001,
    MapTemplateChoice = 0x1001002,
    TerrainSetChoice = 0x1001003,
    PlayerCountChoice = 0x1001004,
    FirstRaceChoice = 0x2001001,
    FirstTeamChoice = 0x2002001,
    FirstPlayerLabel = 0x2003001,
    FirstMapOption = 0x3000001,
    StrongholdsOption = 0x3000007,
    StrongholdsLabel = 0x3000107
};

enum RandomMapDialogValue
{
    SelectionChanged = 0x1a000004,
    ButtonActivated = 0x12345604,
    DisabledWindowStateBit = 0x2,
    UnavailableOption = 0x200,
    VisiblePlayerControl = 0x8000,
    DialogCloseFlags = 0x402,
    LargestMapSizeIndex = 2,
    DefaultRaceSelection = 5,
    UnusedRace = 0xff,
    InactivePlayerController = 4,
    ActivePlayerController = 2,
    MaximumMapPlayers = 8,
    MapOptionCount = 12,
    RaceChoiceNotificationMask = 0x2001000,
    PairedChoiceIdOffset = 0x1000
};

CVXUIPlayerComboBox* FindRandomMapChoice(EditorRandomMapDialog& dialog, unsigned int id)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog.FindChildOfClass(id, g_itemSelectionComboClassName));
}

enum
{
    MapSizeControl = 0x1001001,
    MapTemplateControl = 0x1001002,
    MapSeasonControl = 0x1001003,
    PlayerCountControl = 0x1001004,
    FirstPlayerTypeControl = 0x2001001,
    PlayerOptionControlOffset = 0x1000,
    FirstMapOptionControl = 0x3000001
};

const unsigned int RandomMapPlayerSlots = 8;
const unsigned int RandomMapOptionCount = 12;
const unsigned int FirstOptionGroupCount = 7;

void TranslateRandomMapLabels(char labels[][64])
{
    for (unsigned int index = 0; labels[index][0]; ++index)
    {
        g_gameLocalization->TranslateInPlace(labels[index], 64, kEmptyTextLiteral);
    }
}

void AppendRandomMapLabels(CVXUIPlayerComboBox* combo, char labels[][64])
{
    for (unsigned int index = 0; labels[index][0]; ++index)
    {
        CUISList* list = combo->listControl;
        list->InsertItem(labels[index], nullptr, 0, 0, list->itemCount, 0);
    }
}

void FinishRandomMapList(CVXUIPlayerComboBox* combo)
{
    combo->listControl->EnsureItemVisible(0, 1, 1);
}

enum RandomMapDialogNotification
{
    ControlValueChanged = 0x1a000004,
    CommandInvoked = 0x12345604
};

enum RandomMapDialogControl
{
    GenerateButton = 0x1000,
    CloseButton = 0x1001,
    TemplateChoice = 0x1001002,
    TerrainChoice = 0x1001003,
    FirstPlayerTypeChoice = 0x2001001,
    FirstPlayerTeamChoice = 0x2002001,
    PlayerChoiceGroup = 0x2001000,
    PlayerRowStep = 0x1000,
    FirstOptionButton = 0x3000001,
    LargeMapOptionButton = 0x3000007,
    LargeMapOptionLabel = 0x3000107
};

enum
{
    MapPlayerSlots = 8,
    DefaultPlayerType = 5,
    NoPlayer = 0xff,
    ClosedPlayerController = 4,
    OpenPlayerController = 2,
    AcceptAnswer = 0x1000,
    VisibleWindow = 0x2,
    DisabledWindow = 0x200,
    ShownPlayerRow = 0x8000,
    ModalDialogFlags = 0x402
};

CUIButton* FindButton(EditorRandomMapDialog& dialog, unsigned int controlId)
{
    return static_cast<CUIButton*>(dialog.FindChildOfClass(controlId, g_cUIButtonClassName));
}

CUITextW* FindLabel(EditorRandomMapDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void RefreshPlayerCountChoices(EditorRandomMapDialog& dialog)
{
    CVXUIPlayerComboBox* templates = FindRandomMapChoice(dialog, TemplateChoice);
    CVXUIPlayerComboBox* sizes = FindRandomMapChoice(dialog, MapSizeChoice);
    CVXUIPlayerComboBox* playerCounts = FindRandomMapChoice(dialog, PlayerCountChoice);
    unsigned int sizeIndex = sizes->GetSelectedIndex();
    unsigned int templateIndex = templates->GetSelectedIndex();
    int count = GetRandomMapTemplateSize(dialog.strings[templateIndex], sizeIndex);
    int selection = playerCounts->GetSelectedIndex();
    playerCounts->listControl->RemoveItems(0, playerCounts->listControl->itemCount, 0);
    for (int index = count - 1; index >= 0; --index)
        playerCounts->listControl->InsertItem(g_randomMapPlayerCountLabels[index], nullptr, 0, 0, 0, 1);
    if (selection == -1)
        selection = 0;
    playerCounts->SetSelectedIndex(count > selection ? selection : count - 1, 1);

    // Only the largest maps offer the option; it remembers its state while it is unavailable.
    CUIButton* largeMapOption = FindButton(dialog, LargeMapOptionButton);
    CUITextW* largeMapLabel = FindLabel(dialog, LargeMapOptionLabel);
    if (sizes->GetSelectedIndex() == LargestMapSizeIndex)
    {
        largeMapOption->ModifyFlags(0, DisabledWindow, 1);
        largeMapOption->SetValue(dialog.optionsInitialized, 1);
        largeMapLabel->ModifyFlags(0, DisabledWindow, 1);
    }
    else
    {
        dialog.optionsInitialized = largeMapOption->value != 0;
        largeMapOption->SetValue(0, 1);
        largeMapOption->ModifyFlags(DisabledWindow, 0, 1);
        largeMapLabel->ModifyFlags(DisabledWindow, 0, 1);
    }
}

void ShowPlayerRows(EditorRandomMapDialog& dialog)
{
    int playerCount = FindRandomMapChoice(dialog, PlayerCountChoice)->GetSelectedIndex();
    for (unsigned int teamId = FirstPlayerTeamChoice; teamId < FirstPlayerTeamChoice + MapPlayerSlots; ++teamId)
    {
        CVXUIPlayerComboBox* type = FindRandomMapChoice(dialog, teamId - PlayerRowStep);
        CVXUIPlayerComboBox* team = FindRandomMapChoice(dialog, teamId);
        CUITextW* label = FindLabel(dialog, teamId + PlayerRowStep);
        if (static_cast<int>(teamId - FirstPlayerTeamChoice) > playerCount)
        {
            type->SetSelectedIndex(0, 0);
            type->ModifyFlags(0, ShownPlayerRow, 1);
            team->ModifyFlags(0, ShownPlayerRow, 1);
            label->ModifyFlags(0, ShownPlayerRow, 1);
        }
        else
        {
            if (type->GetSelectedIndex() == 0)
                type->SetSelectedIndex(DefaultPlayerType, 0);
            type->ModifyFlags(ShownPlayerRow, 0, 1);
            team->ModifyFlags(ShownPlayerRow, 0, 1);
            label->ModifyFlags(ShownPlayerRow, 0, 1);
        }
    }
}

void HandleControlChange(EditorRandomMapDialog& dialog, const WindowEvent& notification)
{
    if (notification.source->GetId() == TemplateChoice || notification.source->GetId() == MapSizeChoice)
    {
        RefreshPlayerCountChoices(dialog);
    }
    else if ((notification.source->GetId() & PlayerChoiceGroup) == PlayerChoiceGroup)
    {
        CWindow* paired = static_cast<CWindow*>(
            dialog.FindChildOfClass(notification.source->GetId() + PlayerRowStep, g_itemSelectionComboClassName));
        if (paired)
        {
            if (notification.firstParameter == 0)
                paired->ModifyFlags(0, VisibleWindow, 1);
            else
                paired->ModifyFlags(VisibleWindow, 0, 1);
        }
    }
    else if (notification.source->GetId() == PlayerCountChoice)
    {
        ShowPlayerRows(dialog);
    }
}

int AskTranslated(const char* resourcePath, const char* message)
{
    return RunModalTextDialog(g_keyboardInput, resourcePath,
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral)),
        MessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
}

void CloseRandomMapDialog(EditorRandomMapDialog& dialog)
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    desktop->SetModalWindow(nullptr);
    dialog.ModifyFlags(0, ModalDialogFlags, 1);
    desktop->InvalidateRect(dialog.bounds, nullptr, 1);
}

void ReadGenerationSettings(EditorRandomMapDialog& dialog, RandomMapSettings& settings)
{
    settings.mapSize = kRandomMapSizeChoices[FindRandomMapChoice(dialog, MapSizeChoice)->GetSelectedIndex()];
    CVXUIPlayerComboBox* templates = FindRandomMapChoice(dialog, TemplateChoice);
    settings.randomMapXml = dialog.strings[templates->GetSelectedIndex()];

    CUIButton* options[RandomMapOptionCount];
    for (unsigned int option = 0; option != RandomMapOptionCount; ++option)
        options[option] = FindButton(dialog, FirstOptionButton + option);
    // The buttons are checked to enable a feature; the settings name what is left out.
    for (int option = 0; option != RandomMapOptionCount; ++option)
        (&settings.noDecorations)[option] = options[option]->value == 0;

    for (unsigned int slot = 0; slot != MapPlayerSlots; ++slot)
    {
        CVXUIPlayerComboBox* team = FindRandomMapChoice(dialog, FirstPlayerTeamChoice + slot);
        CVXUIPlayerComboBox* type = FindRandomMapChoice(dialog, FirstPlayerTypeChoice + slot);
        unsigned char race = static_cast<unsigned char>(type->GetSelectedIndex() - 1);
        settings.races[slot] = race;
        settings.teams[slot] = race == NoPlayer ? NoPlayer : static_cast<unsigned char>(team->GetSelectedIndex());
    }
}

int GetScreenHeight(Point32& position)
{
    int height = g_world->SampleHeight(&position);
    return (position.y * 181 >> 8) - height;
}

void PlaceStartPositions()
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
            continue;
        stl::deque<unsigned short>& buildings = settlement->buildings.objectIds;
        for (stl::deque<unsigned short>::iterator building = buildings.begin(); building != buildings.end(); ++building)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*building));
            if (!object->GetSelectionClass()->IsDerivedFromName("BaseTownhall"))
                continue;
            PlayerData* player =
                static_cast<MapEditorGame*>(g_game)->GetPlayerSettings(object->player->playerIndex);
            Point32 start = object->position;
            start.y = GetScreenHeight(start);
            player->configurationValue = start.x;
            player->configurationLimit = start.y;
            if (object->player->playerIndex == static_cast<unsigned int>(g_game->currentPlayer - g_game->players))
            {
                Point32 camera = object->position;
                camera.y = GetScreenHeight(camera);
                g_game->mapLoadParameters.startX = camera.x;
                g_game->mapLoadParameters.startY = camera.y;
            }
        }
    }
}

// -> whether the dialog closes
bool GenerateMap(EditorRandomMapDialog& dialog)
{
    SelectCursor("wait");
    MarkEditorModified();
    RandomMapSettings settings;
    ReadGenerationSettings(dialog, settings);
    if (GenerateRandomMap(&settings, &g_world))
    {
        AskTranslated("editorini/OkMsgBox.ini", "Random map generation failed - bad map template");
        RequestLoadGame(stl::string("packs/emptyscn"));
        CloseRandomMapDialog(dialog);
        return false;
    }

    MapEditorGame* game = static_cast<MapEditorGame*>(g_game);
    game->ChangeTerrainSet(FindRandomMapChoice(dialog, TerrainChoice)->GetSelectedIndex() + 1);
    for (int slot = 0; slot != MapPlayerSlots; ++slot)
    {
        PlayerData* player = game->GetPlayerSettings(slot);
        player->control = settings.races[slot] == NoPlayer ? ClosedPlayerController : OpenPlayerController;
        player->race = settings.races[slot] == NoPlayer ? ClosedPlayerController : settings.races[slot];
    }
    PlaceStartPositions();
    g_game->mapHeight = settings.mapSize;
    g_game->mapWidth = settings.mapSize;
    g_mapView->UpdateProjectedMapBounds();
    delete g_miniMapWindow;
    new MiniMapWindow(g_uiRootWindow);
    g_mapView->CenterOn(0, 0, 0);
    SelectCursor("default");
    return true;
}
}

EditorRandomMapDialog::EditorRandomMapDialog() : InterfaceDialog(g_uiRootWindow)
{
}

int EditorRandomMapDialog::Initialize()
{
    const char* error = LoadFromFile("editorini/RandomMap.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    if (error)
    {
        return reinterpret_cast<int>(error);
    }

    int status = InterfaceDialog::Initialize();
    if (status != 0)
    {
        return status;
    }

    InitializeControls();
    return 0;
}

void EditorRandomMapDialog::InitializeControls()
{
    if (!g_randomMapSetupLabelsTranslated)
    {
        TranslateRandomMapLabels(g_randomMapPlayerTypeLabels);
        TranslateRandomMapLabels(g_randomMapPlayerOptionLabels);
        TranslateRandomMapLabels(g_randomMapSeasonLabels);
        TranslateRandomMapLabels(g_randomMapSizeLabels);
        g_randomMapSetupLabelsTranslated = 1;
    }

    CVXUIPlayerComboBox* combo =
        static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(MapTemplateControl, g_itemSelectionComboClassName));
    PopulateRandomMapTemplateList(combo, &strings, 1, 0);

    combo = static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(MapSizeControl, g_itemSelectionComboClassName));
    AppendRandomMapLabels(combo, g_randomMapSizeLabels);
    combo->SetSelectedIndex(1, 0);
    FinishRandomMapList(combo);

    combo = static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(MapSeasonControl, g_itemSelectionComboClassName));
    AppendRandomMapLabels(combo, g_randomMapSeasonLabels);
    combo->SetSelectedIndex(0, 0);
    FinishRandomMapList(combo);

    for (unsigned int slot = 0; slot < RandomMapPlayerSlots; ++slot)
    {
        unsigned int playerControlId = FirstPlayerTypeControl + slot;
        combo = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(playerControlId + PlayerOptionControlOffset, g_itemSelectionComboClassName));
        AppendRandomMapLabels(combo, g_randomMapPlayerOptionLabels);
        combo->SetSelectedIndex(0, 0);
        FinishRandomMapList(combo);

        combo = static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(playerControlId, g_itemSelectionComboClassName));
        AppendRandomMapLabels(combo, g_randomMapPlayerTypeLabels);
        combo->SetSelectedIndex(5, 0);
        FinishRandomMapList(combo);
    }

    combo = static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(PlayerCountControl, g_itemSelectionComboClassName));
    combo->SetSelectedIndex(1, 1);

    CUIButton* buttons[RandomMapOptionCount];
    for (unsigned int index = 0; index < RandomMapOptionCount; ++index)
    {
        buttons[index] = static_cast<CUIButton*>(FindChildOfClass(FirstMapOptionControl + index, g_cUIButtonClassName));
    }
    for (unsigned int index = 0; index < FirstOptionGroupCount; ++index)
    {
        buttons[index]->SetValue(1, 1);
    }
    optionsInitialized = true;
    for (unsigned int index = FirstOptionGroupCount; index < RandomMapOptionCount; ++index)
    {
        buttons[index]->SetValue(1, 1);
    }
}

int EditorRandomMapDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == ControlValueChanged)
    {
        HandleControlChange(*this, notification);
    }
    else if (notification.notificationCode == CommandInvoked)
    {
        unsigned int command = notification.source->GetId();
        bool close = command == CloseButton;
        if (command == GenerateButton)
        {
            if (AskTranslated("editorini/YesNoMsgBox.ini",
                    "Do you really want to lose your current map and replace it with a randomly generated one")
                != AcceptAnswer)
            {
                return InterfaceDialog::HandleEvent(event);
            }
            close = GenerateMap(*this);
        }
        if (close)
            CloseRandomMapDialog(*this);
    }
    return InterfaceDialog::HandleEvent(event);
}
