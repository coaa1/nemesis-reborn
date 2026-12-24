#include "game/ScriptHeroes.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Formation.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/vector.h"

namespace
{
enum
{
    kObjectListScriptValueType = 0x17,
    kHeroArmyScriptReferenceOffset = 0x15c,
    kNullScriptObjectHandle = 0xffff
};

enum
{
    ObjectListScriptType = 0x17,
    InvalidObjectHandle = 0xffff,
    HeroArmyReferenceOffset = 0x15c,
    FormationMoveAction = 3,
    ContinueFormationMoveFlag = 0x10000,
    ObjectFormationDestinationFlag = 0x400000,
    HolderShipRetryDelay = 100
};

#pragma pack(push, 1)
struct HeroArmyValue
{
    ScriptObjectReference reference;
    ScriptObjectList* list;
};
#pragma pack(pop)

enum ScriptValueType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPoint = 6,
    ScriptBoolean = 7,
    ScriptText = 11,
    ScriptObject = 20,
    ScriptObjectListValue = 23,
    ScriptHero = 24
};

const unsigned short InvalidHolderHandle = 0xffff;

bool CompareHeroClassNames(ScriptClassDefinition* left, ScriptClassDefinition* right)
{
    return left->className < right->className;
}

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_Hero_army(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    ScriptObjectReference reference;
    ScriptObjectList* army;

    if (hero)
    {
        reference.handle = hero->Handle;
        reference.offset = kHeroArmyScriptReferenceOffset;
        army = &hero->army;
    }
    else
    {
        ReportScriptError("The function 'Hero::army' called for an uninitialized or invalid object.");
        army = new ScriptObjectList();
        reference.handle = kNullScriptObjectHandle;
        reference.offset = 0;
    }

    ++army->referenceCount;
    stack.Push(reference);
    stack.Push(army);
    stack.PushCleanupRecord(kObjectListScriptValueType);
    return 0;
}

int Script_Hero_IsHeroArmyFull(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::IsHeroArmyFull' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    stack.Push(hero->army.objectIds.size() >= static_cast<unsigned int>(hero->maxarmy));
    return 0;
}

int Script_Hero_HasArmy(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::HasArmy' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    stack.Push(hero->army.objectIds.size() != 0);
    return 0;
}

int Script_Hero_FormSetupAndMoveToPoint(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<unsigned char>();
    int option = arguments.Pop<signed char>();
    int minimumRange = arguments.Pop<int>();
    int range = arguments.Pop<int>();
    Point32 destination = arguments.Pop<Point32>();
    ScriptStack referenceStack = arguments;
    ScriptObjectReference reference = referenceStack.Pop<ScriptObjectReference>();
    CVXHero* hero = arguments.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'FormSetupAndMoveTo(point)' called for an uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }
    if (hero->holderId != InvalidObjectHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(hero->holderId));
        if (holder->GetShip())
        {
            *g_scriptYieldDelay = HolderShipRetryDelay;
            return 1;
        }
        int delay = hero->ExitHolder(destination.x, destination.y);
        if (delay)
        {
            *g_scriptYieldDelay = delay;
            return 1;
        }
    }

    hero->log->InvokeRuntimePathOperation();
    DebugLogOutput* log = reinterpret_cast<DebugLogOutput*>(hero->log);
    DebugLogSection section;
    section.BeginSection(log);
    unsigned int loggedHandle = (reference.offset << 16) | static_cast<unsigned short>(hero->Handle);
    PrintIndentedDebugLog(log,
        "scHeroFormSetupAndMoveTo: %u(%s) - pt: %d,%d  range: %d  minrange: %d\n",
        loggedHandle, hero->definition->className.c_str(), destination.x, destination.y, range, minimumRange);
    Point32 position = hero->position;
    Point32 interpolatedY;
    int exactY = hero->GetInterpolatedPosition(&interpolatedY)->y;
    Point32 interpolatedX;
    int exactX = hero->GetInterpolatedPosition(&interpolatedX)->x;
    PrintIndentedDebugLog(log, "Hero now at - pt: %d,%d  exact pt: %d, %d\n",
        position.x, position.y, exactX, exactY);
    hero->SetPath(nullptr);
    if (!hero->formObject->ChangeDest(destination.x, destination.y, range, minimumRange, option))
    {
        PrintIndentedDebugLog(log, "unable to change dest\n");
    }
    else
    {
        hero->SetPath(new CVXPathRetry(hero));
        static_cast<CVXPathRetry*>(hero->path)->ResetPath(hero->formObject);
        hero->formObject->CreateNextSample();
        hero->action = FormationMoveAction;
        if (hero->IsAnimationFinished())
        {
            hero->ScheduleAnimationThread(1);
        }
    }
    stack = arguments;
    section.EndSection();
    return 0;
}

