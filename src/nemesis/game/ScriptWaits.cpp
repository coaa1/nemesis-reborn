#include "game/ScriptWaits.h"

#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/MapNotes.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/WaitManager.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int MinimumQueryWait = 100;

int LimitWaitToTimeout(int delay, int& remaining)
{
    if (remaining >= 0)
    {
        if (delay >= remaining)
            delay = remaining;
        remaining -= delay;
        if (remaining < 0)
        {
            delay += remaining;
            remaining = 0;
        }
    }
    return delay;
}

int QueryWaitDelay(CVXAQuery* query)
{
    unsigned int now = g_game->commandTime;
    int delay = static_cast<int>(query->GetNextRefresh() - now);
    return delay <= MinimumQueryWait ? MinimumQueryWait : delay;
}

bool HaveOnlyIdleObjects(ScriptObjectList* objects)
{
    if (objects->objectIds.empty())
        return false;
    for (unsigned short identifier : objects->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(identifier));
        if (object && strcmp(object->method.c_str(), "idle") != 0 && strcmp(object->method.c_str(), "standstill") != 0)
            return false;
    }
    return true;
}

const int kSettlementPollDelay = 1000;
const int kEnvironmentPollDelay = 2000;
const int kConversationPollDelay = 1000;
const int kNotePollDelay = 2000;
const unsigned short kNullObjectHandle = 0xffff;
const int kReadyWaitStatus = 1;

int ConsumeWaitTime(int& remaining, int pollDelay)
{
    if (remaining < 0)
    {
        return pollDelay;
    }

    int delay = stl::min(remaining, pollDelay);
    remaining -= delay;
    return delay;
}

int YieldWait(int delay)
{
    *g_scriptYieldDelay = delay;
    return 1;
}

int CompleteWait(ScriptStack& stack, const ScriptStack& arguments, bool completed)
{
    stack = arguments;
    stack.Push<bool>(completed);
    return 0;
}

void ReleaseWaitQueries(CVXAQuery* targetQuery, CVXAQuery* sourceQuery)
{
    if (targetQuery)
    {
        targetQuery->Release();
    }
    if (sourceQuery)
    {
        sourceQuery->Release();
    }
}

void StoreWaitObject(ScriptObjectReference& reference, unsigned short handle)
{
    reference.handle = handle;
    reference.offset = 0;
}

int WaitForNoteState(ScriptStack& stack, bool waitForPresence, const char* invalidNameMessage)
{
    ScriptStack arguments = stack;
    arguments.Pop<unsigned char>();
    int& remaining = *arguments.PopStorage<int>();
    ScriptString* name = arguments.PopString();

    if (!name || !name->text[0])
    {
        ReportScriptError(invalidNameMessage);
        ReleaseScriptString(name);
        return CompleteWait(stack, arguments, true);
    }

    bool present = FindNoteDefinition(stl::string(name->text)) != nullptr;
    if (present == waitForPresence)
    {
        ReleaseScriptString(name);
        return CompleteWait(stack, arguments, true);
    }

    int delay = ConsumeWaitTime(remaining, kNotePollDelay);
    if (delay <= 0)
    {
        ReleaseScriptString(name);
        return CompleteWait(stack, arguments, false);
    }

    return YieldWait(delay);
}

int FindSettlementIndex(const char* name)
{
    const stl::vector<CVXSettlement*>& settlements = g_world->settlements;
    for (unsigned int index = 0; index < settlements.size(); ++index)
    {
        const CVXSettlement* settlement = settlements[index];
        if (settlement && strcmp(settlement->name.c_str(), name) == 0)
        {
            return static_cast<int>(index);
        }
    }

    return static_cast<int>(settlements.size());
}

enum
{
    kMaxEnvironmentPollDelay = 2000,
    kMinQueryPollDelay = 100
};

// Takes up to `delay` from the time left and returns what was taken. A negative time left means no limit.
int TakeWaitDelay(int& remaining, int delay)
{
    if (remaining < 0)
        return delay;

    delay = stl::min(delay, remaining);
    remaining -= delay;
    return delay;
}

int ReturnWaitResult(ScriptStack& stack, const ScriptStack& arguments, bool succeeded)
{
    stack = arguments;
    stack.Push(succeeded);
    return 0;
}

