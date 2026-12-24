#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Catapult_RotateTo(ScriptStack& stack);
int Script_Catapult_Attack(ScriptStack& stack);
int Script_PlaceCatapult(ScriptStack& stack);
int Script_Catapult_IsBuilt(ScriptStack& stack);
int Script_Catapult_SetBuilt(ScriptStack& stack);
int Script_Catapult_SetBuildFrame(ScriptStack& stack);
int Script_GetCatapultAttackPoint(ScriptStack& stack);
int Script_Catapult_BestTarget(ScriptStack& stack);
int Script_Catapult_GetPointOnTarget(ScriptStack& stack);
int Script_Catapult_InRange(ScriptStack& stack);
int Script_Catapult_AttackWait(ScriptStack& stack);
int Script_Catapult_CalcEscapeDirection(ScriptStack& stack);
int Script_Catapult_GetCurrentTarget(ScriptStack& stack);
int Script_Catapult_SetTarget(ScriptStack& stack);
int Script_Catapult_ClearTarget(ScriptStack& stack);
int Script_Catapult_ClearTowerTarget(ScriptStack& stack);
int RegisterCatapultScriptFunctions(ScriptBindingRegistry* registry);
