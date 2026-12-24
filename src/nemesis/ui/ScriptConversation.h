#pragma once

class ConversationWindow;
class ScriptBindingRegistry;
class ScriptStack;

int Script_Conversation_Init(ScriptStack& stack);
int Script_RunConv(ScriptStack& stack);
int Script_Conversation_SetActor(ScriptStack& stack);
int Script_Conversation_Run(ScriptStack& stack);
int Script_ConvResult(ScriptStack& stack);
int Script_ActorPresent(ScriptStack& stack);
int Script_ListConvs(ScriptStack& stack);
int Script_Conversation_SetDefActor(ScriptStack& stack);
int RegisterConversationScriptBindings(ScriptBindingRegistry* registry);

extern ConversationWindow* g_activeConversation;
