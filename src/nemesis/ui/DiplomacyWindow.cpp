#include "ui/DiplomacyWindow.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerCommand.h"
#include "game/ScriptAI.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

namespace
{
enum
{
    diplomacyRowStride = 16,
    diplomacyRowLimit = 7,
    diplomacyRowHeight = 40,
    diplomacyOptionId = 0x100a,
    diplomacyConfirmId = 0x1000,
    diplomacyCancelId = 0x1001,
    controlNotification = 0x12345604,
    controlDisabledFlag = 0x200,
    controlVisibleFlag = 2,
    ceaseFireRelation = 1,
    sharedVisionRelation = 0x10,
    sharedSupportRelation = 4,
    sharedControlRelation = 0x20
};

void MoveDiplomacyFooter(CUIControl* control, short offset)
{
    control->bounds[1] += offset;
    control->bounds[3] += offset;
    for (unsigned int coordinate = 0; coordinate < 4; ++coordinate)
        control->layoutReferenceBounds[coordinate] = control->bounds[coordinate];
}

void ResizeDiplomacyBackground(CUIControl* control, short offset)
{
    control->bounds[3] += offset;
    for (unsigned int coordinate = 0; coordinate < 4; ++coordinate)
        control->layoutReferenceBounds[coordinate] = control->bounds[coordinate];
}
}

DiplomacyWindow::DiplomacyWindow() : InterfaceDialog(g_uiRootWindow)
{
    g_diplomacyWindow = this;
    InterfaceDialog::LoadFromFile("menuini/Diplomacy.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    PositionNamedControlsBesideDialogText(this, 0x1007f, 0x75ee, 0x75ef);
    InterfaceDialog::Initialize();

    playerCount = 0;
    for (int playerId = 0; playerId < 16; ++playerId)
    {
        if (g_game->currentPlayer->playerIndex == playerId ||
            !g_editableGameSettings->diplomacyParticipants[playerId].active)
            continue;

        playerIds[playerCount++] = playerId;
        if (playerCount >= diplomacyRowLimit)
            break;
    }
    if (playerCount < 1)
        return;

    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    for (int row = 1; row <= playerCount; ++row)
    {
        for (int column = 0; column < 4; ++column)
        {
            CWindow* button = static_cast<CWindow*>(
                FindChildOfClass(row * diplomacyRowStride + 6 + column, g_cUIButtonClassName));
            if (button)
                button->ModifyFlags(controlDisabledFlag, 0, 1);
        }
    }
    for (int row = playerCount + 1; row <= diplomacyRowLimit; ++row)
    {
        for (int column = 0; column < 11; ++column)
        {
            CWindow* control = static_cast<CWindow*>(
                FindChildOfClass(row * diplomacyRowStride + column, g_uiControlClassName));
            if (control)
                control->ModifyFlags(0, controlVisibleFlag, 1);
        }
    }

    short heightAdjustment = static_cast<short>((static_cast<short>(playerCount) - diplomacyRowLimit) *
        diplomacyRowHeight);
    for (int controlId = 0x1000; controlId <= 0x100b; ++controlId)
    {
        CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(controlId, g_uiControlClassName));
        if (control)
            MoveDiplomacyFooter(control, heightAdjustment);
    }
    bounds[3] += heightAdjustment;
    CUIControl* background = static_cast<CUIControl*>(FindChildOfClass(0x1100, g_uiControlClassName));
    if (background)
        ResizeDiplomacyBackground(background, heightAdjustment);
    background = static_cast<CUIControl*>(FindChildOfClass(0x1101, g_uiControlClassName));
    if (background)
        ResizeDiplomacyBackground(background, heightAdjustment);

    InitializePlayerRows();
    UpdateIncomingDiplomacyButtons();

    Rect16 dialogBounds;
    Rect16 parentBounds;
    CWindow::GetBounds(&dialogBounds);
    g_uiRootWindow->GetBounds(&parentBounds);
    short horizontalOffset = static_cast<short>((parentBounds.left + parentBounds.right) / 2) -
        static_cast<short>((dialogBounds.left + dialogBounds.right) / 2);
    short verticalOffset = static_cast<short>((parentBounds.top + parentBounds.bottom) / 2) -
        static_cast<short>((dialogBounds.top + dialogBounds.bottom) / 2);
    dialogBounds.left += horizontalOffset;
    dialogBounds.right += horizontalOffset;
    dialogBounds.top += verticalOffset;
    dialogBounds.bottom += verticalOffset;
    CUIDialog::SetBounds(&dialogBounds, 1, 1);
}

