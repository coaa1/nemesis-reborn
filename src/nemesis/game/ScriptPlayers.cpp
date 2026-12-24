#include "game/ScriptPlayers.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Party.h"
#include "game/PlayerScripts.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptDiplomacy.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "ui/BasicGame.h"
#include "world/World.h"

namespace
{
const int kPlayerCount = 16;
const int kScriptsPerPlayer = 8;

enum DiplomacyFlag
{
    DiplomacyAllied = 0x01,
    DiplomacyShareSupport = 0x04,
    DiplomacyShareView = 0x10,
    DiplomacyShareControl = 0x20,
    DiplomacySelf = DiplomacyAllied | DiplomacyShareSupport | DiplomacyShareView | DiplomacyShareControl
};

enum PlayerScriptValueType
{
    PlayerScriptVoid = 0,
    PlayerScriptInteger = 1,
    PlayerScriptBoolean = 7,
    PlayerScriptString = 11
};

void UpdateMutualDiplomacy(ScriptStack& stack, unsigned int addedFlags, unsigned int removedFlags)
{
    unsigned int secondIndex = stack.Pop<unsigned int>() - 1u;
    unsigned int firstIndex = stack.Pop<unsigned int>() - 1u;
    if (secondIndex == firstIndex || secondIndex >= kPlayerCount || firstIndex >= kPlayerCount)
    {
        return;
    }

    PlayerState* second = &g_game->players[secondIndex];
    PlayerState* first = &g_game->players[firstIndex];
    second->SetDiplomacy(first, (second->diplomacyFlags[first->playerIndex] | addedFlags) & ~removedFlags);
    first->SetDiplomacy(second, (first->diplomacyFlags[second->playerIndex] | addedFlags) & ~removedFlags);
}

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

const unsigned short kScriptStringValueType = 11;
const unsigned int kUnsignedPlayerCount = 16;

enum
{
    ScriptPlayerCount = 16,
    EnemyRelationMask = 4,
    ExcludedEnemySettlementPlayerIndex = 14
};

enum class SettlementKind
{
    Stronghold,
    Village,
    Outpost
};

enum class SettlementOwnership
{
    Player,
    Ally,
    Enemy,
    Anyone
};

int PopScriptPlayerIndex(ScriptStack& stack)
{
    return static_cast<int>(static_cast<unsigned int>(stack.Pop<int>()) - 1u);
}

bool HasScriptPlayer(int playerIndex)
{
    return playerIndex < ScriptPlayerCount && &g_game->players[playerIndex] != nullptr;
}

int SumRelatedMilitary(int playerIndex, bool enemies, bool evaluation)
{
    if (!HasScriptPlayer(playerIndex))
        return 0;

    unsigned int total = 0;
    for (int otherPlayerIndex = 0; otherPlayerIndex < ScriptPlayerCount; ++otherPlayerIndex)
    {
        if (&g_game->players[otherPlayerIndex] == nullptr)
            continue;
        if ((GetPlayerRelationMask(playerIndex, otherPlayerIndex) == EnemyRelationMask) != enemies)
            continue;

        CVXArmy* army = g_game->players[otherPlayerIndex].army;
        total += evaluation ? static_cast<unsigned int>(army->GetMilitaryEvaluation())
                            : static_cast<unsigned int>(army->militaryUnitCount);
    }
    return static_cast<int>(total);
}

bool MatchesSettlementKind(CVXSettlement* settlement, SettlementKind kind)
{
    switch (kind)
    {
    case SettlementKind::Stronghold:
        return IsSettlementStronghold(settlement) != 0;
    case SettlementKind::Village:
        return IsSettlementVillage(settlement) != 0;
    case SettlementKind::Outpost:
        return IsSettlementOutpost(settlement) != 0;
    }
    return false;
}

int CountPlayerSettlements(int playerIndex, SettlementKind kind, SettlementOwnership ownership)
{
    if (ownership != SettlementOwnership::Anyone && !HasScriptPlayer(playerIndex))
        return 0;

    unsigned int count = 0;
    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;

        if (ownership == SettlementOwnership::Player && settlement->player->playerIndex != playerIndex)
            continue;

        bool matchesOwner = true;
        if (ownership == SettlementOwnership::Ally || ownership == SettlementOwnership::Enemy)
        {
            bool enemy = GetPlayerRelationMask(playerIndex, settlement->player->playerIndex) == EnemyRelationMask;
            matchesOwner = enemy == (ownership == SettlementOwnership::Enemy);
        }

        if (matchesOwner && MatchesSettlementKind(settlement, kind) &&
            (ownership != SettlementOwnership::Enemy ||
             settlement->player->playerIndex != ExcludedEnemySettlementPlayerIndex))
        {
            ++count;
        }
        world = g_world;
    }
    return static_cast<int>(count);
}

