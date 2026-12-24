#pragma once

class ScriptCompiler;
class ScriptStack;

int Script_Run(ScriptStack& stack);
int Script_Run_2(ScriptStack& stack);
int Script_Run_3(ScriptStack& stack);
int Script_Run_4(ScriptStack& stack);
int Script_Run_5(ScriptStack& stack);
int Script_Run_6(ScriptStack& stack);
int Script_Run_7(ScriptStack& stack);
int Script_Settlement_Run(ScriptStack& stack);
int Script_IRun(ScriptStack& stack);
int Script_IRun_2(ScriptStack& stack);
int Script_IRun_3(ScriptStack& stack);
int Script_IRun_4(ScriptStack& stack);
int Script_IRun_5(ScriptStack& stack);
int Script_IRun_6(ScriptStack& stack);

extern ScriptCompiler* g_scriptCompilerDiagnostics;
