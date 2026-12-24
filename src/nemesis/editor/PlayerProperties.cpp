#include "editor/PlayerProperties.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/AreaProperties.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/PlayerDiplomacy.h"
#include "game/AI.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/PaletteShaderCache.h"
#include "graphics/VXImage.h"
#include "resource/HPFileSystem.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/DragDrop.h"
#include "ui/Frame.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/TerrainView.h"

#include "stl/string.h"

namespace
{
enum
{
    PlayerCount = 16,
    StandardPlayerCount = 8,
    PlayerRowStart = 0x100,
    PlayerRowStride = 0x10,
    PlayerRowEnd = 0x200,
    RelationControlCount = 7,
    PlayerColorCount = 12,
    WindowVisible = 2,
    ControlDisabled = 0x200,
    ButtonActivated = 0x12345604,
    RelationPrimary = 1,
    RelationThird = 4,
    RelationSecond = 0x10,
    RelationFourth = 0x20,
    PrimaryDependents = RelationPrimary | RelationThird | RelationSecond | RelationFourth
};

enum PlayerPropertyControl
{
    PlayerColorControl = 0x1001,
    PlayerNameControl = 0x1002,
    PlayerStartControl = 0x1006,
    LockedPlayerSettingA = 0x1003,
    LockedPlayerSettingB = 0x1004,
    LockedPlayerSettingC = 0x1007,
    LockedPlayerSettingD = 0x1008,
    LockedPlayerSettingE = 0x1009,
    LockedPlayerSettingF = 0x100a,
    PlayerNationControl = 0x1100,
    PlayerControllerControl = 0x1200,
    PlayerAIControl = 0x1300
};

enum PlayerController
{
    HumanController,
    ComputerController,
    CombinedController
};

enum
{
    DisabledControlFlag = 0x200,
    EnabledWindowFlag = 2,
    PlayerDifficultyCount = 3,
    PlayerLabelCapacity = 256,
    PlayerNotificationArgument = 500,
    NationMappedToFirstChoice = 5,
    ExtendedPlayerCount = 16,
    NextColorMessageA = 0x8111,
    NextColorMessageB = 0x8113,
    PreviousColorMessageA = 0x8121,
    PreviousColorMessageB = 0x8123,
    PackedChannelMaximum = 31,
    ByteChannelMaximum = 255,
    PackedGreenShift = 5,
    PackedRedShift = 10,
    GreenByteShift = 8,
    RedByteShift = 16,
    ChannelReductionShift = 3,
    InsertBeforeNode = 2
};

unsigned int ExpandPlayerColor(unsigned int color)
{
    unsigned int blue = (color & PackedChannelMaximum) * ByteChannelMaximum / PackedChannelMaximum;
    unsigned int green = ((color >> PackedGreenShift) & PackedChannelMaximum) *
        ByteChannelMaximum / PackedChannelMaximum;
    unsigned int red = ((color >> PackedRedShift) & PackedChannelMaximum) *
        ByteChannelMaximum / PackedChannelMaximum;
    return blue | (green << GreenByteShift) | (red << RedByteShift);
}

enum
{
    nationComboId = 0x1100,
    controllerComboId = 0x1200,
    aiProfileComboId = 0x1300,
    playerColorControlId = 0x1001,
    aiProfileLabelCount = 256,
    playerColorCount = 12,
    nextColorPress = 0x8111,
    nextColorRepeat = 0x8113,
    previousColorPress = 0x8121,
    previousColorRepeat = 0x8123
};

void FormatAIProfileLabel(char* label, const stl::string& profile, const char* difficultyKey)
{
    TranslateFormat(g_gameLocalization, label, "%s1(%s2)",
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(profile, "AIProfile")),
        g_gameLocalization->TranslateNoteText(difficultyKey, "ai").data());
}

