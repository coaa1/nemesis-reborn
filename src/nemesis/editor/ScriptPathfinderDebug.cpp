#include "editor/ScriptPathfinderDebug.h"

#include "editor/PathfinderDebugWindow.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"

namespace
{
void RegisterVoidPathfinderDebugScript(
    ScriptBindingRegistry& registry, int (*callback)(ScriptStack&), const char* name)
{
    registry.RegisterFunctionFromSignature(
        reinterpret_cast<unsigned int>(callback), name, reinterpret_cast<const unsigned char*>("void"));
}
}

int Script_pfd(ScriptStack& stack)
{
    if (g_pathfinderDebugWindow)
    {
        delete g_pathfinderDebugWindow;
        g_pathfinderDebugWindow = nullptr;
        return 0;
    }

    g_pathfinderDebugWindow = new PathfinderDebugWindow();
    g_mapView->RedrawMap();
    return 0;
}

int Script_testpf(ScriptStack& stack)
{
    if (g_pathfinderDebugWindow)
    {
        g_pathfinderDebugWindow->BenchmarkPathfinders();
    }
    return 0;
}

int RegisterPathfinderDebugScripts(ScriptBindingRegistry* registry)
{
    RegisterVoidPathfinderDebugScript(*registry, Script_pfd, "pfd");
    RegisterVoidPathfinderDebugScript(*registry, Script_testpf, "testpf");
    return 0;
}
