#include "ui/ScriptConversation.h"

#include "base/Logger.h"
#include "engine/Environment.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptWaits.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/MapViewportWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum
{
    kScriptStringValue = 11,
    kConversationVisibleFlags = 3,
    kConversationStartNotification = 0x18000010,
    kConversationHorizontalPlacement = 2,
    kConversationVerticalPlacement = 0
};

Logger* GetConversationLogger()
{
    if (!g_logger)
        g_logger = new Logger();
    return g_logger;
}

enum
{
    kShownWindowFlags = 3
};

stl::string GetConversationResult(const char* name)
{
    stl::string conversationName(name);
    stl::string key = "/" + conversationName + "/Return Value";
    return g_environment->GetString(key.c_str());
}

void PushString(ScriptStack& stack, const char* text)
{
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(kScriptStringValue);
}

enum
{
    kConversationListBufferSize = 8192
};

enum ConversationBindingType
{
    ConversationBindingVoid = 0,
    ConversationBindingBool = 7,
    ConversationBindingString = 0x0b,
    ConversationBindingActorObject = 0x15,
    ConversationBindingConversation = 0x1d,
    ConversationBindingConversationReference = 0x11d
};

const unsigned short ConversationTypeAttributes = 4;
const int ConversationRunLatentParameter = 0;
const int RunConvLatentParameter = 4;

