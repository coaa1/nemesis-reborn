#include "engine/ThreadManager.h"

#include "base/PtrPool.h"
#include "game/ScriptAI.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"

#include "stl/algorithm.h"
#include "stl/list.h"

namespace
{
const unsigned int kSuspendChecksumMarker = 0xd9828abdu;
const unsigned int kResumeChecksumMarker = 0xdba8289du;
const int kSuspendedThreadTime = -1;

void UpdateThreadChecksum(unsigned int* checksum, unsigned int contribution)
{
    if (checksum)
    {
        const unsigned int previous = *checksum;
        *checksum = ((previous >> 31) | (previous << 1)) ^ contribution;
    }
}

void AppendScheduledThread(ThreadManager& manager, ThreadRecord* thread, unsigned int time)
{
    thread->scheduledTime = time;
    const unsigned int bucketIndex = time % manager.bucketCount;
    stl::list<ThreadRecord*>& bucket = manager.buckets[bucketIndex];
    const bool extendsActiveRange =
        bucketIndex == manager.currentBucketIndex && bucket.end() == manager.nextThread;
    const auto position = bucket.insert(bucket.end(), thread);
    if (extendsActiveRange)
        manager.nextThread = position;
}

void RemoveOwnedThread(CVXThreadable& owner, ThreadRecord* thread)
{
    if (!owner.threads || thread->ownerArrayIndex >= owner.threadCapacity || owner.threadCount == 0)
        return;

    const unsigned int index = thread->ownerArrayIndex;
    --owner.threadCount;
    owner.threads[index] = owner.threads[owner.threadCount];
    owner.threads[index]->ownerArrayIndex = index;
}

ThreadRecord* FindOwnedThread(const CVXThreadable& owner, unsigned int id)
{
    for (unsigned int index = 0; index < owner.threadCount; ++index)
    {
        if (owner.threads[index]->id == id)
            return owner.threads[index];
    }
    return nullptr;
}

const unsigned int kThreadIdBitmapCapacity = 1024;

void AllocateThreadStorage(CVXThreadable& owner)
{
    owner.threadCapacity = owner.GetThreadCount();
    owner.threads = new ThreadRecord*[owner.threadCapacity];
}

unsigned int RotateThreadChecksum(unsigned int checksum)
{
    return (checksum << 1) | (checksum >> 31);
}

void ReleaseOwnedThreads(CVXThreadable& owner)
{
    for (unsigned int index = 0; index < owner.threadCount; ++index)
    {
        ThreadRecord* thread = owner.threads[index];
        ThreadManager* manager = owner.threadManager;
        if (thread->scheduledTime != kSuspendedThreadTime)
            manager->UnscheduleThread(thread);
        thread->owner->OnThreadRemoved(thread);
        manager->threadPool->Free(thread);
    }
    owner.threadCount = 0;
}

ThreadRecord* FindOwnedThreadCachedCount(const CVXThreadable& owner, unsigned int id)
{
    const unsigned int count = owner.threadCount;
    for (unsigned int index = 0; index < count; ++index)
    {
        if (owner.threads[index]->id == id)
            return owner.threads[index];
    }
    return nullptr;
}

void InsertScheduledThread(ThreadManager& manager, ThreadRecord* thread)
{
    const unsigned int bucketIndex = static_cast<unsigned int>(thread->scheduledTime) % manager.bucketCount;
    stl::list<ThreadRecord*>& bucket = manager.buckets[bucketIndex];
    const bool updateNext = bucketIndex == manager.currentBucketIndex && manager.nextThread == bucket.end();
    stl::list<ThreadRecord*>::iterator inserted = bucket.insert(bucket.end(), thread);
    if (updateNext)
        manager.nextThread = inserted;
}

const unsigned short kInvalidObjectHandle = 0xffffu;
const int kThreadListEndTime = -2;
const unsigned int kThreadPoolAllocationRequest = static_cast<unsigned int>(-1);
const unsigned int kSuspendThreadChecksumSalt = 0xd9828abdu;

unsigned int RotateScheduleChecksum(unsigned int checksum)
{
    return (checksum >> 31) | (checksum << 1);
}

void SuspendMatchingThread(CVXThreadable& owner, unsigned int id)
{
    for (unsigned int index = 0; index < owner.threadCount; ++index)
    {
        ThreadRecord* thread = owner.threads[index];
        if (thread->id != id)
        {
            continue;
        }
        if (thread)
        {
            ThreadManager* manager = owner.threadManager;
            if (manager->synchronizationChecksum)
            {
                *manager->synchronizationChecksum =
                    RotateScheduleChecksum(*manager->synchronizationChecksum) ^ owner.Handle ^
                    static_cast<unsigned int>(manager->currentTime) ^ id ^ kSuspendThreadChecksumSalt;
            }
            manager->UnscheduleThread(thread);
            thread->scheduledTime = kSuspendedThreadTime;
        }
        return;
    }
}
}

