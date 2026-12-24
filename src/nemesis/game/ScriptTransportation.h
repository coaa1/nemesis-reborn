#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_GetInnState(ScriptStack& stack);
int Script_SetInnState(ScriptStack& stack);
int Script_GetInnState_2(ScriptStack& stack);
int Script_SetInnState_2(ScriptStack& stack);
int RegisterInnStateScriptFunctions(ScriptBindingRegistry* registry);
