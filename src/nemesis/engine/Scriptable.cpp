#include "engine/Scriptable.h"

#include "base/IntrusiveHashTable.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptPersistenceContext.h"
#include "engine/ScriptRegistry.h"
#include "engine/ThreadManager.h"
#include "game/Game.h"
#include "game/ScriptAI.h"
#include "game/ScriptItems.h"
#include "resource/HPFileSystem.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"

namespace
{
enum MapInitializationConstants
{
    DefaultSeason = 1,
    PlayerCount = 16,
    GoldResource = 0,
    ObserverPlayerIndex = PlayerCount - 1,
    ObserverControl = 3,
    SettlementWithoutPopulationScaling = 14,
    UnspecifiedSetting = -1,
    MinimumGameSpeed = 1,
    MaximumGameSpeed = 100000,
    PopulationPercentDivisor = 100,
    TerrainXmlBufferCapacity = 0x800,
    MapStartScriptCount = 8,
    PlayerScriptCount = PlayerCount * MapStartScriptCount
};

const unsigned int kScriptThreadIdBase = 0x04ba74bdU;
const unsigned int kNoScriptIndex = 0xffffffffU;
const unsigned int kScriptInstructionLimit = 15000;
const int kSuspendedThreadTime = -1;
const unsigned char kScriptFinished = 1;
const unsigned char kScriptRestarting = 3;
const char kOwnedScriptNameMarker = 1;

bool IsScriptThread(unsigned int id, unsigned int scriptCount)
{
    return id >= kScriptThreadIdBase && id <= scriptCount + kScriptThreadIdBase - 1;
}

void DestroyScriptState(ScriptThreadState* state)
{
    if (!state)
    {
        return;
    }
    if (state->interpreter)
    {
        delete static_cast<CVXPersistent*>(state->interpreter);
        state->interpreter = 0;
    }
    delete state;
}

const unsigned int kFirstScriptThreadId = 0x04ba74bdu;
const unsigned int kScriptHashBucketCount = 0xffffffffu;

unsigned int HashScriptId(const char* scriptId)
{
    CPtrPool* pool = GetMemoryPool();
    unsigned int length = StringLength(scriptId);
    char* copy = static_cast<char*>(pool->Allocate(length + 1));
    CopyString(copy, scriptId);
    unsigned int hash = HashString(copy, kScriptHashBucketCount);
    GetMemoryPool()->Free(copy);
    return hash;
}

const char kSharedScriptIdMarker = 1;
const unsigned int kScriptIdReferenceCountIndex = 1;
const unsigned int kSharedScriptIdPrefixSize = 2;
const unsigned char kMinimumScriptIdReferenceCount = 1;
const unsigned int kStringTerminatorSize = 1;

void RetainScriptId(const char*& scriptId)
{
    char* text = const_cast<char*>(scriptId);
    if (text[0] == kSharedScriptIdMarker)
    {
        unsigned char referenceCount = static_cast<unsigned char>(text[kScriptIdReferenceCountIndex]);
        ++referenceCount;
        text[kScriptIdReferenceCountIndex] = static_cast<char>(
            referenceCount ? referenceCount : kMinimumScriptIdReferenceCount);
        return;
    }

    unsigned int length = 0;
    while (scriptId[length])
    {
        ++length;
    }
    char* owned = new char[length + kSharedScriptIdPrefixSize + kStringTerminatorSize];
    owned[0] = kSharedScriptIdMarker;
    owned[kScriptIdReferenceCountIndex] = kMinimumScriptIdReferenceCount;
    stl::copy(scriptId, scriptId + length + kStringTerminatorSize, owned + kSharedScriptIdPrefixSize);
    delete[] scriptId;
    scriptId = owned;
}
}

void CVXScriptable::InitializeMapStartScripts()
{
    InitializeScripts(MapStartScriptCount);
}

void CVXScriptable::Initialize()
{
    InitializeScripts(PlayerScriptCount);
}

void* CVXScriptable::CastTo(const char* className)
{
    if (className == kScriptableClassToken)
    {
        return this;
    }
    return CVXThreadable::CastTo(className);
}

CVXScriptable::CVXScriptable(ThreadManager* manager, unsigned int useHashedScripts,
    unsigned int allocateHandle, unsigned int handleMode)
    : CVXThreadable(manager, allocateHandle, handleMode), hashed(useHashedScripts)
{
}