CHandleObject::~CHandleObject()
{
    if (Handle != kInvalidObjectHandle)
    {
        ReleaseHandle(Handle);
    }
}

// Compiler gap: not proven equal to the original (different: 102 of 173 trials agree. First difference: memory at 0x10006120: original leaves 0x0000000a, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
ThreadManager::ThreadManager(unsigned int bucketCount, unsigned int poolArgument)
    : currentTime(0), bucketCount(bucketCount)
{
    threadPool = new FSPtrPool;
    threadPool->SetBlockGeometry(sizeof(ThreadRecord), poolArgument);
    currentThread = nullptr;
    currentBucketIndex = bucketCount;
    synchronizationChecksum = nullptr;
    auxiliaryEntries = nullptr;
    ownsEntries = 1;
    buckets.resize(bucketCount, stl::list<ThreadRecord*>());
}

ThreadManager::~ThreadManager()
{
    ClearScheduledThreads();
    delete threadPool;
    threadPool = nullptr;

    if (auxiliaryEntries && ownsEntries)
    {
        delete auxiliaryEntries;
        auxiliaryEntries = nullptr;
    }
}

unsigned int ThreadManager::DispatchThreadsThrough(unsigned int targetTime)
{
    bool dispatched = false;
    while (static_cast<unsigned int>(currentTime) <= targetTime)
    {
        const unsigned int bucketIndex = static_cast<unsigned int>(currentTime) % bucketCount;
        stl::list<ThreadRecord*>& bucket = buckets[bucketIndex];
        currentBucketIndex = bucketIndex;
        nextThread = bucket.begin();
        while (nextThread != bucket.end())
        {
            const stl::list<ThreadRecord*>::iterator position = nextThread++;
            currentThread = *position;
            if (currentThread->scheduledTime != currentTime)
                continue;

            currentThread->owner->DispatchThread(currentThread);
            if (currentThread)
            {
                RemoveOwnedThread(*currentThread->owner, currentThread);
                bucket.erase(position);
                currentThread->owner->OnThreadRemoved(currentThread);
                threadPool->Free(currentThread);
            }
            dispatched = true;
        }
        currentTime = static_cast<unsigned int>(currentTime) + 1;
    }
    currentTime = targetTime;
    currentThread = nullptr;
    currentBucketIndex = bucketCount;
    return dispatched;
}

void ThreadManager::ClearScheduledThreads()
{
    for (unsigned int index = 0; index < bucketCount; ++index)
    {
        stl::list<ThreadRecord*>& bucket = buckets[index];
        for (auto position = bucket.begin(); position != bucket.end(); ++position)
        {
            ThreadRecord* thread = *position;
            thread->owner->OnThreadRemoved(thread);
            threadPool->Free(thread);
        }
        bucket.clear();
    }
}

void ThreadManager::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "ThreadManager");
    stream->SerializeInt(&currentTime, "CurrentTime");
}

void ThreadManager::UnscheduleThread(ThreadRecord* thread)
{
    if (thread == currentThread)
        currentThread = nullptr;

    const unsigned int bucketIndex = static_cast<unsigned int>(thread->scheduledTime) % bucketCount;
    stl::list<ThreadRecord*>& bucket = buckets[bucketIndex];
    const auto position = stl::find(bucket.begin(), bucket.end(), thread);
    if (bucketIndex == currentBucketIndex && nextThread == position)
    {
        nextThread = bucket.erase(position);
        return;
    }
    bucket.erase(position);
}

const char* CVXThreadable::GetClassName()
{
    return kThreadableRuntimeClassToken;
}

void* CVXThreadable::CastTo(const char* className)
{
    if (className == kThreadableRuntimeClassToken)
        return this;
    return CHandleObject::CastTo(className);
}

CVXThreadable::CVXThreadable(ThreadManager* manager, int allocateHandle, int handleMode)
    : CHandleObject(0)
{
    if (allocateHandle)
        {
        unsigned short allocatedHandle;
        Handle = handleMode ? *AllocateSyncHandle(&allocatedHandle, this) :
            *AllocateAsyncHandle(&allocatedHandle, this);
    }
    threadCount = 0;
    threadCapacity = 0;
    threads = nullptr;
    threadManager = manager;
}

void CVXThreadable::InitializeThreads()
{
    AllocateThreadStorage(*this);
}

CVXThreadable::~CVXThreadable()
{
    for (unsigned int index = 0; index < threadCount; ++index)
    {
        ThreadRecord* thread = threads[index];
        ThreadManager* manager = threadManager;
        if (thread->scheduledTime != kSuspendedThreadTime)
        {
            manager->UnscheduleThread(thread);
        }
        thread->owner->OnThreadRemoved(thread);
        manager->threadPool->Free(thread);
    }
    threadCount = 0;
    if (threads)
    {
        delete[] threads;
        threads = nullptr;
    }
}