int Script_Hero_FormSetupAndMoveToObject(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<unsigned char>();
    int option = arguments.Pop<signed char>();
    int minimumRange = arguments.Pop<int>();
    int range = arguments.Pop<int>();
    CVXMapObj* target = arguments.PopObject<CVXMapObj>();
    CVXHero* hero = arguments.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'FormSetupAndMoveTo(object)' called for an uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }
    if (!target)
    {
        ReportScriptError("Parameter #3 in function 'FormSetupAndMoveTo(Object)' is uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }
    if (hero->holderId != InvalidObjectHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(hero->holderId));
        if (holder->GetShip())
        {
            *g_scriptYieldDelay = HolderShipRetryDelay;
            return 1;
        }
        int delay = hero->ExitHolder(target->position.x, target->position.y);
        if (delay)
        {
            *g_scriptYieldDelay = delay;
            return 1;
        }
    }
    hero->SetPath(nullptr);
    int destinationChanged;
    if (target->dwFlags & ObjectFormationDestinationFlag)
    {
        destinationChanged = hero->formObject->ChangeDestToObject(target, range, minimumRange, option);
    }
    else
    {
        int clearance = hero->formObject->GetRadius();
        clearance += target->definition->stepLength;
        destinationChanged = hero->formObject->ChangeDest(target->position.x, target->position.y,
            range + clearance, clearance, option);
    }
    if (!destinationChanged)
    {
        stack = arguments;
        return 0;
    }
    hero->SetPath(new CVXPathRetry(hero));
    static_cast<CVXPathRetry*>(hero->path)->ResetPath(hero->formObject);
    hero->formObject->CreateNextSample();
    hero->action = FormationMoveAction;
    if (hero->IsAnimationFinished())
    {
        hero->ScheduleAnimationThread(1);
    }
    stack = arguments;
    return 0;
}

int Script_Hero_FormKeepMoving(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool enabled = arguments.Pop<unsigned char>() != 0;
    unsigned int continuation = arguments.Pop<unsigned int>();
    CVXHero* hero = arguments.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::FormKeepMoving' called for an uninitialized or invalid object.");
        stack = arguments;
        return 0;
    }
    if (enabled)
    {
        hero->formObject->UpdateMove();
        hero->action = FormationMoveAction;
        if (hero->IsAnimationFinished())
        {
            hero->ScheduleAnimationThread(1);
        }
        hero->SetUnitFlags(ContinueFormationMoveFlag, 1);
        *g_scriptYieldDelay = continuation;
        return 1;
    }
    if (hero->path && static_cast<CVXPathRetry*>(hero->path)->HasReachedDestination())
    {
        hero->SetPath(nullptr);
    }
    hero->SetUnitFlags(ContinueFormationMoveFlag, 0);
    stack = arguments;
    return 0;
}

int Script_Hero_FormPathLeft(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    int remainingLength = 0;
    if (!hero)
    {
        ReportScriptError("The function 'Hero::FormPathLeft' called for an uninitialized or invalid object.");
    }
    else if (hero->formObject->path)
    {
        remainingLength = hero->formObject->path->GetRemainingLength();
    }
    stack.Push(remainingLength);
    return 0;
}

int Script_Hero_FormRadius(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::FormRadius' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }
    stack.Push(hero->formObject->GetRadius());
    return 0;
}

int Script_Hero_SetFormation(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::SetFormation' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!g_formationLibrary->FindFormation(name->text))
    {
        ReportScriptError("Hero::SetFormation - unknown formation name, check the spelling");
        ReleaseScriptString(name);
        return 0;
    }
    if (hero->formObject)
    {
        hero->formObject->SetShapeClass(name->text);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Hero_DetachArmy(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::DetachArmy' called for an uninitialized or invalid object.");
        return 0;
    }
    while (!hero->army.objectIds.empty())
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(hero->army.objectIds.front()));
        if (unit && unit->attachedHeroId == static_cast<unsigned short>(hero->Handle))
        {
            unit->DetachHero();
        }
        else
        {
            hero->army.objectIds.pop_front();
        }
    }
    return 0;
}

