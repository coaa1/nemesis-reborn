#include "game/ItemHolder.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ScriptObjectLists.h"
#include "resource/PersistStream.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
constexpr unsigned int ItemReplenishmentThread = 44;
constexpr unsigned int EnemySearchThread = 63;
constexpr unsigned int AnimationThread = 27;
constexpr unsigned int InvalidThread = 0x12345678;
constexpr int DisabledReplenishmentInterval = -15000000;
constexpr int RemoveWhenEmpty = 1;

bool ContainsConfiguredItem(CVXItemHolder& holder)
{
    if (holder.GetItemCount() == 0)
        return false;

    unsigned int index = 0;
    do
    {
        const stl::string& wanted = holder.definition->replenishedItemId;
        CVXItem* item = holder.GetItem(index);
        if (item->definition->id == wanted)
            return true;
        ++index;
    } while (index < holder.GetItemCount());

    return false;
}

void RemoveItemHolderIfEmpty(CVXItemHolder& holder)
{
    if (holder.definition->removeWhenEmpty != RemoveWhenEmpty)
        return;
    if (holder.GetItemCount() == 0 && g_editorMode == 0)
        holder.OnDeath();
}
}

void* CreateHolder()
{
    return new CVXHolder;
}

void* CreateItemHolder()
{
    return new CVXItemHolder;
}

void CVXItemHolder::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case ItemReplenishmentThread:
        ReplenishConfiguredItem(thread);
        return;
    case InvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case EnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case AnimationThread:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

const char* CVXItemHolder::GetClassName()
{
    return g_cvxItemHolderClassName;
}

void* CVXItemHolder::CastTo(const char* className)
{
    return className == g_cvxItemHolderClassName ? this : CVXScriptObj::CastTo(className);
}

CVXItemHolder::~CVXItemHolder() = default;

CVXMapObj* CVXItemHolder::Clone(CVXMapObj** result)
{
    *result = new CVXItemHolder(GetSelectionClass());
    (*result)->Initialize();
    return CopyTo(*result);
}

void CVXItemHolder::Initialize()
{
    CVXScriptObj::Initialize();
    if (g_editorMode != 0)
        return;
    const int interval = definition->itemReplenishmentInterval;
    if (interval == DisabledReplenishmentInterval)
        return;
    if (definition->replenishedItemId == "**Invalid**")
        return;
    ScheduleThread(ItemReplenishmentThread, interval);
}

void CVXItemHolder::ReplenishConfiguredItem(ThreadRecord* thread)
{
    RescheduleThread(thread, definition->itemReplenishmentInterval);
    const unsigned int capacity = GetItemCapacity();
    if (GetItemCount() >= capacity)
        return;
    if (ContainsConfiguredItem(*this))
        return;

    CVXItem* item = CreateItemById(definition->replenishedItemId.c_str());
    if (item)
        AddItem(item);
}

int CVXItemHolder::TransferItemsTo(CVXScriptObj* destination)
{
    if (GetItemCount() == 0)
        return 0;
    int moved = 0;
    for (int index = static_cast<int>(GetItemCount() - 1); index >= 0; --index)
    {
        const unsigned int capacity = destination->GetItemCapacity();
        const unsigned int count = destination->GetItemCount();
        if (capacity <= count)
            break;
        CVXItem* item = GetItem(index);
        RemoveItemAt(index, 0);
        if (!destination->AddItem(item))
        {
            AddItem(item);
            break;
        }
        ++moved;
        NotifySelectedObjectItemRemoved(this, item);
        NotifySelectedObjectItemAdded(destination, item);
    }
    if (moved != 0)
        RemoveItemHolderIfEmpty(*this);
    return moved;
}

bool CVXItemHolder::AddItem(CVXItem* item)
{
    const bool added = CVXScriptObj::AddItem(item);
    RemoveItemHolderIfEmpty(*this);
    return added;
}

void CVXItemHolder::RemoveItemAt(unsigned int index, int mode)
{
    CVXScriptObj::RemoveItemAt(index, mode);
    RemoveItemHolderIfEmpty(*this);
}

void CVXItemHolder::Persist(CVXPersistStream* stream)
{
    CVXScriptObj::Persist(stream);
}

bool NearestItemHolderSearch::ConsiderItemHolder(CVXMapObj* candidate)
{
    CObject* candidateObject = candidate;
    if (!candidateObject)
    {
        return true;
    }

    auto* holder = static_cast<CVXItemHolder*>(candidateObject->CastTo(g_cvxItemHolderClassName));
    if (!holder || holder->GetItemCount() == 0)
    {
        return true;
    }

    Point32 holderStorage;
    const Point32 holderPosition = *holder->GetTargetPosition(&holderStorage);
    Point32 collectorStorage;
    const Point32* collectorPosition = collector->GetTargetPosition(&collectorStorage);
    const unsigned int dx = static_cast<unsigned int>(collectorPosition->x) -
                            static_cast<unsigned int>(holderPosition.x);
    const unsigned int dy = static_cast<unsigned int>(collectorPosition->y) -
                            static_cast<unsigned int>(holderPosition.y);
    const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
    if (!nearestHolder || distance < nearestDistance)
    {
        nearestHolder = holder;
        nearestDistance = distance;
    }
    return true;
}
