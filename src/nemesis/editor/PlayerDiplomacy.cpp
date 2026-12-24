#include "editor/PlayerDiplomacy.h"

#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Palette.h"
#include "graphics/PaletteShaderCache.h"
#include "graphics/TextImage.h"
#include "resource/Browseable.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/DragDrop.h"
#include "ui/Frame.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "world/TerrainView.h"

namespace
{
enum
{
    DiplomacyPlayerCount = 16,
    DiplomacyControlBase = 0x100,
    DiplomacyControlsPerPlayer = 16,
    PlayerColorCount = 12,
    DisabledControlFlag = 0x200,
    FirstRelationFlag = 1,
    SecondRelationFlag = 0x10,
    ThirdRelationFlag = 4,
    FourthRelationFlag = 0x20
};

PlayerState* FindDiplomacyPlayer(int playerIndex)
{
    return playerIndex < DiplomacyPlayerCount ? &g_game->players[playerIndex] : nullptr;
}

unsigned int PackDiplomacyColor(const IniColor& color)
{
    return ((color.red >> 3) * 32 + (color.green >> 3)) * 32 + (color.blue >> 3);
}

void RefreshDiplomacyPlayerName(PlayerDiplomacyDialog& dialog, int controlId, int playerIndex)
{
    CUIImgButton* button = static_cast<CUIImgButton*>(dialog.FindChildOfClass(controlId, "CUIImgButton"));
    if (!button || !button->contentImage)
    {
        return;
    }
    CTextImage* text = static_cast<CTextImage*>(button->contentImage->CastTo("CTextImage"));
    if (!text || controlId - 1 >= 0x200)
    {
        return;
    }
    PlayerState* player = FindDiplomacyPlayer(playerIndex);
    if (player)
    {
        text->UpdateText(player->name, nullptr, 0, nullptr, nullptr);
    }
}

enum
{
    PlayerCount = 16,
    StandardPlayerCount = 8,
    PlayerRowStart = 0x100,
    PlayerRowStride = 0x10,
    PlayerRowEnd = 0x200,
    RelationControlCount = 7,
    WindowVisible = 2,
    ControlDisabled = 0x200,
    ButtonActivated = 0x12345604,
    RelationPrimary = 1,
    RelationThird = 4,
    RelationSecond = 0x10,
    RelationFourth = 0x20,
    PrimaryDependents = RelationPrimary | RelationThird | RelationSecond | RelationFourth
};

unsigned int PackPlayerColor(const IniColor& color)
{
    return (color.blue >> 3) + ((color.green >> 3) + (color.red >> 3) * 32) * 32;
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

struct PropertyDialogBrowser : public CBrowser, public CDDObject
{
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

constexpr unsigned int AdvancePlayerColorMessage = 0x8111;
constexpr unsigned int AdvancePlayerColorAlternateMessage = 0x8113;
constexpr unsigned int PreviousPlayerColorMessage = 0x8121;
constexpr unsigned int PreviousPlayerColorAlternateMessage = 0x8123;
constexpr int FirstPlayerColorControlId = 0x100;
constexpr int PlayerColorControlIdStride = 0x10;
constexpr int PlayerPanelCount = 16;
constexpr int AvailablePlayerColorCount = 12;
}

void PlayerDiplomacyDialog::RefreshRelationsForPlayer(int playerIndex)
{
    selectedPlayer = playerIndex;
    for (int row = 0; row < DiplomacyPlayerCount; ++row)
    {
        PlayerState* player = FindDiplomacyPlayer(row);
        if (!player)
        {
            continue;
        }
        const int rowId = DiplomacyControlBase + row * DiplomacyControlsPerPlayer;
        CUIBkgnd* background = static_cast<CUIBkgnd*>(FindChildOfClass(rowId, "CUIBkgnd"));
        if (background)
        {
            const unsigned int blue = (player->minimapColor & 31) * 255 / 31;
            const unsigned int green = ((player->minimapColor >> 5) & 31) * 255 / 31;
            const unsigned int red = ((player->minimapColor >> 10) & 31) * 255 / 31;
            const unsigned int color = blue | (green << 8) | (red << 16);
            background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);
        }
        if (row == playerIndex)
        {
            int colorIndex = 0;
            while (colorIndex < PlayerColorCount && PackDiplomacyColor(g_playerColors[colorIndex]) != player->minimapColor)
            {
                ++colorIndex;
            }
            selectedColor = colorIndex % PlayerColorCount;
            for (int column = 1; column < 8; ++column)
            {
                const int controlId = rowId + column;
                CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(controlId, "CUIButton"));
                if (column != 7)
                {
                    ModifyChildFlags(controlId, DisabledControlFlag, 0, 1);
                    button->SetValue(0, 1);
                    if (column == 1)
                    {
                        RefreshDiplomacyPlayerName(*this, rowId + 1, row);
                    }
                }
                PlayerState* selected = FindDiplomacyPlayer(playerIndex);
                button->SetValue(selected->allianceSetting != 0, 1);
            }
            continue;
        }
        PlayerState* selected = FindDiplomacyPlayer(playerIndex);
        player = FindDiplomacyPlayer(row);
        for (int column = 1; column < 8; ++column)
        {
            const int controlId = rowId + column;
            ModifyChildFlags(controlId, 0, DisabledControlFlag, 1);
            CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(controlId, "CUIButton"));
            switch (column)
            {
            case 1:
                RefreshDiplomacyPlayerName(*this, controlId, row);
                break;
            case 2:
                button->SetValue((selected->diplomacyFlags[player->playerIndex] & FirstRelationFlag) != 0, 1);
                break;
            case 3:
                button->SetValue((selected->diplomacyFlags[player->playerIndex] & SecondRelationFlag) != 0, 1);
                break;
            case 4:
                button->SetValue((selected->diplomacyFlags[player->playerIndex] & ThirdRelationFlag) != 0, 1);
                break;
            case 5:
                button->SetValue((selected->diplomacyFlags[player->playerIndex] & FourthRelationFlag) != 0, 1);
                break;
            case 6:
                button = static_cast<CUIButton*>(FindChildOfClass(
                    DiplomacyControlBase + player->playerIndex * DiplomacyControlsPerPlayer + 6, "CUIButton"));
                button->SetValue(selected->diplomacyFlags[player->playerIndex] ==
                    player->diplomacyFlags[selected->playerIndex], 1);
                break;
            case 7:
                button->SetValue(player->allianceSetting != 0, 1);
                break;
            }
        }
    }
    PlayerDiplomacyBrowseable* owner = static_cast<PlayerDiplomacyBrowseable*>(browseable);
    CBrowseable* entry = owner->parent->GetFirstChildBrowseable();
    for (int index = 0; index < selectedPlayer; ++index)
    {
        entry = entry->GetNextSiblingBrowseable();
    }
    if (!entry)
    {
        return;
    }
    CUIAdvBrowseable* selectedEntry = static_cast<CUIAdvBrowseable*>(entry->CastTo("CUIAdvBrowseable"));
    if (!selectedEntry || selectedEntry == owner)
    {
        return;
    }
    selectedEntry->propertyDialog = owner->propertyDialog;
    owner->propertyDialog = nullptr;
    browseable = selectedEntry;
    owner->GetBrowseToken()->SelectNodeSilently(&selectedEntry->treeLinks);
}

