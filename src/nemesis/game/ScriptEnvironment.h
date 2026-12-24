#pragma once

class CVXEnvironment;
class ScriptBindingRegistry;
class ScriptStack;

int Script_EnvWriteString(ScriptStack& stack);
int Script_EnvWriteInt(ScriptStack& stack);
int Script_EnvWriteObj(ScriptStack& stack);
int Script_EnvReadString(ScriptStack& stack);
int Script_EnvReadInt(ScriptStack& stack);
int Script_EnvReadObj(ScriptStack& stack);
int Script_EnvExport(ScriptStack& stack);
int Script_EnvReadInt_2(ScriptStack& stack);
int Script_EnvReadString_2(ScriptStack& stack);
int Script_EnvReadObj_2(ScriptStack& stack);
int Script_EnvWriteString_2(ScriptStack& stack);
int Script_EnvWriteInt_2(ScriptStack& stack);
int Script_EnvWriteObj_2(ScriptStack& stack);
int Script_EnvReadInt_3(ScriptStack& stack);
int Script_EnvReadString_3(ScriptStack& stack);
int Script_EnvReadObj_3(ScriptStack& stack);
int Script_EnvWriteString_3(ScriptStack& stack);
int Script_EnvWriteInt_3(ScriptStack& stack);
int Script_EnvWriteObj_3(ScriptStack& stack);
int Script_EnvReadInt_4(ScriptStack& stack);
int Script_EnvReadString_4(ScriptStack& stack);
int Script_EnvReadObj_4(ScriptStack& stack);
int Script_EnvWriteString_4(ScriptStack& stack);
int Script_EnvWriteInt_4(ScriptStack& stack);
int Script_EnvWriteObj_4(ScriptStack& stack);
int Script_RegisterSettlementUpgrade(ScriptStack& stack);
int Script_RegisterPlayerUpgrade(ScriptStack& stack);
int Script_ClearEnv(ScriptStack& stack);
int RegisterEnvironmentScriptFunctions(ScriptBindingRegistry* registry);

extern const char kEmptyTextLiteral[1];
extern CVXEnvironment* g_environment;