int GetQueryPollDelay(CVXAQuery* query)
{
    int currentTime = g_game->commandTime;
    int delay = static_cast<int>(query->GetNextRefresh()) - currentTime;
    return stl::max<int>(delay, kMinQueryPollDelay);
}

constexpr int ConversationPollDelay = 1000;
constexpr int ConversationSetupDelay = 300;
constexpr int ReadyWaitStatus = 1;
constexpr int SettlementCaptureLatentParameter = 4;
constexpr unsigned short InvalidWaitObject = 0xffff;

enum ScriptWaitType
{
    NoScriptResult = 0,
    ScriptInteger = 1,
    ScriptBoolean = 7,
    ScriptText = 0xb,
    ScriptObject = 0x14,
    ScriptQuery = 0x20,
    ScriptObjectOutput = 0x114
};

template<class Callback>
static unsigned int ScriptCallbackAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int WaitIdle(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int& remaining = *stack.PopStorage<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("WaitIdle: Called for invalid or uninitialized query");
        stack.Push(true);
        return 0;
    }
    if (HaveOnlyIdleObjects(query->GetResults()))
    {
        query->Release();
        stack.Push(true);
        return 0;
    }
    int delay = LimitWaitToTimeout(QueryWaitDelay(query), remaining);
    if (delay > 0)
    {
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    query->Release();
    stack.Push(false);
    return 0;
}

int WaitObjInQuery(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int& remaining = *stack.PopStorage<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    ScriptObjectReference object = stack.Pop<ScriptObjectReference>();
    if (!query)
    {
        ReportScriptError("WaitObjInQuery: called for invalid query");
        stack.Push(true);
        return 0;
    }
    if (query->ContainsObject(&object.handle))
    {
        query->Release();
        stack.Push(true);
        return 0;
    }
    int delay = LimitWaitToTimeout(QueryWaitDelay(query), remaining);
    if (delay > 0)
    {
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    query->Release();
    stack.Push(false);
    return 0;
}

int WaitQueryCountBetween(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int& remaining = *stack.PopStorage<int>();
    int maximum = stack.Pop<int>();
    int minimum = stack.Pop<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("WaitQueryCountBetween called for invalid query");
        stack.Push(true);
        return 0;
    }
    int count = static_cast<int>(query->GetResults()->objectIds.size());
    if ((count <= maximum || maximum < 0) && count >= minimum)
    {
        query->Release();
        stack.Push(true);
        return 0;
    }
    int delay = LimitWaitToTimeout(QueryWaitDelay(query), remaining);
    if (delay > 0)
    {
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    query->Release();
    stack.Push(false);
    return 0;
}

int WaitCommonObjects(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int& remaining = *stack.PopStorage<int>();
    stack.PopCleanupRecord();
    CVXAQuery* second = stack.PopObject<CVXAQuery>();
    stack.PopCleanupRecord();
    CVXAQuery* first = stack.PopObject<CVXAQuery>();
    bool satisfied = true;
    if (!first || !second)
    {
        ReportScriptError("WaitCommonObjects called for invalid query");
        if (first)
            first->Release();
        if (second)
            second->Release();
        stack.Push(true);
        return 0;
    }
    bool common = false;
    ScriptObjectList* objects = first->GetResults();
    for (unsigned short& identifier : objects->objectIds)
    {
        if (second->ContainsObject(&identifier))
        {
            common = true;
            break;
        }
    }
    if (!common)
    {
        unsigned int now = g_game->commandTime;
        int firstDelay = static_cast<int>(first->GetNextRefresh() - now);
        now = g_game->commandTime;
        int delay = static_cast<int>(second->GetNextRefresh() - now);
        if (firstDelay < delay)
            delay = firstDelay;
        if (delay <= MinimumQueryWait)
            delay = MinimumQueryWait;
        delay = LimitWaitToTimeout(delay, remaining);
        if (delay > 0)
        {
            *g_scriptYieldDelay = delay;
            stack = suspendedStack;
            return 1;
        }
        satisfied = false;
    }
    first->Release();
    second->Release();
    stack.Push(satisfied);
    return 0;
}

int Script_WaitQueryAggregatePercentageBetween(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int& remaining = *stack.PopStorage<int>();
    int maximum = stack.Pop<int>();
    int minimum = stack.Pop<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("WaitQueryCountBetween called for invalid query");
        stack.Push(true);
        return 0;
    }
    int health = 0;
    int maximumHealth = 0;
    ScriptObjectList* objects = query->GetResults();
    for (unsigned short identifier : objects->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(identifier));
        if (object)
        {
            maximumHealth += object->maxhealth;
            health += object->health;
        }
    }
    int percentage = health == maximumHealth ? 100 :
        static_cast<int>(static_cast<unsigned int>(health) * 100u) / maximumHealth;
    if (percentage <= maximum && percentage >= minimum)
    {
        query->Release();
        stack.Push(true);
        return 0;
    }
    int delay = LimitWaitToTimeout(QueryWaitDelay(query), remaining);
    if (delay > 0)
    {
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    query->Release();
    stack.Push(false);
    return 0;
}

