#pragma once

class ScriptStack;

int Script_ExportObjs(ScriptStack& stack);
int Script_Explorer(ScriptStack& stack);
int Script_UndoMemory(ScriptStack& stack);
int Script_AdvExplorer(ScriptStack& stack);
int Script_SaveEdit(ScriptStack& stack);

extern const char kCompiledSuccessfullyMessage[22];
extern const char kCompilationSucceededText[22];
extern int g_adventureExplorerCascadeStep;
