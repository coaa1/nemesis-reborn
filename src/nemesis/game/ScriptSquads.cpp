#include "game/ScriptSquads.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/StandardContainers.h"
#include "engine/Environment.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/Command.h"
#include "game/Gaika.h"
#include "game/GlobalAI.h"
#include "game/Item.h"
#include "game/ItemHolder.h"
#include "game/Party.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/Teleport.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/deque.h"

namespace
{
constexpr unsigned int kPlayerIdentifierMask = 0xf;
constexpr unsigned int kSquadIdentifierShift = 4;
constexpr unsigned short kSquadSendDisabled = 1;
constexpr unsigned int kSendSquadOrder = 1;
const unsigned int SquadPlayerMask = 0x0f;
const unsigned int SquadIndexShift = 4;
const unsigned short SquadLocked = 8;
const unsigned short NoUnitHolder = 0xffff;

unsigned short PopSquadHandle(ScriptStack& stack)
{
    return static_cast<unsigned short>(stack.Pop<unsigned int>());
}

const unsigned short LogisticsSquadFlag = 4;
const unsigned int UnitObjectFlag = 0x400000;
const unsigned int BuildingObjectFlag = 0x800000;
const unsigned int AttachEligibleFlag = 0x1000000;
const unsigned int FreedomUnitFlag = 0x1000;
const int FoodResource = 1;
const int MinimumWarehouseFood = 100;
const unsigned int WarehouseDistanceAllowance = 1200;
const int ObjectCommandSignature = 2;
const int MaximumAttachSquadSize = 50;
const int UnderTargetAttachBonus = 100;
const int LevelsPerAttachMultiplier = 5;

stl::deque<unsigned int>::iterator SquadListEnd(ScriptSquadList* list)
{
    return list->squads ? list->squads->end() : g_emptyUintDequeIterator;
}

const unsigned int FoodWagonResource = 1;

// A squad on the script stack: only the lower half of the word is meaningful, and only that half is copied.
union ScriptSquadValue
{
    ScriptSquadValue(const ScriptSquadValue& source) : id(source.id)
    {
    }

    unsigned short id;
    unsigned int packed;
};

unsigned int GetDistance(const Point32& from, const Point32& to)
{
    unsigned int deltaX = from.x - to.x;
    unsigned int deltaY = from.y - to.y;
    return IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
}

CVXWagon* AsWagon(CObject* object)
{
    return object ? static_cast<CVXWagon*>(object->CastTo(g_cvxWagonClassName)) : nullptr;
}

CVXCmdObject* AsObjectCommand(CObject* command)
{
    return command ? static_cast<CVXCmdObject*>(command->CastTo(g_cvxCmdObjectClassName)) : nullptr;
}

// A wagon is taken when it follows a unit or heads for a building outside a stronghold.
bool IsAvailable(CVXWagon* wagon)
{
    CVXCmd* command = wagon->GetCommand(0);
    if (!command)
        return false;

    CVXCmdObject* objectCommand = AsObjectCommand(command);
    if (!objectCommand)
        return true;

    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(objectCommand->targetObjectId));
    if (!target)
        return true;
    if (target->dwFlags & UnitObjectFlag)
        return false;
    if (!(target->dwFlags & BuildingObjectFlag))
        return true;

    CVXBuilding* building = static_cast<CVXBuilding*>(target);
    return IsSettlementStronghold(static_cast<CVXSettlement*>(ResolveHandle(building->settlementId))) != 0;
}

CVXWagon* FindNearestFoodWagon(CVXArmy* army, const Point32& destination, int foodLimit,
                                      unsigned int maximumDistance, unsigned int& nearestDistance)
{
    CVXWagon* nearest = nullptr;
    for (unsigned int squadIndex = 1; squadIndex < army->squads.size(); ++squadIndex)
    {
        ArmySquad* squad = army->squads[squadIndex];
        if (!(squad->flags & LogisticsSquadFlag))
            continue;

        stl::deque<unsigned short>& members = squad->units.objectIds;
        for (stl::deque<unsigned short>::iterator member = members.begin(); member != members.end(); ++member)
        {
            CVXWagon* wagon = AsWagon(static_cast<CVXMapObj*>(ResolveHandle(*member)));
            if (!wagon || wagon->cargoType != FoodWagonResource || wagon->cargoAmount > foodLimit || !IsAvailable(wagon))
                continue;

            unsigned int distance = GetDistance(wagon->position, destination);
            if (distance <= maximumDistance && (!nearest || distance < nearestDistance))
            {
                nearest = wagon;
                nearestDistance = distance;
            }
        }
    }
    return nearest;
}

CVXSettlement* FindNearestFoodSettlement(unsigned int playerIndex, const Point32& destination,
                                                unsigned int maximumDistance, unsigned int& nearestDistance)
{
    CVXSettlement* nearest = nullptr;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement || settlement->player->playerIndex != playerIndex)
            continue;

        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse->cur_food < MinimumWarehouseFood)
            continue;

        Point32 position;
        unsigned int distance = GetDistance(*settlement->GetPosition(&position), destination);
        if (distance <= maximumDistance && (!nearest || distance < nearestDistance))
        {
            nearest = settlement;
            nearestDistance = distance;
        }
    }
    return nearest;
}

