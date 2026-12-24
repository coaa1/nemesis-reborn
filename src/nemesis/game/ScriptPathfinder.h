#pragma once

class ScriptBindingRegistry;
class ScriptStack;
class SmartPathfinderBuildState;

int Script_SPFDone(ScriptStack& stack);
int Script_SPFInitData(ScriptStack& stack);
int Script_SPFInitDirectionData(ScriptStack& stack);
int Script_SPFInitPointToAreaData(ScriptStack& stack);
int Script_SPFFindAreas_Quant(ScriptStack& stack);
int Script_SPFInitConnectData(ScriptStack& stack);
int Script_SPFCalcConnectHighRes_Quant(ScriptStack& stack);
int Script_SPFIncreaseConnect(ScriptStack& stack);
int Script_SPFIncreaseConnect_Quant(ScriptStack& stack);
int RegisterSmartPathfinderScriptFunctions(ScriptBindingRegistry* registry);

extern SmartPathfinderBuildState* g_smartPathfinderBuildState;
