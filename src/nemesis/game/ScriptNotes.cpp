#include "game/ScriptNotes.h"

#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/MapNotes.h"
#include "ui/ScriptInterface.h"

#include "stl/string.h"

namespace
{
enum NoteScriptType
{
    NoteScriptVoid = 0,
    NoteScriptBool = 7,
    NoteScriptString = 11
};

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_GiveNote(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    g_activeNotes->GiveNote(stl::string(name->text), false);
    ReleaseScriptString(name);
    return 0;
}

int Script_RemoveNote(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    g_activeNotes->RemoveNote(stl::string(name->text));
    ReleaseScriptString(name);
    return 0;
}

int Script_ClearNotes(ScriptStack& stack)
{
    g_activeNotes->notes.clear();
    return 0;
}

int Script_IsNoteActive(ScriptStack& stack)
{
    ScriptString* argument = stack.PopString();
    bool active;
    {
        stl::string name(argument->text);
        active = g_activeNotes->notes.find(name) != g_activeNotes->notes.end();
        stack.Push<bool>(active);
    }
    ReleaseScriptString(argument);
    return 0;
}

int RegisterNoteScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GiveNote),
        "GiveNote", NoteScriptVoid, 1, NoteScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_RemoveNote),
        "RemoveNote", NoteScriptVoid, 1, NoteScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ShowNotes),
        "ShowNotes", NoteScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ClearNotes),
        "ClearNotes", NoteScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_IsNoteActive),
        "IsNoteActive", NoteScriptBool, 1, NoteScriptString);
    return 0;
}