bool SendFoodWagon(unsigned int playerIndex, unsigned int squadIndex, int foodLimit,
                          unsigned int maximumDistance)
{
    PlayerState* player = &g_game->players[playerIndex];
    if (!player || !GetPlayerSquad(playerIndex, squadIndex)->GetLeader())
        return false;

    const Point32 destination = GetPlayerSquad(playerIndex, squadIndex)->GetLeader()->position;
    unsigned int wagonDistance = 0;
    CVXUnit* wagon =
        FindNearestFoodWagon(player->army, destination, foodLimit, maximumDistance, wagonDistance);
    unsigned int settlementDistance = 0;
    CVXSettlement* settlement =
        FindNearestFoodSettlement(playerIndex, destination, maximumDistance, settlementDistance);

    if (settlement && (!wagon || settlementDistance < wagonDistance + WarehouseDistanceAllowance))
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse)
        {
            int amount = foodLimit > warehouse->cur_food ? warehouse->cur_food : foodLimit;
            wagon = warehouse->CreateResourceTransport(amount, FoodWagonResource, 0);
        }
    }
    if (!wagon)
        return false;

    ScriptObjectReference leader;
    leader.handle = GetPlayerSquad(playerIndex, squadIndex)->GetLeader()->Handle;
    leader.offset = 0;
    CVXCmd* follow = DispatchCommandBySignatureType(wagon, "follow", ObjectCommandSignature, leader);
    if (!follow)
        return false;

    wagon->ClearCommands(false);
    wagon->AddCommand(follow, 0);
    wagon->RemoveCommand(0);
    return true;
}

enum
{
    SquadIndexMask = 0x0fff,
    MaximumScriptPlayers = 16
};

ScriptObjectList* ResolveObjectListArgument(ScriptStack referenceStack)
{
    return referenceStack.PopObject<ScriptObjectList>();
}

enum SquadTrainingStatus
{
    NoTrainingChange,
    TrainingStarted,
    TrainingExpanded,
    TrainingStopped,
    UnitsSentToEnter
};

const unsigned short LockedSquad = 1;
const unsigned short InvalidObjectHandle = 0xffff;
const int MinimumTrainingExitDistance = 64;
const int MaximumTrainingExitDistance = 128;
const int MaximumDirectionDegrees = 359;

bool HasQueuedTraining(CVXScriptObj* unit)
{
    const unsigned int commandCount = unit->GetCommandCount();
    for (unsigned int index = 0; index < commandCount; ++index)
    {
        const CVXCmd* command = unit->GetCommand(index);
        if (command->method == "train" || command->method == "waitarmytrain" || command->method == "unittrain")
        {
            return true;
        }
    }
    return false;
}

void AppendObjectIds(ScriptObjectList& destination, const ScriptObjectList& source)
{
    destination.objectIds.insert(destination.objectIds.end(), source.objectIds.begin(), source.objectIds.end());
}

enum
{
    GoingAround = 0x8,
    ResumeCommandAfterMove = 0x80000,
    StopSquadCommandIteration = 0x1000000,
    VoidCommandSignature = 0,
    PointCommandSignature = 1
};

CVXCmd* RecreateCommand(CVXUnit* unit, CVXCmd* command)
{
    if (!command)
    {
        return nullptr;
    }

    CObject* object = command;
    if (object->CastTo(g_cvxCmdVoidClassName))
    {
        return DispatchCommandBySignatureType(unit, command->method.c_str(), VoidCommandSignature);
    }
    if (object->CastTo(g_cvxCmdPointClassName))
    {
        CVXCmdPoint* pointCommand = static_cast<CVXCmdPoint*>(object->CastTo(g_cvxCmdPointClassName));
        return DispatchCommandBySignatureType(
            unit, command->method.c_str(), PointCommandSignature, pointCommand->position.x, pointCommand->position.y);
    }
    if (object->CastTo(g_cvxCmdObjectClassName))
    {
        CVXCmdObject* objectCommand = static_cast<CVXCmdObject*>(object->CastTo(g_cvxCmdObjectClassName));
        CVXUnit* target = static_cast<CVXUnit*>(ResolveHandle(objectCommand->targetObjectId));
        if (target)
        {
            ScriptObjectReference reference = {target->Handle, 0};
            return DispatchCommandBySignatureType(unit, command->method.c_str(), ObjectCommandSignature, reference);
        }
    }
    return nullptr;
}

const unsigned int squadLeaderFlag = 0x01000000;
const unsigned int scriptedOrderFlag = 0x00080000;
const unsigned short squadIssuingOrdersFlag = 8;

enum CommandArgumentType
{
    voidCommandArgument,
    pointCommandArgument,
    objectCommandArgument
};

const unsigned int squadPlayerMask = 15;
const unsigned int squadIndexShift = 4;
const int spatialCellSize = 256;
const int spatialRowWidth = 128;
const int partiallyInsideCircle = 1;
const int fullyInsideCircle = 2;

ScriptObjectReference MakeScriptReference(const CHandleObject* object)
{
    ScriptObjectReference reference;
    reference.handle = object->Handle;
    reference.offset = 0;
    return reference;
}

void QueueSquadCommand(CVXUnit* unit, CVXCmd* command)
{
    if (command)
        unit->AddCommand(command, 0);
}

void SearchNearbyItemHolders(World* world, Circle& circle, NearestItemHolderSearch& search)
{
    Rect32 area;
    circle.GetBoundingRectangle(&area);
    area.Intersect(&world->bounds);
    const unsigned int mask = search.objectMask;
    const int left = area.left / spatialCellSize;
    const int right = area.right / spatialCellSize;
    const unsigned int bottom = static_cast<unsigned int>(area.bottom / spatialCellSize);
    const unsigned int top = static_cast<unsigned int>(area.top / spatialCellSize);

    for (unsigned int row = top; row <= bottom; ++row)
    {
        Rect32 cellArea(left * spatialCellSize, row * spatialCellSize,
                        (left + 1) * spatialCellSize, row * spatialCellSize + spatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * spatialRowWidth + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = circle.ClassifyRectangle(&cellArea);
                if (overlap == fullyInsideCircle || overlap == partiallyInsideCircle)
                {
                    for (CVXMapObj* item = cell.firstObject; item; item = item->nextInCell)
                    {
                        if (overlap == partiallyInsideCircle &&
                            circle.ClassifyPoint(&item->position) != fullyInsideCircle)
                        {
                            continue;
                        }
                        if ((item->dwFlags & mask) && !search.ConsiderItemHolder(item))
                            return;
                    }
                }
            }
            cellArea.left += spatialCellSize;
            cellArea.right += spatialCellSize;
        }
    }
}

