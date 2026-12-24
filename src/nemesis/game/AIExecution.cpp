#include "game/AIExecution.h"

#include "base/Geometry.h"
#include "base/Strings.h"
#include "engine/Scriptable.h"
#include "game/AI.h"
#include "game/ArmySquad.h"
#include "game/ScriptAI.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"

namespace
{
enum AIExecutionOrderType
{
    EmptyOrder = 0,
    SendSquadOrder = 1,
    TrainUnitsOrder = 2,
    UpgradeSettlementOrder = 3,
    SupplySettlementOrder = 4,
    SupplySquadOrder = 5
};

const short NoExecutionOrder = -1;
const int PriorityBandSize = 5;
const unsigned int PayloadHandleShift = 16;
const unsigned int PayloadUpperWordMask = 0xffff0000u;

void ReleaseExecutionOrder(CExecutionAI& executionAI, short orderIndex)
{
    AIExecutionOrder& order = executionAI.todo[orderIndex];
    if (order.type == SendSquadOrder)
    {
        ArmySquad* squad = GetPlayerSquad(executionAI.owner->player, static_cast<unsigned short>(order.subjectId));
        UpdateSquadRegionRegistrationWithDefaults(squad->id, static_cast<unsigned short>(order.payload), 0);
        squad->order = static_cast<unsigned short>(NoExecutionOrder);
    }
    order.subjectId = executionAI.firstFree;
    executionAI.firstFree = orderIndex;
    order.type = EmptyOrder;
}

enum ExecutionOrderType
{
    ExecuteSendSquadOrder = 1,
    TrainOrder = 2,
    ExecuteUpgradeSettlementOrder = 3,
    ExecuteSupplySettlementOrder = 4,
    ExecuteSupplySquadOrder = 5
};

const unsigned int ExecutionScriptIndex = 2;
const unsigned int ExecutionScriptInterval = 100;
const unsigned int SquadJoinDistance = 240;

// A squad named by its player and its index; the rest of the word carries no meaning and is left unset.
struct PackedSquad
{
    PackedSquad(unsigned int player, short squadIndex) : player(player), index(squadIndex)
    {
    }

    ArmySquad* Find() const
    {
        return GetPlayerSquad(player, index);
    }

    unsigned int player : 4;
    unsigned int index : 12;
    unsigned int unused : 16;
};

// The payload's low half names the order's destination for every order except training.
unsigned short GetDestination(const AIExecutionOrder& order)
{
    return static_cast<unsigned short>(order.payload);
}

// Adds the squad to the list and makes the gaika it stands in its new starting point.
void SendSquadWithList(int squadList, PackedSquad squad)
{
    AppendSquadToList(squadList, reinterpret_cast<const unsigned int&>(squad));

    ArmySquad* located = squad.Find();
    ArmySquad* departing = squad.Find();
    departing->sourceGaika = located->gaikaIn;
}

Point32 GetOrderPosition(const CVXAI& owner, const AIExecutionOrder& order)
{
    CVXUnit* leader = 0;
    if (order.type == ExecuteSendSquadOrder)
    {
        ArmySquad* squad = GetPlayerSquad(owner.player, static_cast<unsigned short>(order.subjectId));
        if (squad)
        {
            leader = squad->GetLeader();
        }
    }

    Point32 position(-1, -1);
    if (leader)
    {
        leader->GetTargetPosition(&position);
    }
    return position;
}

bool AreWithinJoinDistance(const Point32& first, const Point32& second)
{
    unsigned int deltaX = first.x - second.x;
    unsigned int deltaY = first.y - second.y;
    return IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY) < SquadJoinDistance;
}
}

void RemoveExecutionOrderForPackedSquad(unsigned int packedSquadId)
{
    constexpr unsigned int PlayerMask = 15;
    constexpr unsigned int SquadMask = 4095;
    constexpr unsigned int SquadShift = 4;
    CVXAI* ai = g_game->players[packedSquadId & PlayerMask].ai;
    if (ai)
    {
        ai->executionAI->RemoveSquadOrder((packedSquadId >> SquadShift) & SquadMask);
    }
}

CExecutionAI::CExecutionAI(CVXAI* owner)
    : firstFree(NoExecutionOrder), originX(-1), originY(-1), owner(owner)
{
}

void CExecutionAI::Persist(CVXPersistStream* archive)
{
    FormatSharedString("CExecutionAI::Persist()\n");
    archive->SerializeUShort(reinterpret_cast<unsigned short*>(&firstFree), "FirstFree");
    archive->SerializeIntPair(&originX, "View");

    PersistTagScope todoScope(archive, "Todo");
    int count;
    {
        XmlTagScope propertiesScope(archive, "properties");
        if (!archive->loading)
        {
            count = static_cast<int>(todo.size());
            archive->SerializeInt(&count, "count");
        }
        else
        {
            archive->SerializeInt(&count, "count");
            todo.clear();
        }
    }

    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        XmlTagScope objectScope(archive, "object");
        if (!archive->loading)
        {
            archive->SerializeBytes(&todo[index], sizeof(AIExecutionOrder), "order");
        }
        else
        {
            AIExecutionOrder order;
            archive->SerializeBytes(&order, sizeof(order), "order");
            todo.push_back(order);
        }
    }
}