int WaitSettlementCapture(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool resolveName = arguments.Pop<unsigned char>() != 0;
    int& settlementIndex = *arguments.PopStorage<int>();
    int& remaining = *arguments.PopStorage<int>();
    unsigned int playerNumber = arguments.Pop<unsigned int>();
    ScriptString* settlementName = arguments.PopString();

    if (resolveName)
    {
        settlementIndex = FindSettlementIndex(settlementName->text);
    }

    if (settlementIndex < 0 || settlementIndex >= static_cast<int>(g_world->settlements.size()) ||
        !g_world->settlements[settlementIndex])
    {
        ReportScriptError("WaitSettlementCapture called for invalid settlement");
        ReleaseScriptString(settlementName);
        return CompleteWait(stack, arguments, true);
    }

    if (g_world->settlements[settlementIndex]->player->playerIndex == playerNumber - 1u)
    {
        ReleaseScriptString(settlementName);
        return CompleteWait(stack, arguments, true);
    }

    int delay = ConsumeWaitTime(remaining, kSettlementPollDelay);
    if (delay <= 0)
    {
        ReleaseScriptString(settlementName);
        return CompleteWait(stack, arguments, false);
    }

    return YieldWait(delay);
}

int WaitEnvStringEqual(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<bool>();
    int& remaining = *arguments.PopStorage<int>();
    ScriptString* value = arguments.PopString();
    ScriptString* key = arguments.PopString();

    bool succeeded = true;
    if (!value || !key || !key->text[0])
    {
        ReportScriptError("WaitEnvStringEqual: invalid environment key or value");
    }
    else if (strcmp(g_environment->GetString(key->text).c_str(), value->text) != 0)
    {
        int delay = TakeWaitDelay(remaining, kMaxEnvironmentPollDelay);
        if (delay > 0)
            return YieldWait(delay);
        succeeded = false;
    }

    ReleaseScriptString(value);
    ReleaseScriptString(key);
    return ReturnWaitResult(stack, arguments, succeeded);
}

int WaitEnvIntBetween(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<unsigned char>();
    int& remaining = *arguments.PopStorage<int>();
    int maximum = arguments.Pop<int>();
    int minimum = arguments.Pop<int>();
    ScriptString* key = arguments.PopString();
    bool completed = true;

    if (!key)
    {
        ReportScriptError("WaitEnvIntBetween: invalid environment key");
    }
    else
    {
        int value = g_environment->GetInt(key->text);
        if (!((value <= maximum || maximum < 0) && value >= minimum))
        {
            int delay = ConsumeWaitTime(remaining, kEnvironmentPollDelay);
            if (delay > 0)
            {
                return YieldWait(delay);
            }
            completed = false;
        }
    }

    ReleaseScriptString(key);
    return CompleteWait(stack, arguments, completed);
}

int WaitAddNote(ScriptStack& stack)
{
    return WaitForNoteState(stack, true, "WaitAddNote: invalid or empty note name");
}

int Script_WaitRemoveNote(ScriptStack& stack)
{
    return WaitForNoteState(stack, false, "WaitRemoveNote called with invalid or empty note name");
}

