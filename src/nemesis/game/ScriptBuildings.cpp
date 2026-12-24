#include "game/ScriptBuildings.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/Building.h"
#include "game/Druid.h"
#include "game/GlobalSpells.h"
#include "game/Item.h"
#include "game/Projectile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Settlement.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "game/UnitTargetSearch.h"
#include "resource/HandleObject.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/TransportationWindow.h"
#include "world/Area.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapGenerator.h"
#include "world/SpacedPointList.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int BrokenBuildingState = 3;
const int UnsetExitVector = -15000000;
const unsigned int AlternateProjectileTarget = 1u << 23;
const unsigned int UnitAttackNotification = 1u << 22;

bool IsMissingAccessPoint(const Point32& point)
{
    return point.x == -1 && point.y == -1;
}

constexpr int kFirstGlobalSpell = 1;
constexpr int kLastGlobalSpell = 7;
constexpr int kDefaultWindOfWisdomLevelLimit = 40;
constexpr unsigned int kAllObjects = ~0u;
constexpr int kGoldenRainIntervalNumerator = 300;

CVXTownHall* GetSpellTownHall(CVXBuilding* building)
{
    CObject* object = building;
    return object ? static_cast<CVXTownHall*>(object->CastTo(g_townHallClassName)) : nullptr;
}

ScriptClassDefinition* FindSpellTargetClass(const char* name)
{
    const auto found = g_objectClassRegistry->classes.find(name);
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

const unsigned int kAnyObject = 0xffffffff;
const unsigned int kWisdomRecipientFlag = 0x400000;

bool IsStonehenge(CVXBuilding* building)
{
    CObject* object = building;
    CVXTownHall* townHall =
        object ? static_cast<CVXTownHall*>(object->CastTo(g_townHallClassName)) : nullptr;
    return townHall && townHall->GetSelectionClass()->IsDerivedFromName("Stonehenge");
}

// The area query hands out holders through the same untyped list as map objects.
stl::deque<unsigned short>& GetHeldUnits(CVXMapObj* holder)
{
    return reinterpret_cast<CVXHolder*>(holder)->containedUnits.objectIds;
}

void CollectAllUnits(stl::deque<CVXMapObj*>& units)
{
    World* world = g_world;
    RectangleArea wholeMap(world->bounds);
    world->CollectFilteredObjectsInArea(&units, &wholeMap, kAnyObject, nullptr, 0, 0);

    stl::deque<CVXMapObj*> holders;
    world->CollectObjectsByFlagsInArea(&holders, &wholeMap, kAnyObject);
    for (auto holder = holders.begin(); holder != holders.end(); ++holder)
    {
        for (auto handle = GetHeldUnits(*holder).begin(); handle != GetHeldUnits(*holder).end(); ++handle)
            units.push_back(static_cast<CVXMapObj*>(ResolveHandle(*handle)));
    }
}

void RaiseLevel(CVXUnit* unit, int levels, int levelLimit)
{
    int level = GetLevelFromExperience(unit->experience);
    if (level < levelLimit)
        unit->AddExperience(GetLevelExperienceThreshold(stl::min(level + levels, levelLimit)), 1);
}

const unsigned int kAllObjectFlags = ~0u;
const int kSpatialCellSize = 256;
const int kSpatialGridWidth = 128;
const int kPartialRectangleOverlap = 1;
const int kFullRectangleOverlap = 2;
const int kFinalSacrificeDamage = 40;
const int kTeutonPlayer = 14;
const unsigned int kTeutonLevelInterval = 1200000u;
const int kTeutonLevelsPerInterval = 4;
const int kMaximumTeutonLevel = 12;
const short kTeutonAIValue = 3;

CVXTownHall* PopStonehenge(ScriptStack& stack, const char* invalidObjectError, const char* wrongClassError)
{
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    if (!object)
    {
        ReportScriptError(invalidObjectError);
        return nullptr;
    }

    CObject* interfaceObject = object;
    CVXTownHall* building = interfaceObject
        ? static_cast<CVXTownHall*>(interfaceObject->CastTo(g_townHallClassName))
        : nullptr;
    if (!building || !building->definition->IsDerivedFromName("Stonehenge"))
    {
        ReportScriptError(wrongClassError);
        return nullptr;
    }
    return building;
}

void CollectSpatialSacrificeTargets(World& world, RectangleArea& area, FinalSacrificeCollector& collector)
{
    Rect32 bounds;
    area.CopyViewBounds(&bounds);
    bounds.Intersect(&world.bounds);

    const unsigned int mask = collector.objectMask;
    const int firstColumn = bounds.left / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    const unsigned int lastRow = static_cast<unsigned int>(bounds.bottom / kSpatialCellSize);
    for (unsigned int row = static_cast<unsigned int>(bounds.top / kSpatialCellSize); row <= lastRow; ++row)
    {
        const int cellTop = row * kSpatialCellSize;
        Rect32 cellBounds(firstColumn * kSpatialCellSize, cellTop,
                          (firstColumn + 1) * kSpatialCellSize, cellTop + kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialGridWidth + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialRectangleOverlap)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (candidate->position.IsInside(&area.bounds) && (candidate->dwFlags & mask) &&
                            !collector.CollectUnit(candidate))
                        {
                            return;
                        }
                    }
                }
                else if (overlap == kFullRectangleOverlap)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if ((candidate->dwFlags & mask) && !collector.CollectUnit(candidate))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

void SpawnTeutonDisasterUnits(CVXSettlement& settlement, const char* className,
                                     unsigned int count, int level)
{
    for (unsigned int remaining = count; remaining; --remaining)
    {
        CVXMapObj* created;
        g_objectClassRegistry->CreateObjectByName(className, &created);
        CVXUnit* unit = static_cast<CVXUnit*>(created);
        unit->SetPlayer(kTeutonPlayer);
        const unsigned int experience = GetLevelExperienceThreshold(level);
        unit->AddExperience(experience, true);
        RegisterUnitWithAI(unit);

        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement.unitHolderId));
        unit->EnterHolder(holder->Handle, true);
    }
}

