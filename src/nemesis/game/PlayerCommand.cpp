#include "game/PlayerCommand.h"

#include "game/AI.h"
#include "game/CommandSubmission.h"
#include "game/Exploration.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "network/TcpNetworkSession.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "ui/DiplomacyWindow.h"
#include "ui/GameConsole.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"

namespace
{
const int kPlayerCount = 16;
const unsigned int kShareExploration = 0x10;
const unsigned int kPlayerDroppedSoundPriority = 300;
const unsigned int kInterfaceSoundCategory = 8;
const unsigned int kFullSoundVolume = 100;
const int kNoPlayer = -1;
const int kQuitReplacementEnabled = 1;
const unsigned int kPlayerMaskBitCount = 32;
}

const char* CVXDiplomacyChange::GetClassName()
{
    return g_diplomacyChangeClassName;
}

void* CVXDiplomacyChange::CastTo(const char* className)
{
    if (className == g_diplomacyChangeClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXDiplomacyChange::Execute()
{
    if (player1 == -1)
        return;

    if (player2 == -1)
    {
        PlayerState* source = player1 < kPlayerCount ? &g_game->players[player1] : nullptr;
        source->allianceSetting = allied;
    }
    else
    {
        PlayerState* target = player2 < kPlayerCount ? &g_game->players[player2] : nullptr;
        PlayerState* source = player1 < kPlayerCount ? &g_game->players[player1] : nullptr;
        source->SetDiplomacy(target, relations);
        if (relations & kShareExploration)
            AddExplorationFromMatchingOwners(player2, 1u << (static_cast<unsigned int>(player1) & 31));
    }
    RefreshDiplomacyWindow();
}

void CVXDiplomacyChange::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeLong(&player1, "player1");
    stream->SerializeLong(&player2, "player2");
    stream->SerializeInt(&relations, "relations");
    stream->SerializeUnsignedInt(&allied, "allied");
}

const char* CVXPlayerWantsToQuit::GetClassName()
{
    return g_playerWantsToQuitClassName;
}

void* CVXPlayerWantsToQuit::CastTo(const char* className)
{
    if (className == g_playerWantsToQuitClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXPlayerWantsToQuit::Execute()
{
    if (player == kNoPlayer)
    {
        return;
    }

    if (HasEnabledGameSettingsFlag())
    {
        if (player_to_quit == kNoPlayer || player >= kPlayerCount)
        {
            return;
        }

        const PlayerState& quittingPlayer = g_game->players[player];
        if (quittingPlayer.status == kQuitReplacementEnabled && !quittingPlayer.ai)
        {
            ReplacePlayerAI(player_to_quit, nullptr, 0);
        }
        return;
    }

    if (player == g_game->currentPlayer - g_game->players)
    {
        g_game->InvokeKeyboardInputCallback();
        return;
    }

    TcpNetworkSession* session = g_multiplayerSynchronizer->networkSession;
    if (session)
    {
        const unsigned char playerBit =
            static_cast<unsigned char>(1u << (static_cast<unsigned int>(player) % kPlayerMaskBitCount));
        session->enabledPeerMask &= static_cast<unsigned char>(~playerBit);
    }
    g_multiplayerSynchronizer->HandleDroppedPlayers();
}

void CVXPlayerWantsToQuit::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeLong(&player, "player");
    stream->SerializeLong(&player_to_quit, "player_to_quit");
}

CVXPlayerWantsToQuit::~CVXPlayerWantsToQuit()
{
}

const char* CVXNetworkSplit::GetClassName()
{
    return g_networkSplitClassName;
}

void* CVXNetworkSplit::CastTo(const char* className)
{
    if (className == g_networkSplitClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXNetworkSplit::Execute()
{
    if (forget_mask == 0)
        return;

    if (!HasEnabledGameSettingsFlag())
    {
        if (g_multiplayerSynchronizer)
            g_multiplayerSynchronizer->HandleDroppedPlayers();
        return;
    }

    char message[2048];
    int droppedCount = 0;
    int playerIndex = 0;
    for (unsigned int bit = 1; bit <= static_cast<unsigned int>(forget_mask); bit <<= 1, ++playerIndex)
    {
        if (!(bit & forget_mask))
            continue;

        if (playerIndex < kPlayerCount)
        {
            PlayerState* droppedPlayer = &g_game->players[playerIndex];
            if (droppedPlayer)
            {
                const char* text = TranslateFormat(g_gameLocalization, message, "Player %s1 dropped\n",
                                                   droppedPlayer->name);
                PrintConsoleFormatted(g_game->console, text);
            }
        }
        ReplacePlayerAI(playerIndex, nullptr, 0);
        ++droppedCount;
    }

    if (droppedCount)
    {
        g_soundManager->PlaySound("Sounds/UI/PlayerDropped.wav", kPlayerDroppedSoundPriority,
                                  kInterfaceSoundCategory, -1, -1, 0, kFullSoundVolume);
    }
}

void CVXNetworkSplit::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeInt(&forget_mask, "forget_mask");
}

const char* CVXCmdPlayerSurrender::GetClassName()
{
    return kPlayerSurrenderCommandClassName;
}

void* CVXCmdPlayerSurrender::CastTo(const char* className)
{
    if (className == kPlayerSurrenderCommandClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdPlayerSurrender::Execute()
{
    int playerIndex = player->playerIndex;
    g_game->EndPlayerGame(&playerIndex, 1);
}

CVXCmdBase* CreatePlayerWantsToQuit()
{
    return new CVXPlayerWantsToQuit;
}
