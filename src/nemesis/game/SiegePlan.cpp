#include "game/SiegePlan.h"

#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/CatapultSpotCache.h"
#include "game/Command.h"
#include "game/Item.h"
#include "game/Party.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/MinimapObjectRenderer.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"

namespace
{
const unsigned char kIteratorInitialized = 1;

enum CommandSignature
{
    ObjectReferenceSignature = 2
};

const char* const BuildCatapultCommand = "build_catapult";

unsigned short HandleOf(const CVXScriptObj* object)
{
    return object ? object->Handle : 0;
}

// Unassigned builders come first, then each target's builders from nearest to farthest.
struct SiegeAssignmentOrder
{
    bool operator()(const SiegeBuilderAssignment& first, const SiegeBuilderAssignment& second) const
    {
        if (first.target != second.target)
            return HandleOf(first.target) < HandleOf(second.target);
        return first.distanceSquared < second.distanceSquared;
    }
};

int DistanceSquared(const Point32& first, const Point32& second)
{
    const int deltaX = first.x - second.x;
    const int deltaY = first.y - second.y;
    return deltaX * deltaX + deltaY * deltaY;
}

const unsigned int kSettlementBuildingFlag = 1u << 23;

// An order given to one such unit already covers the whole list.
const unsigned int kSharedOrdersFlag = 1u << 24;

const unsigned int kNeutralPlayer = 15;
const int kAssaultRounds = 5;
const int kMinimumSiegeCrew = 10;
const int kSiegeStandoffDistance = 200;
const int kMapEdgeStandoffDistance = 400;
const int kObjectArgument = 2;
const int kPointArgument = 1;
const int kNoArgument = 0;

struct CatapultCrews
{
    unsigned int catapultCount = 0;
    int crewSize = 0;
    bool hasPosition = false;
    Point32 lastPosition = Point32(-1, -1);

    void AddCatapult(const Point32& position)
    {
        ++catapultCount;
        hasPosition = true;
        lastPosition = position;
    }
};

CVXScriptObj* ResolveUnit(unsigned short handle)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(handle));
}

CVXHolder* ResolveHolder(const CVXSettlement* settlement)
{
    return static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
}

CVXSettlement* ResolveSettlement(const CVXBuilding* building)
{
    return static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
}

bool CanBuildCatapults(CVXScriptObj* unit)
{
    return !(unit->dwFlags & kSharedOrdersFlag)
        && unit->GetSelectionClass()->IsDerivedFromName("Military")
        && !unit->GetSelectionClass()->IsDerivedFromName("GVikingLord");
}

int FindMostCommonType(const stl::map<int, int>& unitCountByType)
{
    int mostCommonType = 0;
    int highestCount = -1;
    for (stl::map<int, int>::const_iterator entry = unitCountByType.begin(); entry != unitCountByType.end(); ++entry)
    {
        if (entry->second > highestCount)
        {
            mostCommonType = entry->first;
            highestCount = entry->second;
        }
    }
    return mostCommonType;
}

// Splits the units into catapult builders and attackers; returns the most common type among the builders.
int SplitBuildersFromAttackers(const ScriptObjectList& units, CVXScriptObj* target, bool useSiege,
                                      CSiegePlan& plan, ScriptObjectList& attackers, int& attackDamage)
{
    stl::map<int, int> builderCountByType;
    for (stl::deque<unsigned short>::const_iterator handle = units.objectIds.begin();
         handle != units.objectIds.end(); ++handle)
    {
        CVXScriptObj* unit = ResolveUnit(*handle);
        if (!unit)
            continue;

        const bool canAttack = unit->CanAttackTarget(target) != 0;
        if (useSiege && !canAttack && CanBuildCatapults(unit))
        {
            ++builderCountByType[unit->ReadDefinitionExtensionWord()];
            plan.assignments[plan.assignmentCount++].builder = static_cast<CVXUnit*>(unit);
            ++plan.remainingBuilderCount;
            continue;
        }

        attackers.objectIds.push_back(unit->Handle);
        if (canAttack)
            attackDamage += unit->maxattack;
    }
    return FindMostCommonType(builderCountByType);
}

