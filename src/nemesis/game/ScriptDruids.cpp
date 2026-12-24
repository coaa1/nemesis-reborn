#include "game/ScriptDruids.h"

#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/Building.h"
#include "game/Druid.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"

namespace
{
constexpr const char* InvalidDruidMessage =
    "The function 'Druid::FindUnit2HTL' called for an uninitialized or invalid object.";

#pragma pack(push, 1)
struct DruidUnitSelectionContext
{
    unsigned char mode;
    unsigned char reserved;
    CVXDruid* druid;
};
#pragma pack(pop)

enum DruidScriptValueType
{
    DruidScriptVoid = 0,
    DruidScriptInteger = 1,
    DruidScriptUnit = 0x15,
    DruidScriptBuilding = 0x16,
    DruidScriptDruid = 0x23
};

const unsigned int JupiterAngerTargetFlag = 0x400000;

unsigned int DruidScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_Druid_FindUnit2HTL(ScriptStack& stack)
{
    int mode = stack.Pop<int>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    if (!druid)
    {
        ReportScriptError(InvalidDruidMessage);
        stack.PushNullObject();
        return 0;
    }

    unsigned short unitHandle;
    stack.PushHandle(*FindDruidUnit2HTL(&unitHandle, mode, druid, druid->sight));
    return 0;
}

int Script_Druid_FindUnit2HTL_2(ScriptStack& stack)
{
    unsigned int range = stack.Pop<unsigned int>();
    int mode = stack.Pop<int>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    if (!druid)
    {
        ReportScriptError(InvalidDruidMessage);
        stack.PushNullObject();
        return 0;
    }

    unsigned short unitHandle;
    stack.PushHandle(*FindDruidUnit2HTL(&unitHandle, mode, druid, range));
    return 0;
}

int Script_Druid_FindUnitBelowILevel(ScriptStack& stack)
{
    int levelLimit = stack.Pop<int>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    if (!druid)
    {
        ReportScriptError("The function 'Druid::FindUnitBelowILevel' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    unsigned short unitHandle;
    unsigned short* foundHandle = FindDruidUnitBelowILevel(&unitHandle, levelLimit, druid, druid->sight);
    stack.PushHandle(*foundHandle);
    return 0;
}

int Script_Druid_FindUnitBelowILevel_2(ScriptStack& stack)
{
    unsigned int range = stack.Pop<unsigned int>();
    int levelLimit = stack.Pop<int>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    if (!druid)
    {
        ReportScriptError("The function 'Druid::FindUnitBelowILevel' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    unsigned short unitHandle;
    unsigned short* foundHandle = FindDruidUnitBelowILevel(&unitHandle, levelLimit, druid, range);
    stack.PushHandle(*foundHandle);
    return 0;
}

int Script_Druid_SetStonehenge(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    if (!druid)
    {
        ReportScriptError("The function 'Druid::SetStonehenge' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!building)
    {
        ReportScriptError("Parameter #1 in function 'Druid::SetStonehenge' is uninitialized or invalid object.");
        return 0;
    }

    druid->stonehengeId = building->Handle;
    return 0;
}

int Script_Druid_GetJupiterAngerTarget(ScriptStack& stack)
{
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    CVXUnit* target = static_cast<CVXUnit*>(ResolveHandle(druid->jupiterAngerTargetId));
    if (!target || !(target->dwFlags & JupiterAngerTargetFlag))
    {
        stack.PushNullObject();
        return 0;
    }

    unsigned short targetHandle;
    stack.PushHandle(*AllocateAsyncHandle(&targetHandle, target));
    return 0;
}

int Script_Druid_SetJupiterAngerTarget(ScriptStack& stack)
{
    CVXUnit* target = stack.PopObject<CVXUnit>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    druid->jupiterAngerTargetId = target->Handle;
    return 0;
}

int RegisterDruidScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_FindUnit2HTL),
                           "Druid::FindUnit2HTL", DruidScriptUnit, 2, DruidScriptDruid, DruidScriptInteger);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_FindUnit2HTL_2),
                           "Druid::FindUnit2HTL", DruidScriptUnit, 3,
                           DruidScriptDruid, DruidScriptInteger, DruidScriptInteger);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_FindUnitBelowILevel),
                           "Druid::FindUnitBelowILevel", DruidScriptUnit, 2, DruidScriptDruid, DruidScriptInteger);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_FindUnitBelowILevel_2),
                           "Druid::FindUnitBelowILevel", DruidScriptUnit, 3,
                           DruidScriptDruid, DruidScriptInteger, DruidScriptInteger);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_SetStonehenge),
                           "Druid::SetStonehenge", DruidScriptVoid, 2, DruidScriptDruid, DruidScriptBuilding);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_GetJupiterAngerTarget),
                           "Druid::GetJupiterAngerTarget", DruidScriptUnit, 1, DruidScriptDruid);
    RegisterScriptFunction(registry, DruidScriptCallbackAddress(Script_Druid_SetJupiterAngerTarget),
                           "Druid::SetJupiterAngerTarget", DruidScriptVoid, 2, DruidScriptDruid, DruidScriptUnit);
    return 0;
}
