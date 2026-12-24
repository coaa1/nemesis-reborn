#include "game/ScriptDiplomacy.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptStack.h"
#include "game/Exploration.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "world/Area.h"
#include "world/World.h"

namespace
{
enum DiplomacyFlag
{
    DiplomacyCeaseFire = 0x01u,
    DiplomacyShareSupport = 0x04u,
    DiplomacyShareView = 0x10u,
    DiplomacyShareControl = 0x20u
};

const int DiplomacyPlayerCount = 16;

bool IsValidDiplomacyPlayer(int playerNumber)
{
    return playerNumber >= 1 && playerNumber <= DiplomacyPlayerCount;
}
}

int Script_DiplCeaseFire(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplCeaseFire: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    unsigned int flags = firstPlayer.diplomacyFlags[secondPlayer.playerIndex];
    if (enabled)
        flags |= DiplomacyCeaseFire;
    else
        flags &= ~static_cast<unsigned int>(DiplomacyCeaseFire);
    firstPlayer.SetDiplomacy(&secondPlayer, flags);
    return 0;
}

int Script_DiplGetCeaseFire(ScriptStack& stack)
{
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplGetCeaseFire: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        stack.Push<bool>(false);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    const bool enabled = (firstPlayer.diplomacyFlags[secondPlayer.playerIndex] & DiplomacyCeaseFire) != 0;
    stack.Push<bool>(enabled);
    return 0;
}

int Script_DiplShareSupport(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplShareSupport: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    unsigned int flags = firstPlayer.diplomacyFlags[secondPlayer.playerIndex];
    if (enabled)
        flags |= DiplomacyShareSupport;
    else
        flags &= ~static_cast<unsigned int>(DiplomacyShareSupport);
    firstPlayer.SetDiplomacy(&secondPlayer, flags);
    return 0;
}

int Script_DiplGetShareSupport(ScriptStack& stack)
{
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplGetShareSupport: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        stack.Push<bool>(false);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    const bool enabled = (firstPlayer.diplomacyFlags[secondPlayer.playerIndex] & DiplomacyShareSupport) != 0;
    stack.Push<bool>(enabled);
    return 0;
}

int Script_DiplShareView(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplShareView: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    unsigned int flags = firstPlayer.diplomacyFlags[secondPlayer.playerIndex];
    if (enabled)
        flags |= DiplomacyShareView;
    else
        flags &= ~static_cast<unsigned int>(DiplomacyShareView);
    firstPlayer.SetDiplomacy(&secondPlayer, flags);

    if (enabled)
    {
        ExplorationSourceVisitor exploration;
        exploration.objectMask = (1u << (firstPlayerNumber - 1)) | (1u << (secondPlayerNumber - 1));
        exploration.playerMask = 1u << (secondPlayerNumber - 1);
        RectangleArea area(&g_world->bounds);
        g_world->AddObjectExplorationInArea(&area, &exploration);
    }
    return 0;
}

int Script_DiplGetShareView(ScriptStack& stack)
{
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplGetShareView: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        stack.Push<bool>(false);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    const bool enabled = (firstPlayer.diplomacyFlags[secondPlayer.playerIndex] & DiplomacyShareView) != 0;
    stack.Push<bool>(enabled);
    return 0;
}

int Script_DiplShareControl(ScriptStack& stack)
{
    const bool enabled = stack.Pop<unsigned char>() != 0;
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplShareControl: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    unsigned int flags = firstPlayer.diplomacyFlags[secondPlayer.playerIndex];
    if (enabled)
        flags |= DiplomacyShareControl;
    else
        flags &= ~static_cast<unsigned int>(DiplomacyShareControl);
    firstPlayer.SetDiplomacy(&secondPlayer, flags);
    return 0;
}

int Script_DiplGetShareControl(ScriptStack& stack)
{
    const int secondPlayerNumber = stack.Pop<int>();
    const int firstPlayerNumber = stack.Pop<int>();

    if (!IsValidDiplomacyPlayer(firstPlayerNumber) || !IsValidDiplomacyPlayer(secondPlayerNumber))
    {
        ReportScriptError("Function DiplGetShareControl: Player number should be between 1 and 16");
        PrintConsoleFormatted(g_game->console, "(called for players %d and %d)",
                              firstPlayerNumber, secondPlayerNumber);
        stack.Push<bool>(false);
        return 0;
    }

    PlayerState& firstPlayer = g_game->players[firstPlayerNumber - 1];
    PlayerState& secondPlayer = g_game->players[secondPlayerNumber - 1];
    const bool enabled = (firstPlayer.diplomacyFlags[secondPlayer.playerIndex] & DiplomacyShareControl) != 0;
    stack.Push<bool>(enabled);
    return 0;
}