int SumGarrisonHealth(const CVXSettlement* settlement)
{
    const stl::deque<unsigned short>& garrison = ResolveHolder(settlement)->containedUnits.objectIds;
    int totalHealth = 0;
    for (stl::deque<unsigned short>::const_iterator handle = garrison.begin(); handle != garrison.end(); ++handle)
    {
        if (const CVXScriptObj* unit = ResolveUnit(*handle))
            totalHealth += unit->health;
    }
    return totalHealth;
}

// The more damaged the building is, the more of each round's damage reaches the garrison inside.
bool GarrisonSurvivesAssault(const CVXScriptObj* building, int garrisonHealth, int attackDamage)
{
    if (garrisonHealth >= attackDamage * kAssaultRounds)
        return true;

    int buildingHealth = building->health;
    for (int round = 0; round < kAssaultRounds; ++round)
    {
        const int garrisonDamage = attackDamage - buildingHealth * attackDamage / building->maxhealth;
        garrisonHealth -= garrisonDamage;
        if (garrisonHealth <= 0)
            return false;

        buildingHealth -= stl::max(attackDamage - garrisonDamage, 1);
        buildingHealth = stl::max(buildingHealth, 0);
    }
    return true;
}

CVXCatapult* FindCatapultOf(const CVXSettlement* settlement)
{
    CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    return centralBuilding ? static_cast<CVXCatapult*>(centralBuilding->CastTo(g_cvxCatapultClassName)) : nullptr;
}

CatapultCrews ReinforceExistingCatapults(CSiegePlan& plan, const CVXBuilding* target, unsigned int playerIndex)
{
    CatapultCrews crews;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        const CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
            continue;

        CVXCatapult* catapult = FindCatapultOf(settlement);
        if (!catapult || catapult->player->playerIndex != playerIndex || catapult->currentTargetId != target->Handle)
            continue;

        crews.AddCatapult(catapult->position);
        const CVXHolder* holder = ResolveHolder(settlement);
        if (!holder)
            continue;

        const unsigned int crewSize = holder->units;
        const unsigned int crewCapacity = holder->maxunits;
        crews.crewSize += crewSize;
        if (crewSize < crewCapacity && !plan.AssignNearestBuilders(catapult, crewCapacity - crewSize))
            break;
    }
    return crews;
}

void PlaceNewCatapults(CSiegePlan& plan, CVXBuilding* target, CVXScriptObj* firstUnit, unsigned int maxCatapults,
                              unsigned int playerIndex, ScriptClassDefinition* catapultDefinition, CatapultCrews& crews)
{
    CVXSettlement* targetSettlement = ResolveSettlement(target);
    Point32 origin;
    firstUnit->GetTargetPosition(&origin);

    while (crews.catapultCount < maxCatapults && plan.remainingBuilderCount != 0)
    {
        const Point32 spot =
            FindSettlementCatapultSpot(targetSettlement, origin.x, origin.y, target, catapultDefinition);
        if (spot.x < 0 || spot.y < 0)
            return;

        CVXCatapult* catapult = PlaceCatapult(spot.x, spot.y, playerIndex, catapultDefinition);
        if (!catapult)
            return;

        catapult->currentTargetId = target->Handle;
        crews.AddCatapult(spot);
        const CVXHolder* holder = ResolveHolder(ResolveSettlement(catapult));
        if (holder && !plan.AssignNearestBuilders(catapult, holder->maxunits))
            return;
    }
}

bool AreMostUnitsRanged(const ScriptObjectList& units)
{
    unsigned int rangedCount = 0;
    for (stl::deque<unsigned short>::const_iterator handle = units.objectIds.begin();
         handle != units.objectIds.end(); ++handle)
    {
        const CVXScriptObj* unit = ResolveUnit(*handle);
        if (unit && unit->definition->projectileAnimationName != "**Invalid**")
            ++rangedCount;
    }
    return rangedCount > units.objectIds.size() / 2;
}

