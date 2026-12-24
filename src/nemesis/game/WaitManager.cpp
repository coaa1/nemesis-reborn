#include "game/WaitManager.h"

#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/Query.h"
#include "game/ScriptWaits.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"

namespace
{
const unsigned short InvalidObjectId = 0xffff;

CVXAQuery* AsQuery(CObject* object)
{
    return object ? static_cast<CVXAQuery*>(object->CastTo(g_aQueryClassName)) : nullptr;
}

CVXScriptObj* AsScriptObject(CObject* object)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName)) : nullptr;
}

// A selector is either a query, matching all of its results, or a single script object.
bool SelectorMatches(CHandleObject* selector, CVXScriptObj* subject)
{
    if (CVXAQuery* query = AsQuery(selector))
    {
        unsigned short subjectId = subject->Handle;
        return query->ContainsObject(&subjectId) != 0;
    }
    return AsScriptObject(selector) == subject;
}

bool FindCandidate(CHandleObject* selector, ScriptObjectList* candidates, unsigned short* result)
{
    stl::deque<unsigned short>& candidateIds = candidates->objectIds;
    if (CVXAQuery* query = AsQuery(selector))
    {
        for (stl::deque<unsigned short>::iterator candidate = candidateIds.begin(); candidate != candidateIds.end();
             ++candidate)
        {
            if (query->ContainsObject(&*candidate))
            {
                *result = *candidate;
                return true;
            }
        }
        return false;
    }

    CVXScriptObj* object = AsScriptObject(selector);
    if (!object)
        return false;

    unsigned short objectId = object->Handle;
    const int candidateCount = static_cast<int>(candidateIds.size());
    for (int index = 0; index < candidateCount; ++index)
    {
        if (candidateIds[index] == objectId)
        {
            *result = objectId;
            return true;
        }
    }
    return false;
}

enum
{
    WaitPending = 0,
    WaitReady = 1,
    WaitMissing = 2,
    PairedActionTargetSignature = 2
};

void* CastWaitSelector(CHandleObject* selector, const char* className)
{
    CObject* object = selector;
    return object ? object->CastTo(className) : nullptr;
}

enum WaitReadiness
{
    PairedActionWaitPending = 0
};

// Tells the command dispatcher that the only argument is an object id.
const int ObjectTargetSignature = 2;

bool IsPerformingPairedAction(const CVXScriptObj& actor)
{
    return actor.method == kPairedActionCommandName;
}

void SortAndCompact(stl::deque<unsigned short>& objectIds)
{
    stl::sort(objectIds.begin(), objectIds.end());
    // The tail behind the unique ids is not erased, so the list keeps its length.
    stl::unique(objectIds.begin(), objectIds.end());
}

void AppendWaitSelector(unsigned short selectorId, stl::deque<unsigned short>& objectIds)
{
    CObject* selector = static_cast<CHandleObject*>(ResolveHandle(selectorId));
    if (!selector)
        return;

    if (CVXAQuery* query = static_cast<CVXAQuery*>(selector->CastTo(g_aQueryClassName)))
    {
        const ScriptObjectList* matches = query->GetResults();
        for (unsigned short objectId : matches->objectIds)
            objectIds.push_back(objectId);
    }
    else if (selector->CastTo(g_scriptObjClassName))
    {
        objectIds.push_back(selectorId);
    }
}

bool SelectorMatches(CObject* selector, const CVXScriptObj* candidate)
{
    if (CVXAQuery* query = static_cast<CVXAQuery*>(selector->CastTo(g_aQueryClassName)))
    {
        const unsigned short candidateId = candidate->Handle;
        return query->ContainsObject(&candidateId) != 0;
    }
    return static_cast<CVXScriptObj*>(selector->CastTo(g_scriptObjClassName)) == candidate;
}

const unsigned short InvalidWaitHandle = 0xffff;

void AppendWaitSelector(const unsigned short& selectorId, ScriptObjectList* output)
{
    CHandleObject* selector = static_cast<CHandleObject*>(ResolveHandle(selectorId));
    if (!selector)
    {
        return;
    }

    CVXAQuery* query = static_cast<CVXAQuery*>(CastWaitSelector(selector, g_aQueryClassName));
    if (query)
    {
        ScriptObjectList* objects = query->GetResults();
        for (auto object = objects->objectIds.begin(); object != objects->objectIds.end(); ++object)
        {
            output->objectIds.push_back(*object);
        }
    }
    else if (CastWaitSelector(selector, g_scriptObjClassName))
    {
        output->objectIds.push_back(selectorId);
    }
}