void CExecutionAI::Update()
{
    short selected = NoExecutionOrder;
    for (short index = 0; index < static_cast<short>(todo.size()); ++index)
    {
        AIExecutionOrder& candidate = todo[index];
        if (candidate.type == EmptyOrder || candidate.priority <= 0)
        {
            continue;
        }
        if (selected == NoExecutionOrder || IsOrderPreferred(&candidate, &todo[selected]))
        {
            selected = index;
        }
    }
    if (selected != NoExecutionOrder)
    {
        ExecuteOrder(&todo[selected]);
    }
    if (static_cast<short>(todo.size()) > 0 && todo.front().priority > 1)
    {
        --todo.front().priority;
    }
}

int AddAIExecutionOrder(CExecutionAI* executionAI, unsigned int priority, unsigned int type,
                        unsigned int subjectId, unsigned int value, unsigned char option)
{
    AIExecutionOrder order;
    order.type = static_cast<unsigned short>(type);
    order.priority = static_cast<short>(priority);
    switch (order.type)
    {
    case SendSquadOrder:
    {
        order.subjectId = static_cast<short>(subjectId);
        order.payload = (order.payload & PayloadUpperWordMask) | static_cast<unsigned short>(value);
        ArmySquad* squad = GetPlayerSquad(executionAI->owner->player, subjectId);
        if (squad && static_cast<short>(squad->order) >= 0)
        {
            executionAI->RemoveOrder(static_cast<short>(squad->order));
        }
        break;
    }
    case TrainUnitsOrder:
    {
        order.subjectId = static_cast<short>(subjectId);
        const char* unitType = reinterpret_cast<const char*>(value);
        int length = StringLength(unitType);
        char* unitTypeCopy = new char[length + 1];
        CopyString(unitTypeCopy, unitType);
        order.payload = reinterpret_cast<unsigned int>(unitTypeCopy);
        order.trainingCount = option;
        break;
    }
    case UpgradeSettlementOrder:
        order.subjectId = static_cast<short>(subjectId);
        break;
    case SupplySettlementOrder:
    case SupplySquadOrder:
        order.subjectId = static_cast<short>(subjectId);
        order.payload = (order.payload & PayloadUpperWordMask) | static_cast<unsigned short>(value);
        break;
    }

    short orderIndex = executionAI->firstFree;
    if (orderIndex != NoExecutionOrder)
    {
        short nextFree = executionAI->todo[orderIndex].subjectId;
        executionAI->todo[orderIndex] = order;
        executionAI->firstFree = nextFree;
    }
    else
    {
        orderIndex = static_cast<short>(executionAI->todo.size());
        executionAI->todo.push_back(order);
    }

    if (order.type == SendSquadOrder)
    {
        unsigned int squadKey = static_cast<unsigned short>(order.subjectId) |
                               (static_cast<unsigned int>(static_cast<unsigned short>(order.payload)) << PayloadHandleShift);
        ArmySquad* squad = GetPlayerSquad(executionAI->owner->player, squadKey);
        UpdateSquadRegionRegistrationWithDefaults(squad->id, 0, order.payload);
        squad->order = static_cast<unsigned short>(orderIndex);
    }
    return 0;
}

void CExecutionAI::RemoveOrder(short orderIndex)
{
    ReleaseExecutionOrder(*this, orderIndex);
}

__declspec(noinline) int CExecutionAI::RemoveSquadOrder(unsigned int squadId)
{
    ArmySquad* squad = GetPlayerSquad(owner->player, squadId);
    if (!squad || static_cast<short>(squad->order) < 0)
    {
        return 0;
    }
    ReleaseExecutionOrder(*this, static_cast<short>(squad->order));
    return 1;
}