CVXCmd* RecreateSquadCommand(ArmySquad* squad, CVXCmd* previous)
{
    CObject* commandObject = previous;
    if (commandObject->CastTo(g_cvxCmdVoidClassName))
    {
        CVXUnit* leader = squad->GetLeader();
        return DispatchCommandBySignatureType(leader, previous->method.c_str(), voidCommandArgument);
    }
    if (commandObject->CastTo(g_cvxCmdPointClassName))
    {
        CVXCmdPoint* pointCommand = static_cast<CVXCmdPoint*>(
            commandObject->CastTo(g_cvxCmdPointClassName));
        const int y = pointCommand->position.y;
        const int x = pointCommand->position.x;
        const char* name = previous->method.c_str();
        CVXUnit* leader = squad->GetLeader();
        return DispatchCommandBySignatureType(leader, name, pointCommandArgument, x, y);
    }
    if (commandObject->CastTo(g_cvxCmdObjectClassName))
    {
        CVXCmdObject* objectCommand = static_cast<CVXCmdObject*>(
            commandObject->CastTo(g_cvxCmdObjectClassName));
        CHandleObject* target = static_cast<CHandleObject*>(ResolveHandle(objectCommand->targetObjectId));
        const ScriptObjectReference reference = MakeScriptReference(target);
        const char* name = previous->method.c_str();
        CVXUnit* leader = squad->GetLeader();
        return DispatchCommandBySignatureType(leader, name, objectCommandArgument, reference);
    }
    return nullptr;
}

bool IsMovementCommand(const char* command)
{
    return strcmp(command, g_moveCommandName) == 0 || strcmp(command, g_advanceCommandName) == 0
        || strcmp(command, g_sneakCommandName) == 0;
}

int FinishUseTeleport(ScriptStack& stack, ScriptString* command, bool succeeded)
{
    ReleaseScriptString(command);
    stack.Push(succeeded);
    return 0;
}

const unsigned int buildingFlag = 1u << 23;
const unsigned int stopSquadOrdersFlag = 1u << 24;
const unsigned short squadOrdersLockedFlag = 1u;
const int gateCaptureHealthDivisor = 20;
}

int Script_Squad_SendTo(ScriptStack& stack)
{
    const unsigned int priority = stack.Pop<unsigned int>();
    const unsigned short destination = static_cast<unsigned short>(stack.Pop<unsigned int>());
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    const unsigned int playerIndex = handle & kPlayerIdentifierMask;
    CVXAI* controller = g_game->players[playerIndex].ai;
    if (!controller)
    {
        return 0;
    }

    const unsigned int squadIndex = handle >> kSquadIdentifierShift;
    ArmySquad* squad = GetPlayerSquad(playerIndex, squadIndex);
    if ((squad->flags & kSquadSendDisabled) == 0)
    {
        AddAIExecutionOrder(controller->executionAI, priority, kSendSquadOrder, squadIndex, destination, 0);
    }
    return 0;
}

int Script_Squad_AIDest(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    unsigned short destination = squad->GetAssignmentType();
    if (destination == 0)
    {
        destination = squad->destinationGaika;
    }
    stack.Push<unsigned int>(destination);
    return 0;
}

int Script_Squad_OrderDest(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    stack.Push<unsigned int>(squad->GetAssignmentType());
    return 0;
}

int Script_Squad_DelOrder(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    CVXAI* controller = g_game->players[handle & kPlayerIdentifierMask].ai;
    if (controller)
    {
        controller->executionAI->RemoveSquadOrder(handle >> kSquadIdentifierShift);
    }
    return 0;
}

int Script_Squad_GetFlags(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    stack.Push<unsigned int>(squad->flags);
    return 0;
}

int Script_Squad_TestFlags(ScriptStack& stack)
{
    unsigned short mask = static_cast<unsigned short>(stack.Pop<unsigned int>());
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    stack.Push<bool>((squad->flags & mask) == mask);
    return 0;
}

int Script_Squad_SetFlags(ScriptStack& stack)
{
    unsigned short clearFlags = static_cast<unsigned short>(stack.Pop<unsigned int>());
    unsigned short setFlags = static_cast<unsigned short>(stack.Pop<unsigned int>());
    unsigned short handle = PopSquadHandle(stack);
    int playerIndex = handle & SquadPlayerMask;
    unsigned int squadIndex = handle >> SquadIndexShift;
    GetPlayerSquad(playerIndex, squadIndex)->flags |= setFlags;
    GetPlayerSquad(playerIndex, squadIndex)->flags &= static_cast<unsigned short>(~clearFlags);
    return 0;
}

int Script_Squad_Lock(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    squad->flags |= SquadLocked;
    return 0;
}

int Script_Squad_Unlock(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    squad->flags &= static_cast<unsigned short>(~SquadLocked);
    return 0;
}

int Script_Squad_LastFightTime(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    stack.Push<unsigned int>(squad->lastFight);
    return 0;
}

int Script_Squad_InHolder(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    int playerIndex = handle & SquadPlayerMask;
    unsigned int squadIndex = handle >> SquadIndexShift;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit && unit->holderId == NoUnitHolder)
        {
            stack.Push<bool>(false);
            return 0;
        }
    }
    stack.Push<bool>(true);
    return 0;
}