const int PlayerCount = 16;
const unsigned int CountedEnemyRelationMask = 4;
const unsigned int ExcludedOutpostOwner = 14;
}

int Script_ClearDiplomacy(ScriptStack& stack)
{
    for (int source = 0; source < kPlayerCount; ++source)
    {
        for (int target = 0; target < kPlayerCount; ++target)
        {
            CVXBasicGame* game = g_game;
            game->players[source].SetDiplomacy(&game->players[target], source == target ? DiplomacySelf : 0u);
        }
    }
    return 0;
}

int Script_DiplAreAllied(ScriptStack& stack)
{
    int firstPlayer = stack.Pop<int>();
    int secondPlayer = stack.Pop<int>();
    if (firstPlayer < 1 || firstPlayer > kPlayerCount || secondPlayer < 1 || secondPlayer > kPlayerCount)
    {
        ReportScriptError("Function \"DiplAreAllied\": Player number should be between 1 and 16");
        stack.Push<bool>(false);
        return 0;
    }
    if (firstPlayer == secondPlayer)
    {
        stack.Push<bool>(true);
        return 0;
    }

    const PlayerState& first = g_game->players[firstPlayer - 1];
    const PlayerState& second = g_game->players[secondPlayer - 1];
    bool allied = first.allianceSetting != 0 && second.allianceSetting != 0 &&
                  (first.diplomacyFlags[second.playerIndex] & DiplomacyAllied) != 0 &&
                  (second.diplomacyFlags[first.playerIndex] & DiplomacyAllied) != 0;
    stack.Push<bool>(allied);
    return 0;
}

int RegisterDiplomacyScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplCeaseFire), "DiplCeaseFire", PlayerScriptVoid, 3,
                           PlayerScriptInteger, PlayerScriptInteger, PlayerScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplShareView), "DiplShareView", PlayerScriptVoid, 3,
                           PlayerScriptInteger, PlayerScriptInteger, PlayerScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplShareControl), "DiplShareControl", PlayerScriptVoid, 3,
                           PlayerScriptInteger, PlayerScriptInteger, PlayerScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplShareSupport), "DiplShareSupport", PlayerScriptVoid, 3,
                           PlayerScriptInteger, PlayerScriptInteger, PlayerScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplGetCeaseFire), "DiplGetCeaseFire", PlayerScriptBoolean, 2,
                           PlayerScriptInteger, PlayerScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplGetShareView), "DiplGetShareView", PlayerScriptBoolean, 2,
                           PlayerScriptInteger, PlayerScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplGetShareControl), "DiplGetShareControl", PlayerScriptBoolean, 2,
                           PlayerScriptInteger, PlayerScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DiplGetShareSupport), "DiplGetShareSupport", PlayerScriptBoolean, 2,
                           PlayerScriptInteger, PlayerScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ClearDiplomacy), "ClearDiplomacy", PlayerScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_RecreateExploration), "RecreateExploration", PlayerScriptVoid, 0);
    return 0;
}

int Script_StartPlayerScript(ScriptStack& stack)
{
    ScriptString* scriptName = stack.PopString();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    g_playerScripts->StartPlayerScript(playerIndex, scriptName->text);
    ReleaseScriptString(scriptName);
    return 0;
}

