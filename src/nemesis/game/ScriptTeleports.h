#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Obj_AsTeleport(ScriptStack& stack);
int Script_Teleport_destination(ScriptStack& stack);
int Script_Teleport_exit_vector(ScriptStack& stack);
int Script_Teleport_Traverse(ScriptStack& stack);
int RegisterTeleportScriptFunctions(ScriptBindingRegistry* registry);