enum
{
    SpatialCellSize = 256,
    SpatialGridColumns = 128,
    CircleIntersects = 1,
    CircleContains = 2,
    ScriptStringType = 11
};

void VisitMagesInCircle(Circle& area, unsigned int playerMask, MageCountVisitor& counter)
{
    World* world = g_world;
    Rect32 bounds;
    area.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    int firstColumn = bounds.left / SpatialCellSize;
    int lastColumn = bounds.right / SpatialCellSize;
    unsigned int lastRow = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize, row * SpatialCellSize + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialGridColumns + column];
            if (cell.objectFlags & playerMask)
            {
                int relation = area.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            area.ClassifyPoint(&object->position) != CircleContains)
                        {
                            continue;
                        }
                        if ((object->dwFlags & playerMask) && !counter.Visit(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.left += SpatialCellSize;
            cellBounds.right += SpatialCellSize;
        }
    }
}

enum ScriptValueType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPoint = 6,
    ScriptBoolean = 7,
    ScriptStringValue = 11,
    ScriptObject = 20,
    ScriptUnit = 21,
    ScriptBuilding = 22,
    ScriptSettlement = 27
};

enum BuildingInteractionKind
{
    BuildingEnterExit = 12,
    BuildingWaterSource = 13
};

const unsigned short InvalidObjectHandle = 0xffff;
const int InvalidInteractionCoordinate = -1;
const unsigned int InteractionKindBitMask = 31;
const unsigned int TerrainProjectionScale = 181;
const int TerrainProjectionShift = 8;

bool ContainsPoint(const Rect32& bounds, int x, int y)
{
    return x >= bounds.left && x <= bounds.right && y >= bounds.top && y <= bounds.bottom;
}

unsigned int ScriptCallbackId(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

enum BuildingInteractionPointKind
{
    GoodsSourcePoint = 14,
    FixSitePoint = 15
};

const int InvalidBuildingPointCoordinate = -1;
}