CVXScriptable::~CVXScriptable()
{
    ClearThreads();
}

__declspec(noinline) void CVXScriptable::InitializeScripts(unsigned int maxScripts)
{
    MaxScripts = maxScripts;
    InitializeThreads();
}

unsigned int CVXScriptable::GetThreadCount()
{
    return MaxScripts;
}

const char* ScheduleScriptCall(CVXScriptable* object, unsigned int scriptIndex, const char* scriptKey,
    unsigned int delay, unsigned int callInterval, ...)
{
    auto* script = static_cast<ScriptLookupEntry*>(g_scriptLibrary->FindScript(scriptKey));
    va_list arguments;
    va_start(arguments, callInterval);
    const char* error = object->ScheduleScriptProgram(scriptIndex, script->program, 0,
        delay, callInterval, arguments, script->name);
    va_end(arguments);
    return error;
}

const char* CVXScriptable::ScheduleScriptCall(unsigned int scriptIndex, const char* scriptKey,
    unsigned int delay, unsigned int callInterval, void* arguments)
{
    auto* script = static_cast<ScriptLookupEntry*>(g_scriptLibrary->FindScript(scriptKey));
    return ScheduleScriptProgram(scriptIndex, script->program, 0, delay, callInterval,
        arguments, script->name);
}

const char* ScheduleScriptProgramCall(CVXScriptable* object, unsigned int scriptIndex, void* program,
    unsigned int initialState, unsigned int delay, unsigned int callInterval, ...)
{
    va_list arguments;
    va_start(arguments, callInterval);
    const char* error = object->ScheduleScriptProgram(scriptIndex, program, initialState, delay,
        callInterval, arguments, nullptr);
    va_end(arguments);
    return error;
}

const char* CVXScriptable::ScheduleScriptProgram(
    unsigned int scriptIndex, void* program, unsigned int initialState, unsigned int delay,
    unsigned int callInterval, void* arguments, const char* scriptId)
{
    ScriptThreadState* volatile state = new ScriptThreadState;
    state->scriptId = scriptId;
    state->callInterval = callInterval;
    state->interpreter = new ScriptInterpreter(
        static_cast<const ScriptBytecodeHeader*>(program), static_cast<unsigned char*>(arguments));
    const char* error = state->interpreter->error;
    if (error)
    {
        DestroyScriptState(state);
        return error;
    }

    state->interpreter->ownsCode = initialState;
    ScheduleThread(scriptIndex + kFirstScriptThreadId, delay)->SetScriptState(state);
    return 0;
}

void CVXScriptable::OnThreadRemoved(ThreadRecord* thread)
{
    if (!IsScriptThread(thread->id, MaxScripts))
    {
        return;
    }
    ScriptThreadState* state = thread->GetScriptState();
    if (!state)
    {
        return;
    }
    if (state->scriptId && state->scriptId[0] == kOwnedScriptNameMarker)
    {
        delete[] state->scriptId;
    }
    delete state->interpreter;
    state->interpreter = nullptr;
    delete state;
}

void CVXScriptable::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    g_currentScriptObject = this;
    g_currentScriptIndex = thread->id - kScriptThreadIdBase;
    BeforeScriptExecution(thread->id - kScriptThreadIdBase);
    ScriptThreadState* state = thread->GetScriptState();
    unsigned int delay = state->callInterval;
    unsigned int executionResult = state->interpreter->Execute(kScriptInstructionLimit, &delay,
        reinterpret_cast<unsigned int>(hashed ? &g_gameHashesScriptExecutionComponent : nullptr));
    g_currentScriptObject = nullptr;
    g_currentScriptIndex = kNoScriptIndex;
    if (AfterScriptExecution(thread->id - kScriptThreadIdBase, executionResult) ||
        thread->scheduledTime == kSuspendedThreadTime)
    {
        return;
    }
    unsigned char status = state->interpreter->status;
    if (status == kScriptFinished || status == kScriptRestarting)
    {
        DeleteThread(thread->id);
        OnScriptFinished(thread->id - kScriptThreadIdBase, status == kScriptRestarting);
    }
    else if (delay == kNoScriptIndex)
    {
        SuspendThread(thread->id);
    }
    else
    {
        RescheduleThread(thread, delay);
    }
}

