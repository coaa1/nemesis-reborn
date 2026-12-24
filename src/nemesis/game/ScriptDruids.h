#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Druid_FindUnit2HTL(ScriptStack& stack);
int Script_Druid_FindUnit2HTL_2(ScriptStack& stack);
int Script_Druid_FindUnitBelowILevel(ScriptStack& stack);
int Script_Druid_FindUnitBelowILevel_2(ScriptStack& stack);
int Script_Druid_SetStonehenge(ScriptStack& stack);
int Script_Druid_GetJupiterAngerTarget(ScriptStack& stack);
int Script_Druid_SetJupiterAngerTarget(ScriptStack& stack);
int RegisterDruidScriptFunctions(ScriptBindingRegistry* registry);