int Script_Squad_pos(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    ArmySquad* squad = GetPlayerSquad(handle & SquadPlayerMask, handle >> SquadIndexShift);
    CVXUnit* leader = squad->GetLeader();
    Point32 position;
    if (leader)
    {
        Point32* target = leader->GetTargetPosition(&position);
        stack.Push<int>(target->x);
        stack.Push<int>(target->y);
    }
    else
    {
        stack.Push<int>(-1);
        stack.Push<int>(-1);
    }
    return 0;
}

int Script_Squad_health(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    int playerIndex = handle & SquadPlayerMask;
    unsigned int squadIndex = handle >> SquadIndexShift;
    unsigned int totalHealth = 0;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit)
        {
            totalHealth += unit->health;
        }
    }
    stack.Push<unsigned int>(totalHealth);
    return 0;
}

int Script_Squad_maxhealth(ScriptStack& stack)
{
    unsigned short handle = PopSquadHandle(stack);
    int playerIndex = handle & SquadPlayerMask;
    unsigned int squadIndex = handle >> SquadIndexShift;
    unsigned int totalHealth = 0;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit)
        {
            totalHealth += unit->maxhealth;
        }
    }
    stack.Push<unsigned int>(totalHealth);
    return 0;
}

int Script_Squad_food(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    int playerIndex = squadId & SquadPlayerMask;
    unsigned int squadIndex = squadId >> SquadIndexShift;
    unsigned int totalFood = 0;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit)
            totalFood += unit->food;
    }
    stack.Push(totalFood);
    return 0;
}

int Script_Squad_FoodComing(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    unsigned int playerIndex = squadId & SquadPlayerMask;
    int totalFood = 0;
    PlayerState* player = &g_game->players[playerIndex];
    if (!player)
    {
        stack.Push(totalFood);
        return 0;
    }
    CVXArmy* army = player->army;
    for (unsigned int index = 1; index < army->squads.size(); ++index)
    {
        ArmySquad* squad = army->squads[index];
        if (!(squad->flags & LogisticsSquadFlag))
            continue;

        for (auto member = squad->units.objectIds.begin(); member != squad->units.objectIds.end(); ++member)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*member));
            if (!object)
                continue;
            CObject* castable = object;
            CVXWagon* wagon = castable ? static_cast<CVXWagon*>(castable->CastTo(g_cvxWagonClassName)) : nullptr;
            if (!wagon || wagon->cargoType != FoodResource)
                continue;
            CVXCmd* command = wagon->GetCommand(0);
            if (!command)
                continue;
            CObject* castableCommand = command;
            CVXCmdObject* targetCommand = castableCommand
                ? static_cast<CVXCmdObject*>(castableCommand->CastTo(g_cvxCmdObjectClassName)) : nullptr;
            if (!targetCommand)
                continue;
            CVXUnit* target = static_cast<CVXUnit*>(ResolveHandle(targetCommand->targetObjectId));
            if (target && (target->dwFlags & UnitObjectFlag) && target->squadId == squadId)
                totalFood += wagon->cargoAmount;
        }
    }
    stack.Push(totalFood);
    return 0;
}

int Script_Squad_SendFoodWagon(ScriptStack& stack)
{
    unsigned int maximumDistance = stack.Pop<unsigned int>();
    int foodLimit = stack.Pop<int>();
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());

    stack.Push(SendFoodWagon(squadId & SquadPlayerMask, squadId >> SquadIndexShift, foodLimit, maximumDistance));
    return 0;
}

int Script_Squad_EvalAttach(ScriptStack& stack)
{
    int targetSize = stack.Pop<int>();
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetUnitSquad(unit);
    int squadSize = static_cast<int>(squad->units.objectIds.size());
    int score = 0;
    if (unit && (unit->dwFlags & AttachEligibleFlag) && squadSize <= MaximumAttachSquadSize)
    {
        ArmySquad* requestedSquad = GetPlayerSquad(squadId & SquadPlayerMask, squadId >> SquadIndexShift);
        unsigned short requestedAssignment = requestedSquad->GetAssignmentType();
        if (!requestedAssignment)
            requestedAssignment = requestedSquad->destinationGaika;
        ArmySquad* unitSquad = GetUnitSquad(unit);
        unsigned short unitAssignment = unitSquad->GetAssignmentType();
        if (!unitAssignment)
            unitAssignment = unitSquad->destinationGaika;
        if (requestedAssignment == unitAssignment)
            score = squadSize - targetSize + (squadSize < targetSize ? UnderTargetAttachBonus : 1);
    }
    int level = static_cast<int>(unit->GetLevel());
    stack.Push((level / LevelsPerAttachMultiplier + 1) * score);
    return 0;
}

int Script_Squad_Count(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    int playerIndex = squadId & SquadPlayerMask;
    unsigned int squadIndex = squadId >> SquadIndexShift;
    unsigned int count = 0;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        ScriptClassDefinition* definition = reinterpret_cast<ScriptClassDefinition*>(unit->definition);
        if (definition->IsDerivedFromName(className->text))
            ++count;
    }
    stack.Push(count);
    ReleaseScriptString(className);
    return 0;
}

int Script_Squad_HasFreedom(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    int playerIndex = squadId & SquadPlayerMask;
    unsigned int squadIndex = squadId >> SquadIndexShift;
    for (auto member = GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.begin();
         member != GetPlayerSquad(playerIndex, squadIndex)->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit->GetUnitFlags(FreedomUnitFlag))
        {
            stack.Push(false);
            return 0;
        }
    }
    stack.Push(true);
    return 0;
}

int AppendInvalidTokenAndAdvanceCursor(ScriptStack& stack)
{
    stack.Push(-1);
    return 0;
}

int CopyUnsignedWordAndAdvanceCursor(ScriptStack& stack, const unsigned int* source)
{
    stack.Push(*source);
    return 0;
}

int PopAndReleaseSquadList(ScriptStack& stack)
{
    ReleaseSquadList(stack.Pop<int>());
    return 0;
}

