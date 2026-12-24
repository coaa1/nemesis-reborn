#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_CreateFeedback(ScriptStack& stack);
int Script_CreateFeedback_2(ScriptStack& stack);
int Script_CreateFeedback_3(ScriptStack& stack);
int Script_CreateFeedback_4(ScriptStack& stack);
int RegisterFeedbackScriptFunctions(ScriptBindingRegistry* registry);

extern const char* const kFeedbackRuntimeClassName;
extern const char kCurseFeedbackClassName[6];
