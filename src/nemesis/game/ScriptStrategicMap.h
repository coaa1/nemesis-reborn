#pragma once

class ScriptStack;

int Script_GAIKA_LSA(ScriptStack& stack);
int Script_LSA_2(ScriptStack& stack);
int Script_LSA_3(ScriptStack& stack);
int Script_Obj_LSA(ScriptStack& stack);
int Script_CheckLsaPath(ScriptStack& stack);
int Script_Ships(ScriptStack& stack);
int Script_AllyShips(ScriptStack& stack);
int Script_EnemyShips(ScriptStack& stack);
int Script_ShipNeeds(ScriptStack& stack);
int Script_ClrShipNeeds(ScriptStack& stack);
int Script_IncShipNeeds(ScriptStack& stack);
int Script_IsWaterLsa(ScriptStack& stack);
int Script_Settlement_WaterLsa(ScriptStack& stack);
int Script_Settlement_LandLsa(ScriptStack& stack);
int Script_CheckLP(ScriptStack& stack);
int Script_SendSquadToLsaX(ScriptStack& stack);
int Script_PrepareAiTransportShip(ScriptStack& stack);