int Script_WaitConvRequestForQueries(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool startRequest = arguments.Pop<unsigned char>() != 0;
    ScriptObjectReference* secondObjectResult = arguments.PopObject<ScriptObjectReference>();
    ScriptObjectReference* firstObjectResult = arguments.PopObject<ScriptObjectReference>();
    int& remaining = *arguments.PopStorage<int>();
    arguments.PopCleanupRecord();
    CVXAQuery* targetQuery = arguments.PopObject<CVXAQuery>();
    arguments.PopCleanupRecord();
    CVXAQuery* sourceQuery = arguments.PopObject<CVXAQuery>();

    if (!targetQuery || !sourceQuery)
    {
        ReportScriptError("WaitConvRequest called for invalid query");
        ReleaseWaitQueries(targetQuery, sourceQuery);
        return CompleteWait(stack, arguments, true);
    }

    if (startRequest)
    {
        unsigned short sourceId = sourceQuery->Handle;
        unsigned short targetId = targetQuery->Handle;
        g_waitManager->AddObjectPairRule(&sourceId, &targetId);
    }

    unsigned short sourceId = sourceQuery->Handle;
    unsigned short targetId = targetQuery->Handle;
    unsigned short sourceObjectHandle = kNullObjectHandle;
    unsigned short targetObjectHandle = kNullObjectHandle;
    int status = g_waitManager->GetWaitStatus(&sourceId, &targetId, &sourceObjectHandle, &targetObjectHandle);
    bool completed = status == kReadyWaitStatus;
    if (!completed)
    {
        int delay = ConsumeWaitTime(remaining, kConversationPollDelay);
        if (delay > 0)
        {
            return YieldWait(delay);
        }
    }

    short sourceRule = static_cast<short>(sourceQuery->Handle);
    short targetRule = static_cast<short>(targetQuery->Handle);
    g_waitManager->EraseFirstMatchingShortPair(&sourceRule, &targetRule);

    StoreWaitObject(*firstObjectResult, completed ? sourceObjectHandle : kNullObjectHandle);
    StoreWaitObject(*secondObjectResult, completed ? targetObjectHandle : kNullObjectHandle);
    ReleaseWaitQueries(targetQuery, sourceQuery);
    return CompleteWait(stack, arguments, completed);
}

int Script_WaitEmptyQuery(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<bool>();
    int& remaining = *arguments.PopStorage<int>();
    arguments.PopCleanupRecord();
    CVXAQuery* query = arguments.PopObject<CVXAQuery>();

    if (!query)
    {
        ReportScriptError("WaitEmptyQuery called for invalid query");
        return ReturnWaitResult(stack, arguments, true);
    }

    if (query->IsResultEmpty())
    {
        query->Release();
        return ReturnWaitResult(stack, arguments, true);
    }

    int delay = TakeWaitDelay(remaining, GetQueryPollDelay(query));
    if (delay <= 0)
    {
        query->Release();
        return ReturnWaitResult(stack, arguments, false);
    }

    return YieldWait(delay);
}

int Script_WaitNonEmptyQuery(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<bool>();
    int& remaining = *arguments.PopStorage<int>();
    arguments.PopCleanupRecord();
    CVXAQuery* query = arguments.PopObject<CVXAQuery>();

    if (!query)
    {
        ReportScriptError("WaitNonEmptyQuery called with invalid query");
        return ReturnWaitResult(stack, arguments, true);
    }

    if (!query->IsResultEmpty())
    {
        query->Release();
        return ReturnWaitResult(stack, arguments, true);
    }

    int delay = TakeWaitDelay(remaining, GetQueryPollDelay(query));
    if (delay <= 0)
    {
        query->Release();
        return ReturnWaitResult(stack, arguments, false);
    }

    return YieldWait(delay);
}