void OrderAttack(const ScriptObjectList& attackers, const CVXMapObj* target, bool isGate)
{
    const char* commandName = isGate ? "ai_attack_gate" : "attack";
    const unsigned int targetHandle = target->Handle;
    for (stl::deque<unsigned short>::const_iterator handle = attackers.objectIds.begin();
         handle != attackers.objectIds.end(); ++handle)
    {
        CVXScriptObj* unit = ResolveUnit(*handle);
        if (!unit)
            continue;

        unit->ClearCommands(false);
        CVXCmd* attack = DispatchCommandBySignatureType(unit, commandName, kObjectArgument, targetHandle, 0);
        if (attack)
        {
            unit->AddCommand(attack, 0);
            unit->RemoveCommand(0);
        }
        else
        {
            ReportScriptError("Squad::Siege - Command %s not found", commandName);
        }
        if (unit->dwFlags & kSharedOrdersFlag)
            return;
    }
}

bool ClampToMap(Point32& point)
{
    const Rect32& bounds = g_world->bounds;
    const Point32 requested = point;
    if (point.x < bounds.left)
        point.x = bounds.left;
    if (point.x > bounds.right)
        point.x = bounds.right;
    if (point.y < bounds.top)
        point.y = bounds.top;
    if (point.y > bounds.bottom)
        point.y = bounds.bottom;
    return point.x != requested.x || point.y != requested.y;
}

Point32 StepBackFrom(const Point32& target, const Point32& point, int distance)
{
    Point32 result;
    OffsetPointAwayFromPoint(&result, point.x, point.y, target.x, target.y, distance);
    return result;
}

Point32 FindWaitingPosition(const Point32& siegePosition, const Point32& targetPosition)
{
    Point32 position = StepBackFrom(targetPosition, siegePosition, kSiegeStandoffDistance);
    if (ClampToMap(position))
    {
        position = StepBackFrom(targetPosition, position, kMapEdgeStandoffDistance);
        ClampToMap(position);
    }
    return position;
}

void OrderMoveToSiege(const ScriptObjectList& units, CVXBuilding* target, CVXSettlement* settlement,
                             ScriptClassDefinition* catapultDefinition, const CatapultCrews& crews)
{
    for (stl::deque<unsigned short>::const_iterator handle = units.objectIds.begin();
         handle != units.objectIds.end(); ++handle)
    {
        CVXScriptObj* unit = ResolveUnit(*handle);
        if (!unit)
            continue;

        unit->ClearCommands(false);
        Point32 siegePosition = crews.lastPosition;
        if (!crews.hasPosition)
        {
            Point32 buffer;
            const Point32* origin = unit->GetTargetPosition(&buffer);
            siegePosition = FindSettlementCatapultSpot(settlement, origin->x, origin->y, target, catapultDefinition);
        }
        if (siegePosition.x == -1 && siegePosition.y == -1)
            continue;

        const Point32 destination = FindWaitingPosition(siegePosition, target->position);
        CVXCmd* move = DispatchCommandBySignatureType(unit, "move", kPointArgument, destination.x, destination.y);
        CVXCmd* idle = DispatchCommandBySignatureType(unit, "idle", kNoArgument);
        if (move)
        {
            unit->AddCommand(move, 0);
            unit->AddCommand(idle, 0);
            unit->RemoveCommand(0);
        }
        if (unit->dwFlags & kSharedOrdersFlag)
            return;
    }
}
}

