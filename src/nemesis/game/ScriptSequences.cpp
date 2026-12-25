#include "game/ScriptSequences.h"

#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "engine/Sequence.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "platform/CRuntime.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum SequenceStatus
{
    SequenceWaiting = 0,
    SequenceRunning = 1,
    SequenceFinished = 2
};

enum SequenceBindingType
{
    SequenceVoidType = 0,
    SequenceBoolType = 7,
    SequenceStringType = 11
};

unsigned int SequenceCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

// Sequences record their progress in the environment, under the name of the running game.
int PushWhetherSequenceHasStatus(ScriptStack& stack, const char* status)
{
    ScriptString* sequenceName = stack.PopString();
    stack.Push<bool>(g_environment->GetString(
        ("/SequenceStatus/" + g_game->name + "/" + sequenceName->text).c_str()) == status);
    ReleaseScriptString(sequenceName);
    return 0;
}
}

int Script_SequencesStatus(ScriptStack& stack)
{
    char text[256];
    for (const auto& entry : g_world->sequenceManager->sequences)
    {
        CVXSequence* sequence = entry.second;
        switch (sequence->GetStatus())
        {
        case SequenceWaiting:
            sprintf(text, "'%s' waiting.", entry.first.c_str());
            break;
        case SequenceRunning:
        {
            ScriptExecutionState* state = g_world->sequenceManager->GetScriptThreadState(sequence->scriptId);
            if (state)
                sprintf(text, "'%s' running. [Line %d]", entry.first.c_str(), state->context->sourceLine);
            else
                sprintf(text, "'%s' ERROR", entry.first.c_str());
            break;
        }
        case SequenceFinished:
            sprintf(text, "'%s' finished.", entry.first.c_str());
            break;
        }
        PrintConsoleFormatted(g_game->console, text);
    }
    return 0;
}

int Script_RunSequence(ScriptStack& stack)
{
    ScriptString* sequenceName = stack.PopString();
    if (g_world->sequenceManager->RunSequence(stl::string(sequenceName->text)))
        g_world->sequenceManager->RunReadySequences();
    else
        ReportScriptError("Could not find sequence named '%s' in function 'RunSequence'. Check the spelling.",
                          sequenceName->text);
    ReleaseScriptString(sequenceName);
    return 0;
}

int Script_IsRunning(ScriptStack& stack)
{
    return PushWhetherSequenceHasStatus(stack, "Running");
}

int Script_IsWaiting(ScriptStack& stack)
{
    return PushWhetherSequenceHasStatus(stack, "Waiting");
}

// Compiler gap: not proven equal to the original (different: 195 of 197 trials agree. First difference: call #0 to 006079a0: stack argument 2 is 0x4c in the original, 0x10014000 in the rebuilt). The game runs the original machine code for this function.
int Script_IsFinished(ScriptStack& stack)
{
    ScriptString* sequence = stack.PopString();
    {
        const stl::string prefixPath = kSequenceStatusPathPrefix + g_game->name;
        const stl::string separatorPath = prefixPath + kDirectorySlashSuffix;
        const stl::string path = separatorPath + sequence->text;
        const stl::string status = g_environment->GetString(path.c_str());
        stack.Push<bool>(status == kSequenceFinishedStatus);
    }
    ReleaseScriptString(sequence);
    return 0;
}

int RegisterSequenceScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, SequenceCallbackAddress(Script_RunSequence), "RunSequence", SequenceVoidType, 1, SequenceStringType);
    RegisterScriptFunction(registry, SequenceCallbackAddress(Script_SequencesStatus), "_SequencesStatus", SequenceVoidType, 0);
    RegisterScriptFunction(registry, SequenceCallbackAddress(Script_IsRunning), "IsRunning", SequenceBoolType, 1, SequenceStringType);
    RegisterScriptFunction(registry, SequenceCallbackAddress(Script_IsWaiting), "IsWaiting", SequenceBoolType, 1, SequenceStringType);
    RegisterScriptFunction(registry, SequenceCallbackAddress(Script_IsFinished), "IsFinished", SequenceBoolType, 1, SequenceStringType);
    return 0;
}
