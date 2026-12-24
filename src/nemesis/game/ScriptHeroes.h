#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Hero_army(ScriptStack& stack);
int Script_Hero_IsHeroArmyFull(ScriptStack& stack);
int Script_Hero_HasArmy(ScriptStack& stack);
int Script_Hero_FormSetupAndMoveToPoint(ScriptStack& stack);
int Script_Hero_FormSetupAndMoveToObject(ScriptStack& stack);
int Script_Hero_FormKeepMoving(ScriptStack& stack);
int Script_Hero_FormPathLeft(ScriptStack& stack);
int Script_Hero_FormRadius(ScriptStack& stack);
int Script_Hero_SetFormation(ScriptStack& stack);
int Script_Hero_DetachArmy(ScriptStack& stack);
int Script_GetRandomHeroClass(ScriptStack& stack);
int Script_Hero_TimePastLastAttack(ScriptStack& stack);
int Script_Hero_LastAttacker(ScriptStack& stack);
int Script_Hero_CancelArmyBoard(ScriptStack& stack);
int Script_Hero_IsArmyOutside(ScriptStack& stack);
int RegisterHeroScriptFunctions(ScriptBindingRegistry* registry);
