#pragma once

class PathfinderDebugWindow;
class ScriptBindingRegistry;
class ScriptStack;

int Script_pfd(ScriptStack& stack);
int Script_testpf(ScriptStack& stack);
int RegisterPathfinderDebugScripts(ScriptBindingRegistry* registry);

extern PathfinderDebugWindow* g_pathfinderDebugWindow;