void DiplomacyWindow::UpdateIncomingDiplomacyButtons()
{
    int buttonId = 0x17;
    for (int row = 0; row < playerCount; ++row, buttonId += diplomacyRowStride)
    {
        int playerId = playerIds[row];
        PlayerState* player = playerId < 16 ? &g_game->players[playerId] : nullptr;
        CUIButton* first = static_cast<CUIButton*>(FindChildOfClass(buttonId - 1, g_cUIButtonClassName));
        CUIButton* second = static_cast<CUIButton*>(FindChildOfClass(buttonId, g_cUIButtonClassName));
        CUIButton* third = static_cast<CUIButton*>(FindChildOfClass(buttonId + 1, g_cUIButtonClassName));
        CUIButton* fourth = static_cast<CUIButton*>(FindChildOfClass(buttonId + 2, g_cUIButtonClassName));
        if (first)
            first->SetValue((~player->diplomacyFlags[g_game->currentPlayer->playerIndex]) & 1, 1);
        if (second)
            second->SetValue((~(player->diplomacyFlags[g_game->currentPlayer->playerIndex] >> 4)) & 1, 1);
        if (third)
            third->SetValue((~(player->diplomacyFlags[g_game->currentPlayer->playerIndex] >> 2)) & 1, 1);
        if (fourth)
            fourth->SetValue((~(player->diplomacyFlags[g_game->currentPlayer->playerIndex] >> 5)) & 1, 1);
    }
}

void DiplomacyWindow::InitializePlayerRows()
{
    int controlId = 0x12;
    for (int row = 0; row < playerCount; ++row, controlId += diplomacyRowStride)
    {
        int playerId = playerIds[row];
        PlayerState* player = playerId < 16 ? &g_game->players[playerId] : nullptr;
        CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(controlId - 1, g_cUITextWClassName));
        CUIButton* first = static_cast<CUIButton*>(FindChildOfClass(controlId, g_cUIButtonClassName));
        CUIButton* second = static_cast<CUIButton*>(FindChildOfClass(controlId + 1, g_cUIButtonClassName));
        CUIButton* third = static_cast<CUIButton*>(FindChildOfClass(controlId + 2, g_cUIButtonClassName));
        CUIButton* fourth = static_cast<CUIButton*>(FindChildOfClass(controlId + 3, g_cUIButtonClassName));
        if (first)
            first->SetValue((~g_game->currentPlayer->diplomacyFlags[player->playerIndex]) & 1, 1);
        if (second)
            second->SetValue((~(g_game->currentPlayer->diplomacyFlags[player->playerIndex] >> 4)) & 1, 1);
        if (third)
            third->SetValue((~(g_game->currentPlayer->diplomacyFlags[player->playerIndex] >> 2)) & 1, 1);
        if (fourth)
            fourth->SetValue((~(g_game->currentPlayer->diplomacyFlags[player->playerIndex] >> 5)) & 1, 1);
        text->SetText(reinterpret_cast<const unsigned char*>(player->name.c_str()), 1);
        CUIBkgnd* background = static_cast<CUIBkgnd*>(
            FindChildOfClass(controlId - 2, g_cUIBkgndClassName));
        if (background)
        {
            unsigned int red = (player->minimapColor & 31) * 255 / 31;
            unsigned int green = ((player->minimapColor >> 5) & 31) * 255 / 31;
            unsigned int blue = ((player->minimapColor >> 10) & 31) * 255 / 31;
            unsigned int color = red | (green << 8) | (blue << 16);
            background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);
        }
    }
    CUIButton* option = static_cast<CUIButton*>(FindChildOfClass(diplomacyOptionId, g_cUIButtonClassName));
    if (option)
        option->SetValue(g_game->currentPlayer->allianceSetting != 0, 1);
}