__declspec(noinline) int CVXScriptable::TestScriptThreadZeroStatus(unsigned int scriptIndex)
{
    const unsigned int threadId = scriptIndex + kScriptThreadIdBase;
    return FindThread(threadId) && !IsThreadScheduleUnset(threadId);
}

void CVXScriptable::StopScript(unsigned int scriptIndex, int notify, unsigned int result)
{
    DeleteThread(scriptIndex + kFirstScriptThreadId);
    if (notify)
    {
        OnScriptFinished(scriptIndex, result);
    }
}

void CVXScriptable::FindUnusedScriptIndex(unsigned int* result, unsigned int first, unsigned int last)
{
    unsigned int upper = last == kNoScriptIndex ? MaxScripts - 1 : last;
    if (FindUnusedThreadId(&last, first + kScriptThreadIdBase, upper + kScriptThreadIdBase))
    {
        *result = last - kScriptThreadIdBase;
    }
}

ScriptExecutionState* CVXScriptable::GetScriptThreadState(unsigned int scriptIndex)
{
    ThreadRecord* thread = FindThread(scriptIndex + kFirstScriptThreadId);
    return thread ? thread->GetExecutionState() : 0;
}

void CVXScriptable::PersistThreadParams(CVXPersistStream* stream, ThreadRecord* thread)
{
    if (thread->id < kFirstScriptThreadId ||
        thread->id > static_cast<unsigned int>(MaxScripts) + kFirstScriptThreadId - 1)
    {
        CVXThreadable::PersistThreadParams(stream, thread);
        return;
    }

    const bool usesPersistenceContext = g_scriptPersistenceContext != 0;
    ScriptThreadState* state;
    if (stream->loading)
    {
        state = new ScriptThreadState;
        thread->SetScriptState(state);
    }
    else
    {
        state = thread->GetScriptState();
    }

    if (!usesPersistenceContext && !state->scriptId)
    {
        const char* error = g_rleMappingError;
        throw error;
    }

    stream->SerializeInt(&state->callInterval, "ThreadCallInterval");
    stream->SerializeStringValue(&state->scriptId, "ScriptID");

    if (usesPersistenceContext)
    {
        if (!stream->loading)
        {
            g_scriptPersistenceContext->RegisterScriptObject(state->scriptId, state->interpreter);
            return;
        }

        state->interpreter = new ScriptInterpreter(&g_scriptRegistry, 0);
        if (!state->interpreter)
        {
            const char* error = g_outOfMemoryError;
            throw error;
        }
        g_scriptPersistenceContext->RegisterNamedValue(state->scriptId, state->interpreter);
        RetainScriptId(state->scriptId);
        return;
    }

    unsigned int hash = HashScriptId(state->scriptId);
    auto script = g_scriptLibrary->scripts.find(hash);
    if (script == g_scriptLibrary->scripts.end())
    {
        const char* error = g_iniInvalidIntegerError;
        throw error;
    }

    ScriptLibraryEntry& record = script->second;
    if (stream->loading)
    {
        int savedHash;
        stream->SerializeInt(&savedHash, "Hash");
        if (record.hash != savedHash)
        {
            const char* error = g_iniInvalidIntegerError;
            throw error;
        }

        state->interpreter = new ScriptInterpreter(
            &g_scriptRegistry, static_cast<const ScriptBytecodeHeader*>(record.compiledScript));
        if (!state->interpreter)
        {
            const char* error = g_outOfMemoryError;
            throw error;
        }
        const char* error = state->interpreter->error;
        if (error)
        {
            DestroyScriptState(state);
            throw error;
        }

        delete[] state->scriptId;
        state->scriptId = record.name;
    }
    else
    {
        stream->SerializeInt(&record.hash, "Hash");
    }

    stream->SerializeObjectReference(state->interpreter, "interpreter");
}

void CVXScriptable::Persist(CVXPersistStream* stream)
{
    PersistTagScope scriptableScope(stream, "Scriptable");
    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeInt(&MaxScripts, "MaxScripts");
    }
    stream->SerializeUnsignedInt(&hashed, "hashed");
    CVXThreadable::Persist(stream);
}