void CVXThreadable::ClearThreads()
{
    ReleaseOwnedThreads(*this);
}

void CVXThreadable::PersistThreadParams(CVXPersistStream* stream, ThreadRecord* thread)
{
    XmlTagScope params(stream, "Params");
    stream->SerializeInt(reinterpret_cast<int*>(&thread->dwParams[0]), "dwParam1");
    stream->SerializeInt(reinterpret_cast<int*>(&thread->dwParams[1]), "dwParam2");
}

void CVXThreadable::Persist(CVXPersistStream* stream)
{
    PersistTagScope outer(stream, "Threadable");
    CHandleObject::Persist(stream);
    unsigned char managerIndex;

    if (!stream->loading)
    {
        if (threadManager == g_game->threadManagers[0])
        {
            managerIndex = 0;
        }
        else if (threadManager == g_game->threadManagers[1])
        {
            managerIndex = 1;
        }
        else if (threadManager == g_game->threadManagers[2])
        {
            return;
        }
        else
        {
            const char* error = g_rleMappingError;
            throw error;
        }

        {
            XmlTagScope record(stream, "threadman");
            stream->SerializeUChar(&managerIndex, "num");
        }
        for (unsigned int index = 0; index < threadCount; ++index)
        {
            {
                XmlTagScope record(stream, "Thread");
                stream->SerializeInt(&threads[index]->scheduledTime, "Time");
                stream->SerializeInt(&threads[index]->id, "id");
            }
            PersistTagScope params(stream, "ThreadParams");
            PersistThreadParams(stream, threads[index]);
        }
        {
            XmlTagScope record(stream, "Thread");
            int endTime = kThreadListEndTime;
            stream->SerializeInt(&endTime, "Time");
        }
        return;
    }

    threadCount = 0;
    {
        XmlTagScope record(stream, "threadman");
        stream->SerializeUChar(&managerIndex, "num");
    }
    switch (managerIndex)
    {
    case 0:
        threadManager = g_game->threadManagers[0];
        break;
    case 1:
        threadManager = g_game->threadManagers[1];
        break;
    case 2:
        threadManager = g_game->threadManagers[2];
        return;
    default:
    {
        const char* error = g_iniInvalidIntegerError;
        throw error;
    }
    }

    threadCapacity = GetThreadCount();
    threads = new ThreadRecord*[threadCapacity];
    for (;;)
    {
        int time;
        unsigned int id;
        {
            XmlTagScope record(stream, "Thread");
            stream->SerializeInt(&time, "Time");
            if (time == kThreadListEndTime)
            {
                break;
            }
            stream->SerializeInt(&id, "id");
        }

        ThreadRecord* thread;
        if (time == kSuspendedThreadTime)
        {
            thread = ScheduleThreadAt(id, threadManager->currentTime);
            SuspendMatchingThread(*this, id);
        }
        else
        {
            thread = ScheduleThreadAt(id, time);
        }

        PersistTagScope params(stream, "ThreadParams");
        PersistThreadParams(stream, thread);
    }
}

int CVXThreadable::FindUnusedThreadId(unsigned int* result, unsigned int first, unsigned int last)
{
    const unsigned int rangeSize = last - first + 1;
    if (rangeSize <= kThreadIdBitmapCapacity)
    {
        unsigned char occupied[kThreadIdBitmapCapacity];
        stl::fill_n(occupied, rangeSize, static_cast<unsigned char>(0));
        for (unsigned int index = 0; index < threadCount; ++index)
        {
            const unsigned int id = threads[index]->id;
            if (id >= first && id <= last)
                occupied[id - first] = 1;
        }
        for (unsigned int candidate = first; candidate <= last; ++candidate)
        {
            if (!occupied[candidate - first])
            {
                *result = candidate;
                return 1;
            }
        }
        return 0;
    }

    const unsigned int count = threadCount;
    for (unsigned int candidate = first; candidate <= last; ++candidate)
    {
        unsigned int index = 0;
        while (index < count && threads[index]->id != candidate)
            ++index;
        if (index == count || !threads[index])
        {
            *result = candidate;
            return 1;
        }
    }
    return 0;
}

ThreadRecord* CVXThreadable::FindThread(unsigned int id)
{
    return FindOwnedThreadCachedCount(*this, id);
}