int Script_SquadList_IsValid(ScriptStack& stack)
{
    stack.Push(GetSquadList(stack.Pop<int>()) != nullptr);
    return 0;
}

int Script_SquadList_EOL(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    stack.Push(!list || !list->valid || list->current == SquadListEnd(list));
    return 0;
}

int Script_SquadList_Rewind(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    bool hasCurrent = false;
    if (list)
    {
        list->current = list->squads ? list->squads->begin() : g_emptyUintDequeIterator;
        hasCurrent = list->current != SquadListEnd(list);
    }
    stack.Push(hasCurrent);
    return 0;
}

int Script_SquadList_Next(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    bool hasCurrent = false;
    if (list && list->current != SquadListEnd(list))
    {
        ++list->current;
        hasCurrent = list->current != SquadListEnd(list);
    }
    stack.Push(hasCurrent);
    return 0;
}

int Script_SquadList_Cur(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    unsigned int squadId = 0;
    if (list && list->valid && list->current != SquadListEnd(list))
        squadId = static_cast<unsigned short>(*list->current);
    stack.Push(squadId);
    return 0;
}

int Script_SquadList_Size(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    unsigned int size = 0;
    if (list && list->valid && list->squads && list->current != list->squads->end())
    {
        size = list->squads->size();
    }
    stack.Push(size);
    return 0;
}

int Script_SquadList_Eval(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    unsigned int total = 0;
    if (list && list->valid && list->squads && list->current != list->squads->end())
    {
        for (auto entry = list->squads->begin(); entry != list->squads->end(); ++entry)
        {
            unsigned int squadId = *list->current;
            ArmySquad* squad = GetPlayerSquad(squadId & SquadPlayerMask,
                (squadId >> SquadIndexShift) & SquadIndexMask);
            total += squad->evaluation;
        }
    }
    stack.Push(total);
    return 0;
}

int Script_SquadList_Lock(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    if (!list || !list->squads)
    {
        return 0;
    }
    for (auto entry = list->squads->begin(); entry != list->squads->end(); ++entry)
    {
        unsigned int squadId = *entry;
        ArmySquad* squad = GetPlayerSquad(squadId & SquadPlayerMask,
            (squadId >> SquadIndexShift) & SquadIndexMask);
        squad->flags |= SquadLocked;
    }
    return 0;
}

int Script_SquadList_Unlock(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    if (!list || !list->squads)
    {
        return 0;
    }
    for (auto entry = list->squads->begin(); entry != list->squads->end(); ++entry)
    {
        unsigned int squadId = *entry;
        ArmySquad* squad = GetPlayerSquad(squadId & SquadPlayerMask,
            (squadId >> SquadIndexShift) & SquadIndexMask);
        squad->flags &= ~SquadLocked;
    }
    return 0;
}

int Script_SquadList_Add(ScriptStack& stack)
{
    const ScriptSquadValue squad = stack.Pop<ScriptSquadValue>();
    int* listHandle = stack.PopObject<int>();
    ScriptSquadList* list = GetSquadList(*listHandle);
    if (!list)
    {
        *listHandle = AllocateSquadList();
        list = GetSquadList(*listHandle);
    }

    if (!list->squads)
        list->squads = new stl::deque<unsigned int>();
    if (list->squads)
        list->squads->push_back(squad.packed);
    return 0;
}

int Script_SquadList_Select(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    PlayerState* player = playerIndex < MaximumScriptPlayers ? &g_game->players[playerIndex] : nullptr;
    if (g_game->currentPlayer != player)
    {
        return 0;
    }
    g_userInput->ClearSelection(1u);
    if (!list || !list->valid || !list->squads || list->current == list->squads->end())
    {
        return 0;
    }
    for (auto entry = list->squads->begin(); entry != list->squads->end(); ++entry)
    {
        unsigned int squadId = *entry;
        ArmySquad* squad = GetPlayerSquad(squadId & SquadPlayerMask,
            (squadId >> SquadIndexShift) & SquadIndexMask);
        for (auto unitId = squad->units.objectIds.begin(); unitId != squad->units.objectIds.end(); ++unitId)
        {
            CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(*unitId));
            if (unit)
            {
                g_userInput->AddToSelection(unit, 1);
            }
        }
    }
    return 0;
}

int Script_GetSquadCenter(ScriptStack& stack)
{
    unsigned int squadIndex = stack.Pop<unsigned int>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    ArmySquad* squad = GetPlayerSquad(playerIndex, squadIndex);
    Point32 center = { -1, -1 };
    if (squad && squad->units.objectIds.size() != 0)
    {
        unsigned int sumX = 0;
        unsigned int sumY = 0;
        for (auto unitId = squad->units.objectIds.begin(); unitId != squad->units.objectIds.end(); ++unitId)
        {
            CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(*unitId));
            if (!unit)
            {
                continue;
            }
            Point32 position = unit->position;
            if (position.x < 0)
            {
                Point32 target;
                position = *unit->GetTargetPosition(&target);
            }
            sumX += static_cast<unsigned int>(position.x);
            sumY += static_cast<unsigned int>(position.y);
        }
        center.x = static_cast<int>(sumX / squad->units.objectIds.size());
        center.y = static_cast<int>(sumY / squad->units.objectIds.size());
    }
    stack.Push(center);
    return 0;
}

