#include "game/CFBManager.h"

#include "base/Logger.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Unit.h"
#include "game/WaitManager.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    FeedbackExpirationThread = 23,
    FeedbackRefreshThread = 24,
    InvalidThreadId = 0x12345678,
    CheckTargetHolder = 0x400000
};

const unsigned int FeedbackDestroyThread = 23;
const unsigned int UnitHolderFlag = 0x400000;

void CollectFeedbackCandidates(
    const ScriptObjectList& selectedIds,
    const ScriptObjectList& registeredIds,
    ScriptObjectList& candidates)
{
    for (auto selected = selectedIds.objectIds.begin(); selected != selectedIds.objectIds.end(); ++selected)
    {
        if (stl::find(registeredIds.objectIds.begin(), registeredIds.objectIds.end(), *selected)
            == registeredIds.objectIds.end())
        {
            continue;
        }

        CVXScriptObj* owner = static_cast<CVXScriptObj*>(ResolveHandle(*selected));
        if (!owner)
            continue;

        ScriptObjectList nearbyIds;
        g_waitManager->CollectWaitTargetsForObject(owner, &nearbyIds);
        for (auto nearby = nearbyIds.objectIds.begin(); nearby != nearbyIds.objectIds.end(); ++nearby)
        {
            CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(*nearby));
            if (!target)
                continue;

            if ((target->dwFlags & UnitHolderFlag)
                && ResolveHandle(static_cast<CVXUnit*>(target)->holderId))
            {
                continue;
            }

            if (owner->IsInSight(target)
                && stl::find(candidates.objectIds.begin(), candidates.objectIds.end(), *nearby)
                    == candidates.objectIds.end())
            {
                candidates.objectIds.push_back(*nearby);
            }
        }
    }
}

bool KeepFeedback(CVXConvFeedback* feedback, ScriptObjectList& candidates)
{
    auto candidate = stl::find(
        candidates.objectIds.begin(), candidates.objectIds.end(), feedback->following_unit);
    if (candidate != candidates.objectIds.end())
    {
        feedback->DeleteThread(FeedbackDestroyThread);
        candidates.objectIds.erase(candidate);
        return true;
    }

    const int stayLitInterval = g_convFeedbackStayLitInterval;
    if (stayLitInterval > 0)
    {
        if (!feedback->FindThread(FeedbackDestroyThread))
            feedback->ScheduleThread(FeedbackDestroyThread, stayLitInterval);
        return true;
    }

    ThreadRecord thread;
    thread.ownerArrayIndex = 0;
    thread.scheduledTime = 0;
    thread.id = 0;
    thread.owner = nullptr;
    feedback->DestroyFeedback(&thread);
    return false;
}

unsigned short CreateFeedback(CVXMapObj* target)
{
    CVXConvFeedback* feedback = new CVXConvFeedback(
        g_objectClassRegistry->FindClass("Exclamation_Mark"), g_game->threadManagers[1]);
    feedback->Initialize();
    feedback->FollowUnit(target);
    return feedback->Handle;
}
}

void* CreateCVXCFBMan()
{
    return new CVXCFBMan;
}

void CVXCFBMan::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == FeedbackRefreshThread)
    {
        OnRefreshThread(thread);
    }
    else if (thread->id == InvalidThreadId && GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

const char* CVXCFBMan::GetClassName()
{
    return g_cfbManClassName;
}

void* CVXCFBMan::CastTo(const char* className)
{
    if (className == g_cfbManClassName)
        return this;
    return CVXThreadable::CastTo(className);
}

CVXCFBMan::CVXCFBMan(ThreadManager* manager, int allocateHandle, int handleMode)
    : CVXThreadable(manager, allocateHandle, handleMode), feedbackObjects()
{
    int interval;
    g_gameplayConfiguration->ReadInteger("GamePlay", "CFStayLitIvl", &interval);
    g_convFeedbackStayLitInterval = interval;

    g_gameplayConfiguration->ReadInteger("GamePlay", "CFRefreshIvl", &interval);
    if (interval > 0)
        g_convFeedbackRefreshInterval = interval;

    g_gameplayConfiguration->ReadInteger("GamePlay", "CFUpdateIvl", &interval);
    if (interval > 0)
        g_convFeedbackUpdateInterval = interval;
}

// Compiler gap: not proven equal to the original (different: 264 of 267 trials agree. First difference: memory at this+0x1c or 0x1004001c: original leaves 0x77500073, rebuilt leaves 0x8de40073). The game runs the original machine code for this function.
CVXCFBMan::~CVXCFBMan()
{
    const auto& handles = feedbackObjects.objectIds;
    for (auto object = handles.begin(); object != handles.end(); ++object)
    {
        CHandleObject* feedback = static_cast<CHandleObject*>(ResolveHandle(*object));
        delete feedback;
    }
}

void CVXCFBMan::InitializeThreads()
{
    CVXThreadable::InitializeThreads();
    ScheduleThread(FeedbackRefreshThread, g_convFeedbackRefreshInterval);
}

void CVXCFBMan::RefreshFeedback()
{
    ObjectSelection* selection = g_userInput->GetSelection();
    if (!selection)
        return;

    ScriptObjectList selectedIds;
    selection->CopySelectedObjectIds(&selectedIds);

    ScriptObjectList registeredIds;
    g_waitManager->CollectWaitSources(&registeredIds);

    ScriptObjectList candidates;
    CollectFeedbackCandidates(selectedIds, registeredIds, candidates);

    ScriptObjectList replacement;
    for (auto object = feedbackObjects.objectIds.begin(); object != feedbackObjects.objectIds.end(); ++object)
    {
        CVXConvFeedback* feedback = static_cast<CVXConvFeedback*>(ResolveHandle(*object));
        if (!feedback)
            continue;

        if (KeepFeedback(feedback, candidates))
            replacement.objectIds.push_back(*object);
    }

    for (auto candidate = candidates.objectIds.begin(); candidate != candidates.objectIds.end(); ++candidate)
    {
        const unsigned short& targetId = *candidate;
        CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(targetId));
        if (!target)
            continue;

        const unsigned short feedbackId = CreateFeedback(target);
        replacement.objectIds.push_back(feedbackId);
    }

    feedbackObjects.objectIds = replacement.objectIds;
}

__declspec(noinline) ThreadRecord* CVXCFBMan::OnRefreshThread(ThreadRecord* thread)
{
    RefreshFeedback();
    return RescheduleThread(thread, g_convFeedbackRefreshInterval);
}

void CVXCFBMan::Persist(CVXPersistStream* stream)
{
    feedbackObjects.Persist(stream);
    CVXThreadable::Persist(stream);
}
