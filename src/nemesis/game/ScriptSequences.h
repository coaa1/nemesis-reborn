#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_SequencesStatus(ScriptStack& stack);
int Script_RunSequence(ScriptStack& stack);
int Script_IsRunning(ScriptStack& stack);
int Script_IsWaiting(ScriptStack& stack);
int Script_IsFinished(ScriptStack& stack);
int RegisterSequenceScriptFunctions(ScriptBindingRegistry* registry);

extern const char kSequenceStatusPathPrefix[17];
extern const char kSequenceFinishedStatus[9];