int Script_Squadize(ScriptStack& stack)
{
    unsigned int state = stack.Pop<unsigned int>();
    unsigned int* listHandle = stack.PopObject<unsigned int>();
    stack.PopCleanupRecord();
    ScriptObjectList* objects = stack.Pop<ScriptObjectList*>();
    ScriptStack objectReferenceStack = stack;
    stack.Pop<ScriptObjectReference>();

    ReleaseSquadList(*listHandle);
    int newListHandle = AllocateSquadList();
    ScriptSquadList* list = GetSquadList(newListHandle);
    if (list)
    {
        if (!objects)
        {
            objects = ResolveObjectListArgument(objectReferenceStack);
        }
        CreateSingleUnitSquads(objects, &list->squads, static_cast<unsigned short>(state));
    }
    *listHandle = newListHandle;

    if (!objects)
    {
        objects = ResolveObjectListArgument(objectReferenceStack);
    }
    if (objects && --objects->referenceCount == 0 && objects->owned == 0)
    {
        delete objects;
    }
    return 0;
}

int Script_SquadList_Train(ScriptStack& stack)
{
    ScriptObjectReference enterObject = stack.Pop<ScriptObjectReference>();
    int startOn = stack.Pop<int>();
    int stopOn = stack.Pop<int>();
    int enterState = stack.Pop<int>();
    int trainState = stack.Pop<int>();
    ScriptSquadList* squadList = GetSquadList(stack.Pop<int>());
    if (!squadList || !squadList->valid || squadList->current == squadList->squads.GetEnd())
    {
        stack.Push<int>(0);
        return 0;
    }

    int maximumTrainingLevel = -1;
    ScriptObjectList training;
    ScriptObjectList trainable;
    ScriptObjectList other;
    squadList->current = squadList->squads.GetBegin();
    squadList->squads.GetEnd();
    auto squadIterator = squadList->squads ? squadList->squads->begin() : g_emptyUintDequeIterator;
    for (; squadIterator != (squadList->squads ? squadList->squads->end() : g_emptyUintDequeIterator);
        ++squadIterator)
    {
        ArmySquad* squad = ResolveGaikaGroup(*squadIterator);
        if (squad->flags & LockedSquad)
        {
            continue;
        }
        squad = ResolveGaikaGroup(*squadIterator);
        for (auto unitId = squad->units.objectIds.begin(); unitId != squad->units.objectIds.end(); ++unitId)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
            if (!unit)
            {
                continue;
            }
            ScriptObjectList* destination = &training;
            if (!HasQueuedTraining(unit))
            {
                if (maximumTrainingLevel < 0)
                {
                    char key[256];
                    sprintf(key, "/%s/Player%d/maxtrainlevel", g_game->name.c_str(), unit->player->playerIndex + 1);
                    maximumTrainingLevel = g_environment->GetInt(key) - 1;
                }
                destination = &other;
                if (maximumTrainingLevel >= 1
                    && static_cast<int>(static_cast<unsigned int>(unit->health) * 2) >= unit->maxhealth
                    && GetLevelFromExperience(unit->experience) < maximumTrainingLevel
                    && !unit->GetSelectionClass()->IsDerivedFromName("BaseMage"))
                {
                    CVXCmd* command = DispatchCommandBySignatureType(unit, "train", 0);
                    if (command)
                    {
                        delete command;
                        destination = &trainable;
                    }
                }
            }
            destination->objectIds.push_back(unit->Handle);
        }
    }

    ScriptObjectList toTrain;
    ScriptObjectList toEnter;
    int status = NoTrainingChange;
    int total = static_cast<int>(trainable.objectIds.size() + training.objectIds.size());
    if (training.objectIds.empty())
    {
        if (total >= startOn)
        {
            status = TrainingStarted;
            AppendObjectIds(toTrain, trainable);
        }
    }
    else if (total > stopOn)
    {
        if (!trainable.objectIds.empty())
        {
            status = TrainingExpanded;
            AppendObjectIds(toTrain, trainable);
        }
    }
    else
    {
        status = TrainingStopped;
        AppendObjectIds(toEnter, training);
        AppendObjectIds(toEnter, trainable);
    }
    AppendObjectIds(toEnter, other);

    for (auto unitId = toTrain.objectIds.begin(); unitId != toTrain.objectIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (unit)
        {
            unit->DetachHero();
        }
    }

    stl::deque<unsigned int>* stateChanges = nullptr;
    for (auto unitId = toEnter.objectIds.begin(); unitId != toEnter.objectIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (!unit || unit->holderId != InvalidObjectHandle)
        {
            continue;
        }
        CVXCmd* command = unit->GetCommand(0);
        if (command && command->method == "enter")
        {
            continue;
        }
        if (status == NoTrainingChange)
        {
            status = UnitsSentToEnter;
        }
        CVXCmd* enter = DispatchCommandBySignatureType(unit, "enter", 2, enterObject);
        if (enter)
        {
            unit->ClearCommands(false);
            unit->AddCommand(enter, 0);
            unit->RemoveCommand(0);
        }
    }
    CreateSingleUnitSquads(&toEnter, &stateChanges, enterState);

    for (auto unitId = toTrain.objectIds.begin(); unitId != toTrain.objectIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (!unit || HasTrainingCommand(unit))
        {
            continue;
        }
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        unit->ClearCommands(false);
        if (holder)
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
            Point32 position;
            settlement->GetPosition(&position);
            settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
            CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
            int radius = centralBuilding->definition->stepLength;
            radius += g_game->randomGenerators[0].NextInt(MinimumTrainingExitDistance, MaximumTrainingExitDistance);
            int degrees = g_game->randomGenerators[0].NextInt(0, MaximumDirectionDegrees);
            double angle = degrees * kDirectionRadiansPerDegree;
            position.x += static_cast<int>(cos(angle) * radius);
            position.y += static_cast<int>(sin(angle) * radius);
            CVXCmd* move = DispatchCommandBySignatureType(unit, "move", 1, position.x, position.y);
            if (move)
            {
                unit->AddCommand(move, 0);
            }
        }
        CVXCmd* train = DispatchCommandBySignatureType(unit, "train", 0);
        if (train)
        {
            unit->AddCommand(train, 0);
            unit->RemoveCommand(0);
        }
    }
    CreateSingleUnitSquads(&toTrain, &stateChanges, trainState);
    stack.Push<int>(status);
    delete stateChanges;
    return 0;
}