void RaisePropertyDialogOnActivation(CWindow& dialog, unsigned int message)
{
    enum
    {
        firstActivationMessage = 0x111,
        secondActivationMessage = 0x121,
        firstDialogActivationMessage = 0x8111,
        secondDialogActivationMessage = 0x8121
    };
    if (message != firstActivationMessage && message != secondActivationMessage &&
        message != firstDialogActivationMessage && message != secondDialogActivationMessage)
    {
        return;
    }
    CWindow* parentWindow = dialog.GetParentWindow();
    if (parentWindow->nextSibling)
    {
        g_uiRootWindow->BringChildToFront(parentWindow, 1);
    }
}

// Out of line so that the insertion method is looked up before the label is translated.
__declspec(noinline) static stl::string MakeText(const char* text)
{
    return stl::string(text);
}

const char* AddTranslatedChoice(CUIComboBox* combo, const char* label)
{
    return combo->listControl->InsertItem(
        AllocateStringCopy(GetTranslatedStringData(
            g_gameLocalization->TranslateNoteText(MakeText(label), MakeText("")))),
        nullptr, 0, 0, -1, 1);
}

template <int labelCount>
static const char* FillTranslatedChoices(CVXUIPlayerComboBox* combo, const char* const (&labels)[labelCount])
{
    for (const char* label : labels)
    {
        if (const char* error = AddTranslatedChoice(combo, label))
        {
            return error;
        }
    }
    combo->listControl->destroyItemCallback = ReleaseAllocatedValue;
    combo->SetSelectedIndex(1, 1);
    return nullptr;
}

enum PlayerControlId
{
    NameControl = 0x1002,
    CaptureStartControl = 0x1003,
    CenterStartControl = 0x1004,
    StartPositionControl = 0x1006,
    NationControl = 0x1100,
    ControllerControl = 0x1200,
    AIProfileControl = 0x1300
};

const unsigned int TextChangedNotification = 0x02babde1;
const unsigned int ButtonClickedNotification = 0x12345604;
const unsigned int SelectionChangedNotification = 0x1a000004;

unsigned int GetAIProfileDifficulty(const ListEntry& profile)
{
    return reinterpret_cast<unsigned int>(profile.containingObject);
}

constexpr int kPlayerCount = 8;

#pragma pack(push, 1)
struct RetryTimerRecord
{
    unsigned short leadingTag;
    int (__cdecl *callback)(const void*);
    unsigned short secondTag;
    int secondArgument;
    int category;
    unsigned int timerEvent;
    unsigned int timerContext;
    unsigned int timestamp;
    unsigned int orderingKey;
    unsigned int secondaryOrderingKey;
};
#pragma pack(pop)
}

void PlayerPropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (CompareStrings(reinterpret_cast<const unsigned char*>(notification),
        reinterpret_cast<const unsigned char*>("Players")) == 0)
    {
        Refresh();
    }
}

PlayerPropertiesDialog::PlayerPropertiesDialog(
    unsigned int parentWindow, unsigned int browseableToken, unsigned int playerId)
    : UpdatingPropertyDialog(parentWindow, browseableToken, PlayerNotificationArgument),
      playerId(playerId), colorIndex(0), startX(0), startY(0)
{
}

void PlayerPropertiesDialog::PopulateAIProfiles(CUISList* list)
{
    unsigned int labelCount = 0;
    for (unsigned int index = 0;
        index < static_cast<unsigned int>(g_aiProfileNamesEnd - g_aiProfileNamesBegin); ++index)
    {
        const stl::string& entry = g_aiProfileNamesBegin[index];
        if (entry[0] != '_' && _stricmp(entry.c_str(), "default") != 0)
        {
            stl::string profile(entry.begin(), entry.end());
            for (unsigned int character = 1; character < profile.size(); ++character)
            {
                profile[character] = static_cast<char>(tolower(static_cast<signed char>(profile[character])));
            }
            const char* difficultyKeys[] = {"easy", "medium", "hard"};
            for (unsigned int difficulty = 0; difficulty < 3; ++difficulty)
            {
                char* label = aiProfileLabels[labelCount++];
                FormatAIProfileLabel(label, profile, difficultyKeys[difficulty]);
                list->InsertItem(label, nullptr, index, difficulty, -1, 1);
            }
        }
        if (labelCount >= aiProfileLabelCount)
        {
            return;
        }
    }
}

