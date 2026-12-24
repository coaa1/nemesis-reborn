#pragma once

class ScriptBindingRegistry;
class ScriptStack;
class WaitManager;

int WaitIdle(ScriptStack& stack);
int WaitObjInQuery(ScriptStack& stack);
int WaitQueryCountBetween(ScriptStack& stack);
int WaitCommonObjects(ScriptStack& stack);
int Script_WaitQueryAggregatePercentageBetween(ScriptStack& stack);
int WaitSettlementCapture(ScriptStack& stack);
int WaitEnvStringEqual(ScriptStack& stack);
int WaitEnvIntBetween(ScriptStack& stack);
int WaitAddNote(ScriptStack& stack);
int Script_WaitRemoveNote(ScriptStack& stack);
int Script_WaitConvRequestForQueries(ScriptStack& stack);
int Script_WaitEmptyQuery(ScriptStack& stack);
int Script_WaitNonEmptyQuery(ScriptStack& stack);
int Script_WaitConvRequestForObjects(ScriptStack& stack);
int Script_EndConvSetup(ScriptStack& stack);
int RegisterScriptWaitFunctions(ScriptBindingRegistry* registry);

extern WaitManager* g_waitManager;
extern unsigned int* g_scriptYieldDelay;