int Script_WaitConvRequestForObjects(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool begin = arguments.Pop<bool>();
    int* remaining = arguments.PopStorage<int>();
    CHandleObject* first = arguments.PopObject<CHandleObject>();
    ScriptStack secondArgument = arguments;
    ScriptObjectReference objectSource = secondArgument.Pop<ScriptObjectReference>();
    CHandleObject* second = arguments.PopObject<CHandleObject>();
    bool haveObjects = first && second;

    if (haveObjects)
    {
        if (begin)
        {
            unsigned short firstId = first->Handle;
            unsigned short secondId = second->Handle;
            g_waitManager->AddObjectPairRule(&secondId, &firstId);
        }

        unsigned short secondId = second->Handle;
        objectSource.handle = InvalidWaitObject;
        unsigned short objectTarget = InvalidWaitObject;
        unsigned short firstId = first->Handle;
        int status = g_waitManager->GetWaitStatus(&secondId, &firstId, &objectSource.handle, &objectTarget);
        if (status == ReadyWaitStatus)
        {
            short secondId = second->Handle;
            short firstId = first->Handle;
            g_waitManager->EraseFirstMatchingShortPair(&secondId, &firstId);
            stack = arguments;
            stack.Push<bool>(true);
            return 0;
        }
    }

    int delay = *remaining;
    if (delay < 0)
    {
        delay = ConversationPollDelay;
    }
    else
    {
        if (delay > ConversationPollDelay)
        {
            delay = ConversationPollDelay;
        }
        *remaining -= delay;
        if (*remaining < 0)
        {
            delay += *remaining;
            *remaining = 0;
        }
        if (delay <= 0)
        {
            if (haveObjects)
            {
                short secondId = second->Handle;
                short firstId = first->Handle;
                g_waitManager->EraseFirstMatchingShortPair(&secondId, &firstId);
            }
            stack = arguments;
            stack.Push<bool>(false);
            return 0;
        }
    }

    *g_scriptYieldDelay = delay;
    return 1;
}

int Script_EndConvSetup(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool useAlternate = arguments.Pop<bool>();
    ScriptObjectReference second = arguments.Pop<ScriptObjectReference>();
    ScriptObjectReference first = arguments.Pop<ScriptObjectReference>();
    *g_scriptYieldDelay = ConversationSetupDelay;
    if (useAlternate && g_waitManager->AllowWaitForObjects(&first.handle, &second.handle) != 0)
    {
        return 1;
    }
    return (g_waitManager->HasNoReadyWaitForObjects(&first.handle, &second.handle) != 0) + 1;
}

int RegisterScriptWaitFunctions(ScriptBindingRegistry* registry)
{
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitIdle),
        "WaitIdle", 0, ScriptBoolean, 2, ScriptQuery, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitObjInQuery),
        "WaitObjInQuery", 0, ScriptBoolean, 3, ScriptObject, ScriptQuery, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitQueryCountBetween),
        "WaitQueryCountBetween", 0, ScriptBoolean, 4, ScriptQuery, ScriptInteger, ScriptInteger, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitCommonObjects),
        "WaitCommonObjects", 0, ScriptBoolean, 3, ScriptQuery, ScriptQuery, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitQueryAggregatePercentageBetween),
        "WaitHealthBetween", 0, ScriptBoolean, 4, ScriptQuery, ScriptInteger, ScriptInteger, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitSettlementCapture),
        "WaitSettlementCapture", SettlementCaptureLatentParameter, ScriptBoolean, 3, ScriptText, ScriptInteger, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitEnvStringEqual),
        "WaitEnvStringEqual", 0, ScriptBoolean, 3, ScriptText, ScriptText, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitEnvIntBetween),
        "WaitEnvIntBetween", 0, ScriptBoolean, 4, ScriptText, ScriptInteger, ScriptInteger, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&WaitAddNote),
        "WaitAddNote", 0, ScriptBoolean, 2, ScriptText, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitRemoveNote),
        "WaitRemoveNote", 0, ScriptBoolean, 2, ScriptText, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitConvRequestForQueries),
        "WaitConvRequest", 0, ScriptBoolean, 5,
        ScriptQuery, ScriptQuery, ScriptInteger, ScriptObjectOutput, ScriptObjectOutput);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitUnitsInArea),
        "WaitUnitsInArea", 0, ScriptBoolean, 3, ScriptQuery, ScriptText, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitIdleUnitsInArea),
        "WaitIdleUnitsInArea", 0, ScriptBoolean, 3, ScriptQuery, ScriptText, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitEmptyQuery),
        "WaitEmptyQuery", 0, ScriptBoolean, 2, ScriptQuery, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitNonEmptyQuery),
        "WaitNonEmptyQuery", 0, ScriptBoolean, 2, ScriptQuery, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_WaitConvRequestForObjects),
        "WaitConvRequest", 0, ScriptBoolean, 3, ScriptObject, ScriptObject, ScriptInteger);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(&Script_EndConvSetup),
        "EndConvSetup", 0, NoScriptResult, 2, ScriptObject, ScriptObject);
    return 0;
}
