#include "game/CommandSubmission.h"

#include "base/Object.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"

namespace
{
constexpr int kPlayerCount = 16;
}

const char* CVXCmdImmediate::GetClassName()
{
    return g_cvxCmdImmediateClassName;
}

void* CVXCmdImmediate::CastTo(const char* className)
{
    if (className == g_cvxCmdImmediateClassName)
        return this;

    return CVXCmdBase::CastTo(className);
}

const char* CVXCmdBase::GetClassName()
{
    return g_cmdBaseClassName;
}

__declspec(noinline) void* CVXCmdBase::CastTo(const char* className)
{
    if (className == g_cmdBaseClassName)
        return this;

    return CObject::CastTo(className);
}

void CVXCmdBase::Submit(void* submittingPlayer)
{
    player = static_cast<PlayerState*>(submittingPlayer);
    g_commandCatalog->AssignCommandType(this);
}

void CVXCmdBase::Serialize(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "CmdBase");
    signed char playerId;

    if (!stream->loading)
    {
        playerId = static_cast<signed char>(player->playerIndex);
        stream->SerializeSChar(&playerId, "playerid");
        return;
    }

    stream->SerializeSChar(&playerId, "playerid");
    player = playerId < kPlayerCount
        ? reinterpret_cast<PlayerState*>(&g_game->players[playerId])
        : nullptr;
}