template<class Callback>
static unsigned int ConversationCallbackAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_Conversation_Init(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    ConversationWindow** destination = stack.PopObject<ConversationWindow*>();
    delete *destination;
    *destination = new ConversationWindow(kConversationHorizontalPlacement, kConversationVerticalPlacement);
    if ((*destination)->InitializeConversation(name->text))
    {
        ReportScriptError("'Conversation::Init' : Conversation named '%s' not present!", name->text);
        if (*destination)
        {
            delete *destination;
            *destination = 0;
        }
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_RunConv(ScriptStack& stack)
{
    // The arguments remain in place while the script waits.
    ScriptStack arguments = stack;
    bool firstCall = arguments.Pop<bool>();
    ConversationWindow** storage = arguments.PopStorage<ConversationWindow*>();
    ScriptString* name = arguments.PopString();

    if (firstCall)
    {
        ConversationWindow* conversation =
            new ConversationWindow(kConversationHorizontalPlacement, kConversationVerticalPlacement);
        if (conversation->InitializeConversation(name->text))
        {
            ReportScriptError("'RunConv' : Conversation named '%s' not present!", name->text);
            ReleaseScriptString(name);
            delete conversation;
            stack = arguments;
            PushString(stack, kEmptyTextLiteral);
            return 0;
        }
        *storage = conversation;
    }
    else
    {
        ConversationWindow* conversation = *storage;
        if (conversation->finished)
        {
            conversation->Invalidate(0, 1);
            stl::string result = GetConversationResult(name->text);
            ReleaseScriptString(name);
            delete conversation;
            g_mapViewport->UpdateMapViewportRedraw();
            stack = arguments;
            PushString(stack, result.c_str());
            return 0;
        }
        if (!g_activeConversation)
        {
            g_activeConversation = conversation;
            conversation->ModifyFlags(kShownWindowFlags, 0, 1);
            int pauseGame = reinterpret_cast<int>(storage);
            g_gameplayConfiguration->ReadInteger("GamePlay", "ConversationPause", &pauseGame);
            conversation->pauseGame = pauseGame;
            if (pauseGame)
            {
                g_game->OnPlayerJoined(0);
                g_game->VisitDirtyRegionMask();
            }
            conversation->inputWasEnabled = g_userInput->IsInputEnabled();
            if (!conversation->inputWasEnabled)
                g_userInput->SetInputEnabled(1, g_userInput->secondaryInputEnabled);
            conversation->PostNotification(conversation, kConversationStartNotification, 0, 0, 0);
            conversation->FocusActors();
        }
    }

    *g_scriptYieldDelay = 1;
    return 1;
}

int Script_Conversation_SetActor(ScriptStack& stack)
{
    CVXUnit* actor = stack.PopObject<CVXUnit>();
    ScriptString* name = stack.PopString();
    ConversationWindow* conversation = stack.Pop<ConversationWindow*>();
    if (!conversation)
    {
        ReportScriptError("Use of uninitialized 'Conversation' object!");
        ReleaseScriptString(name);
        return 0;
    }
    if (conversation->SetActor(name->text, actor, 0, 0))
        ReportScriptError("Possibly invalid actor name for function 'Conversation::SetActor'");
    ReleaseScriptString(name);
    return 0;
}

int Script_Conversation_Run(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<bool>();
    ConversationWindow** storage = arguments.PopObject<ConversationWindow*>();
    ConversationWindow* conversation = *storage;
    if (!conversation)
    {
        ReportScriptError("Use of uninitialized 'Conversation' object!");
        stack = arguments;
        return 0;
    }
    if (conversation->finished)
    {
        conversation->Invalidate(0, 1);
        if (*storage)
        {
            delete *storage;
            *storage = 0;
        }
        stack = arguments;
        return 0;
    }
    if (!g_activeConversation)
    {
        g_activeConversation = conversation;
        conversation->ModifyFlags(kConversationVisibleFlags, 0, 1);
        int pause;
        g_gameplayConfiguration->ReadInteger("GamePlay", "ConversationPause", &pause);
        conversation->pauseGame = pause;
        if (pause)
        {
            g_game->OnPlayerJoined(0);
            g_game->VisitDirtyRegionMask();
        }
        conversation->inputWasEnabled = g_userInput->inputEnabled;
        if (!conversation->inputWasEnabled)
            g_userInput->SetInputEnabled(1, g_userInput->secondaryInputEnabled);
        conversation->PostNotification(conversation, kConversationStartNotification, 0, 0, 0);
        (*storage)->FocusActors();
    }
    *g_scriptYieldDelay = 1;
    return 1;
}

// Compiler gap: not proven equal to the original (different: 219 of 253 trials agree. First difference: memory at 0x1002220c: original leaves 0x00016575, rebuilt leaves 0x10006575). The game runs the original machine code for this function.
int Script_ConvResult(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stl::string value = GetConversationResult(name->text);
    stack.Push(CreateScriptString(value.c_str()));
    stack.PushCleanupRecord(kScriptStringValue);
    ReleaseScriptString(name);
    return 0;
}

int Script_ActorPresent(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    bool present = false;
    if (g_activeConversation)
    {
        for (unsigned int index = 0; index < g_activeConversation->actorNames.size(); ++index)
        {
            if (g_activeConversation->actorNames[index] == name->text && g_activeConversation->actors[index])
            {
                present = true;
                break;
            }
        }
    }
    stack.Push(present);
    ReleaseScriptString(name);
    return 0;
}

int Script_ListConvs(ScriptStack& stack)
{
    char names[kConversationListBufferSize];
    strcpy(names, "");
    for (const auto& conversation : g_globalConversations->conversationFilenames)
    {
        strcat(names, conversation.first.c_str());
        strcat(names, " ");
    }
    for (const auto& conversation : g_localConversations->conversationFilenames)
    {
        strcat(names, conversation.first.c_str());
        strcat(names, " ");
    }
    names[strlen(names) - 1] = '\0';
    stack.Push(CreateScriptString(names));
    stack.PushCleanupRecord(kScriptStringValue);
    return 0;
}

int Script_Conversation_SetDefActor(ScriptStack& stack)
{
    ScriptString* icon = stack.PopString();
    ScriptString* actor = stack.PopString();
    ConversationWindow* conversation = stack.Pop<ConversationWindow*>();
    if (!conversation)
    {
        ReportScriptError("Use of uninitialized 'Conversation' object!");
        ReleaseScriptString(actor);
        ReleaseScriptString(icon);
        return 0;
    }
    conversation->defaultSpeakerText = actor->text;
    const char* iconName = icon->text;
    if (iconName)
    {
        SharedBitmap* portrait = AcquireSharedBitmap(iconName, 0);
        if (!portrait && GetConversationLogger()->reportInvalidThread)
        {
            LogFormatted(GetConversationLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetConversationLogger(), "SetActor: Icon bitmap not found ('%s')!", iconName);
        }
        conversation->defaultPortrait = portrait;
    }
    ReleaseScriptString(actor);
    ReleaseScriptString(icon);
    return 0;
}

int RegisterConversationScriptBindings(ScriptBindingRegistry* registry)
{
    registry->RegisterType("Conversation", ConversationBindingConversation, ConversationTypeAttributes,
        ConversationCallbackAddress(Script_PushIntZero), ConversationCallbackAddress(Script_PushInt),
        ConversationCallbackAddress(SubtractFourFromUnsigned), 0, 0);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_Conversation_Init), "Conversation::Init",
        ConversationBindingVoid, 2, ConversationBindingConversationReference, ConversationBindingString);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_Conversation_SetActor),
        "Conversation::SetActor", ConversationBindingVoid, 3,
        ConversationBindingConversation, ConversationBindingString, ConversationBindingActorObject);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_Conversation_SetDefActor),
        "Conversation::SetDefActor", ConversationBindingVoid, 3,
        ConversationBindingConversation, ConversationBindingString, ConversationBindingString);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_ActorPresent), "ActorPresent",
        ConversationBindingBool, 1, ConversationBindingString);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_ConvResult), "ConvResult",
        ConversationBindingString, 1, ConversationBindingString);
    RegisterLatentScriptFunction(registry, ConversationCallbackAddress(Script_Conversation_Run),
        "Conversation::Run", ConversationRunLatentParameter, ConversationBindingVoid, 1,
        ConversationBindingConversationReference);
    RegisterLatentScriptFunction(registry, ConversationCallbackAddress(Script_RunConv), "RunConv",
        RunConvLatentParameter, ConversationBindingString, 1, ConversationBindingString);
    RegisterScriptFunction(registry, ConversationCallbackAddress(Script_ListConvs), "_ListConvs",
        ConversationBindingString, 0);
    return 0;
}
