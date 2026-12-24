#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"

class CHandleObject;
class CVXPersistStream;
class CVXThreadable;
class FSPtrPool;
struct ScriptExecutionState;
struct ScriptThreadState;
class ThreadManager;
struct ThreadRecord;

#pragma pack(push, 2)
// Scheduler record containing owner-array index, time, two parameters, identifier, and owner.
struct ThreadRecord
{
    ScriptThreadState* GetScriptState() const
    {
        return reinterpret_cast<ScriptThreadState*>(dwParams[0]);
    }
    void SetScriptState(ScriptThreadState* state)
    {
        dwParams[0] = reinterpret_cast<unsigned int>(state);
    }
    ScriptExecutionState* GetExecutionState() const
    {
        return reinterpret_cast<ScriptExecutionState*>(dwParams[0]);
    }

    unsigned int ownerArrayIndex;
    int scheduledTime;
    unsigned int dwParams[2];
    unsigned int id;
    CVXThreadable* owner;
};

// Polymorphic time-bucket scheduler owning thread records, scheduling lists, and auxiliary entries.
class ThreadManager
{
public:
    virtual void Persist(CVXPersistStream* stream);
    ThreadManager(unsigned int bucketCount, unsigned int poolArgument);
    ~ThreadManager();
    unsigned int DispatchThreadsThrough(unsigned int targetTime);
    void ClearScheduledThreads();
    void UnscheduleThread(ThreadRecord* thread);

    int currentTime;
    FSPtrPool* threadPool;
    stl::vector<stl::list<ThreadRecord*>> buckets;
    unsigned int bucketCount;
    ThreadRecord* currentThread;
    stl::list<ThreadRecord*>::iterator nextThread;
    unsigned int currentBucketIndex;
    unsigned int* synchronizationChecksum;
    stl::vector<stl::string>* auxiliaryEntries;
    unsigned int ownsEntries;
};

class CVXThreadable : public CHandleObject, virtual public CObject
{
public:
    virtual ~CVXThreadable();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void OnThreadRemoved(ThreadRecord* thread);
    virtual void PersistThreadParams(CVXPersistStream* stream, ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXThreadable(ThreadManager* manager, int allocateHandle, int handleMode);
    void InitializeThreads();
    void ClearThreads();
    int FindUnusedThreadId(unsigned int* result, unsigned int first, unsigned int last);
    ThreadRecord* FindThread(unsigned int id);
    ThreadRecord* SetThreadTime(ThreadRecord* thread, unsigned int time);
    ThreadRecord* ScheduleThreadAt(unsigned int id, unsigned int time);
    ThreadRecord* RescheduleThread(ThreadRecord* thread, unsigned int delay);
    ThreadRecord* ScheduleThread(unsigned int id, unsigned int delay);
    void DeleteThread(unsigned int id);
    ThreadRecord* SuspendThread(unsigned int id);
    ThreadRecord* ResumeThread(unsigned int id, unsigned int delay);
    int IsThreadScheduleUnset(int threadId);
    CVXThreadable() : CHandleObject(0)
    {
    }
    explicit CVXThreadable(int forLoading) : CHandleObject(0) {}

    ThreadRecord** threads;
    unsigned int threadCount;
    unsigned int threadCapacity;
    ThreadManager* threadManager;
};
#pragma pack(pop)

extern const char* const kThreadableRuntimeClassToken;
