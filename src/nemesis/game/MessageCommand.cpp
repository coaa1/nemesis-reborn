#include "game/MessageCommand.h"

#include "base/Geometry.h"
#include "game/CommandPump.h"
#include "game/CommandSubmission.h"
#include "game/GameSoundManager.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptObjectLists.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotificationManager.h"
#include "ui/SelectionController.h"

#include "stl/string.h"

namespace
{
constexpr int kNoMapCoordinate = -1;
constexpr unsigned int kPlayerIndexMask = 31;
constexpr unsigned int kChatSoundPriority = 300;
constexpr unsigned int kChatSoundCategory = 6;
constexpr unsigned int kChatSoundVolume = 100;
}

const char* CVXCmdMessage::GetClassName()
{
    return g_cvxCmdMessageClassName;
}

void* CVXCmdMessage::CastTo(const char* className)
{
    if (className == g_cvxCmdMessageClassName)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXCmdMessage::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeString(&text, "message");
}

const char* CVXChatMessage::GetClassName()
{
    return g_cvxChatMessageClassName;
}

void* CVXChatMessage::CastTo(const char* className)
{
    if (className == g_cvxChatMessageClassName || className == g_cvxCmdImmediateClassName)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXChatMessage::Execute()
{
    if (g_editorMode != 0)
    {
        return;
    }

    CVXBasicGame* game = g_game;
    PlayerState* localPlayer = game->currentPlayer;
    if ((playersmask & (1u << (localPlayer->playerIndex & kPlayerIndexMask))) == 0)
    {
        return;
    }

    if (mapX != kNoMapCoordinate && mapY != kNoMapCoordinate &&
        static_cast<const void*>(player) != localPlayer)
    {
        const unsigned int senderId = player->playerIndex;
        Point32 unprojectedPosition;
        const Point32* position = UnprojectTerrainPoint(&unprojectedPosition, mapX, mapY);
        ShowNotification(stl::string("location message"), stl::string(kEmptyTextLiteral),
                         position->x, position->y, senderId);
        game = g_game;
    }

    if (text.empty())
    {
        return;
    }

    if (game->savedGameActionsEnabled != 0)
    {
        PrintConsoleFormatted(game->console, "%s: %s", g_currentProfile->name.c_str(), text.c_str());
        return;
    }

    PrintConsoleFormatted(game->console, "%s: %s", player->name.c_str(), text.c_str());
    if (static_cast<const void*>(player) != g_game->currentPlayer)
    {
        g_soundManager->PlaySound("Sounds/UI/ChatMessage.wav", kChatSoundPriority, kChatSoundCategory,
                                  kNoMapCoordinate, kNoMapCoordinate, 0, kChatSoundVolume);
    }
}

void CVXChatMessage::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeString(&text, "message");
    stream->SerializeIntPair(&mapX, "location");
    stream->SerializeUShort(&playersmask, "playersmask");
}
