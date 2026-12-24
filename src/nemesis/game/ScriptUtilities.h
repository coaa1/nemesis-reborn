#pragma once

class ScriptStack;
class TranslationTable;

int Script_GetConst(ScriptStack& stack);
int Script_GetConstStr(ScriptStack& stack);
int Script_rand(ScriptStack& stack);
int Script_Translate(ScriptStack& stack);
int Script_Translatef(ScriptStack& stack);
int Script_Translatef_2(ScriptStack& stack);
int Script_Translatef_3(ScriptStack& stack);
int Script_GetVec(ScriptStack& stack);
int Script_RandomOffset(ScriptStack& stack);

extern TranslationTable* g_localAdventureLocalization;