int CExecutionAI::IsOrderPreferred(const AIExecutionOrder* candidate, const AIExecutionOrder* previous)
{
    if (candidate->priority <= 0)
    {
        return false;
    }

    short candidateBand = static_cast<short>(candidate->priority / PriorityBandSize);
    short previousBand = static_cast<short>(previous->priority / PriorityBandSize);
    if (candidateBand != previousBand)
    {
        return candidateBand > previousBand;
    }

    Point32 candidatePosition;
    CVXUnit* candidateLeader = nullptr;
    if (candidate->type == SendSquadOrder)
    {
        ArmySquad* squad = GetPlayerSquad(owner->player, static_cast<unsigned short>(candidate->subjectId));
        if (squad)
        {
            candidateLeader = squad->GetLeader();
        }
    }
    if (candidateLeader)
    {
        candidateLeader->GetTargetPosition(&candidatePosition);
    }
    else
    {
        candidatePosition.x = -1;
        candidatePosition.y = -1;
    }

    Point32 previousPosition;
    CVXUnit* previousLeader = nullptr;
    if (previous->type == SendSquadOrder)
    {
        ArmySquad* squad = GetPlayerSquad(owner->player, static_cast<unsigned short>(previous->subjectId));
        if (squad)
        {
            previousLeader = squad->GetLeader();
        }
    }
    if (previousLeader)
    {
        previousLeader->GetTargetPosition(&previousPosition);
    }
    else
    {
        previousPosition.x = -1;
        previousPosition.y = -1;
    }

    unsigned int candidateX = static_cast<unsigned int>(candidatePosition.x) - static_cast<unsigned int>(originX);
    unsigned int candidateY = static_cast<unsigned int>(candidatePosition.y) - static_cast<unsigned int>(originY);
    unsigned int previousX = static_cast<unsigned int>(previousPosition.x) - static_cast<unsigned int>(originX);
    unsigned int previousY = static_cast<unsigned int>(previousPosition.y) - static_cast<unsigned int>(originY);
    return static_cast<int>(candidateX * candidateX + candidateY * candidateY) <
           static_cast<int>(previousX * previousX + previousY * previousY);
}

void CExecutionAI::ExecuteOrder(AIExecutionOrder* order)
{
    if (owner->GetScriptThreadState(ExecutionScriptIndex))
    {
        return;
    }

    order->priority = 0;

    switch (order->type)
    {
    case ExecuteSendSquadOrder:
    {
        int squadList = AllocateSquadList();
        unsigned int player = owner->player;
        SendSquadWithList(squadList, PackedSquad(player, order->subjectId));

        // Squads close by that are bound for the same place travel together.
        for (short index = 0; index < static_cast<short>(todo.size()); ++index)
        {
            AIExecutionOrder& candidate = todo[index];
            if (candidate.priority <= 0 || candidate.type != ExecuteSendSquadOrder ||
                GetDestination(candidate) != GetDestination(*order))
            {
                continue;
            }

            Point32 orderPosition = GetOrderPosition(*owner, *order);
            Point32 candidatePosition = GetOrderPosition(*owner, candidate);
            if (AreWithinJoinDistance(orderPosition, candidatePosition))
            {
                SendSquadWithList(squadList, PackedSquad(player, candidate.subjectId));
                candidate.priority = 0;
            }
        }

        ScheduleScriptCall(owner, ExecutionScriptIndex, "data/ai/AIOSendSquad.vs", 0, ExecutionScriptInterval,
            squadList, GetDestination(*order));
        break;
    }

    case TrainOrder:
    {
        char* trainingData = reinterpret_cast<char*>(order->payload);
        ScheduleScriptCall(owner, ExecutionScriptIndex, "data/ai/AIOTrain.vs", 0, ExecutionScriptInterval,
            order->subjectId, trainingData, order->trainingCount);
        if (trainingData)
        {
            delete[] trainingData;
            order->payload = 0;
        }
        break;
    }

    case ExecuteUpgradeSettlementOrder:
        ScheduleScriptCall(owner, ExecutionScriptIndex, "data/ai/AIOUpgradeSet.vs", 0, ExecutionScriptInterval,
            order->subjectId);
        break;

    case ExecuteSupplySettlementOrder:
        ScheduleScriptCall(owner, ExecutionScriptIndex, "data/ai/AIOSupplySet.vs", 0, ExecutionScriptInterval,
            order->subjectId, static_cast<short>(GetDestination(*order)));
        break;

    case ExecuteSupplySquadOrder:
        ScheduleScriptCall(owner, ExecutionScriptIndex, "data/ai/AIOSupplySquad.vs", 0, ExecutionScriptInterval,
            order->subjectId, GetDestination(*order));
        break;
    }

    owner->WriteStoredIntegerToScriptThreadText(ExecutionScriptIndex);
}

int RegisterAIExecutionScripts()
{
    CompileScriptFileWithDiagnostics("data/ai/AIOSendSquad.vs", "void, SquadList l, GAIKA g");
    CompileScriptFileWithDiagnostics("data/ai/AIOTrain.vs", "void, int nSetIdx, str UnitType, int nCount");
    CompileScriptFileWithDiagnostics("data/ai/AIOUpgradeSet.vs", "void, int nSetIdx");
    CompileScriptFileWithDiagnostics("data/ai/AIOSupplySet.vs", "void, int nSetSrc, int nSetDst");
    CompileScriptFileWithDiagnostics("data/ai/AIOSupplySquad.vs", "void, int nSetSrc, int nSquad");
    return 0;
}