int ScriptBuildingAttack(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    arguments.Pop<unsigned char>();
    ScriptStack targetArguments = arguments;
    arguments.Pop<ScriptObjectReference>();
    CVXBuilding* building = arguments.PopObject<CVXBuilding>();
    CVXScriptObj* target = targetArguments.PopObject<CVXScriptObj>();

    if (!building)
    {
        ReportScriptError("The function 'Building::Attack' called for an uninitialized or invalid object.");
    }
    else if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Building::Attack' is uninitialized or invalid object.");
    }
    else if (static_cast<CVXSettlement*>(ResolveHandle(building->settlementId))->GetBuildingAttackRate() &&
             building->CanAttackTargetInRange(target))
    {
        stl::string projectileName = (target->dwFlags & AlternateProjectileTarget)
            ? building->definition->alternateProjectileAnimationName
            : building->definition->projectileAnimationName;
        unsigned int delay = building->definition->attackDelay;
        unsigned int elapsed = g_game->commandTime - building->gt_lastfired;
        if (delay >= elapsed && delay != elapsed)
        {
            *g_scriptYieldDelay = delay - elapsed;
            return 1;
        }

        unsigned int remaining =
            static_cast<CVXSettlement*>(ResolveHandle(building->settlementId))->GetBuildingAttackCooldown();
        if (remaining)
        {
            *g_scriptYieldDelay = remaining;
            return 1;
        }

        building->gt_lastfired = g_game->commandTime;
        static_cast<CVXSettlement*>(ResolveHandle(building->settlementId))->SetLastAttackTime(building->gt_lastfired);

        Point32 launchPoint;
        Point32 targetPoint;
        FindClosestAttackPoints(building, target, &launchPoint, &targetPoint);
        stl::map<stl::string, ScriptClassDefinition*>::iterator definition =
            g_objectClassRegistry->classes.find(stl::string(projectileName.c_str()));
        ScriptClassDefinition* projectileDefinition = definition == g_objectClassRegistry->classes.end()
            ? nullptr : definition->second;
        CVXArrowShot* projectile = new CVXArrowShot(projectileDefinition, building, target,
            launchPoint.x, launchPoint.y, targetPoint.x, targetPoint.y);
        projectile->Initialize();
        if (target->dwFlags & UnitAttackNotification)
        {
            static_cast<CVXUnit*>(target)->NotifyAIOfAttack(building);
        }

        stack = arguments;
        stack.Push(true);
        return 0;
    }

    stack = arguments;
    stack.Push(false);
    return 0;
}

int Script_Building_BestTarget(ScriptStack& stack)
{
    CVXUnit* building = stack.PopObject<CVXUnit>();
    unsigned short targetHandle = 0xffff;
    if (!building)
    {
        ReportScriptError("The function 'Building::GetBestTarget' called for an uninitialized or invalid object.");
    }
    else
    {
        int range = building->sight;
        Rect32 bounds(building->position.x - range, building->position.y - range,
                      building->position.x + range, building->position.y + range);
        ObjectPlayerQueryMasks masks;
        masks.Initialize(building->player->playerIndex, building->player->enemyMask);
        BuildingTargetSelection selection;
        selection.objectMask = masks.spatialMask;
        selection.playerMask = masks.playerMask;
        selection.selector = building;
        selection.selectedTarget = nullptr;
        selection.selectedPreferred = 0;
        {
            RectangleArea area(bounds);
            g_world->SelectBuildingTargetInRectangle(&area, &selection);
        }
        if (selection.selectedTarget)
        {
            selection.selectedTarget->AdjustDanger(1);
            targetHandle = selection.selectedTarget->Handle;
        }
    }
    stack.PushHandle(targetHandle);
    return 0;
}

int Script_Building_settlement(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::settlement' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    stack.PushHandle(settlement->Handle);
    return 0;
}

int Script_Building_GetEnterPoint(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GetEnterPoint' called for an uninitialized or invalid object.");
        stack.Push(unit ? unit->position : Point32{0, 0});
        return 0;
    }
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'Building::GetEnterPoint' is uninitialized or invalid object.");
        stack.Push(building->position);
        return 0;
    }

    Point32 unitPosition = unit->position;
    bool useWaterApproach = unit->definition->usesWaterApproach != 0;
    if (!building->accessPointsInitialized)
    {
        building->InitializeAccessPoints();
    }
    SpacedPointList& points = useWaterApproach ? building->landApproachPoints : building->landSpawnPoints;
    Point32 enterPoint = building->position;
    if (points.points.size() != 0)
    {
        points.GetNearestPoint(&enterPoint, unitPosition.x, unitPosition.y);
    }
    if (IsMissingAccessPoint(enterPoint))
    {
        ReportScriptError("Buildilng::GetEnterPoint: No enter points found!");
        enterPoint = building->position;
    }
    stack.Push(enterPoint);
    return 0;
}

