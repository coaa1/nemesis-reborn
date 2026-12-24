#pragma once

class ScriptStack;

#pragma pack(push, 2)
// Identifier of a squad as script functions pass it on.
struct ScriptSquadId
{
    explicit ScriptSquadId(unsigned short squadId) : id(squadId)
    {
    }
    ScriptSquadId(const ScriptSquadId& other) : id(other.id)
    {
    }

    unsigned short id;
};
#pragma pack(pop)

int Script_Squad_SendTo(ScriptStack& stack);
int Script_Squad_AIDest(ScriptStack& stack);
int Script_Squad_OrderDest(ScriptStack& stack);
int Script_Squad_DelOrder(ScriptStack& stack);
int Script_Squad_GetFlags(ScriptStack& stack);
int Script_Squad_TestFlags(ScriptStack& stack);
int Script_Squad_SetFlags(ScriptStack& stack);
int Script_Squad_Lock(ScriptStack& stack);
int Script_Squad_Unlock(ScriptStack& stack);
int Script_Squad_LastFightTime(ScriptStack& stack);
int Script_Squad_InHolder(ScriptStack& stack);
int Script_Squad_pos(ScriptStack& stack);
int Script_Squad_health(ScriptStack& stack);
int Script_Squad_maxhealth(ScriptStack& stack);
int Script_Squad_food(ScriptStack& stack);
int Script_Squad_FoodComing(ScriptStack& stack);
int Script_Squad_SendFoodWagon(ScriptStack& stack);
int Script_Squad_EvalAttach(ScriptStack& stack);
int Script_Squad_Count(ScriptStack& stack);
int Script_Squad_HasFreedom(ScriptStack& stack);
int AppendInvalidTokenAndAdvanceCursor(ScriptStack& stack);
int CopyUnsignedWordAndAdvanceCursor(ScriptStack& stack, const unsigned int* source);
int PopAndReleaseSquadList(ScriptStack& stack);
int Script_SquadList_IsValid(ScriptStack& stack);
int Script_SquadList_EOL(ScriptStack& stack);
int Script_SquadList_Rewind(ScriptStack& stack);
int Script_SquadList_Next(ScriptStack& stack);
int Script_SquadList_Cur(ScriptStack& stack);
int Script_SquadList_Size(ScriptStack& stack);
int Script_SquadList_Eval(ScriptStack& stack);
int Script_SquadList_Lock(ScriptStack& stack);
int Script_SquadList_Unlock(ScriptStack& stack);
int Script_SquadList_Add(ScriptStack& stack);
int Script_SquadList_Select(ScriptStack& stack);
int Script_GetSquadCenter(ScriptStack& stack);
int Script_Squadize(ScriptStack& stack);
int Script_SquadList_Train(ScriptStack& stack);
int Script_Squad_CalcGoAround(ScriptStack& stack);
int Script_Squad_TakeNearbyItems(ScriptStack& stack);
int Script_Squad_UseTeleport(ScriptStack& stack);
int Script_Squad_InvadeThroughGate(ScriptStack& stack);

extern const char g_advanceCommandName[8];
extern const char g_moveCommandName[5];
extern const char* g_cvxCmdObjectClassName;
extern const char g_sneakCommandName[6];
