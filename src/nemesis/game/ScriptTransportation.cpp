#include "game/ScriptTransportation.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/TownHall.h"
#include "game/Transportation.h"
#include "platform/CRuntime.h"
#include "ui/BasicGame.h"

#include "stl/string.h"

namespace
{
enum
{
    kNoInn = -1,
    kInnPathCapacity = 1024
};

enum
{
    InnLookupFailure = 3,
    noSelectedInn = -1,
    fallbackMapWidth = 640,
    fallbackMapHeight = 480,
    fallbackMapFormat = 3,
    fallbackMapOrientation = 1
};

stl::string GetInnKeyOrEmpty(int innId)
{
    if (innId == kNoInn)
    {
        return stl::string(kEmptyTextLiteral);
    }
    return GetInnKeyById(innId);
}

stl::string FindMapFolder(const char* displayName)
{
    for (const auto& map : g_game->mapNames)
    {
        if (map.second == displayName)
        {
            return map.first;
        }
    }
    return stl::string();
}

enum
{
    InvalidInnObject = 2,
    UnregisteredInnId = -1
};

stl::string GetRegisteredInnKeyOrEmpty(int innId)
{
    if (innId != UnregisteredInnId)
    {
        return GetInnKeyById(innId);
    }
    return stl::string("");
}

enum
{
    ScriptVoidType = 0,
    ScriptIntegerType = 1,
    ScriptStringType = 11,
    ScriptObjectType = 20
};

unsigned int NativeScriptCallback(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_GetInnState(ScriptStack& stack)
{
    ScriptString* innName = stack.PopString();
    ScriptString* mapName = stack.PopString();
    const stl::string mapFolder = FindMapFolder(mapName->text);
    if (mapFolder.empty())
    {
        ReportScriptError("GetInnState: Cannot find a map named %s", mapName->text);
        stack.Push<int>(InnLookupFailure);
        ReleaseScriptString(mapName);
        ReleaseScriptString(innName);
        return 0;
    }

    const stl::string innKey = FindInnKey(mapFolder, stl::string(innName->text));
    if (innKey.empty())
    {
        const stl::string description = stl::string(mapName->text) + ", " + innName->text;
        ReportScriptError("GetInnState called for nonexisting inn (%s)", description.c_str());
        stack.Push<int>(InnLookupFailure);
    }
    else
    {
        stack.Push<int>(GetInnState(innKey));
    }

    ReleaseScriptString(mapName);
    ReleaseScriptString(innName);
    return 0;
}

int Script_SetInnState(ScriptStack& stack)
{
    const int state = stack.Pop<int>();
    ScriptString* innName = stack.PopString();
    ScriptString* mapName = stack.PopString();
    const stl::string mapFolder = FindMapFolder(mapName->text);
    if (mapFolder.empty())
    {
        ReportScriptError("SetInnState: Cannot find a map named %s", mapName->text);
        ReleaseScriptString(mapName);
        ReleaseScriptString(innName);
        return 0;
    }

    const stl::string innKey = FindInnKey(mapFolder, stl::string(innName->text));
    if (innKey.empty())
    {
        const stl::string description = stl::string(mapName->text) + ", " + innName->text;
        ReportScriptError("SetInnState called for nonexisting inn (%s)", description.c_str());
    }
    else
    {
        SetInnState(innKey, state);
    }

    ReleaseScriptString(mapName);
    ReleaseScriptString(innName);
    return 0;
}

int Script_GetInnState_2(ScriptStack& stack)
{
    CVXTownHall* inn = stack.PopObject<CVXTownHall>();
    if (!inn)
    {
        ReportScriptError("The function 'GetInnState' called for an uninitialized or invalid object.");
        stack.Push<int>(InvalidInnObject);
        return 0;
    }
    if (!inn->definition->IsDerivedFromName("Inn"))
    {
        ReportScriptError("GetInnState called for object that is not an inn!");
        stack.Push<int>(InvalidInnObject);
        return 0;
    }

    stl::string key = GetRegisteredInnKeyOrEmpty(inn->innId);
    if (key.empty())
    {
        key = RegisterInn(inn);
    }
    const int state = GetInnState(key);
    stack.Push(state);
    return 0;
}

int Script_SetInnState_2(ScriptStack& stack)
{
    const int state = stack.Pop<int>();
    CVXTownHall* inn = stack.PopObject<CVXTownHall>();
    if (!inn)
    {
        ReportScriptError("The function 'SetInnState' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!inn->definition->IsDerivedFromName("Inn"))
    {
        ReportScriptError("SetInnState called for object that is not an inn!");
        return 0;
    }

    stl::string key = GetInnKeyOrEmpty(inn->innId);
    if (key.empty())
    {
        key = RegisterInn(inn);
    }
    SetInnState(key, state);
    return 0;
}

int RegisterInnStateScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, NativeScriptCallback(Script_GetInnState), "GetInnState",
                           ScriptIntegerType, 2, ScriptStringType, ScriptStringType);
    RegisterScriptFunction(registry, NativeScriptCallback(Script_SetInnState), "SetInnState",
                           ScriptVoidType, 3, ScriptStringType, ScriptStringType, ScriptIntegerType);
    RegisterScriptFunction(registry, NativeScriptCallback(Script_GetInnState_2), "GetInnState",
                           ScriptIntegerType, 1, ScriptObjectType);
    RegisterScriptFunction(registry, NativeScriptCallback(Script_SetInnState_2), "SetInnState",
                           ScriptVoidType, 2, ScriptObjectType, ScriptIntegerType);
    return 0;
}
