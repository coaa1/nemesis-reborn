#include "game/ScriptSacrifice.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/Druid.h"
#include "game/PlayerStatistics.h"
#include "game/Sacrifice.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptWaits.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"

#include "stl/deque.h"

namespace
{
enum SacrificeScriptType
{
    SacrificeScriptVoid = 0,
    SacrificeScriptInteger = 1,
    SacrificeScriptBoolean = 7,
    SacrificeScriptObjectList = 0x17,
    SacrificeScriptDruid = 0x23,
    SacrificeScriptSacrifice = 0x27
};

const unsigned int kMistTargetUnitFlag = 0x400000;
const unsigned short kNullObjectHandle = 0xffff;

unsigned int ScriptCallbackAddress(int (__cdecl *callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int ScriptConsumeDruidHealthOrYield(ScriptStack& stack)
{
    ScriptStack savedStack = stack;
    unsigned char enabled = stack.Pop<unsigned char>();
    unsigned char wait = stack.Pop<unsigned char>();
    int elapsedMilliseconds = stack.Pop<int>();
    int amount = stack.Pop<int>();
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (wait && enabled)
    {
        *g_scriptYieldDelay = elapsedMilliseconds;
        stack = savedStack;
        return 1;
    }

    stack.Push(sacrifice->ConsumeDruidHealth(amount, elapsedMilliseconds));
    return 0;
}

int Script_Sacrifice_AddDruid(ScriptStack& stack)
{
    unsigned int duration = stack.Pop<unsigned int>();
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::AddUnit' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    bool added = sacrifice->AddDruid(druid, sacrifice->threadManager->currentTime + duration) != 0;
    stack.Push(added);
    return 0;
}

int Script_Sacrifice_RemoveDruid(ScriptStack& stack)
{
    CVXDruid* druid = stack.PopObject<CVXDruid>();
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::RemoveUnit' called for an uninitialized or invalid object.");
        return 0;
    }

    sacrifice->RemoveDruid(druid);
    return 0;
}

int Script_Sacrifice_IsEmpty(ScriptStack& stack)
{
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::IsEmpty' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }

    stack.Push(sacrifice->empty != 0);
    return 0;
}

int Script_Sacrifice_MistAction(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::MistAction' called for an uninitialized or invalid object.");
        return 0;
    }

    stl::deque<CVXMapObj*> objects;
    Point32 center = sacrifice->position;
    g_world->CollectObjectsInCircle(&objects, &center, sacrifice->range, ~0u, IsLivingUnit, 0, 0);
    for (CVXMapObj* object : objects)
    {
        if (!object || !(object->dwFlags & kMistTargetUnitFlag))
        {
            continue;
        }

        CVXUnit* target = static_cast<CVXUnit*>(object);
        void* assignedSacrifice = ResolveHandle(target->damage_magic);
        if (assignedSacrifice && assignedSacrifice != sacrifice)
        {
            continue;
        }

        target->ScheduleDamageMagicReset();
        target->damage_magic = sacrifice->Handle;
        target->ApplyDamage(amount);

        PlayerGameStatistics* statistics =
            g_game->gameStatistics.GetActivePlayerStatistics(sacrifice->player->playerIndex);
        statistics->damageInflicted += amount;
        statistics = g_game->gameStatistics.GetActivePlayerStatistics(target->player->playerIndex);
        statistics->damageTaken += amount;
    }
    return 0;
}

int Script_Sacrifice_IsInvisibility(ScriptStack& stack)
{
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::IsInvisibility' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    stack.Push(_stricmp(sacrifice->definition->className.c_str(), "Hide") == 0);
    return 0;
}

int Script_Sacrifice_Druids(ScriptStack& stack)
{
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    ScriptObjectList* list = new ScriptObjectList();
    for (const SacrificeUnitTime& druid : sacrifice->druids)
    {
        list->objectIds.push_back(druid.unitId);
    }

    ++list->referenceCount;
    stack.PushHandle(kNullObjectHandle);
    stack.Push(list);
    stack.PushCleanupRecord(SacrificeScriptObjectList);
    return 0;
}

int Script_Sacrifice_UpdateCoverOfMercy(ScriptStack& stack)
{
    CVXSacrifice* sacrifice = stack.PopObject<CVXSacrifice>();
    if (!sacrifice)
    {
        ReportScriptError("The function 'Sacrifice::UpdateCoverOfMercy' called for an uninitialized or invalid object.");
        return 0;
    }

    CObject* object = sacrifice;
    if (!object)
    {
        return 0;
    }

    CVXProtectiveSacrifice* protectiveSacrifice =
        static_cast<CVXProtectiveSacrifice*>(object->CastTo(g_cvxProtectiveSacrificeClassName));
    if (protectiveSacrifice)
    {
        protectiveSacrifice->UpdateCoverOfMercy();
    }
    return 0;
}

int RegisterSacrificeScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_AddDruid),
                           "Sacrifice::AddDruid", SacrificeScriptBoolean, 3,
                           SacrificeScriptSacrifice, SacrificeScriptDruid, SacrificeScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_RemoveDruid),
                           "Sacrifice::RemoveDruid", SacrificeScriptVoid, 2, SacrificeScriptSacrifice, SacrificeScriptDruid);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(ScriptConsumeDruidHealthOrYield),
                           "Sacrifice::Consume", 0, SacrificeScriptInteger, 4,
                                 SacrificeScriptSacrifice, SacrificeScriptInteger,
                                 SacrificeScriptInteger, SacrificeScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_IsEmpty),
                           "Sacrifice::IsEmpty", SacrificeScriptBoolean, 1, SacrificeScriptSacrifice);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_MistAction),
                           "Sacrifice::MistAction", SacrificeScriptVoid, 2, SacrificeScriptSacrifice, SacrificeScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_IsInvisibility),
                           "Sacrifice::IsInvisibility", SacrificeScriptBoolean, 1, SacrificeScriptSacrifice);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_Druids),
                           "Sacrifice::Druids", SacrificeScriptObjectList, 1, SacrificeScriptSacrifice);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Sacrifice_UpdateCoverOfMercy),
                           "Sacrifice::UpdateCoverOfMercy", SacrificeScriptVoid, 1, SacrificeScriptSacrifice);
    return 0;
}