void PersistWaitRule(CVXPersistStream* stream, WaitRule& rule)
{
    PersistTagScope itemScope(stream, "WaitInfo");
    unsigned char readiness = static_cast<unsigned char>(rule.cango);
    stream->SerializeUChar(&readiness, "cango");
    rule.cango = readiness;
    stream->SerializeHandle(&rule.querySource, "querysrc");
    stream->SerializeHandle(&rule.queryTarget, "querytarget");
    stream->SerializeHandle(&rule.objectSource, "objsource");
    stream->SerializeHandle(&rule.objectTarget, "objtarget");
}
}

void* AllocatePairedObjectListsWithThreadState()
{
    return new ArmySquad;
}

bool WaitManager::FindMatchingObjectPair(stl::list<WaitRule>::iterator* position, CVXScriptObj* subject,
                                         ScriptObjectList* candidates, unsigned short* result)
{
    for (; *position != waitRules.end(); ++*position)
    {
        const WaitRule& rule = **position;
        CHandleObject* targetSelector = static_cast<CHandleObject*>(ResolveHandle(rule.queryTarget));
        if (!targetSelector || !SelectorMatches(targetSelector, subject))
            continue;

        CHandleObject* sourceSelector = static_cast<CHandleObject*>(ResolveHandle(rule.querySource));
        if (sourceSelector && FindCandidate(sourceSelector, candidates, result))
            return true;
    }
    return false;
}

bool WaitManager::HasMatchingObjectPair(const unsigned short* subjectId, ScriptObjectList* candidates)
{
    CVXScriptObj* subject = static_cast<CVXScriptObj*>(ResolveHandle(*subjectId));
    if (!subject)
        return false;

    unsigned short matchedId = InvalidObjectId;
    auto position = waitRules.begin();
    return FindMatchingObjectPair(&position, subject, candidates, &matchedId);
}

bool WaitManager::TryIssuePairedAction(const unsigned short* subjectId, ScriptObjectList* candidates)
{
    CVXScriptObj* subject = static_cast<CVXScriptObj*>(ResolveHandle(*subjectId));
    if (!subject)
        return false;

    unsigned short actorId = InvalidObjectId;
    for (auto position = waitRules.begin(); FindMatchingObjectPair(&position, subject, candidates, &actorId); ++position)
    {
        WaitRule& rule = *position;
        if (rule.cango != PairedActionWaitPending)
            continue;

        CVXScriptObj* actor = static_cast<CVXScriptObj*>(ResolveHandle(actorId));
        if (!actor || !actor->IsInSight(subject))
            continue;

        const unsigned short targetId = subject->Handle;
        actor = static_cast<CVXScriptObj*>(ResolveHandle(actorId));
        if (IsPerformingPairedAction(*actor))
            continue;

        rule.objectSource = actorId;
        rule.objectTarget = targetId;
        CVXCmd* command =
            DispatchCommandBySignatureType(actor, kPairedActionCommandName, ObjectTargetSignature, targetId);
        actor->GiveCommand(command, 1);
        return true;
    }
    return false;
}

void WaitManager::AddObjectPairRule(const unsigned short* first, const unsigned short* second)
{
    WaitRule rule;
    rule.cango = WaitPending;
    rule.querySource = *first;
    rule.queryTarget = *second;
    rule.objectSource = InvalidObjectId;
    rule.objectTarget = InvalidObjectId;
    waitRules.push_back(rule);
}

bool WaitManager::EraseFirstMatchingShortPair(const short* first, const short* second)
{
    for (auto rule = waitRules.begin(); rule != waitRules.end(); ++rule)
    {
        if (rule->queryTarget == static_cast<unsigned short>(*second) &&
            rule->querySource == static_cast<unsigned short>(*first))
        {
            waitRules.erase(rule);
            return true;
        }
    }
    return false;
}

