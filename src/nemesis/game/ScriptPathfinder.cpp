#include "game/ScriptPathfinder.h"

#include "base/Geometry.h"
#include "base/SortRecords.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"
#include "world/SmartPathfinderBuilder.h"

#include "stl/algorithm.h"

namespace
{
const int kConnectionBorder = 2;
const unsigned int kConnectionsPerQuant = 10;

void RegisterPathfinderFunction(ScriptBindingRegistry& registry, int (*callback)(ScriptStack&),
    const char* name, const char* signature)
{
    registry.RegisterFunctionFromSignature(reinterpret_cast<unsigned int>(callback), name,
        reinterpret_cast<const unsigned char*>(signature));
}
}

int Script_SPFDone(ScriptStack& stack)
{
    delete g_referencePathfinder;
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    if (!state)
    {
        g_referencePathfinder = nullptr;
        return 0;
    }

    g_referencePathfinder = state->pathfinder;
    delete state->init;
    if ((!g_referencePathfinder || !g_referencePathfinder->CastTo(g_smartPathfinderClassName))
        && state->pathfinder)
    {
        delete state->pathfinder;
        state->pathfinder = nullptr;
    }
    delete state;
    g_smartPathfinderBuildState = nullptr;
    return 0;
}

int Script_SPFInitData(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    SmartPathfinderInit* init = state->init;
    state->pathfinder->data = new SmartPathfinderData(init->areaCount, &init->grid, &init->areaCenters, false);
    return 0;
}

int Script_SPFInitDirectionData(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    state->pathfinder->data->BuildDirectionData(state->init->areaCount, &state->init->grid);
    return 0;
}

int Script_SPFInitPointToAreaData(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    state->pathfinder->data->BuildPointToAreaData(state->init->areaCount, &state->init->grid);
    return 0;
}

int Script_SPFFindAreas_Quant(ScriptStack& stack)
{
    stack.Push<bool>(g_smartPathfinderBuildState->init->AdvanceRegionBuild() != 0);
    return 0;
}

int Script_SPFInitConnectData(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    Rect32& bounds = state->left;
    const int lastCoordinate = static_cast<int>(
        static_cast<unsigned int>(state->init->grid.size) - kConnectionBorder - 1u);
    bounds.left = kConnectionBorder;
    bounds.top = kConnectionBorder;
    bounds.right = lastCoordinate;
    bounds.bottom = lastCoordinate;
    state->currentRow = bounds.top;
    return 0;
}

int Script_SPFCalcConnectHighRes_Quant(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    state->pathfinder->data->ConnectGridRow(&state->left, state->currentRow, &state->init->grid);
    ++state->currentRow;
    stack.Push<bool>(state->currentRow <= state->left.bottom);
    return 0;
}

int Script_SPFIncreaseConnect(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    state->pathfinder->data->FindShortcutConnections(state->init->areaCount, &state->newLinks, false);
    state->nextConnection = 0;
    return 0;
}

int Script_SPFIncreaseConnect_Quant(ScriptStack& stack)
{
    SmartPathfinderBuildState* state = g_smartPathfinderBuildState;
    const unsigned int limit = stl::min(state->nextConnection + kConnectionsPerQuant,
        static_cast<unsigned int>(state->newLinks.size()));
    for (; state->nextConnection < limit; ++state->nextConnection)
    {
        const IntPair& link = state->newLinks[state->nextConnection];
        state->pathfinder->data->ConnectAreas(link.x, link.y);
    }
    stack.Push<bool>(state->nextConnection < static_cast<unsigned int>(state->newLinks.size()));
    return 0;
}

int RegisterSmartPathfinderScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterPathfinderFunction(*registry, Script_SPFDone, "SPFDone", "void");
    RegisterPathfinderFunction(*registry, Script_SPFFindAreas_Quant, "SPFFindAreas_Quant", "bool");
    RegisterPathfinderFunction(*registry, Script_SPFInitData, "SPFInitData", "void");
    RegisterPathfinderFunction(*registry, Script_SPFInitDirectionData, "SPFInitDirectionData", "void");
    RegisterPathfinderFunction(*registry, Script_SPFInitPointToAreaData, "SPFInitPointToAreaData", "void");
    RegisterPathfinderFunction(*registry, Script_SPFInitConnectData, "SPFInitConnectData", "void");
    RegisterPathfinderFunction(*registry, Script_SPFCalcConnectHighRes_Quant, "SPFCalcConnectHighRes_Quant", "bool");
    RegisterPathfinderFunction(*registry, Script_SPFIncreaseConnect, "SPFIncreaseConnect", "void");
    RegisterPathfinderFunction(*registry, Script_SPFIncreaseConnect_Quant, "SPFIncreaseConnect_Quant", "bool");
    return 0;
}