// Compiler gap: not proven equal to the original (different: 228 of 251 trials agree. First difference: call #2 to 004a0320: stack argument 3 is 0x1000c106 in the original, 0x1000c105 in the rebuilt). The game runs the original machine code for this function.
int PlayerPropertiesDialog::Initialize()
{
    auto* nationCombo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(nationComboId, g_itemSelectionComboClassName));
    if (nationCombo)
    {
        const char* const nationNames[] = {"Gaul", "Rome", "Carthage", "Iberia"};
        if (const char* error = FillTranslatedChoices(nationCombo, nationNames))
        {
            return reinterpret_cast<int>(error);
        }
    }

    auto* controllerCombo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(controllerComboId, g_itemSelectionComboClassName));
    if (controllerCombo)
    {
        const char* const controllerNames[] = {"Human", "Computer", "Both", "Rescue", "Disabled"};
        if (const char* error = FillTranslatedChoices(controllerCombo, controllerNames))
        {
            return reinterpret_cast<int>(error);
        }
    }

    auto* aiProfileCombo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(aiProfileComboId, g_itemSelectionComboClassName));
    if (aiProfileCombo)
    {
        PopulateAIProfiles(aiProfileCombo->listControl);
        aiProfileCombo->SetSelectedIndex(0, 1);
    }
    return UpdatingPropertyDialog::Initialize();
}

void PlayerPropertiesDialog::UpdateControlAvailability()
{
    CUIComboBox* nation = static_cast<CUIComboBox*>(
        FindChildOfClass(PlayerNationControl, g_itemSelectionComboClassName));
    CUIComboBox* controller = static_cast<CUIComboBox*>(
        FindChildOfClass(PlayerControllerControl, g_itemSelectionComboClassName));
    CUIComboBox* ai = static_cast<CUIComboBox*>(
        FindChildOfClass(PlayerAIControl, g_itemSelectionComboClassName));

    if (g_game->savedGameActionsEnabled)
    {
        nation->ModifyFlags(0, EnabledWindowFlag, 1);
        controller->ModifyFlags(0, EnabledWindowFlag, 1);
        const int disabledControls[] =
        {
            LockedPlayerSettingA, LockedPlayerSettingB, PlayerStartControl, LockedPlayerSettingC,
            LockedPlayerSettingD, LockedPlayerSettingE, LockedPlayerSettingF
        };
        for (int index = 0; index < 7; ++index)
            FindChildById(disabledControls[index])->ModifyFlags(0, EnabledWindowFlag, 1);
        return;
    }

    unsigned int mode = controller->GetSelectedIndex();
    bool hasHuman = mode == HumanController || mode == CombinedController;
    nation->ModifyFlags(hasHuman ? 0 : DisabledControlFlag, hasHuman ? DisabledControlFlag : 0, 1);
    bool hasComputer = mode == ComputerController || mode == CombinedController;
    ai->ModifyFlags(hasComputer ? 0 : DisabledControlFlag, hasComputer ? DisabledControlFlag : 0, 1);
}

