#pragma once

class ActiveNoteCollection;
class ScriptBindingRegistry;
class ScriptStack;

int Script_GiveNote(ScriptStack& stack);
int Script_RemoveNote(ScriptStack& stack);
int Script_ClearNotes(ScriptStack& stack);
int Script_IsNoteActive(ScriptStack& stack);
int RegisterNoteScriptFunctions(ScriptBindingRegistry* registry);

extern ActiveNoteCollection* g_activeNotes;
