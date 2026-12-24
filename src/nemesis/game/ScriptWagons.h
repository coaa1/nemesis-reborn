#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Wagon_amount(ScriptStack& stack);
int Script_Wagon_restype(ScriptStack& stack);
int Script_Wagon_SetFood(ScriptStack& stack);
int Script_Wagon_SetGold(ScriptStack& stack);
int Script_Wagon_LoadFood(ScriptStack& stack);
int Script_Wagon_LoadGold(ScriptStack& stack);
int Script_Wagon_loyalty(ScriptStack& stack);
int Script_Wagon_SetLoyalty(ScriptStack& stack);
int Script_Wagon_DecreaseLoyalty(ScriptStack& stack);
int Script_Wagon_StartCapture(ScriptStack& stack);
int Script_Wagon_StopCapture(ScriptStack& stack);
int RegisterWagonScriptFunctions(ScriptBindingRegistry* registry);
