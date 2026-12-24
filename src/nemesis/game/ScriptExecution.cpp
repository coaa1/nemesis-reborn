#include "game/ScriptExecution.h"

#include "base/Logger.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "engine/Scriptable.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "resource/HandleObject.h"
#include "world/World.h"

namespace
{
const unsigned int kWorldRunScriptIndex = 9;
const unsigned int kScriptCallInterval = 100;

Logger* EnsureScriptLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ReportScriptCompilationError(const char* scriptName)
{
    if (!EnsureScriptLogger()->reportInvalidThread)
    {
        return;
    }

    LogFormatted(EnsureScriptLogger(), "\r\n ");
    Logger* logger = EnsureScriptLogger();
    LogFormattedWithContinuationPrefix(
        logger, "Error compiling %s: %s", scriptName, g_scriptCompilerDiagnostics->diagnosticBuffer);
}

void LogScriptCompilationError(const char* script)
{
    if (!EnsureScriptLogger()->reportInvalidThread)
    {
        return;
    }
    LogFormatted(EnsureScriptLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(EnsureScriptLogger(), "Error compiling %s: %s",
                                      script, g_scriptCompilerDiagnostics->diagnosticBuffer);
}
}

int Script_Run(ScriptStack& stack)
{
    ScriptString* script = stack.PopString();
    bool succeeded = false;

    if (script && script->text[0])
    {
        const char* scriptName = script->text;
        if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void", 1) &&
            !ScheduleScriptCall(g_world, kWorldRunScriptIndex, scriptName, 0, kScriptCallInterval))
        {
            succeeded = true;
        }
        else if (EnsureScriptLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureScriptLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(EnsureScriptLogger(), "Cannot run '%s' script", script->text);
        }
    }

    ReleaseScriptString(script);
    stack.Push<bool>(succeeded);
    return 0;
}

int Script_Run_2(ScriptStack& stack)
{
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Run_3(ScriptStack& stack)
{
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int i1", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName, firstArgument);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Run_4(ScriptStack& stack)
{
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int i1, int i2", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName, firstArgument, secondArgument);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Run_5(ScriptStack& stack)
{
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int i1, int i2, int i3", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName, firstArgument, secondArgument, thirdArgument);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Run_6(ScriptStack& stack)
{
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int i1, int i2, int i3, int i4", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName, firstArgument, secondArgument, thirdArgument, fourthArgument);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Run_7(ScriptStack& stack)
{
    int fifthArgument = stack.Pop<int>();
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    const char* scriptName = script ? script->text : 0;

    if (!g_scriptLibrary->CompileScriptFile(scriptName, scriptName, "void, int i1, int i2, int i3, int i4, int i5", 0))
    {
        ExecuteNamedScript(g_scriptLibrary, scriptName, firstArgument, secondArgument, thirdArgument, fourthArgument, fifthArgument);
    }
    else
    {
        ReportScriptCompilationError(scriptName);
    }

    ReleaseScriptString(script);
    return 0;
}

int Script_Settlement_Run(ScriptStack& stack)
{
    ScriptString* scriptString = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    const char* script = scriptString ? scriptString->text : 0;
    if (g_scriptLibrary->CompileScriptFile(script, script, "void, Settlement set", 0))
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, settlement);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    return 0;
}

int Script_IRun(ScriptStack& stack)
{
    ScriptString* scriptString = stack.PopString();
    const char* script = scriptString ? scriptString->text : 0;
    const char* compileError = g_scriptLibrary->CompileScriptFile(script, script, "int", 0);
    int returnValue = 0;
    if (compileError)
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &returnValue);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    stack.Push(returnValue);
    return 0;
}

int Script_IRun_2(ScriptStack& stack)
{
    int firstArgument = stack.Pop<int>();
    ScriptString* scriptString = stack.PopString();
    const char* script = scriptString ? scriptString->text : 0;
    const char* compileError = g_scriptLibrary->CompileScriptFile(script, script, "int, int i1", 0);
    int returnValue = 0;
    if (compileError)
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &returnValue);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference, firstArgument);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    stack.Push(returnValue);
    return 0;
}

int Script_IRun_3(ScriptStack& stack)
{
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* scriptString = stack.PopString();
    const char* script = scriptString ? scriptString->text : 0;
    const char* compileError = g_scriptLibrary->CompileScriptFile(script, script, "int, int i1, int i2", 0);
    int returnValue = 0;
    if (compileError)
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &returnValue);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference, firstArgument, secondArgument);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    stack.Push(returnValue);
    return 0;
}

int Script_IRun_4(ScriptStack& stack)
{
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* scriptString = stack.PopString();
    const char* script = scriptString ? scriptString->text : 0;
    const char* compileError = g_scriptLibrary->CompileScriptFile(script, script, "int, int i1, int i2, int i3", 0);
    int returnValue = 0;
    if (compileError)
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &returnValue);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference, firstArgument, secondArgument, thirdArgument);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    stack.Push(returnValue);
    return 0;
}

int Script_IRun_5(ScriptStack& stack)
{
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* scriptString = stack.PopString();
    const char* script = scriptString ? scriptString->text : 0;
    const char* compileError = g_scriptLibrary->CompileScriptFile(script, script, "int, int i1, int i2, int i3, int i4", 0);
    int returnValue = 0;
    if (compileError)
    {
        LogScriptCompilationError(script);
    }
    else
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &returnValue);
        ScriptObjectReference reference = {handle, 0};
        ExecuteNamedScript(g_scriptLibrary, script, reference, firstArgument, secondArgument, thirdArgument, fourthArgument);
        ReleaseHandle(handle);
    }
    ReleaseScriptString(scriptString);
    stack.Push(returnValue);
    return 0;
}

int Script_IRun_6(ScriptStack& stack)
{
    const int fifthArgument = stack.Pop<int>();
    const int fourthArgument = stack.Pop<int>();
    const int thirdArgument = stack.Pop<int>();
    const int secondArgument = stack.Pop<int>();
    const int firstArgument = stack.Pop<int>();
    ScriptString* scriptString = stack.PopString();
    const char* scriptName = scriptString ? scriptString->text : nullptr;

    const char* error = g_scriptLibrary->CompileScriptFile(
        scriptName, scriptName, "int, int i1, int i2, int i3, int i4, int i5", 0);

    int scriptResult = 0;
    if (!error)
    {
        unsigned short handle;
        handle = *AllocateAsyncHandle(&handle, &scriptResult);

        ScriptObjectReference reference;
        reference.handle = handle;
        reference.offset = 0;
        ExecuteNamedScript(g_scriptLibrary, scriptString ? scriptString->text : nullptr,
            reference, firstArgument, secondArgument, thirdArgument, fourthArgument, fifthArgument);
        ReleaseHandle(handle);
    }
    else
    {
        Logger* logger = EnsureScriptLogger();
        if (logger->reportInvalidThread)
        {
            logger = EnsureScriptLogger();
            LogFormatted(logger, "\r\n ");

            logger = EnsureScriptLogger();
            LogFormattedWithContinuationPrefix(
                logger, "Error compiling %s: %s", scriptName, g_scriptCompilerDiagnostics->diagnosticBuffer);
        }
    }

    ReleaseScriptString(scriptString);
    stack.Push(scriptResult);
    return 0;
}