int PlayerDiplomacyDialog::Initialize()
{
    const int initializationResult = UpdatingPropertyDialog::Initialize();
    if (!g_game->savedGameActionsEnabled)
    {
        for (int row = PlayerRowStart + StandardPlayerCount * PlayerRowStride; row < PlayerRowEnd; row += PlayerRowStride)
        {
            for (int column = 0; column < 8; ++column)
            {
                FindChildById(row + column)->ModifyFlags(0, WindowVisible, 1);
            }
        }
    }
    return initializationResult;
}

int PlayerDiplomacyDialog::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.source)
    {
        const unsigned int controlId = notification.source->GetId();
        if (controlId && notification.notificationCode == ButtonActivated)
        {
            const int targetIndex = (controlId >> 4) & 15;
            if (targetIndex != selectedPlayer)
            {
                const unsigned int action = controlId & 15;
                FindChildOfClass(controlId, g_cUIButtonClassName);
                PlayerState* current = selectedPlayer < PlayerCount ? &g_game->players[selectedPlayer] : nullptr;
                PlayerState* target = targetIndex < PlayerCount ? &g_game->players[targetIndex] : nullptr;
                if (!current || !target)
                {
                    return 0;
                }
                const int row = targetIndex * PlayerRowStride + PlayerRowStart;
                CUIButton* primary = static_cast<CUIButton*>(FindChildOfClass(row + 2, g_cUIButtonClassName));
                CUIButton* second = static_cast<CUIButton*>(FindChildOfClass(row + 3, g_cUIButtonClassName));
                CUIButton* third = static_cast<CUIButton*>(FindChildOfClass(row + 4, g_cUIButtonClassName));
                CUIButton* fourth = static_cast<CUIButton*>(FindChildOfClass(row + 5, g_cUIButtonClassName));
                CUIButton* reciprocal = static_cast<CUIButton*>(FindChildOfClass(row + 6, g_cUIButtonClassName));
                unsigned int relations = current->diplomacyFlags[target->playerIndex];
                if (action == 1)
                {
                    RefreshRelationsForPlayer(targetIndex);
                }
                else if (action >= 2)
                {
                    switch (action)
                    {
                    case 2:
                        if (!(relations & RelationPrimary))
                        {
                            relations |= RelationPrimary;
                        }
                        else
                        {
                            relations &= ~PrimaryDependents;
                            second->SetValue(0, 1);
                            third->SetValue(0, 1);
                            fourth->SetValue(0, 1);
                        }
                        break;
                    case 3:
                        if (!(relations & RelationSecond))
                        {
                            relations |= RelationPrimary | RelationSecond;
                            primary->SetValue(1, 1);
                        }
                        else
                        {
                            relations &= ~RelationSecond;
                        }
                        break;
                    case 4:
                        if (!(relations & RelationThird))
                        {
                            relations |= RelationPrimary | RelationThird;
                            primary->SetValue(1, 1);
                        }
                        else
                        {
                            relations &= ~RelationThird;
                        }
                        break;
                    case 5:
                        if (!(relations & RelationFourth))
                        {
                            relations |= RelationPrimary | RelationFourth;
                            primary->SetValue(1, 1);
                        }
                        else
                        {
                            relations &= ~RelationFourth;
                        }
                        break;
                    }
                    if (action <= 6)
                    {
                        reciprocal->SetValue(action == 6 || relations == target->diplomacyFlags[current->playerIndex], 1);
                    }
                    ApplyAndNotifyPropertyChange("Players");
                }
            }
        }
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void PlayerDiplomacyDialog::Refresh()
{
    RefreshRelationsForPlayer(selectedPlayer);
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int PlayerDiplomacyDialog::ApplyChanges()
{
    PlayerState* selected = selectedPlayer < PlayerCount ? &g_game->players[selectedPlayer] : nullptr;
    for (int index = 0; index < PlayerCount; ++index)
    {
        if (index == selectedPlayer)
        {
            continue;
        }
        PlayerState* other = &g_game->players[index];
        selected->minimapColor = PackPlayerColor(g_playerColors[selectedColor]);
        BuildRgb555SaturationValuePalette(selected->minimapColor, selected->colorPalette);

        const int control = PlayerRowStart + index * PlayerRowStride + 2;
        CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(control + 4, g_cUIButtonClassName));
        const bool reciprocal = button->value != 0;
        button = static_cast<CUIButton*>(FindChildOfClass(control, g_cUIButtonClassName));
        unsigned int relations = selected->diplomacyFlags[other->playerIndex];
        relations = button->value ? relations | RelationPrimary : relations & ~PrimaryDependents;
        selected->SetDiplomacy(other, relations);

        button = static_cast<CUIButton*>(FindChildOfClass(control + 1, g_cUIButtonClassName));
        relations = selected->diplomacyFlags[other->playerIndex];
        relations = button->value ? relations | RelationPrimary | RelationSecond : relations & ~RelationSecond;
        selected->SetDiplomacy(other, relations);

        button = static_cast<CUIButton*>(FindChildOfClass(control + 2, g_cUIButtonClassName));
        relations = selected->diplomacyFlags[other->playerIndex];
        relations = button->value ? relations | RelationPrimary | RelationThird : relations & ~RelationThird;
        selected->SetDiplomacy(other, relations);

        button = static_cast<CUIButton*>(FindChildOfClass(control + 3, g_cUIButtonClassName));
        relations = selected->diplomacyFlags[other->playerIndex];
        relations = button->value ? relations | RelationPrimary | RelationFourth : relations & ~RelationFourth;
        selected->SetDiplomacy(other, relations);

        button = static_cast<CUIButton*>(FindChildOfClass(control + 5, g_cUIButtonClassName));
        other->allianceSetting = button->value != 0;
        if (reciprocal)
        {
            other->SetDiplomacy(selected, selected->diplomacyFlags[other->playerIndex]);
        }
    }
    for (int index = 0; index < PlayerCount; ++index)
    {
        g_game->playerConfigurations[index].ReadFromPlayer(&g_game->players[index]);
    }
    g_paletteShaderCache->Clear();
    RebuildVisibleDecor();
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    modified = 0;
    return 0;
}

void PopulatePlayerDiplomacyBrowser(CBrowser* container)
{
    char playerName[256];
    CUIAdvBrowseable* category = new CUIAdvBrowseable("Players diplomacy", kEmptyTextLiteral, "playersdiplomacy", 0);
    RegisterEditorObject(category);
    container->InsertNode(category, static_cast<CUITreeBrowseable*>(container->GetFirstNode()), 2);
    const int playerCount = g_game->savedGameActionsEnabled ? 16 : kPlayerCount;
    for (int playerIndex = playerCount - 1; playerIndex >= 0; --playerIndex)
    {
        const PlayerState& player = g_game->players[playerIndex];
        if (!player.name.empty())
        {
            CopyString(playerName, player.name.c_str());
        }
        else
        {
            TranslateFormat(g_gameLocalization, playerName, "Player %d1", playerIndex + 1);
        }
        PlayerDiplomacyBrowseable* entry = new PlayerDiplomacyBrowseable(playerName, playerIndex, category);
        container->InsertNode(static_cast<CUITreeBrowseable*>(RegisterEditorObject(entry)), category, 2);
    }
}

void PlayerDiplomacyBrowseable::CreatePropertyDialog()
{
    propertyDialog = new PlayerDiplomacyDialog(
        static_cast<PropertyDialogBrowser*>(GetBrowseToken())->CDDObject::ReadFirstStoredDragWord(),
        this, playerIndex);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void PlayerDiplomacyDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const bool advanceColor = message == AdvancePlayerColorMessage || message == AdvancePlayerColorAlternateMessage;
    const bool previousColor = message == PreviousPlayerColorMessage || message == PreviousPlayerColorAlternateMessage;
    if (!advanceColor && !previousColor)
    {
        return;
    }

    for (int playerIndex = 0; playerIndex < PlayerPanelCount; ++playerIndex)
    {
        const int controlId = FirstPlayerColorControlId + playerIndex * PlayerColorControlIdStride;
        auto* background = static_cast<CUIBkgnd*>(FindChildOfClass(controlId, g_cUIBkgndClassName));
        if (!background || !background->HitTest(reinterpret_cast<const void*>(argument)))
        {
            continue;
        }

        if (selectedPlayer != playerIndex)
        {
            RefreshRelationsForPlayer(playerIndex);
        }

        const unsigned int colorStep = advanceColor ? 1u : AvailablePlayerColorCount - 1u;
        selectedColor = static_cast<int>(static_cast<unsigned int>(selectedColor) + colorStep)
            % AvailablePlayerColorCount;
        background->SetColors(reinterpret_cast<const unsigned int*>(&g_playerColors[selectedColor]),
            nullptr, nullptr, nullptr, nullptr);
        background->Invalidate(nullptr, 1);
        ApplyAndNotifyPropertyChange("Players");
        return;
    }
}
