#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_AdvPlaceAreaRect(ScriptStack& stack);
int Script_AdvPlaceAreaCirc(ScriptStack& stack);
int Script_AreaDistTo(ScriptStack& stack);
int Script_AreaCenter(ScriptStack& stack);
int Script_DisableArea(ScriptStack& stack);
int Script_EnableArea(ScriptStack& stack);
int Script_GetRandomPointInArea(ScriptStack& stack);
int RegisterAreaScriptFunctions(ScriptBindingRegistry* registry);
