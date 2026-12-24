#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Obj_AsGate(ScriptStack& stack);
int Script_Gate_IsOpened(ScriptStack& stack);
int Script_Gate_IsClosed(ScriptStack& stack);
int Script_Gate_AreEnemiesAround(ScriptStack& stack);
int Script_Gate_AreFriendsAround(ScriptStack& stack);
int Script_Gate_LookAround(ScriptStack& stack);
int Script_Gate_OpenNow(ScriptStack& stack);
int Script_Gate_CloseNow(ScriptStack& stack);
int RegisterGateScriptBindings(ScriptBindingRegistry* registry);