ThreadRecord* CVXThreadable::SetThreadTime(ThreadRecord* thread, unsigned int time)
{
    ThreadManager* manager = threadManager;
    if (manager->synchronizationChecksum)
    {
        unsigned int& checksum = *manager->synchronizationChecksum;
        checksum = RotateThreadChecksum(checksum) ^ manager->currentTime ^ thread->id ^ Handle ^ time;
    }
    threadManager->UnscheduleThread(thread);
    thread->scheduledTime = static_cast<int>(time);
    InsertScheduledThread(*threadManager, thread);
    return thread;
}

ThreadRecord* CVXThreadable::ScheduleThreadAt(unsigned int id, unsigned int time)
{
    ThreadManager* manager = threadManager;
    if (manager->synchronizationChecksum)
    {
        *manager->synchronizationChecksum =
            RotateScheduleChecksum(*manager->synchronizationChecksum) ^ manager->currentTime ^ Handle ^ id ^ time;
    }

    ThreadRecord* thread = nullptr;
    for (unsigned int index = 0; index < threadCount; ++index)
    {
        if (threads[index]->id == id)
        {
            thread = threads[index];
            break;
        }
    }

    const bool existing = thread != nullptr;
    if (existing)
    {
        threadManager->UnscheduleThread(thread);
        thread->scheduledTime = static_cast<int>(time);
    }
    else
    {
        thread = static_cast<ThreadRecord*>(threadManager->threadPool->Allocate(kThreadPoolAllocationRequest));
        const bool appendThread = threads && thread && threadCount < threadCapacity;
        thread->id = id;
        thread->dwParams[0] = 0;
        thread->dwParams[1] = 0;
        thread->owner = this;
        thread->scheduledTime = static_cast<int>(time);
        if (appendThread)
        {
            thread->ownerArrayIndex = threadCount;
            threads[threadCount] = thread;
            ++threadCount;
        }
    }

    manager = threadManager;
    const unsigned int bucketIndex = static_cast<unsigned int>(thread->scheduledTime) % manager->bucketCount;
    stl::list<ThreadRecord*>& bucket = manager->buckets[bucketIndex];
    if (bucketIndex == manager->currentBucketIndex && manager->nextThread == bucket.end())
    {
        manager->nextThread = bucket.insert(bucket.end(), thread);
    }
    else
    {
        bucket.push_back(thread);
    }
    return thread;
}

ThreadRecord* CVXThreadable::RescheduleThread(ThreadRecord* thread, unsigned int delay)
{
    const unsigned int now = threadManager->currentTime;
    const unsigned int due = now + delay;
    UpdateThreadChecksum(threadManager->synchronizationChecksum, thread->id ^ Handle ^ now ^ due);
    threadManager->UnscheduleThread(thread);
    AppendScheduledThread(*threadManager, thread, due);
    return thread;
}

ThreadRecord* CVXThreadable::ScheduleThread(unsigned int id, unsigned int delay)
{
    return ScheduleThreadAt(id, threadManager->currentTime + delay);
}

void CVXThreadable::DeleteThread(unsigned int id)
{
    ThreadManager* manager = threadManager;
    UpdateThreadChecksum(manager->synchronizationChecksum, manager->currentTime ^ Handle ^ id);

    ThreadRecord* thread = FindOwnedThread(*this, id);
    if (!thread)
        return;

    RemoveOwnedThread(*this, thread);
    manager = threadManager;
    if (thread->scheduledTime != kSuspendedThreadTime)
        manager->UnscheduleThread(thread);
    thread->owner->OnThreadRemoved(thread);
    manager->threadPool->Free(thread);
}

ThreadRecord* CVXThreadable::SuspendThread(unsigned int id)
{
    ThreadRecord* thread = FindOwnedThread(*this, id);
    if (!thread)
        return nullptr;

    UpdateThreadChecksum(threadManager->synchronizationChecksum,
        threadManager->currentTime ^ Handle ^ id ^ kSuspendChecksumMarker);
    threadManager->UnscheduleThread(thread);
    thread->scheduledTime = kSuspendedThreadTime;
    return thread;
}

ThreadRecord* CVXThreadable::ResumeThread(unsigned int id, unsigned int delay)
{
    const unsigned int now = threadManager->currentTime;
    const unsigned int due = now + delay;
    ThreadRecord* thread = FindOwnedThread(*this, id);
    if (!thread)
        return nullptr;

    UpdateThreadChecksum(threadManager->synchronizationChecksum,
        Handle ^ now ^ due ^ id ^ kResumeChecksumMarker);
    AppendScheduledThread(*threadManager, thread, due);
    return thread;
}

__declspec(noinline) int CVXThreadable::IsThreadScheduleUnset(int threadId)
{
    for (unsigned int index = 0; index < threadCount; ++index)
    {
        const ThreadRecord* thread = threads[index];
        if (thread->id == static_cast<unsigned int>(threadId))
        {
            return thread->scheduledTime == -1;
        }
    }
    return false;
}