void PlayerPropertiesDialog::Refresh()
{
    CUIBkgnd* background = static_cast<CUIBkgnd*>(FindChildOfClass(PlayerColorControl, g_cUIBkgndClassName));
    PlayerData* settings = static_cast<MapEditorGame*>(g_game)->GetPlayerSettings(playerId);
    if (!settings)
        return;

    playerColor = settings->color;
    if (background)
    {
        unsigned int color = ExpandPlayerColor(playerColor);
        background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);
    }

    char buffer[256];
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(PlayerNameControl, g_cUITextWClassName));
    if (text)
    {
        CopyString(buffer, settings->name.c_str());
        text->SetText(buffer, 1);
    }

    CVXUIPlayerComboBox* combo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(PlayerNationControl, g_itemSelectionComboClassName));
    if (combo)
        combo->SetSelectedIndex(settings->race == NationMappedToFirstChoice ? 0 : settings->race, 1);

    combo = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(PlayerControllerControl, g_itemSelectionComboClassName));
    if (combo)
        combo->SetSelectedIndex(settings->control, 1);

    combo = static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(PlayerAIControl, g_itemSelectionComboClassName));
    unsigned int count = static_cast<unsigned int>(g_aiProfileNamesEnd - g_aiProfileNamesBegin);
    unsigned int profileIndex = 0;
    for (; profileIndex < count; ++profileIndex)
    {
        if (g_aiProfileNamesBegin[profileIndex] == settings->ai)
            break;
    }
    if (profileIndex == count)
        profileIndex = 0;
    combo->SetSelectedIndex(profileIndex * PlayerDifficultyCount + settings->controlFlags, 1);

    startX = settings->configurationValue;
    startY = settings->configurationLimit;
    text = static_cast<CUITextW*>(FindChildOfClass(PlayerStartControl, g_cUITextWClassName));
    if (text)
    {
        sprintf(buffer, "%d, %d", startX, startY);
        text->SetText(buffer, 1);
    }

    UpdateControlAvailability();
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

void PlayerPropertiesDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    auto* background = static_cast<CUIBkgnd*>(FindChildOfClass(playerColorControlId, g_cUIBkgndClassName));
    const Point16& point = *reinterpret_cast<const Point16*>(argument);
    if (point.x >= background->bounds[0] && point.x <= background->bounds[2] &&
        point.y >= background->bounds[1] && point.y <= background->bounds[3])
    {
        int step = 0;
        if (message == nextColorPress || message == nextColorRepeat)
        {
            step = 1;
        }
        else if (message == previousColorPress || message == previousColorRepeat)
        {
            step = playerColorCount - 1;
        }
        if (step)
        {
            colorIndex = static_cast<int>(static_cast<unsigned int>(colorIndex) +
                static_cast<unsigned int>(step)) % playerColorCount;
            background->SetColors(reinterpret_cast<const unsigned int*>(&g_playerColors[colorIndex]), nullptr, nullptr, nullptr, nullptr);
            background->Invalidate(nullptr, 1);
            const IniColor& color = g_playerColors[colorIndex];
            playerColor = ((color.red >> 3) << 10) | ((color.green >> 3) << 5) | (color.blue >> 3);
            ApplyAndNotifyPropertyChange("Players");
        }
    }
    RaisePropertyDialogOnActivation(*this, message);
    CUIDialog::HandleInputMessage(message, argument);
}

int PlayerPropertiesDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (!notification->source)
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    unsigned int controlId = notification->source->GetId();
    if (!controlId)
    {
        return UpdatingPropertyDialog::HandleEvent(event);
    }

    char label[64];
    if (controlId == NameControl && notification->notificationCode == TextChangedNotification)
    {
        CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(NameControl, g_cUITextWClassName));
        char text[256];
        char path[2048];
        nameControl->CopyText(text, 255);
        sprintf(path, "Players diplomacy/");
        g_gameLocalization->TranslateInPlace(path, 2048, "editor");
        sprintf(label, "Player %d", playerId);
        AppendString(path, label);
        SetPropertyBrowserEntryText(path, text);
        sprintf(path, "Players/");
        g_gameLocalization->TranslateInPlace(path, 2048, "editor");
        AppendString(path, label);
        SetPropertyBrowserEntryText(path, text);
        ApplyAndNotifyPropertyChange("Players");
    }

    if (notification->notificationCode == ButtonClickedNotification)
    {
        if (controlId == CaptureStartControl)
        {
            startX = (g_mapView->viewport.right + g_mapView->viewport.left) / 2;
            startY = (g_mapView->viewport.bottom + g_mapView->viewport.top) / 2;
            CUITextW* positionControl =
                static_cast<CUITextW*>(FindChildOfClass(StartPositionControl, g_cUITextWClassName));
            if (positionControl)
            {
                sprintf(label, "%d, %d", startX, startY);
                positionControl->SetText(label, 1);
            }
            ApplyAndNotifyPropertyChange("Players");
        }
        else if (controlId == CenterStartControl)
        {
            g_mapView->CenterOn(startX, startY, 0);
        }
    }

    if (notification->notificationCode == SelectionChangedNotification)
    {
        ApplyAndNotifyPropertyChange("Players");
        UpdateControlAvailability();
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

int PlayerPropertiesDialog::ApplyChanges()
{
    PlayerData* settings = static_cast<MapEditorGame*>(g_game)->GetPlayerSettings(playerId);
    PlayerState* player = playerId < PlayerCount ? &g_game->players[playerId] : nullptr;
    if (!settings || !player)
    {
        return reinterpret_cast<int>(g_variantSelectionError);
    }

    settings->color = playerColor;
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(NameControl, g_cUITextWClassName));
    char text[264];
    nameControl->CopyText(text, 255);
    settings->name = text;

    CUIComboBox* nationControl =
        static_cast<CUIComboBox*>(FindChildOfClass(NationControl, g_itemSelectionComboClassName));
    unsigned int selected = nationControl->GetSelectedIndex();
    switch (selected)
    {
    case 1:
    case 2:
    case 3:
        settings->race = selected;
        break;
    default:
        settings->race = 0;
        break;
    }

    CUIComboBox* controllerControl =
        static_cast<CUIComboBox*>(FindChildOfClass(ControllerControl, g_itemSelectionComboClassName));
    selected = controllerControl->GetSelectedIndex();
    switch (selected)
    {
    case 0:
    case 2:
    case 3:
    case 4:
        settings->control = selected;
        break;
    default:
        settings->control = 1;
        break;
    }

    CUIComboBox* profileControl =
        static_cast<CUIComboBox*>(FindChildOfClass(AIProfileControl, g_itemSelectionComboClassName));
    selected = profileControl->GetSelectedIndex();
    if (selected != static_cast<unsigned int>(-1))
    {
        settings->ai = g_aiProfileNamesBegin[profileControl->listControl->items[selected].dataString];
        settings->controlFlags = GetAIProfileDifficulty(profileControl->listControl->items[selected]);
    }
    else
    {
        settings->ai = kEmptyTextLiteral;
        settings->controlFlags = 0;
    }

    settings->configurationValue = startX;
    settings->configurationLimit = startY;
    settings->ApplyToPlayer(player);
    g_paletteShaderCache->Clear();
    RebuildVisibleDecor();
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    modified = 0;
    return 0;
}

void AddPlayersEditorMenu(CBrowser* browser)
{
    char displayName[1024];
    CUIAdvBrowseable* playersMenu = new CUIAdvBrowseable("Players", kEmptyTextLiteral, "players", 0);
    RegisterEditorObject(playersMenu);
    browser->InsertNode(playersMenu, static_cast<CUITreeBrowseable*>(browser->GetFirstNode()), 2);
    const int playerCount = g_game->savedGameActionsEnabled ? 16 : kPlayerCount;
    for (int playerIndex = playerCount - 1; playerIndex >= 0; --playerIndex)
    {
        const PlayerState& player = g_game->players[playerIndex];
        if (!player.name.empty())
        {
            CopyString(displayName, player.name.c_str());
        }
        else
        {
            TranslateFormat(g_gameLocalization, displayName, "Player %d1", playerIndex + 1);
        }
        PlayerPropertiesEntry* entry = new PlayerPropertiesEntry(displayName, playerIndex);
        browser->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(entry)), playersMenu, 2);
    }
}

void PlayerPropertiesEntry::CreatePropertyDialog()
{
    delete propertyDialog;
    propertyDialog = nullptr;
    // The browse token is a tree browser; the original reads the parent of its window part through a getter it shares with CDDObject.
    propertyDialog = new PlayerPropertiesDialog(
        reinterpret_cast<CDDObject&>(static_cast<CCommonTreeBox&>(*static_cast<CUITreeBrowser*>(GetBrowseToken())))
            .CDDObject::ReadFirstStoredDragWord(),
        reinterpret_cast<unsigned int>(this), playerIndex);
    CUIAdvBrowseable::CreatePropertyDialog();
}