int DiplomacyWindow::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    unsigned int senderId = notification->source ? notification->source->GetId() : 0;
    if (notification->notificationCode != controlNotification ||
        (senderId != diplomacyConfirmId && senderId != diplomacyCancelId))
        return InterfaceDialog::HandleEvent(event);

    if (senderId == diplomacyConfirmId)
        ApplyDiplomacyChanges();
    Invalidate(nullptr, 1);
    delete this;
    return 0;
}

void DiplomacyWindow::ApplyDiplomacyChanges()
{
    int controlId = 0x13;
    for (int row = 0; row < playerCount; ++row, controlId += diplomacyRowStride)
    {
        int playerId = playerIds[row];
        PlayerState* player = playerId < 16 ? &g_game->players[playerId] : nullptr;
        unsigned int oldFlags = g_game->currentPlayer->diplomacyFlags[player->playerIndex];
        CUIButton* ceaseFire = static_cast<CUIButton*>(FindChildOfClass(controlId - 1, g_cUIButtonClassName));
        CUIButton* sharedVision = static_cast<CUIButton*>(FindChildOfClass(controlId, g_cUIButtonClassName));
        CUIButton* sharedSupport = static_cast<CUIButton*>(FindChildOfClass(controlId + 1, g_cUIButtonClassName));
        CUIButton* sharedControl = static_cast<CUIButton*>(FindChildOfClass(controlId + 2, g_cUIButtonClassName));
        unsigned int relations = 0;
        if (ceaseFire && ceaseFire->value == 0)
            relations = ceaseFireRelation;
        if (sharedVision && sharedVision->value == 0)
            relations |= sharedVisionRelation;
        if (sharedSupport && sharedSupport->value == 0)
            relations |= sharedSupportRelation;
        if (sharedControl && sharedControl->value == 0)
            relations |= sharedControlRelation;
        if (oldFlags == relations)
            continue;

        CVXDiplomacyChange* command = new CVXDiplomacyChange;
        command->Submit(g_game->currentPlayer);
        command->player1 = g_game->currentPlayer->playerIndex;
        command->player2 = playerIds[row];
        command->relations = relations;
        g_game->EnqueueLocalCommand(command);
    }
    CUIButton* option = static_cast<CUIButton*>(FindChildOfClass(diplomacyOptionId, g_cUIButtonClassName));
    if (!option)
        return;

    bool allied = option->value == 1;
    if (g_game->currentPlayer->allianceSetting == static_cast<unsigned int>(allied))
        return;

    CVXDiplomacyChange* command = new CVXDiplomacyChange;
    command->Submit(g_game->currentPlayer);
    command->player1 = g_game->currentPlayer->playerIndex;
    command->player2 = -1;
    command->allied = allied;
    g_game->EnqueueLocalCommand(command);
}

void OpenDiplomacyWindow()
{
    if (g_game->savedGameActionsEnabled != 0 || g_diplomacyWindow)
        return;

    g_diplomacyWindow = new DiplomacyWindow;
    if (g_diplomacyWindow->playerCount != 0)
        return;

    g_diplomacyWindow->Invalidate(nullptr, 1);
    if (g_diplomacyWindow)
    {
        delete g_diplomacyWindow;
        g_diplomacyWindow = nullptr;
    }
}

void RefreshDiplomacyWindow()
{
    if (g_diplomacyWindow)
        g_diplomacyWindow->UpdateIncomingDiplomacyButtons();
}
