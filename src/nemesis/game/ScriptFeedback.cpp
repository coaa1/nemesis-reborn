#include "game/ScriptFeedback.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"

namespace
{
const unsigned short kNoHolder = 0xffff;
const unsigned int kFeedbackBlockedUnitFlag = 0x01000000;

enum FeedbackScriptType
{
    FeedbackScriptVoid = 0,
    FeedbackScriptInteger = 1,
    FeedbackScriptPoint = 6,
    FeedbackScriptString = 11,
    FeedbackScriptUnit = 21
};

unsigned int ScriptCallbackId(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

CVXFeedback* AsFeedback(CVXMapObj* object)
{
    return object ? static_cast<CVXFeedback*>(object->CastTo(kFeedbackRuntimeClassName)) : nullptr;
}

struct OwnedFeedbackScriptString
{
    explicit OwnedFeedbackScriptString(ScriptString* string) : value(string)
    {
    }

    ~OwnedFeedbackScriptString()
    {
        ReleaseScriptString(value);
    }

    OwnedFeedbackScriptString(const OwnedFeedbackScriptString&) = delete;
    OwnedFeedbackScriptString& operator=(const OwnedFeedbackScriptString&) = delete;

    ScriptString* value;
};
}

int Script_CreateFeedback(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    OwnedFeedbackScriptString name(stack.PopString());
    if (!unit || unit->holderId != kNoHolder || unit->GetUnitFlags(kFeedbackBlockedUnitFlag))
    {
        return 0;
    }

    CVXMapObj* object = nullptr;
    g_objectClassRegistry->CreateObjectByName(name.value->text, &object);
    CVXFeedback* feedback = AsFeedback(object);
    if (!feedback)
    {
        ReportScriptError("No feedback class with name %s", name.value->text);
        return 0;
    }

    if (strcmp(name.value->text, kCurseFeedbackClassName) == 0)
    {
        feedback->isCurse = 1;
    }
    feedback->FollowObject(unit);
    return 0;
}

int Script_CreateFeedback_2(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    OwnedFeedbackScriptString name(stack.PopString());
    CVXMapObj* object;
    g_objectClassRegistry->CreateObjectByName(name.value->text, &object);
    if (!object)
    {
        ReportScriptError("No class with name %s", name.value->text);
        return 0;
    }

    object->SetPosition(&position, 1, 1);
    return 0;
}

int Script_CreateFeedback_3(ScriptStack& stack)
{
    unsigned int duration = stack.Pop<unsigned int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    OwnedFeedbackScriptString name(stack.PopString());
    if (!unit || unit->holderId != kNoHolder || unit->GetUnitFlags(kFeedbackBlockedUnitFlag))
    {
        return 0;
    }

    CVXMapObj* object = nullptr;
    g_objectClassRegistry->CreateObjectByName(name.value->text, &object);
    CVXFeedback* feedback = AsFeedback(object);
    if (!feedback)
    {
        ReportScriptError("No feedback class with name %s", name.value->text);
        return 0;
    }

    feedback->time_end = g_game->gameTime.gameTime + duration;
    if (strcmp(name.value->text, kCurseFeedbackClassName) == 0)
    {
        feedback->isCurse = 1;
    }
    feedback->FollowObject(unit);
    return 0;
}

int Script_CreateFeedback_4(ScriptStack& stack)
{
    const unsigned int duration = stack.Pop<unsigned int>();
    Point32 position = stack.Pop<Point32>();
    ScriptString* className = stack.PopString();

    CVXMapObj* object;
    g_objectClassRegistry->CreateObjectByName(className->text, &object);
    CObject* runtimeObject = object;
    CVXFeedback* feedback = runtimeObject
        ? static_cast<CVXFeedback*>(runtimeObject->CastTo(kFeedbackRuntimeClassName))
        : nullptr;

    if (feedback)
    {
        feedback->time_end = g_game->commandTime + duration;
        feedback->SetPosition(&position, 1, 1);
    }
    else
    {
        ReportScriptError("No class with name %s", className->text);
    }

    ReleaseScriptString(className);
    return 0;
}

int RegisterFeedbackScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackId(Script_CreateFeedback), "CreateFeedback",
        FeedbackScriptVoid, 2, FeedbackScriptString, FeedbackScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_CreateFeedback_2), "CreateFeedback",
        FeedbackScriptVoid, 2, FeedbackScriptString, FeedbackScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_CreateFeedback_3), "CreateFeedback",
        FeedbackScriptVoid, 3, FeedbackScriptString, FeedbackScriptUnit, FeedbackScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_CreateFeedback_4), "CreateFeedback",
        FeedbackScriptVoid, 3, FeedbackScriptString, FeedbackScriptPoint, FeedbackScriptInteger);
    return 0;
}