int Script_GetRandomHeroClass(ScriptStack& stack)
{
    int playerNumber = stack.Pop<int>();
    ScriptString* baseClassName = stack.PopString();
    DerivedClassCollector candidates;
    candidates.requiredBaseClassName = baseClassName->text;
    stl::deque<ScriptClassDefinition*> preferred;
    stl::vector<ScriptClassDefinition*> definitions;
    for (const auto& entry : g_objectClassRegistry->classes)
    {
        if (entry.first == entry.second->className)
            definitions.push_back(entry.second);
    }
    stl::sort(definitions.begin(), definitions.end(), CompareHeroClassNames);
    for (ScriptClassDefinition* definition : definitions)
        candidates.AppendMatchingDefinition(definition->className, definition);

    stl::deque<CVXMapObj*> existingHeroes;
    int playerIndex = static_cast<int>(static_cast<unsigned int>(playerNumber) - 1);
    PlayerState* player = playerIndex < 16 ? &g_game->players[playerIndex] : nullptr;
    unsigned int playerMask = player->playerMask;
    {
        RectangleArea area(g_world->bounds);
        g_world->CollectFilteredObjectsInArea(&existingHeroes, &area, playerMask, IsHeroObject, 0, playerIndex);
        stl::deque<CVXMapObj*> holders;
        g_world->CollectObjectsByFlagsInArea(&holders, &area, playerMask);
        for (CVXMapObj* object : holders)
        {
            CVXHolder* holder = static_cast<CVXHolder*>(static_cast<void*>(object));
            for (unsigned short handle : holder->containedUnits.objectIds)
            {
                CVXMapObj* contained = static_cast<CVXMapObj*>(ResolveHandle(handle));
                if (IsHeroObject(contained, 0))
                    existingHeroes.push_back(contained);
            }
        }
    }

    if (candidates.matchingDefinitions.empty())
    {
        ReportScriptError("No heroes found");
        ReleaseScriptString(baseClassName);
        return 0;
    }

    ScriptClassDefinition* selected = nullptr;
    for (ScriptClassDefinition* definition : candidates.matchingDefinitions)
    {
        selected = definition;
        if (!selected->HasEntityName())
            continue;

        bool used = false;
        for (CVXMapObj* object : existingHeroes)
        {
            if (!object)
                continue;
            CVXHero* hero = static_cast<CVXHero*>(object->CastTo(g_heroClassName));
            if (hero && static_cast<void*>(hero->definition) == selected)
            {
                selected = nullptr;
                used = true;
                break;
            }
        }
        if (!used && selected)
            preferred.push_back(selected);
    }

    if (!preferred.empty())
    {
        int index = g_game->randomGenerators[0].NextInt(0, preferred.size() - 1);
        selected = preferred[index];
    }
    else
    {
        do
        {
            int index = g_game->randomGenerators[0].NextInt(0, candidates.matchingDefinitions.size() - 1);
            selected = candidates.matchingDefinitions[index];
        } while (!selected->HasEntityName());
    }

    ReleaseScriptString(baseClassName);
    stack.Push(CreateScriptString(selected->className.c_str()));
    stack.PushCleanupRecord(ScriptText);
    return 0;
}

int Script_Hero_TimePastLastAttack(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::TimePastLastAttack' called for an uninitialized or invalid object.");
        stack.Push(g_game->commandTime);
        return 0;
    }
    stack.Push(g_game->commandTime - hero->lastAttackTime);
    return 0;
}

int Script_Hero_LastAttacker(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::LastAttacker' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }
    stack.PushHandle(hero->lastAttackerId);
    return 0;
}

int Script_Hero_CancelArmyBoard(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::CancelArmyBoard' called for an uninitialized or invalid object.");
        return 0;
    }
    hero->CancelArmyBoard();
    return 0;
}

int Script_Hero_IsArmyOutside(ScriptStack& stack)
{
    CVXHero* hero = stack.PopObject<CVXHero>();
    if (!hero)
    {
        ReportScriptError("The function 'Hero::IsArmyOutside' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }
    for (unsigned short handle : hero->army.objectIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(handle));
        if (unit && unit->holderId != InvalidHolderHandle)
        {
            stack.Push(false);
            return 0;
        }
    }
    stack.Push(true);
    return 0;
}

int RegisterHeroScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Hero_FormKeepMoving),
        "Hero::FormKeepMoving", 0, ScriptVoid, 2, ScriptHero, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Hero_FormSetupAndMoveToPoint),
        "Hero::FormSetupAndMoveTo", 0, ScriptVoid, 5, ScriptHero, ScriptPoint, ScriptInteger, ScriptInteger,
        ScriptBoolean);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Hero_FormSetupAndMoveToObject),
        "Hero::FormSetupAndMoveTo", 0, ScriptVoid, 5, ScriptHero, ScriptObject, ScriptInteger, ScriptInteger,
        ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_TimePastLastAttack),
        "Hero::TimePastLastAttack", ScriptInteger, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_LastAttacker),
        "Hero::LastAttacker", ScriptObject, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_army),
        "Hero::army", ScriptObjectListValue, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_IsHeroArmyFull),
        "Hero::IsHeroArmyFull", ScriptBoolean, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_FormRadius),
        "Hero::FormRadius", ScriptInteger, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_FormPathLeft),
        "Hero::FormPathLeft", ScriptInteger, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_HasArmy),
        "Hero::HasArmy", ScriptBoolean, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_SetFormation),
        "Hero::SetFormation", ScriptVoid, 2, ScriptHero, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_DetachArmy),
        "Hero::DetachArmy", ScriptVoid, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetRandomHeroClass),
        "GetRandomHeroClass", ScriptText, 2, ScriptText, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Hero_CancelArmyBoard),
        "Hero::CancelArmyBoard", ScriptVoid, 1, ScriptHero);
    return 0;
}