void InitializeSiegeBuilderIteratorAndRegisterCleanup()
{
    if ((g_emptyUintDequeIteratorInitializationFlags & kIteratorInitialized) == 0)
    {
        g_emptyUintDequeIteratorInitializationFlags |= kIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(&CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

bool CSiegePlan::AssignNearestBuilders(CVXScriptObj* target, unsigned int count)
{
    count = stl::min(count, remainingBuilderCount);

    Point32 targetPosition;
    target->GetTargetPosition(&targetPosition);
    for (unsigned int index = 0; index < assignmentCount; ++index)
    {
        SiegeBuilderAssignment& assignment = assignments[index];
        if (assignment.target)
            continue;

        Point32 builderPosition;
        assignment.builder->GetTargetPosition(&builderPosition);
        assignment.distanceSquared = DistanceSquared(builderPosition, targetPosition);
    }

    stl::sort(assignments.begin(), assignments.begin() + assignmentCount, SiegeAssignmentOrder());
    for (unsigned int index = 0; index < count; ++index)
        assignments[index].target = target;

    remainingBuilderCount -= count;
    return remainingBuilderCount != 0;
}

int CSiegePlan::Execute(unsigned int squadParameter, ScriptObjectList* unusedBuilders)
{
    if (assignmentCount == 0)
        return 0;

    stl::sort(assignments.begin(), assignments.begin() + assignmentCount, SiegeAssignmentOrder());

    ScriptObjectList builders;
    int commandedBuilderCount = 0;
    CVXScriptObj* target = nullptr;
    // The empty entry behind the last assignment closes the last target's group.
    for (unsigned int index = 0; index <= assignmentCount; ++index)
    {
        const SiegeBuilderAssignment& assignment = assignments[index];
        if (assignment.target != target)
        {
            stl::deque<unsigned int>* squads = nullptr;
            CreateSingleUnitSquads(&builders, &squads, static_cast<unsigned short>(squadParameter));
            builders.objectIds.clear();
            target = assignment.target;
            delete squads;
        }

        CVXUnit* builder = assignment.builder;
        if (!builder)
            continue;

        if (!target)
        {
            if (unusedBuilders)
                unusedBuilders->objectIds.push_back(builder->Handle);
            continue;
        }

        builders.objectIds.push_back(builder->Handle);
        builder->DetachHero();
        builder->ClearCommands(false);

        const ScriptObjectReference commandTarget = {target->Handle, 0};
        CVXCmd* command =
            DispatchCommandBySignatureType(builder, BuildCatapultCommand, ObjectReferenceSignature, commandTarget);
        if (!command)
        {
            ReportScriptError("CSiegePlan::Execute - Command %s not found", BuildCatapultCommand);
            continue;
        }

        builder->AddCommand(command, 0);
        builder->RemoveCommand(0);
        ++commandedBuilderCount;
    }

    return commandedBuilderCount;
}

int IsTower(CVXScriptObj* object)
{
    if (!object)
        return false;

    if (!g_towerClass)
    {
        const auto tower = g_objectClassRegistry->classes.find("Tower");
        g_towerClass = tower != g_objectClassRegistry->classes.end() ? tower->second : nullptr;
        if (!g_towerClass)
            return false;
    }
    return object->GetSelectionClass()->IsDerivedFrom(g_towerClass);
}

void SiegeObjectList(ScriptObjectList* units, CVXMapObj* target, unsigned int maxCatapults, int siegeState)
{
    if (units->objectIds.empty())
        return;

    CVXScriptObj* firstUnit = ResolveUnit(units->objectIds.front());
    if (!firstUnit)
        return;

    const unsigned int playerIndex = firstUnit->player->playerIndex;
    CVXBuilding* building = static_cast<CVXBuilding*>(target);
    CVXSettlement* settlement = nullptr;
    if (target && (target->dwFlags & kSettlementBuildingFlag))
        settlement = ResolveSettlement(building);

    const bool isGate = target && target->CastTo(kGateRuntimeClassName);
    const bool isCentralBuilding = settlement && target == ResolveHandle(settlement->centralBuildingId);
    bool useSiege = false;
    if (settlement && settlement->player->playerIndex != kNeutralPlayer)
        useSiege = isGate || !isCentralBuilding || ResolveHolder(settlement)->units != 0;

    CSiegePlan plan(units->objectIds.size());
    ScriptObjectList attackers;
    int attackDamage = 0;
    const int builderType = SplitBuildersFromAttackers(*units, building, useSiege, plan, attackers, attackDamage);
    ScriptClassDefinition* catapultDefinition = FindCatapultTypeDefinition(builderType);

    if (useSiege)
    {
        useSiege = isCentralBuilding
            ? GarrisonSurvivesAssault(building, SumGarrisonHealth(settlement), attackDamage)
            : attackDamage * kAssaultRounds < building->health;
    }

    CatapultCrews crews;
    if (useSiege && plan.assignmentCount != 0)
    {
        crews = ReinforceExistingCatapults(plan, building, playerIndex);
        PlaceNewCatapults(plan, building, firstUnit, maxCatapults, playerIndex, catapultDefinition, crews);
    }

    const int assignedBuilders = plan.Execute(siegeState, &attackers);
    const bool isSiegeManned = assignedBuilders + crews.crewSize >= kMinimumSiegeCrew;
    if (isSiegeManned || (useSiege && !AreMostUnitsRanged(attackers)))
        OrderMoveToSiege(attackers, building, settlement, catapultDefinition, crews);
    else
        OrderAttack(attackers, target, isGate);
}
