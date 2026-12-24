#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int ScriptConsumeDruidHealthOrYield(ScriptStack& stack);
int Script_Sacrifice_AddDruid(ScriptStack& stack);
int Script_Sacrifice_RemoveDruid(ScriptStack& stack);
int Script_Sacrifice_IsEmpty(ScriptStack& stack);
int Script_Sacrifice_MistAction(ScriptStack& stack);
int Script_Sacrifice_IsInvisibility(ScriptStack& stack);
int Script_Sacrifice_Druids(ScriptStack& stack);
int Script_Sacrifice_UpdateCoverOfMercy(ScriptStack& stack);
int RegisterSacrificeScriptFunctions(ScriptBindingRegistry* registry);
