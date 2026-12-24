#include "editor/ScriptTools.h"

#include "editor/BuildingImportDialog.h"
#include "editor/DecorImportDialog.h"
#include "editor/DialogEditor.h"
#include "editor/ScriptEditorWindow.h"
#include "editor/UnitImportDialog.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "ui/ScriptInterface.h"

namespace
{
enum ScriptBindingType
{
    ScriptVoid = 0,
    ScriptStringArgument = 11
};

const unsigned char voidSignature[] = "void";

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_bi(ScriptStack& stack)
{
    if (g_editorMode)
    {
        new BuildingImportDialog;
    }
    return 0;
}

int Script_di(ScriptStack& stack)
{
    if (g_editorMode)
    {
        new DecorImportDialog;
    }
    return 0;
}

int Script_DialogEditor(ScriptStack& stack)
{
    new DialogEditor(g_uiRootWindow, "EditorIni/");
    return 0;
}

int Script_DialogEditor_2(ScriptStack& stack)
{
    ScriptString* directory = stack.PopString();
    new DialogEditor(g_uiRootWindow, directory->text);
    ReleaseScriptString(directory);
    return 0;
}

int RegisterDialogEditorScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DialogEditor),
                           "_DialogEditor", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_DialogEditor_2),
                           "_DialogEditor", ScriptVoid, 1, ScriptStringArgument);
    registry->RegisterFunctionFromSignature(ScriptCallbackAddress(Script_DialogEditor), "_de", voidSignature);
    return 0;
}

int Script_ScriptEditor(ScriptStack& stack)
{
    new ScriptEditorWindow(g_uiRootWindow, "data/subai");
    return 0;
}

int Script_ScriptEditor_2(ScriptStack& stack)
{
    ScriptString* searchPath = stack.PopString();
    new ScriptEditorWindow(g_uiRootWindow, searchPath->text);
    ReleaseScriptString(searchPath);
    return 0;
}

int RegisterScriptEditorFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ScriptEditor),
                           "_ScriptEditor", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ScriptEditor_2),
                           "_ScriptEditor", ScriptVoid, 1, ScriptStringArgument);
    return 0;
}

int Script_ui(ScriptStack& stack)
{
    if (!g_editorMode)
    {
        return 0;
    }

    new UnitImportDialog;
    return 0;
}

int RegisterEditorToolScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ui), "_ui", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_di), "_di", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_bi), "_bi", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NothingToDo), "_itools", ScriptVoid, 0);
    return 0;
}