int Script_Building_GetExitPoint(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    CVXMapObj* object = stack.PopObject<CVXMapObj>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GetExitPoint' called for an uninitialized or invalid object.");
        stack.Push(target);
        return 0;
    }

    bool useWaterApproach = object->definition->usesWaterApproach != 0;
    Point32 requested = target;
    if (!building->accessPointsInitialized)
    {
        building->InitializeAccessPoints();
    }
    SpacedPointList& points = useWaterApproach ? building->waterApproachPoints : building->waterSpawnPoints;
    Point32 exitPoint = building->position;
    if (points.points.size() != 0)
    {
        points.SelectDistanceWeightedPoint(&exitPoint, &requested);
    }
    if (IsMissingAccessPoint(exitPoint))
    {
        ReportScriptError("Buildilng::GetExitPoint: No exit points found!");
        exitPoint = target;
    }
    stack.Push(exitPoint);
    return 0;
}

int Script_Building_GetExitPoint_2(ScriptStack& stack)
{
    bool useWaterApproach = stack.Pop<unsigned char>() != 0;
    Point32 reference = stack.Pop<Point32>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GetExitPoint' called for an uninitialized or invalid object.");
        stack.Push(reference);
        return 0;
    }

    Point32 requested = reference;
    if (!building->accessPointsInitialized)
    {
        building->InitializeAccessPoints();
    }
    SpacedPointList& points = useWaterApproach ? building->waterApproachPoints : building->waterSpawnPoints;
    Point32 exitPoint = building->position;
    if (points.points.size() != 0)
    {
        points.SelectDistanceWeightedPoint(&exitPoint, &requested);
    }
    if (IsMissingAccessPoint(exitPoint))
    {
        ReportScriptError("Buildilng::GetExitPoint: No exit points found!");
        exitPoint = reference;
    }
    stack.Push(exitPoint);
    return 0;
}

int Script_Building_IsBroken(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::IsBroken' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    stack.Push(building->buildingState == BrokenBuildingState);
    return 0;
}

int Script_Building_RRepair(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::RRepair' called for an uninitialized or invalid object.");
        return 0;
    }
    if (building->buildingState != BrokenBuildingState || building->definition->damageStateRepairDisabled != 0)
    {
        return 0;
    }

    unsigned int repairPercent = static_cast<unsigned int>(g_buildingStateHysteresis) +
                                 static_cast<unsigned int>(g_buildingStateUpperThreshold) + 1u;
    int health = static_cast<int>(repairPercent * static_cast<unsigned int>(building->maxhealth)) / 100;
    building->SetHealth(health);
    building->UpdateDamageState();
    return 0;
}

int Script_Building_IsCentralBuliding(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::IsCentralBuliding' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }
    stack.Push(building->definition->requiresGroupedDeletion != 0);
    return 0;
}

int Script_Building_GetExitVector(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GetExitVector' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }

    Point32 exitVector = building->definition->teleportExitVector;
    if (exitVector.x == UnsetExitVector)
    {
        exitVector = Point32{-1, -1};
    }
    stack.Push(exitVector);
    return 0;
}

int Script_Building_IsSpellCasted(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::IsSpellCasted' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::IsSpellCasted called for an object that is not a stonehenge.");
        stack.Push<bool>(false);
        return 0;
    }

    stack.Push<bool>(townHall->busy != 0);
    return 0;
}

int Script_Building_GlobalSpellStart(ScriptStack& stack)
{
    const int playerId = stack.Pop<int>();
    const int spellType = stack.Pop<int>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GlobalSpellStart' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::GlobalSpellStart called for an object that is not a stonehenge.");
        return 0;
    }

    if (spellType < kFirstGlobalSpell || spellType > kLastGlobalSpell)
    {
        ReportScriptError("Building::GlobalSpellStart called for invalid spell id (%d)", spellType);
        return 0;
    }

    g_globalSpells->StartSpell(
        townHall, spellType, static_cast<int>(static_cast<unsigned int>(playerId) - 1), 0);
    return 0;
}

int Script_Building_GlobalSpellStart_2(ScriptStack& stack)
{
    const unsigned int data = stack.Pop<unsigned int>();
    const int playerId = stack.Pop<int>();
    const int spellType = stack.Pop<int>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GlobalSpellStart' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::GlobalSpellStart called for an object that is not a stonehenge.");
        return 0;
    }

    if (spellType < kFirstGlobalSpell || spellType > kLastGlobalSpell)
    {
        ReportScriptError("Building::GlobalSpellStart called for invalid spell id (%d)", spellType);
        return 0;
    }

    g_globalSpells->StartSpell(
        townHall, spellType, static_cast<int>(static_cast<unsigned int>(playerId) - 1), data);
    return 0;
}

