#include "editor/ScriptEditor.h"

#include "editor/AdventureExplorer.h"
#include "editor/ExplorerState.h"
#include "editor/TerrainPaintTool.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "ui/GameConsole.h"
#include "world/MapFileCodec.h"

namespace
{
const unsigned int ExplorerToggleFlag = 2;
const unsigned int AdventureExplorerCascadeSpacing = 25;
const unsigned int AdventureExplorerCascadeOrigin = 10;
const int AdventureExplorerCascadeLimit = 10;
}

int Script_ExportObjs(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    const char* filename = name->text[0] ? name->text : "exported.map.obj.xml";
    {
        MapFileCodec codec(g_world);
        codec.ExportMapObjectsXmlToFile(filename);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Explorer(ScriptStack& stack)
{
    if (g_explorerWindow->HasFlags(ExplorerToggleFlag))
    {
        g_explorerWindow->ModifyFlags(0, ExplorerToggleFlag, 1);
    }
    else
    {
        g_explorerWindow->ModifyFlags(ExplorerToggleFlag, 0, 1);
    }
    return 0;
}

int Script_UndoMemory(ScriptStack& stack)
{
    if (!g_undoSystem)
    {
        PrintConsoleFormatted(g_game->console, "[error] Accessible only in *editor* mode");
        return 0;
    }

    PrintConsoleFormatted(g_game->console, "Undo system uses %d byte(s) of memory",
        g_undoSystem->snapshotDataSize);
    return 0;
}

int Script_AdvExplorer(ScriptStack& stack)
{
    const int position = static_cast<int>(
        static_cast<unsigned int>(g_adventureExplorerCascadeStep) * AdventureExplorerCascadeSpacing
        + AdventureExplorerCascadeOrigin);
    OpenAdventureExplorer(position, position);
    if (g_adventureExplorerCascadeStep < AdventureExplorerCascadeLimit)
    {
        ++g_adventureExplorerCascadeStep;
    }
    return 0;
}

int Script_SaveEdit(ScriptStack& stack)
{
    g_game->SaveGameArchive("Scenarios/DeoMap");
    return 0;
}
