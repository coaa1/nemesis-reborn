#include "game/ScriptTeleports.h"

#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/ScriptAI.h"
#include "game/Teleport.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"

namespace
{
constexpr unsigned int kScriptVoidType = 0;
constexpr unsigned int kScriptIntegerType = 1;
constexpr unsigned int kScriptPointType = 6;
constexpr unsigned int kScriptObjectType = 0x14;
constexpr unsigned int kScriptTeleportType = 0x2c;
constexpr int kPlayerCount = 16;

unsigned int NativeScriptCallbackId(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_Obj_AsTeleport(ScriptStack& stack)
{
    CObject* object = stack.PopObject<CVXMapObj>();
    CVXTeleport* teleport = object ? static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName)) : nullptr;
    if (teleport)
        stack.PushHandle(teleport->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Teleport_destination(ScriptStack& stack)
{
    CVXTeleport* teleport = stack.PopObject<CVXTeleport>();
    if (!teleport)
    {
        ReportScriptError("The function 'Teleport::destination' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    stack.PushHandle(teleport->destinationId);
    return 0;
}

int Script_Teleport_exit_vector(ScriptStack& stack)
{
    CVXTeleport* teleport = stack.PopObject<CVXTeleport>();
    if (!teleport)
    {
        ReportScriptError("The function 'Teleport::exit_vector' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    stack.Push(teleport->exitVector);
    return 0;
}

int Script_Teleport_Traverse(ScriptStack& stack)
{
    int playerNumber = stack.Pop<int>();
    CVXTeleport* teleport = stack.PopObject<CVXTeleport>();
    if (!teleport)
    {
        ReportScriptError("The function 'Teleport::exit_vector' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    int playerIndex = static_cast<int>(static_cast<unsigned int>(playerNumber) - 1);
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    teleport->traversedPlayers |= player->visibilityMask;
    return 0;
}

int RegisterTeleportScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, NativeScriptCallbackId(Script_Obj_AsTeleport),
                           "Obj::AsTeleport", kScriptTeleportType, 1, kScriptObjectType);
    RegisterScriptFunction(registry, NativeScriptCallbackId(Script_Teleport_destination),
                           "Teleport::destination", kScriptTeleportType, 1, kScriptTeleportType);
    RegisterScriptFunction(registry, NativeScriptCallbackId(Script_Teleport_exit_vector),
                           "Teleport::exit_vector", kScriptPointType, 1, kScriptTeleportType);
    RegisterScriptFunction(registry, NativeScriptCallbackId(Script_Teleport_Traverse),
                           "Teleport::Traverse", kScriptVoidType, 2, kScriptTeleportType, kScriptIntegerType);
    return 0;
}