int Script_Building_GlobalSpellStop(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GlobalSpellStop' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::GlobalSpellStop called for an object that is not a stonehenge.");
        return 0;
    }

    g_globalSpells->StopSpell(townHall);
    return 0;
}

int Script_Building_SetGlobalSpellData(ScriptStack& stack)
{
    const unsigned int data = stack.Pop<unsigned int>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GlobalSpellStop' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::SetGlobalSpellData called for an object that is not a stonehenge.");
        return 0;
    }

    g_globalSpells->SetSpellData(townHall, data);
    return 0;
}

int Script_Building_GetGlobalSpell(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GetGlobalSpell' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall)
    {
        ReportScriptError("Building::GetGlobalSpell called for an object that is not a stonehenge.");
        return 0;
    }

    stack.Push<unsigned int>(g_globalSpells->GetSpellType(townHall));
    return 0;
}

int Script_Building_WindOfWisdom(ScriptStack& stack)
{
    int levels = stack.Pop<int>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::WindOfWisdom' called for an uninitialized or invalid object.");
        return 0;
    }
    if (!IsStonehenge(building))
    {
        ReportScriptError("Building::WindOfWisdom called for an object that is not a stonehenge.");
        return 0;
    }

    int levelLimit;
    g_gameplayConfiguration->ReadInteger("GamePlay", "WindOfWisdomLimit", &levelLimit);
    if (!levelLimit)
        levelLimit = kDefaultWindOfWisdomLevelLimit;

    stl::deque<CVXMapObj*> units;
    CollectAllUnits(units);

    ScriptClassDefinition* unitClass = g_objectClassRegistry->FindClass(g_unitBaseClassName);
    for (auto it = units.begin(); it != units.end(); ++it)
    {
        if (!(*it)->GetSelectionClass()->IsDerivedFrom(unitClass))
            continue;

        CVXUnit* unit = static_cast<CVXUnit*>(*it);
        if (unit && (unit->dwFlags & kWisdomRecipientFlag))
            RaiseLevel(unit, levels, levelLimit);
    }
    return 0;
}

int Script_Building_GoldenRain(ScriptStack& stack)
{
    const int amount = stack.Pop<int>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::GoldenRain' called for an uninitialized or invalid object.");
        return 0;
    }

    auto* townHall = GetSpellTownHall(building);
    if (!townHall || !townHall->definition->IsDerivedFromName("Stonehenge"))
    {
        ReportScriptError("Building::GoldenRain called for an object that is not a stonehenge.");
        return 0;
    }

    GoldenRainContext context;
    context.amount = kGoldenRainIntervalNumerator / amount;
    context.objectMask = kAllObjects;
    context.classFilters[0] = FindSpellTargetClass("BaseVillage");
    context.classFilters[1] = FindSpellTargetClass("BaseTownhall");
    context.classFilters[2] = FindSpellTargetClass("Outpost");
    World* world = g_world;
    context.affectedCount = 0;
    RectangleArea area(world->bounds);
    world->ApplyGoldenRainInRectangle(&area, &context);
    return 0;
}

int Script_Building_GetGoldenRainObjects(ScriptStack& stack)
{
    if (!PopStonehenge(stack,
        "The function 'Building::GetGoldenRainObjects' called for an uninitialized or invalid object.",
        "Building::GetGoldenRainObjects called for an object that is not a stonehenge."))
    {
        return 0;
    }

    GoldenRainContext context;
    context.objectMask = kAllObjectFlags;
    context.amount = 0;
    context.classFilters[0] = FindSpellTargetClass("BaseVillage");
    context.classFilters[1] = FindSpellTargetClass("BaseTownhall");
    context.classFilters[2] = FindSpellTargetClass("Outpost");
    World* world = g_world;
    context.affectedCount = 0;
    RectangleArea area(world->bounds);
    world->ApplyGoldenRainInRectangle(&area, &context);
    stack.Push(context.affectedCount);
    return 0;
}

