#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_bi(ScriptStack& stack);
int Script_di(ScriptStack& stack);
int Script_DialogEditor(ScriptStack& stack);
int Script_DialogEditor_2(ScriptStack& stack);
int RegisterDialogEditorScriptFunctions(ScriptBindingRegistry* registry);
int Script_ScriptEditor(ScriptStack& stack);
int Script_ScriptEditor_2(ScriptStack& stack);
int RegisterScriptEditorFunctions(ScriptBindingRegistry* registry);
int Script_ui(ScriptStack& stack);
int RegisterEditorToolScriptFunctions(ScriptBindingRegistry* registry);
