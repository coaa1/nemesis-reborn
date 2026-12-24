#pragma once

class CVXPlayerScripts;
class ScriptBindingRegistry;
class ScriptStack;

int Script_ClearDiplomacy(ScriptStack& stack);
int Script_DiplAreAllied(ScriptStack& stack);
int RegisterDiplomacyScriptFunctions(ScriptBindingRegistry* registry);
int Script_StartPlayerScript(ScriptStack& stack);
int Script_StopPlayerScript(ScriptStack& stack);
int Script_GetPlayerScriptsCount(ScriptStack& stack);
int Script_GetPlayerScript(ScriptStack& stack);
int RegisterPlayerScriptFunctions(ScriptBindingRegistry* registry);
int Script_PlayersAlly(ScriptStack& stack);
int Script_PlayersShareControl(ScriptStack& stack);
int Script_PlayersShareView(ScriptStack& stack);
int Script_PlayersShareSupport(ScriptStack& stack);
int Script_PlayersMakeEnemies(ScriptStack& stack);
int Script_MilUnits(ScriptStack& stack);
int Script_MilEval(ScriptStack& stack);
int Script_AllyMilUnits(ScriptStack& stack);
int Script_AllyMilEval(ScriptStack& stack);
int Script_EnemyMilUnits(ScriptStack& stack);
int Script_EnemyMilEval(ScriptStack& stack);
int Script_EnemyPlayersEval(ScriptStack& stack);
int Script_Strongholds(ScriptStack& stack);
int Script_AllyStrongholds(ScriptStack& stack);
int Script_EnemyStrongholds(ScriptStack& stack);
int Script_Villages(ScriptStack& stack);
int Script_AllyVillages(ScriptStack& stack);
int Script_EnemyVillages(ScriptStack& stack);
int Script_Outposts(ScriptStack& stack);
int Script_AllyOutposts(ScriptStack& stack);
int Script_EnemyOutposts(ScriptStack& stack);
int Script_Count(ScriptStack& stack);
int Script_AllyCount(ScriptStack& stack);
int Script_EnemyCount(ScriptStack& stack);

extern CVXPlayerScripts* g_playerScripts;