int Script_Building_FinalSacrifice(ScriptStack& stack)
{
    CVXTownHall* building = PopStonehenge(stack,
        "The function 'Building::FinalSacrifice' called for an uninitialized or invalid object.",
        "Building::FinalSacrifice called for an object that is not a stonehenge.");
    if (!building)
    {
        return 0;
    }

    ScriptObjectList targets;
    FinalSacrificeCollector collector;
    collector.objectMask = kAllObjectFlags;
    collector.building = building;
    collector.collectedUnits = &targets;
    collector.mageClass = FindSpellTargetClass("BaseMage");
    {
        RectangleArea area(g_world->bounds);
        CollectSpatialSacrificeTargets(*g_world, area, collector);
    }
    CollectHeldFinalSacrificeTargets(&collector);

    while (!targets.objectIds.empty())
    {
        CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(targets.objectIds.front()));
        CObject* interfaceObject = object ? static_cast<CObject*>(object) : nullptr;
        CVXDruid* druid = interfaceObject
            ? static_cast<CVXDruid*>(interfaceObject->CastTo(g_cvxDruidClassName))
            : nullptr;
        targets.objectIds.pop_front();
        if (druid)
        {
            druid->ApplyDamage(kFinalSacrificeDamage);
        }
    }
    return 0;
}

int Script_Building_Starvation(ScriptStack& stack)
{
    if (!PopStonehenge(stack,
        "The function 'Building::Starvation' called for an uninitialized or invalid object.",
        "Building::Starvation called for an object that is not a stonehenge."))
    {
        return 0;
    }

    StarvationContext context;
    context.objectMask = kAllObjectFlags;
    context.classFilters[0] = FindSpellTargetClass("BaseVillage");
    context.classFilters[1] = FindSpellTargetClass("BaseTownhall");
    context.classFilters[2] = FindSpellTargetClass("Outpost");
    context.classFilters[3] = FindSpellTargetClass("Wagon");
    World* world = g_world;
    RectangleArea area(world->bounds);
    world->ApplyStarvationInArea(&area, &context);
    return 0;
}

int Script_Building_TeutonDisaster(ScriptStack& stack)
{
    if (!PopStonehenge(stack,
        "The function 'Building::TeutonDisaster' called for an uninitialized or invalid object.",
        "Building::TeutonDisaster called for an object that is not a stonehenge."))
    {
        return 0;
    }

    int level = g_environment->GetInt("/TeutonDisasterLevel");
    if (!level)
    {
        level = (g_game->commandTime / kTeutonLevelInterval) * kTeutonLevelsPerInterval;
        if (!level)
        {
            level = 1;
        }
        else if (level > kMaximumTeutonLevel)
        {
            level = kMaximumTeutonLevel;
        }
    }

    int configuredCount;
    g_gameplayConfiguration->ReadInteger("GamePlay", "TeutonDisasterCount", &configuredCount);
    const unsigned int count = static_cast<unsigned int>(configuredCount);
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
        {
            continue;
        }

        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (!centralBuilding->definition->IsDerivedFromName("TTent"))
        {
            continue;
        }

        settlement->SetPlayer(kTeutonPlayer);
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        while (holder->containedUnits.objectIds.size() != 0)
        {
            holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
            const unsigned short unitHandle = holder->containedUnits.objectIds.front();
            CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(unitHandle));
            CObject* interfaceObject = object ? static_cast<CObject*>(object) : nullptr;
            CVXUnit* unit = interfaceObject
                ? static_cast<CVXUnit*>(interfaceObject->CastTo(g_unitClassName))
                : nullptr;
            if (unit)
            {
                unit->Destroy();
            }
            holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        }

        const unsigned int metalCount = count >> 1;
        SpawnTeutonDisasterUnits(*settlement, "TeutonMetal", metalCount, level);
        SpawnTeutonDisasterUnits(*settlement, "TeutonArcher", count - metalCount, level);
    }

    if (!g_game->players[kTeutonPlayer].ai)
    {
        ReplacePlayerAI(kTeutonPlayer, "_Teuton", kTeutonAIValue);
    }
    return 0;
}