int WaitManager::GetWaitStatus(const unsigned short* querySource, const unsigned short* queryTarget,
                               unsigned short* objectSource, unsigned short* objectTarget)
{
    const unsigned short source = *querySource;
    const unsigned short target = *queryTarget;
    auto rule = stl::find_if(waitRules.begin(), waitRules.end(), [source, target](const WaitRule& entry)
    {
        return entry.querySource == source && entry.queryTarget == target;
    });
    if (rule == waitRules.end())
        return WaitMissing;
    if (rule->cango == WaitReady)
    {
        *objectSource = rule->objectSource;
        *objectTarget = rule->objectTarget;
    }
    return rule->cango;
}

bool WaitManager::HasNoReadyWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget)
{
    auto ready = stl::find_if(waitRules.begin(), waitRules.end(),
                             [objectSource, objectTarget](const WaitRule& rule)
    {
        return rule.cango == WaitReady && rule.objectSource == *objectSource && rule.objectTarget == *objectTarget;
    });
    return ready == waitRules.end();
}

bool WaitManager::AllowWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget)
{
    CVXScriptObj* source = static_cast<CVXScriptObj*>(ResolveHandle(*objectSource));
    CVXScriptObj* target = static_cast<CVXScriptObj*>(ResolveHandle(*objectTarget));
    if (!source || !target)
        return false;
    if (IsNullOrDead(source))
        return false;
    if (IsNullOrDead(target))
        return false;

    for (WaitRule& rule : waitRules)
    {
        if (rule.objectSource == *objectSource && rule.objectTarget == *objectTarget && rule.cango == WaitPending)
        {
            rule.cango = WaitReady;
            return true;
        }
    }
    return false;
}

void WaitManager::CollectWaitSources(ScriptObjectList* output)
{
    output->objectIds.clear();
    for (const WaitRule& rule : waitRules)
        AppendWaitSelector(rule.querySource, output->objectIds);
    SortAndCompact(output->objectIds);
}

void WaitManager::CollectWaitTargets(ScriptObjectList* output)
{
    output->objectIds.clear();
    for (const WaitRule& rule : waitRules)
        AppendWaitSelector(rule.queryTarget, output->objectIds);
    SortAndCompact(output->objectIds);
}

void WaitManager::CollectWaitTargetsForObject(CVXScriptObj* source, ScriptObjectList* output)
{
    stl::deque<unsigned short>& objectIds = output->objectIds;
    objectIds.clear();
    if (!source)
        return;

    for (const WaitRule& rule : waitRules)
    {
        CObject* sourceSelector = static_cast<CHandleObject*>(ResolveHandle(rule.querySource));
        if (!sourceSelector)
            continue;

        const unsigned short targetId = SelectorMatches(sourceSelector, source) ? rule.queryTarget : InvalidObjectId;
        CObject* target = static_cast<CHandleObject*>(ResolveHandle(targetId));
        if (!target)
            continue;

        if (CVXAQuery* query = static_cast<CVXAQuery*>(target->CastTo(g_aQueryClassName)))
        {
            const ScriptObjectList* matches = query->GetResults();
            objectIds.insert(objectIds.end(), matches->objectIds.begin(), matches->objectIds.end());
        }
        else
        {
            objectIds.push_back(targetId);
        }
    }

    SortAndCompact(objectIds);
}

void WaitManager::Persist(CVXPersistStream* stream)
{
    PersistTagScope listScope(stream, "WaitList");
    int length = static_cast<int>(waitRules.size());
    stream->SerializeInt(&length, "Length");
    if (!stream->loading)
    {
        for (WaitRule& rule : waitRules)
        {
            PersistWaitRule(stream, rule);
        }
        return;
    }

    for (; length != 0; --length)
    {
        WaitRule rule = {0, InvalidWaitHandle, InvalidWaitHandle, InvalidWaitHandle, InvalidWaitHandle};
        PersistWaitRule(stream, rule);
        waitRules.push_back(rule);
    }
}

void InitializeWaitManager()
{
    if (!g_waitManager)
        g_waitManager = new WaitManager();
}

void DestroyWaitManager()
{
    if (!g_waitManager)
        return;
    ::operator delete(g_waitManager);
    g_waitManager = nullptr;
}