int Script_StopPlayerScript(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    const int player = stack.Pop<int>();
    const int firstIndex = (player - 1) * kScriptsPerPlayer;

    for (int slot = 0; slot < kScriptsPerPlayer; ++slot)
    {
        const int scriptIndex = firstIndex + slot;
        if (g_playerScripts->GetPlayerScriptName(scriptIndex) == name->text
            && g_playerScripts->TestScriptThreadZeroStatus(scriptIndex))
        {
            g_playerScripts->StopScript(scriptIndex, 1, 0);
        }
    }

    ReleaseScriptString(name);
    return 0;
}

int Script_GetPlayerScriptsCount(ScriptStack& stack)
{
    stack.Pop<int>();
    stack.Push<int>(kScriptsPerPlayer);
    return 0;
}

int Script_GetPlayerScript(ScriptStack& stack)
{
    int slot = stack.Pop<int>();
    unsigned int playerIndex = stack.Pop<unsigned int>() - 1;
    const char* text = kEmptyTextLiteral;

    if (playerIndex < kUnsignedPlayerCount && slot >= 0 && slot < kScriptsPerPlayer)
    {
        text = g_playerScripts->GetPlayerScriptName(playerIndex * kScriptsPerPlayer + slot).c_str();
    }

    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(kScriptStringValueType);
    return 0;
}

int RegisterPlayerScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_StartPlayerScript), "StartPlayerScript", PlayerScriptVoid, 2,
                           PlayerScriptInteger, PlayerScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_StopPlayerScript), "StopPlayerScript", PlayerScriptVoid, 2,
                           PlayerScriptInteger, PlayerScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetPlayerScriptsCount), "GetPlayerScriptsCount", PlayerScriptInteger, 1,
                           PlayerScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetPlayerScript), "GetPlayerScript", PlayerScriptString, 2,
                           PlayerScriptInteger, PlayerScriptInteger);
    return 0;
}

int Script_PlayersAlly(ScriptStack& stack)
{
    UpdateMutualDiplomacy(stack, DiplomacyAllied, 0);
    return 0;
}

int Script_PlayersShareControl(ScriptStack& stack)
{
    UpdateMutualDiplomacy(stack, DiplomacyShareControl, 0);
    return 0;
}

int Script_PlayersShareView(ScriptStack& stack)
{
    UpdateMutualDiplomacy(stack, DiplomacyShareView, 0);
    return 0;
}

int Script_PlayersShareSupport(ScriptStack& stack)
{
    UpdateMutualDiplomacy(stack, DiplomacyShareSupport, 0);
    return 0;
}

int Script_PlayersMakeEnemies(ScriptStack& stack)
{
    UpdateMutualDiplomacy(stack, 0, DiplomacyAllied);
    return 0;
}

int Script_MilUnits(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    if (playerIndex >= kPlayerCount)
    {
        stack.Push<int>(0);
        return 0;
    }

    PlayerState* player = &g_game->players[playerIndex];
    stack.Push<int>(player ? player->army->militaryUnitCount : 0);
    return 0;
}

int Script_MilEval(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    int evaluation = HasScriptPlayer(playerIndex) ? g_game->players[playerIndex].army->GetMilitaryEvaluation() : 0;
    stack.Push<int>(evaluation);
    return 0;
}

int Script_AllyMilUnits(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(SumRelatedMilitary(playerIndex, false, false));
    return 0;
}

int Script_AllyMilEval(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(SumRelatedMilitary(playerIndex, false, true));
    return 0;
}

int Script_EnemyMilUnits(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(SumRelatedMilitary(playerIndex, true, false));
    return 0;
}

int Script_EnemyMilEval(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(SumRelatedMilitary(playerIndex, true, true));
    return 0;
}