// Compiler gap: not proven equal to the original (different: 259 of 262 trials agree. First difference: memory at 0x1000c304: original leaves 0x65ff614d, rebuilt leaves 0x6567614d). The game runs the original machine code for this function.
int Script_Building_CountMages(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::CountMages' called for an uninitialized or invalid object.");
        return 0;
    }

    CObject* interfaceObject = static_cast<CObject*>(building);
    CVXTownHall* townHall = interfaceObject
        ? static_cast<CVXTownHall*>(interfaceObject->CastTo(g_townHallClassName))
        : nullptr;
    if (!townHall || !townHall->GetSelectionClass()->IsDerivedFromName("Stonehenge"))
    {
        ReportScriptError("Building::CountMages called for an object that is not a stonehenge.");
        return 0;
    }

    unsigned int playerMask = g_game->currentPlayer->controlMask;
    CVXSCRegistry* registry = g_objectClassRegistry;
    const auto mageClass = registry->classes.find(stl::string("BaseMage"));
    MageCountVisitor counter;
    counter.playerMask = playerMask;
    counter.mageClass = mageClass == registry->classes.end() ? nullptr : mageClass->second;
    counter.count = 0;

    Circle area;
    area.radius = building->definition->sightRadius;
    area.center.x = building->position.x;
    area.center.y = building->position.y;
    area.radiusSquared = area.radius * area.radius;
    VisitMagesInCircle(area, playerMask, counter);

    stack.Push(counter.count);
    return 0;
}

int Script_Building_itemtypes(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::Starvation' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptString* itemTypeNames = CreateScriptString(building->definition->itemTypes.c_str());
    stack.Push(itemTypeNames);
    stack.PushCleanupRecord(ScriptStringType);
    return 0;
}

int Script_Building_minlevel(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::Starvation' called for an uninitialized or invalid object.");
        return 0;
    }

    stack.Push(building->definition->minimumItemLevel);
    return 0;
}

int Script_Building_levelperitem(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::Starvation' called for an uninitialized or invalid object.");
        return 0;
    }

    stack.Push(building->definition->levelPerItem);
    return 0;
}

int Script_Building_ClearDamageTaken(ScriptStack& stack)
{
    stack.PopObject<CVXBuilding>()->damageTaken = 0;
    return 0;
}

int Script_Building_SetUITarget(ScriptStack& stack)
{
    CHandleObject* target = stack.PopObject<CHandleObject>();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (building)
        building->uiTarget = target ? target->Handle : InvalidObjectHandle;
    return 0;
}

int Script_Building_GetUITarget(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    stack.PushHandle(building ? building->uiTarget : InvalidObjectHandle);
    return 0;
}

int RegisterBuildingScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_BestTarget), "Building::BestTarget",
                           ScriptObject, 1, ScriptBuilding);
    RegisterLatentScriptFunction(registry, ScriptCallbackId(ScriptBuildingAttack), "Building::Attack",
                                 0, ScriptBoolean, 2, ScriptBuilding, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetEnterPoint), "Building::GetEnterPoint",
                           ScriptPoint, 2, ScriptBuilding, ScriptUnit);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetExitPoint), "Building::GetExitPoint",
                           ScriptPoint, 3, ScriptBuilding, ScriptObject, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetExitPoint_2), "Building::GetExitPoint",
                           ScriptPoint, 3, ScriptBuilding, ScriptPoint, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_settlement), "Building::settlement",
                           ScriptSettlement, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_IsBroken), "Building::IsBroken",
                           ScriptBoolean, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_IsCentralBuliding), "Building::IsCentralBuliding",
                           ScriptBoolean, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_RRepair), "Building::RRepair",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetExitVector), "Building::GetExitVector",
                           ScriptPoint, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_PopTransportationUI), "Building::PopTransportationUI",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_IsSpellCasted), "Building::IsSpellCasted",
                           ScriptBoolean, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GlobalSpellStart), "Building::GlobalSpellStart",
                           ScriptVoid, 3, ScriptBuilding, ScriptInteger, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GlobalSpellStart_2), "Building::GlobalSpellStart",
                           ScriptVoid, 4, ScriptBuilding, ScriptInteger, ScriptInteger, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GlobalSpellStop), "Building::GlobalSpellStop",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_SetGlobalSpellData), "Building::SetGlobalSpellData",
                           ScriptVoid, 2, ScriptBuilding, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_WindOfWisdom), "Building::WindOfWisdom",
                           ScriptVoid, 2, ScriptBuilding, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GoldenRain), "Building::GoldenRain",
                           ScriptVoid, 2, ScriptBuilding, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetGoldenRainObjects), "Building::GetGoldenRainObjects",
                           ScriptInteger, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_FinalSacrifice), "Building::FinalSacrifice",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_Starvation), "Building::Starvation",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_TeutonDisaster), "Building::TeutonDisaster",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_itemtypes), "Building::itemtypes",
                           ScriptStringValue, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_minlevel), "Building::minlevel",
                           ScriptInteger, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_levelperitem), "Building::levelperitem",
                           ScriptInteger, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_ClearDamageTaken), "Building::ClearDamageTaken",
                           ScriptVoid, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_CountMages), "Building::CountMages",
                           ScriptInteger, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetGlobalSpell), "Building::GetGlobalSpell",
                           ScriptInteger, 1, ScriptBuilding);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_SetUITarget), "Building::SetUITarget",
                           ScriptVoid, 2, ScriptBuilding, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Building_GetUITarget), "Building::GetUITarget",
                           ScriptObject, 1, ScriptBuilding);
    return 0;
}

