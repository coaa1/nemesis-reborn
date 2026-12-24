#pragma once

class CVXBuilding;
class CVXGlobalSpells;
class CVXMapObj;
class Point32;
class ScriptBindingRegistry;
class ScriptStack;

int ScriptBuildingAttack(ScriptStack& stack);
int Script_Building_BestTarget(ScriptStack& stack);
int Script_Building_settlement(ScriptStack& stack);
int Script_Building_GetEnterPoint(ScriptStack& stack);
int Script_Building_GetExitPoint(ScriptStack& stack);
int Script_Building_GetExitPoint_2(ScriptStack& stack);
int Script_Building_IsBroken(ScriptStack& stack);
int Script_Building_RRepair(ScriptStack& stack);
int Script_Building_IsCentralBuliding(ScriptStack& stack);
int Script_Building_GetExitVector(ScriptStack& stack);
int Script_Building_IsSpellCasted(ScriptStack& stack);
int Script_Building_GlobalSpellStart(ScriptStack& stack);
int Script_Building_GlobalSpellStart_2(ScriptStack& stack);
int Script_Building_GlobalSpellStop(ScriptStack& stack);
int Script_Building_SetGlobalSpellData(ScriptStack& stack);
int Script_Building_GetGlobalSpell(ScriptStack& stack);
int Script_Building_WindOfWisdom(ScriptStack& stack);
int Script_Building_GoldenRain(ScriptStack& stack);
int Script_Building_GetGoldenRainObjects(ScriptStack& stack);
int Script_Building_FinalSacrifice(ScriptStack& stack);
int Script_Building_Starvation(ScriptStack& stack);
int Script_Building_TeutonDisaster(ScriptStack& stack);
int Script_Building_CountMages(ScriptStack& stack);
int Script_Building_itemtypes(ScriptStack& stack);
int Script_Building_minlevel(ScriptStack& stack);
int Script_Building_levelperitem(ScriptStack& stack);
int Script_Building_ClearDamageTaken(ScriptStack& stack);
int Script_Building_SetUITarget(ScriptStack& stack);
int Script_Building_GetUITarget(ScriptStack& stack);
int RegisterBuildingScriptFunctions(ScriptBindingRegistry* registry);
int Script_Building_GetEnterExit(ScriptStack& stack);
int GetRandomBuildingInteractionPoint(CVXBuilding* building, Point32* result, int pointKind);
Point32* GetObjectInteractionPoint(Point32* result, CVXMapObj* object, int pointIndex);
int Script_Building_GetWaterSource(ScriptStack& stack);
int Script_Building_GetGoodsSource(ScriptStack& stack);
int Script_Building_GetFixSite(ScriptStack& stack);

extern const int kSpatialQueryVirtualBaseDisplacement;
extern const char* g_townHallClassName;
extern CVXGlobalSpells* g_globalSpells;
