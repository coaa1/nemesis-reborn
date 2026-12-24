#include "ui/ObjectHighlight.h"

#include "base/Logger.h"
#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

namespace
{
#pragma clang optimize off

enum
{
    ObjectHighlightThreadId = 0x41,
    BuildingHighlightFlag = 0x800000,
    SelectedObjectFlag = 0x10000,
    DefaultHighlightBrightness = 6,
    EnemyHighlight = 1,
    FriendHighlight = 2,
    BuildingHighlight = 3,
    SelectedBuildingHighlight = 4
};

#pragma optimize("", off)
int ReadHighlightSetting(const char* key)
{
    int value;
    g_gameplayConfiguration->ReadInteger("GamePlay", key, &value);
    return value;
}
#pragma optimize("", on)

#pragma optimize("", off)
Logger* GetHighlightLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}
#pragma optimize("", on)
}

#pragma optimize("", off)
int ObjectHighlightList::FindByTargetId(short targetId, unsigned int* outValue, unsigned int* outIndex)
{
    for (ObjectHighlightTask* entry : entries)
    {
        if (entry->targetObjectId == static_cast<unsigned short>(targetId))
        {
            *outValue = entry->highlightKind;
            *outIndex = entry->refreshIteration;
            return 1;
        }
    }
    *outValue = 0;
    *outIndex = static_cast<unsigned int>(-1);
    return 0;
}
#pragma optimize("", on)

#pragma optimize("", off)
void ObjectHighlightList::RemoveByTargetId(short targetId)
{
    for (auto entry = entries.begin(); entry != entries.end(); ++entry)
    {
        if ((*entry)->targetObjectId == static_cast<unsigned short>(targetId))
        {
            delete *entry;
            *entry = nullptr;
            entries.erase(entry);
            return;
        }
    }
}
#pragma optimize("", on)

#pragma optimize("", off)
__declspec(noinline) void ObjectHighlightList::SetObjectHighlight(CVXMapObj* target, unsigned int kind,
                                           unsigned int interval, unsigned int brightness)
{
    for (ObjectHighlightTask* entry : entries)
    {
        if (ResolveHandle(entry->targetObjectId) == target)
        {
            entry->highlightKind = kind;
            entry->refreshInterval = interval;
            entry->refreshIteration = 0;
            entry->DeleteThread(ObjectHighlightThreadId);
            target->RefreshVisibleObject();
            entry->ScheduleThread(ObjectHighlightThreadId, 0);
            return;
        }
    }

    ObjectHighlightTask* entry = new ObjectHighlightTask(interval, brightness);
    entry->targetObjectId = target->Handle;
    entry->highlightKind = kind;
    entry->refreshIteration = 0;
    entries.push_back(entry);
    entry->InitializeThreads();
    CVXMapObj* resolvedTarget = static_cast<CVXMapObj*>(ResolveHandle(entry->targetObjectId));
    resolvedTarget->RefreshVisibleObject();
    entry->ScheduleThread(ObjectHighlightThreadId, 0);
}
#pragma optimize("", on)

#pragma optimize("", off)
void ApplyObjectHighlightSettings(CVXMapObj* object)
{
    bool building = (object->dwFlags & BuildingHighlightFlag) != 0;
    if (!building)
    {
        CObject* base = object;
        building = base && base->CastTo(g_cvxItemHolderClassName) != nullptr;
    }
    if (!building)
    {
        if (object->dwFlags & g_game->currentPlayer->enemyMask)
        {
            int rate = ReadHighlightSetting("RateEnemy");
            g_objectHighlights->SetObjectHighlight(object, EnemyHighlight, rate, DefaultHighlightBrightness);
            return;
        }
        int rate = ReadHighlightSetting("RateFriend");
        g_objectHighlights->SetObjectHighlight(object, FriendHighlight, rate, DefaultHighlightBrightness);
        return;
    }
    if (object->dwFlags & SelectedObjectFlag)
    {
        int brightness = ReadHighlightSetting("BuildingSelBright");
        int rate = ReadHighlightSetting("RateBuildingSel");
        g_objectHighlights->SetObjectHighlight(object, SelectedBuildingHighlight, rate, brightness);
        return;
    }
    int rate = ReadHighlightSetting("RateBuilding");
    g_objectHighlights->SetObjectHighlight(object, BuildingHighlight, rate, DefaultHighlightBrightness);
}
#pragma optimize("", on)

#pragma optimize("", off)
__declspec(noinline) ObjectHighlightTask::ObjectHighlightTask(unsigned int interval, unsigned int refreshLimit)
    : CVXThreadable(g_game->threadManagers[2], 0, 1),
      targetObjectId(static_cast<unsigned short>(-1)),
      refreshIteration(-1),
      highlightKind(0),
      refreshInterval(interval),
      refreshLimit(refreshLimit)
{
}
#pragma optimize("", on)

#pragma optimize("", off)
void ObjectHighlightTask::DispatchThread(void* context)
{
    ThreadRecord* event = static_cast<ThreadRecord*>(context);
    if (event->id != ObjectHighlightThreadId)
    {
        if (GetHighlightLogger()->reportInvalidThread)
        {
            LogFormatted(GetHighlightLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetHighlightLogger(), "Invalid thread ID: %d", event->id);
        }
        return;
    }
    if (!ResolveHandle(targetObjectId))
    {
        g_objectHighlights->RemoveByTargetId(targetObjectId);
        return;
    }
    refreshIteration = static_cast<int>(static_cast<unsigned int>(refreshIteration) + 1);
    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(targetObjectId));
    object->RefreshVisibleObject();
    if (refreshIteration < refreshLimit)
    {
        SetThreadTime(event, refreshInterval + event->scheduledTime);
        return;
    }
    g_objectHighlights->RemoveByTargetId(targetObjectId);
}
#pragma optimize("", on)
