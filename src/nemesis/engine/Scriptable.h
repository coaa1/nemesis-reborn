#pragma once
#include "base/Object.h"
#include "engine/ThreadManager.h"

class CVXPersistStream;
class CVXScriptable;
class CVXThreadable;
struct ScriptBytecodeHeader;
struct ScriptExecutionState;
class ScriptInterpreter;
class ThreadManager;
struct ThreadRecord;

const char* ScheduleScriptCall(CVXScriptable* object, unsigned int scriptIndex, const char* scriptKey, unsigned int delay, unsigned int callInterval, ...);

#pragma pack(push, 2)
class CVXScriptable : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXScriptable();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void OnThreadRemoved(ThreadRecord* thread);
    virtual void PersistThreadParams(CVXPersistStream* stream, ThreadRecord* thread);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual void BeforeScriptExecution(int scriptId);
    virtual int AfterScriptExecution(unsigned int scriptIndex, unsigned int executionResult);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void InitializeMapStartScripts();
    void Initialize();
    CVXScriptable(ThreadManager* manager, unsigned int useHashedScripts, unsigned int allocateHandle, unsigned int handleMode);
    void InitializeScripts(unsigned int maxScripts);
    const char* ScheduleScriptCall(unsigned int scriptIndex, const char* scriptKey, unsigned int delay, unsigned int callInterval, void* arguments);
    const char* ScheduleScriptProgram(unsigned int scriptIndex, void* program, unsigned int initialState, unsigned int delay, unsigned int callInterval, void* arguments, const char* scriptId);
    int TestScriptThreadZeroStatus(unsigned int scriptIndex);
    void StopScript(unsigned int scriptIndex, int notify, unsigned int result);
    void FindUnusedScriptIndex(unsigned int* result, unsigned int first, unsigned int last);
    ScriptExecutionState* GetScriptThreadState(unsigned int scriptIndex);
    CVXScriptable(int forLoading) : CVXThreadable() {}
    CVXScriptable() : CVXThreadable() {}
    explicit CVXScriptable(bool forLoading) : CVXThreadable(0) {}
    explicit CVXScriptable(unsigned int forLoading) : CVXScriptable(static_cast<int>(forLoading)) {}

    int MaxScripts;
    unsigned int hashed;
};

// Script identifier, interpreter, and repeat delay owned by a scheduled script.
struct ScriptThreadState
{

    const char* scriptId;
    ScriptInterpreter* interpreter;
    int callInterval;
};

// Script lookup result containing its key and compiled script data.
struct ScriptLookupEntry
{

    unsigned int key;
    const char* name;
    ScriptBytecodeHeader* program;
    unsigned int hash;
};
#pragma pack(pop)

const char* ScheduleScriptProgramCall(CVXScriptable* object, unsigned int scriptIndex, void* program, unsigned int initialState, unsigned int delay, unsigned int callInterval, ...);

extern unsigned int g_currentScriptIndex;
extern unsigned int g_gameHashesScriptExecutionComponent;
