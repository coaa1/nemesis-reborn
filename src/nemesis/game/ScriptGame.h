#pragma once
#include "platform/CRuntime.h"

class PrefixedTextBuffer;
class ScriptBindingRegistry;
class ScriptStack;

#pragma pack(push, 2)
#pragma pack(push, 1)
// Orders class name pointers by the text they reference.
struct ClassNameLess
{
    bool operator()(const char* left, const char* right) const
    {
        return strcmp(left, right) < 0;
    }

    unsigned char reserved;   // copied into each map with the comparator (006dabf0), never read
};
#pragma pack(pop)
#pragma pack(pop)

int Script_SetSpeed(ScriptStack& stack);
int Script_GetSpeed(ScriptStack& stack);
int Script_Party(ScriptStack& stack);
int Script_GetTime(ScriptStack& stack);
int Script_EndGame(ScriptStack& stack);
int Script_EndGame_2(ScriptStack& stack);
int Script_IsMultiplayer(ScriptStack& stack);
int Script_SetDifficulty(ScriptStack& stack);
int Script_GetDifficulty(ScriptStack& stack);
int Script_TogglePause(ScriptStack& stack);
int Script_GetTeamMilitaryScore(ScriptStack& stack);
int Script_GetTeamPowerScore(ScriptStack& stack);
int Script_GetTeamAchievementsScore(ScriptStack& stack);
int Script_GetTeamOverallScore(ScriptStack& stack);
int Script_NoTents(ScriptStack& stack);
int Script_SetPlayerStatus(ScriptStack& stack);
int Script_SetPlayerStatus_2(ScriptStack& stack);
int Script_CheckClasses(ScriptStack& stack);
int Script_Save_2(ScriptStack& stack);
int Script_Load_2(ScriptStack& stack);
int Script_ChMap(ScriptStack& stack);
int Script_Desync(ScriptStack& stack);
int Script_TestSave(ScriptStack& stack);
int Script_TestLoad(ScriptStack& stack);
int Script_Pause(ScriptStack& stack);
int Script_EdgeOfForever(ScriptStack& stack);
int Script_TestAdventure(ScriptStack& stack);
int Script_TestAdventureDebug(ScriptStack& stack);
int Script_SettlementCount(ScriptStack& stack);
int Script_GetItem(ScriptStack& stack);
int RegisterAdditionalGameScriptFunctions(ScriptBindingRegistry* registry);

extern int g_noTentsCache;
extern const char kScenariosDirectoryPrefix[11];
extern PrefixedTextBuffer* g_scopeStack;
extern int g_pauseStateBeforePause;
extern char* g_endGameMessageTextEnd;