int Script_EnemyPlayersEval(ScriptStack& stack)
{
    int* averageOutput = stack.PopObject<int>();
    int* maximumOutput = stack.PopObject<int>();
    int* minimumOutput = stack.PopObject<int>();
    int playerIndex = PopScriptPlayerIndex(stack);
    *minimumOutput = 0;
    *maximumOutput = 0;
    *averageOutput = 0;

    unsigned int total = 0;
    if (HasScriptPlayer(playerIndex))
    {
        int minimum = -1;
        int maximum = -1;
        int count = 0;
        for (int otherPlayerIndex = 0; otherPlayerIndex < ScriptPlayerCount; ++otherPlayerIndex)
        {
            if (&g_game->players[otherPlayerIndex] == nullptr ||
                GetPlayerRelationMask(playerIndex, otherPlayerIndex) != EnemyRelationMask)
            {
                continue;
            }

            int evaluation = g_game->players[otherPlayerIndex].army->GetMilitaryEvaluation();
            if (minimum < 0 || evaluation < minimum)
                minimum = evaluation;
            if (maximum < 0 || evaluation > maximum)
                maximum = evaluation;
            total += static_cast<unsigned int>(evaluation);
            ++count;
        }
        if (minimum > 0)
            *minimumOutput = minimum;
        if (maximum > 0)
            *maximumOutput = maximum;
        if (count > 0)
            *averageOutput = static_cast<int>(total) / count;
    }

    stack.Push<int>(static_cast<int>(total));
    return 0;
}

int Script_Strongholds(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Stronghold,
                                          SettlementOwnership::Player));
    return 0;
}

int Script_AllyStrongholds(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Stronghold,
                                          SettlementOwnership::Ally));
    return 0;
}

int Script_EnemyStrongholds(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Stronghold,
                                          SettlementOwnership::Enemy));
    return 0;
}

int Script_Villages(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Village,
                                          SettlementOwnership::Player));
    return 0;
}

int Script_AllyVillages(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Village,
                                          SettlementOwnership::Ally));
    return 0;
}

int Script_EnemyVillages(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Village,
                                          SettlementOwnership::Enemy));
    return 0;
}

int Script_Outposts(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Outpost,
                                          playerIndex < 0 ? SettlementOwnership::Anyone : SettlementOwnership::Player));
    return 0;
}

int Script_AllyOutposts(ScriptStack& stack)
{
    int playerIndex = PopScriptPlayerIndex(stack);
    stack.Push<int>(CountPlayerSettlements(playerIndex, SettlementKind::Outpost,
                                          SettlementOwnership::Ally));
    return 0;
}

int Script_EnemyOutposts(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    int count = 0;
    if (playerIndex >= PlayerCount || !&g_game->players[playerIndex])
    {
        stack.Push(count);
        return 0;
    }

    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
        {
            continue;
        }

        if (GetPlayerRelationMask(playerIndex, settlement->player->playerIndex) == CountedEnemyRelationMask &&
            IsSettlementOutpost(settlement) &&
            settlement->player->playerIndex != ExcludedOutpostOwner)
        {
            ++count;
        }
        world = g_world;
    }

    stack.Push(count);
    return 0;
}

int Script_Count(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned int count = 0;
    if (playerIndex < PlayerCount)
    {
        PlayerState* player = &g_game->players[playerIndex];
        if (player)
        {
            count = player->army->GetProperty(className->text);
        }
    }

    ReleaseScriptString(className);
    stack.Push(count);
    return 0;
}

int Script_AllyCount(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned int count = 0;
    if (playerIndex < PlayerCount && &g_game->players[playerIndex])
    {
        for (int otherPlayer = 0; otherPlayer < PlayerCount; ++otherPlayer)
        {
            if (&g_game->players[otherPlayer] &&
                GetPlayerRelationMask(playerIndex, otherPlayer) != CountedEnemyRelationMask)
            {
                count += g_game->players[otherPlayer].army->GetProperty(className->text);
            }
        }
    }

    ReleaseScriptString(className);
    stack.Push(count);
    return 0;
}

int Script_EnemyCount(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned int count = 0;
    if (playerIndex < PlayerCount && &g_game->players[playerIndex])
    {
        for (int otherPlayer = 0; otherPlayer < PlayerCount; ++otherPlayer)
        {
            if (&g_game->players[otherPlayer] &&
                GetPlayerRelationMask(playerIndex, otherPlayer) == CountedEnemyRelationMask)
            {
                count += g_game->players[otherPlayer].army->GetProperty(className->text);
            }
        }
    }

    ReleaseScriptString(className);
    stack.Push(count);
    return 0;
}