int Script_Building_GetEnterExit(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    Point32 point;
    if (!GetRandomBuildingInteractionPoint(building, &point, BuildingEnterExit))
        point = Point32{InvalidInteractionCoordinate, InvalidInteractionCoordinate};
    stack.Push(point);
    return 0;
}

int GetRandomBuildingInteractionPoint(CVXBuilding* building, Point32* result, int pointKind)
{
    EntityResource* resource = reinterpret_cast<EntityResource*>(building->GetDefinitionData());
    stl::vector<Point32> candidates;
    if (!(resource->pointTypeMask & (1u << (pointKind & InteractionKindBitMask))))
        return 0;

    for (int index = 0; index < resource->pointCount; ++index)
    {
        if (resource->points[index].kind != pointKind)
            continue;

        Point32 candidate;
        GetObjectInteractionPoint(&candidate, building, index);
        if (candidate.x != InvalidInteractionCoordinate)
            candidates.push_back(candidate);
    }

    if (candidates.empty())
        return 0;

    int index = g_game->randomGenerators[0].NextInt(0, static_cast<int>(candidates.size()) - 1);
    *result = candidates[index];
    return 1;
}

Point32* GetObjectInteractionPoint(Point32* result, CVXMapObj* object, int pointIndex)
{
    Point32 position = object->position;
    unsigned int height = g_world->SampleHeight(&position);
    int projectedY = static_cast<int>(static_cast<unsigned int>(position.y) * TerrainProjectionScale) >> TerrainProjectionShift;
    projectedY = static_cast<int>(static_cast<unsigned int>(projectedY) - height);
    EntityResource* resource = reinterpret_cast<EntityResource*>(object->GetDefinitionData());
    const Point32& offset = resource->points[pointIndex].position;
    int x = static_cast<int>(static_cast<unsigned int>(position.x) + static_cast<unsigned int>(offset.x));
    int y = static_cast<int>(static_cast<unsigned int>(projectedY) + static_cast<unsigned int>(offset.y));

    if (ContainsPoint(g_mapView->projectedMapBounds, x, y))
    {
        UnprojectTerrainPoint(&position, x, y);
        if (ContainsPoint(g_world->bounds, position.x, position.y))
        {
            *result = position;
            return result;
        }
    }

    *result = Point32{InvalidInteractionCoordinate, InvalidInteractionCoordinate};
    return result;
}

int Script_Building_GetWaterSource(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    Point32 point;
    if (!GetRandomBuildingInteractionPoint(building, &point, BuildingWaterSource))
        point = Point32{InvalidInteractionCoordinate, InvalidInteractionCoordinate};
    stack.Push(point);
    return 0;
}

int Script_Building_GetGoodsSource(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    Point32 source;
    if (!GetRandomBuildingInteractionPoint(building, &source, GoodsSourcePoint))
    {
        source.x = InvalidBuildingPointCoordinate;
        source.y = InvalidBuildingPointCoordinate;
    }
    stack.Push(source);
    return 0;
}

int Script_Building_GetFixSite(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    Point32 site;
    if (!GetRandomBuildingInteractionPoint(building, &site, FixSitePoint))
    {
        site.x = InvalidBuildingPointCoordinate;
        site.y = InvalidBuildingPointCoordinate;
    }
    stack.Push(site);
    return 0;
}
