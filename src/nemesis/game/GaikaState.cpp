#include "game/GaikaState.h"

#include "app/GameSession.h"
#include "game/AI.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "world/World.h"

namespace
{
const int PlayerCount = 16;

enum LaikaFlags
{
    LaikaExplored = 0x2
};

bool IsWholeMapExplored()
{
    if (HasEnabledGameSettingsFlag())
    {
        return !g_editableGameSettings->gaikaExplorationRestricted;
    }
    return g_world->explorationMap->updatePhase != 0;
}
}

unsigned int LAIKA::IsExplored()
{
    return IsWholeMapExplored() || (flags & LaikaExplored) != 0;
}

__declspec(noinline) void LAIKA::Persist(CVXPersistStream* archive)
{
    archive->SerializeUShort(&gaikaId, "GAIKA");
    archive->SerializeUShort(&flags, "flags");
    archive->SerializeUShort(&strategy, "strat");
    archive->SerializeInt(&strategyData, "enemies");
    archive->SerializeInt(&lastSeen, "LastSeen");
    archive->SerializeLong(&priority, "priority");
}

CVXAI* GetPlayerGaikaKnowledgeTable(int playerIndex)
{
    if (playerIndex >= PlayerCount)
    {
        return nullptr;
    }
    return g_game->players[playerIndex].ai;
}