int Script_Squad_CalcGoAround(ScriptStack& stack)
{
    unsigned short squadHandle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    int playerIndex = squadHandle & SquadPlayerMask;
    ArmySquad* squad = GetPlayerSquad(playerIndex, (squadHandle >> SquadIndexShift) & SquadIndexMask);
    CVXUnit* initialLeader = squad ? squad->GetLeader() : nullptr;
    if (!squad || !initialLeader)
    {
        stack.Push<bool>(false);
        return 0;
    }

    GaikaRegion* source = g_globalAI ? g_globalAI->GetGaika(squad->gaikaIn) : nullptr;
    if (source->adjacentCount == 0)
    {
        stack.Push<bool>(false);
        return 0;
    }

    unsigned int destinationId = squad->GetAssignmentType();
    if (static_cast<unsigned short>(destinationId) == 0)
    {
        destinationId = squad->destinationGaika;
    }
    GaikaRegion* destination = g_globalAI ? g_globalAI->GetGaika(destinationId) : nullptr;
    if (!source || !destination || source == destination)
    {
        stack.Push<bool>(false);
        return 0;
    }

    CVXUnit* leader = squad->GetLeader();
    Point32 position;
    leader->GetTargetPosition(&position);
    int lineX = destination->seedPosition.y - position.y;
    int lineY = position.x - destination->seedPosition.x;
    int lineConstant = position.y * destination->seedPosition.x - destination->seedPosition.y * position.x;
    int sourceSide = lineX * source->seedPosition.x + lineConstant + lineY * source->seedPosition.y;
    int metricX = source->seedPosition.x - position.x;
    int metricY = source->seedPosition.y - position.y;
    int metricConstant = (position.x - source->seedPosition.x) * position.x - position.y * metricY;

    GaikaRegion* best = nullptr;
    unsigned short bestId = 0;
    int bestMetric = 0;
    for (int index = 0; index < source->adjacentCount; ++index)
    {
        unsigned short candidateId = source->adjacentRegions[index];
        GaikaRegion* candidate = g_globalAI ? g_globalAI->GetGaika(candidateId) : nullptr;
        if (!candidate)
        {
            continue;
        }
        int candidateSide = lineX * candidate->seedPosition.x + lineConstant + lineY * candidate->seedPosition.y;
        if (sourceSide != 0 && ((candidateSide < 0) == (sourceSide < 0)))
        {
            continue;
        }
        int metric = metricX * candidate->seedPosition.x + metricConstant + metricY * candidate->seedPosition.y;
        if (metric < 0)
        {
            metric = -metric;
        }
        if ((!best || metric <= bestMetric)
            && RunCheckMAIKAScript(playerIndex, squad->sourceGaika, destinationId, candidateId))
        {
            best = candidate;
            bestId = candidateId;
            bestMetric = metric;
        }
    }
    if (!best || bestId == squad->sourceGaika || bestId == static_cast<unsigned short>(destinationId))
    {
        stack.Push<bool>(false);
        return 0;
    }

    unsigned short savedFlags = squad->flags;
    squad->sourceGaika = bestId;
    squad->flags = savedFlags | GoingAround;
    for (auto unitId = squad->units.objectIds.begin(); unitId != squad->units.objectIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (!unit)
        {
            continue;
        }
        CVXCmd* move = DispatchCommandBySignatureType(
            unit, "move", PointCommandSignature, best->seedPosition.x, best->seedPosition.y);
        if (!move)
        {
            continue;
        }
        CVXCmd* oldCommand = unit->GetCommand(0);
        CVXCmd* resumed = RecreateCommand(unit, oldCommand);
        unit->ClearCommands(false);
        unit->SetUnitFlags(ResumeCommandAfterMove, 1);
        unit->AddCommand(move, 0);
        if (resumed)
        {
            unit->AddCommand(resumed, 0);
        }
        unit->RemoveCommand(0);
        if (unit->dwFlags & StopSquadCommandIteration)
        {
            break;
        }
    }
    squad->flags = savedFlags;
    stack.Push<bool>(true);
    return 0;
}

int Script_Squad_TakeNearbyItems(ScriptStack& stack)
{
    const int range = stack.Pop<int>();
    const unsigned short squadHandle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(squadHandle & squadPlayerMask, squadHandle >> squadIndexShift);
    if (!squad || !squad->GetLeader())
    {
        stack.Push(false);
        return 0;
    }

    CVXUnit* leader = squad->GetLeader();
    if (!leader || !(leader->dwFlags & squadLeaderFlag))
    {
        stack.Push(false);
        return 0;
    }

    leader = squad->GetLeader();
    if (static_cast<unsigned int>(leader->GetCommandCount()) > 1)
    {
        stack.Push(false);
        return 0;
    }

    unsigned short assignment = squad->GetAssignmentType();
    if (!assignment)
        assignment = squad->destinationGaika;
    if (squad->destinationGaika != assignment)
    {
        stack.Push(false);
        return 0;
    }

    leader = squad->GetLeader();
    CVXCmd* previous = leader->GetCommand(0);
    if (previous && previous->method == "getitems")
    {
        stack.Push(false);
        return 0;
    }

    CVXUnit* inventoryOwner = squad->GetLeader();
    leader = squad->GetLeader();
    const unsigned int capacity = leader->GetItemCapacity();
    const unsigned int count = inventoryOwner->GetItemCount();
    if (count >= capacity)
    {
        stack.Push(false);
        return 0;
    }

    NearestItemHolderSearch search;
    leader = squad->GetLeader();
    search.objectMask = ~0u;
    search.nearestHolder = nullptr;
    search.collector = leader;
    leader = squad->GetLeader();
    Circle circle;
    circle.center.x = leader->position.x;
    circle.center.y = leader->position.y;
    World* world = g_world;
    circle.radius = range;
    circle.radiusSquared = static_cast<unsigned int>(range) * static_cast<unsigned int>(range);
    SearchNearbyItemHolders(world, circle, search);
    if (!search.nearestHolder)
    {
        stack.Push(false);
        return 0;
    }

    const ScriptObjectReference target = MakeScriptReference(search.nearestHolder);
    leader = squad->GetLeader();
    CVXCmd* getItems = DispatchCommandBySignatureType(leader, "getitems", objectCommandArgument, target);
    if (!getItems)
    {
        stack.Push(false);
        return 0;
    }

    CVXCmd* resume = previous ? RecreateSquadCommand(squad, previous) : nullptr;
    leader = squad->GetLeader();
    leader->ClearCommands(false);
    leader = squad->GetLeader();
    leader->SetUnitFlags(scriptedOrderFlag, 1);
    leader = squad->GetLeader();
    leader->AddCommand(getItems, 0);
    if (resume)
    {
        leader = squad->GetLeader();
        leader->AddCommand(resume, 0);
    }
    leader = squad->GetLeader();
    leader->RemoveCommand(0);
    stack.Push(true);
    return 0;
}

