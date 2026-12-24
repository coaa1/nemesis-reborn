#pragma once

class ScriptBindingRegistry;
class ScriptStack;

int Script_Ship_NotifyBoardUnit(ScriptStack& stack);
int Script_Ship_AreUnitsToBoard(ScriptStack& stack);
int Script_Ship_BestCandidateToBoard(ScriptStack& stack);
int Script_Ship_BoardUnit(ScriptStack& stack);
int Script_Ship_NotifyBoardUnitCancel(ScriptStack& stack);
int Script_Ship_NotifyShipBoardingCancel(ScriptStack& stack);
int Script_Ship_UnboardUnits(ScriptStack& stack);
int Script_Ship_UnboardAllUnits(ScriptStack& stack);
int Script_Ship_FindPointToStay(ScriptStack& stack);
int Script_Ship_UnitsCount(ScriptStack& stack);
int Script_Ship_UnitsMax(ScriptStack& stack);
int Script_SetActionAndClearAttackTarget(ScriptStack& stack);
int Script_Ship_HasAiTransport(ScriptStack& stack);
int Script_Ship_GetUnitsOnBoard(ScriptStack& stack);
int Script_Ship_ApplyAiTransport(ScriptStack& stack);
int Script_Ship_ClearAiTransport(ScriptStack& stack);
int Script_Ship_GetTransPt(ScriptStack& stack);
int Script_Ship_NumUnitsToBoard(ScriptStack& stack);
int Script_Ship_IsBuilding(ScriptStack& stack);
int RegisterShipScriptFunctions(ScriptBindingRegistry* registry);
