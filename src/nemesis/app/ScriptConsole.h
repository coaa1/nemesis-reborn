#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_AppendFile(ScriptStack& stack);
int Script_quit(ScriptStack& stack);
int Script_switch(ScriptStack& stack);
int Script_ProfileStart(ScriptStack& stack);
int Script_ProfileStop(ScriptStack& stack);
int Script_ReloadConstIni(ScriptStack& stack);
int Script_PrintMemStats(ScriptStack& stack);
int Script_sd(ScriptStack& stack);
int Script_DumpFuncToXML(ScriptStack& stack);
int Script_TTest(ScriptStack& stack);
int Script_TTestf(ScriptStack& stack);
int Script_LSA(ScriptStack& stack);
int Script_cvar1(ScriptStack& stack);
int Script_cvar1_2(ScriptStack& stack);
int Script_cvar2(ScriptStack& stack);
int Script_cvar2_2(ScriptStack& stack);
int Script_clock(ScriptStack& stack);
int RegisterConsoleScriptFunctions(ScriptBindingRegistry* registry);

extern int g_memoryStatsParenthesizedHandleCount;
extern int g_memoryStatsParenthesizedPointerCount;
extern int g_memoryStatsParenthesizedNewCount;
extern int g_memoryStatsParenthesizedLockedCount;
extern int g_memoryStatsHandleCount;
extern int g_memoryStatsPointerCount;
extern int g_memoryStatsOperatorNewCount;
extern int g_memoryStatsLockedCount;
