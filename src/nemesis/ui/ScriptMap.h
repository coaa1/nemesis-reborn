#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_SetMiniMapRect(ScriptStack& stack);
int RegisterMiniMapScriptFunctions(ScriptBindingRegistry* registry);
int Script_ToggleZoomMap(ScriptStack& stack);
int Script_HideZoomMap(ScriptStack& stack);
int Script_ShowZoomMap(ScriptStack& stack);
int RegisterZoomMapScriptFunctions(ScriptBindingRegistry* registry);
int Script_BuildMiniMap(ScriptStack& stack);