int Script_Squad_UseTeleport(ScriptStack& stack)
{
    const Point32 destination = stack.Pop<Point32>();
    ScriptString* command = stack.PopString();
    const int state = stack.Pop<int>();
    CObject* object = stack.PopObject<CVXMapObj>();
    const unsigned short squadHandle = static_cast<unsigned short>(stack.Pop<unsigned int>());

    CVXTeleport* teleport = object ? static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName)) : nullptr;
    if (!teleport)
        return FinishUseTeleport(stack, command, false);

    ArmySquad* squad = GetPlayerSquad(squadHandle & 15, squadHandle >> 4);
    if (!squad || !squad->GetLeader())
        return FinishUseTeleport(stack, command, false);

    Point32 positionStorage;
    const Point32* teleportPosition = teleport->GetScriptStatePosition(&positionStorage);
    Point32 leaderStorage;
    const Point32* leaderPosition = squad->GetLeader()->GetTargetPosition(&leaderStorage);
    Point32 offsetStorage;
    const Point32* spawnOffset = teleport->GetSpawnPoint(&offsetStorage, 0, leaderPosition->x, leaderPosition->y);
    const Point32 approach(teleportPosition->x + spawnOffset->x, teleportPosition->y + spawnOffset->y);

    squad->state = static_cast<unsigned short>(state);
    squad->stateSetTime = g_game->commandTime;
    const unsigned short savedFlags = squad->flags;
    squad->flags = savedFlags | squadIssuingOrdersFlag;

    const char* commandName = command->text;
    for (auto member = squad->units.objectIds.begin(); member != squad->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit)
            continue;

        unit->ClearCommands(false);
        unit->SetUnitFlags(scriptedOrderFlag, 1);

        if (IsMovementCommand(commandName))
        {
            QueueSquadCommand(unit, DispatchCommandBySignatureType(unit, commandName, pointCommandArgument,
                                                              approach.x, approach.y));
        }

        ScriptObjectReference teleportReference;
        teleportReference.handle = teleport->Handle;
        teleportReference.offset = 0;
        QueueSquadCommand(unit, DispatchCommandBySignatureType(unit, "teleport", objectCommandArgument,
                                                          teleportReference));
        QueueSquadCommand(unit, DispatchCommandBySignatureType(unit, commandName, pointCommandArgument,
                                                          destination.x, destination.y));
        unit->RemoveCommand(0);

        if (unit->dwFlags & squadLeaderFlag)
            break;
    }

    squad->flags = savedFlags;
    return FinishUseTeleport(stack, command, true);
}

int Script_Squad_InvadeThroughGate(ScriptStack& stack)
{
    const int state = stack.Pop<int>();
    CVXBuilding* gate = stack.PopObject<CVXBuilding>();
    const unsigned short squadHandle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    if (!gate || !(gate->dwFlags & buildingFlag) || gate->health >= gate->maxhealth / gateCaptureHealthDivisor)
        return 0;

    ArmySquad* squad = GetPlayerSquad(squadHandle & squadPlayerMask, squadHandle >> squadIndexShift);
    if (!squad)
        return 0;

    const unsigned short savedFlags = squad->flags;
    if (savedFlags & squadOrdersLockedFlag)
        return 0;

    squad->state = static_cast<unsigned short>(state);
    const unsigned int timestamp = g_game->commandTime;
    squad->flags = savedFlags | squadIssuingOrdersFlag;
    squad->stateSetTime = timestamp;

    CVXBuilding* gateBuilding = (gate->dwFlags & buildingFlag) ? gate : nullptr;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(gateBuilding->settlementId));
    CHandleObject* target = static_cast<CHandleObject*>(ResolveHandle(settlement->centralBuildingId));
    if (!target)
        return 0;

    for (auto member = squad->units.objectIds.begin(); member != squad->units.objectIds.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit)
            continue;

        unit->ClearCommands(false);
        unit->SetUnitFlags(scriptedOrderFlag, 1);
        QueueSquadCommand(unit, DispatchCommandBySignatureType(
            unit, "advance", pointCommandArgument, gate->position.x, gate->position.y));
        const ScriptObjectReference captureTarget = MakeScriptReference(target);
        QueueSquadCommand(unit, DispatchCommandBySignatureType(unit, "capture", objectCommandArgument, captureTarget));
        unit->RemoveCommand(0);
        if (unit->dwFlags & stopSquadOrdersFlag)
            break;
    }

    squad->flags = savedFlags;
    return 0;
}
