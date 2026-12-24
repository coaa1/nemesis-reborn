#include "game/Projectile.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/NoiseGenerator.h"
#include "base/Object.h"
#include "base/Profiler.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/CombatBonusTable.h"
#include "game/CommandRegistry.h"
#include "game/FlyingUnit.h"
#include "game/GameSoundManager.h"
#include "game/Hero.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "game/UnitBonuses.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/Fog.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
constexpr unsigned int kBuildingFlag = 0x800000;
constexpr unsigned int kFlightThread = 0x33;
constexpr unsigned int kAnimationThread = 0x1b;
constexpr unsigned int kInvalidThread = 0x12345678;
constexpr int kExplosionViewMargin = 1024;

ScriptClassDefinition* FindProjectileAnimation(const char* name)
{
    const auto entry = g_objectClassRegistry->classes.find(stl::string(name));
    return entry == g_objectClassRegistry->classes.end()
        ? nullptr : static_cast<ScriptClassDefinition*>(static_cast<void*>(entry->second));
}

int ProjectTerrainY(int y, int height)
{
    return static_cast<int>(static_cast<unsigned int>(
        static_cast<int>(static_cast<unsigned int>(y) * 181u) >> 8) - static_cast<unsigned int>(height));
}

float ProjectileHeight(const CVXCatapultShot& shot)
{
    return (shot.trajectoryQuadraticCoefficient * shot.traveledDistance + shot.launchSlope)
        * shot.traveledDistance + shot.launchHeight;
}

constexpr unsigned int UnitFlag = 0x400000;
constexpr unsigned int ScatteredArrowTargetFlag = 0x800000;
constexpr unsigned int TrainingFlag = 0x10000000;
constexpr unsigned int AnimationThread = 27;
constexpr unsigned int FogVisibilityThread = 225;
constexpr unsigned int FlightVisibilityThread = 255;
constexpr unsigned int InvalidThread = 0x12345678;
constexpr int FlightUpdateInterval = 50;
constexpr int FogUpdateInterval = 200;
constexpr int SpatialCellSize = 256;
constexpr int SpatialRowWidth = 128;
constexpr int RadialSearchMargin = 512;
constexpr int PartiallyInside = 1;
constexpr int FullyInside = 2;
constexpr int ElevatedLayerSortThreshold = 800;

enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};

constexpr unsigned int kDamageableObjectFlags = 0x00c00000;
constexpr unsigned int kFlightInterval = 100;
constexpr int kFirePointKind = 4;
constexpr int kMaxFirePoints = 64;
constexpr int kMaximumFireStrength = 90;
constexpr int kMinimumFireStrength = 20;
constexpr int kFireDistanceDivisor = 3;
constexpr int kTerrainProjectionScale = 181;
constexpr int kTerrainProjectionShift = 8;
constexpr int kPercentScale = 100;

Point32 InterpolateFlightPosition(const Point32& launch, const Point32& destination, double fraction)
{
    const double remaining = kUnitFloat - fraction;
    return Point32{
        static_cast<int>(launch.x * remaining + destination.x * fraction),
        static_cast<int>(launch.y * remaining + destination.y * fraction)
    };
}

unsigned int CombatBonusKey(const ScriptClassDefinition* definition)
{
    return reinterpret_cast<unsigned int>(definition);
}

unsigned int SquaredDistance(int dx, int dy)
{
    return static_cast<unsigned int>(dx) * dx + static_cast<unsigned int>(dy) * dy;
}

__declspec(noinline) CObject* GetProjectileTargetObject(CVXMapObj* target)
{
    return target;
}

enum ProjectileConstants
{
    UnitObjectFlag = 0x00400000,
    BuildingObjectFlag = 0x00800000,
    TrainingParticipantFlag = 0x10000000,
    AttackStateFlag = 0x08000000,
    ImpactFireIntensity = 5,
    MaximumExperienceLevelGap = 20,
    TrainingHealthDivisor = 10
};

CVXUnit* GetProjectileUnit(CVXMapObj* object)
{
    return object && (object->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(object) : nullptr;
}
}

unsigned int CVXCatapultShot::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + 2u;
}

unsigned int CVXArrowShot::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + 3;
}

void* CreateCVXArrowShot()
{
    return new CVXArrowShot;
}

void CVXArrowShot::DispatchThread(void* context)
{
    auto* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case FogVisibilityThread:
        UpdateFogVisibility(context);
        return;
    case FlightVisibilityThread:
        UpdateFlightVisibility(context);
        return;
    case AnimationThread:
        ProcessAnimationThread(thread);
        return;
    case InvalidThread:
        break;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
    if (!GetLogger()->reportInvalidThread)
        return;
    LogFormatted(GetLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
}

void* CreateCatapultShot()
{
    return new CVXCatapultShot;
}

void CVXCatapultShot::DispatchThread(void* context)
{
    auto* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kFlightThread)
    {
        AdvanceFlight(thread);
    }
    else if (thread->id == kInvalidThread)
    {
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
    }
    else if (thread->id == kAnimationThread)
    {
        ProcessAnimationThread(thread);
    }
    else
    {
        CVXScriptable::DispatchThread(context);
    }
}

void ApplyRadialDamage(void* effectType, int x, int y)
{
    World* world = g_world;
    auto* effectDefinition = static_cast<ScriptClassDefinition*>(effectType);
    Circle circle;
    circle.center.x = x;
    circle.center.y = y;
    circle.radius = effectDefinition->radialDamageRadius + RadialSearchMargin;
    circle.radiusSquared = static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius);
    RadialDamageVisitor visitor;
    visitor.objectMask = ~0u;
    visitor.effectType = effectType;
    visitor.centerX = x;
    visitor.centerY = y;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    const unsigned int mask = visitor.objectMask;
    const int firstColumn = bounds.left / SpatialCellSize;
    const int columnCount = bounds.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowWidth + firstColumn + column];
            if (cell.objectFlags & mask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == PartiallyInside)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (circle.ClassifyPoint(&object->position) == FullyInside &&
                            (object->dwFlags & mask) && !visitor.VisitObject(object))
                            return;
                    }
                }
                else if (relation == FullyInside)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if ((object->dwFlags & mask) && !visitor.VisitObject(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

bool RadialDamageVisitor::VisitObject(CVXMapObj* object)
{
    CObject* objectBase = object;
    CVXScriptObj* scriptObject = objectBase
        ? static_cast<CVXScriptObj*>(objectBase->CastTo(g_scriptObjClassName)) : nullptr;
    if (!object || !(object->dwFlags & kDamageableObjectFlags))
    {
        return true;
    }
    if ((object->dwFlags & kBuildingFlag)
        && !static_cast<CVXSettlement*>(ResolveHandle(static_cast<CVXBuilding*>(object)->settlementId))->canbeattacked)
    {
        return true;
    }

    int dx = centerX - object->position.x;
    int dy = centerY - object->position.y;
    const int distance = static_cast<int>(
        IntegerSquareRoot(SquaredDistance(dx, dy)) - object->definition->stepLength);
    const ScriptClassDefinition* damageDefinition = static_cast<ScriptClassDefinition*>(effectType);
    const int radius = damageDefinition->radialDamageRadius;
    if (distance >= radius)
    {
        return true;
    }

    int damage = damageDefinition->maxAttack;
    if (distance > 0)
    {
        const int remaining = radius - distance;
        damage = damage * remaining * remaining / (radius * radius);
    }
    const int multiplier = g_bonusLibrary->GetBonus(
        CombatBonusKey(damageDefinition), CombatBonusKey(scriptObject->definition));
    scriptObject->ApplyDamage(multiplier * damage / kPercentScale);

    if (object->dwFlags & kBuildingFlag)
    {
        objectBase = object;
        CVXBuilding* building = objectBase
            ? static_cast<CVXBuilding*>(objectBase->CastTo(g_buildingClassName)) : nullptr;
        Point32 offsets[kMaxFirePoints];
        EntityResource* entity = reinterpret_cast<ScriptClassDefinition*>(object->definition)->GetEntityResource();
        const int count = entity->GetPointsByKind(kFirePointKind, offsets, kMaxFirePoints);
        for (int index = 0; index < count; ++index)
        {
            Point32 origin = building->position;
            const int height = g_world->SampleHeight(&origin);
            int x = offsets[index].x + origin.x;
            int y = offsets[index].y + ((origin.y * kTerrainProjectionScale >> kTerrainProjectionShift) - height);
            const Rect32& bounds = g_mapView->projectedMapBounds;
            if (x < bounds.left) x = bounds.left;
            if (x > bounds.right) x = bounds.right;
            if (y < bounds.top) y = bounds.top;
            if (y > bounds.bottom) y = bounds.bottom;
            Point32 worldPosition;
            UnprojectTerrainPoint(&worldPosition, x, y);
            dx = worldPosition.x - centerX;
            dy = worldPosition.y - centerY;
            const int strength = kMaximumFireStrength
                - static_cast<int>(IntegerSquareRoot(SquaredDistance(dx, dy))) / kFireDistanceDivisor;
            if (strength >= kMinimumFireStrength)
            {
                building->SetFireSmokeAtPoint(worldPosition.x, worldPosition.y, strength);
            }
        }
    }
    return true;
}

int CVXArrowShot::CanSelect(int playerId)
{
    return 0;
}

const char* CVXArrowShot::GetClassName()
{
    return g_cvxArrowShotClassName;
}

__declspec(noinline) void* CVXArrowShot::CastTo(const char* className)
{
    if (className == g_cvxArrowShotClassName)
        return this;
    return CVXMapObj::CastTo(className);
}

__declspec(noinline) CVXArrowShot::CVXArrowShot(ScriptClassDefinition* objectDefinition, CVXMapObj* archer, CVXMapObj* target,
    int srcX, int srcY, int destX, int destY)
    : CVXMapObj(static_cast<ScriptClassDefinition*>(static_cast<void*>(objectDefinition)), 0u, 1u, nullptr),
      targethandle(-1), archerhandle(-1)
{
    archerhandle = archer->Handle;
    targethandle = target->Handle;

    if (archer && (archer->dwFlags & UnitFlag) && target && (target->dwFlags & UnitFlag))
    {
        player = static_cast<CVXUnit*>(archer)->player->playerIndex;
    }
    else
    {
        player = -1;
    }

    int attackerDelta;
    int defenderDelta;
    int attackerEffect;
    int defenderEffect;
    CalculateCombatDamage(archer, target, &attackerDelta, &defenderDelta, &attackerEffect, &defenderEffect, 0);

    launchPosition.x = srcX;
    damage = 0u - static_cast<unsigned int>(defenderDelta);
    destx = destX;
    launchPosition.y = srcY;
    desty = destY;

    CVXUnit* archerUnit = archer && (archer->dwFlags & UnitFlag) ? static_cast<CVXUnit*>(archer) : nullptr;
    CVXUnit* targetUnit = target && (target->dwFlags & UnitFlag) ? static_cast<CVXUnit*>(target) : nullptr;
    train = archerUnit && targetUnit && (archer->dwFlags & TrainingFlag) && (targetUnit->dwFlags & TrainingFlag);
    draw_it = 0;

    CObject* targetObject = GetProjectileTargetObject(target);
    int targetHeight = -1;
    if (targetObject)
    {
        CVXFlyingUnit* flyingUnit = static_cast<CVXFlyingUnit*>(targetObject->CastTo(g_cvxFlyingUnitClassName));
        if (flyingUnit)
        {
            targetHeight = flyingUnit->GetZ();
        }
    }
    targetz = targetHeight;
    CVXMapObj::SetPosition(&launchPosition, 1, 1);
}

void CVXArrowShot::Initialize()
{
    CVXMapObj::Initialize();
    auto* target = static_cast<CVXMapObj*>(ResolveHandle(static_cast<unsigned short>(targethandle)));
    int xOffset = 0;
    int yOffset = 0;
    if (target && (target->dwFlags & ScatteredArrowTargetFlag))
    {
        yOffset = 50 - g_game->randomGenerators[0].NextInt(0, 100);
        xOffset = 50 - g_game->randomGenerators[0].NextInt(0, 100);
    }
    int animation = g_game->randomGenerators[0].NextInt(0, 100) >= 50 ? 2 : 0;
    EntityResource* resource = reinterpret_cast<ScriptClassDefinition*>(definition)->GetEntityResource();
    if (animation >= resource->animationCount)
        animation = 0;
    Point32 destination = {destx + xOffset, desty + yOffset};
    StartAnimation(animation, destination, destination, 0, 0);
    if (targetz != -1)
        ScheduleThread(FlightVisibilityThread, FlightUpdateInterval);
    else
        ScheduleThread(FogVisibilityThread, FogUpdateInterval);
}

void CVXArrowShot::UpdateTargetHeightOffsets()
{
    if (!visibleObject)
        return;
    unsigned int times[2];
    GetAnimationTimes(times);
    if (times[1] == ~0u)
        return;
    const int elapsed = static_cast<int>(threadManager->currentTime - times[1]);
    const int heightProduct = static_cast<unsigned int>(elapsed) * static_cast<unsigned int>(targetz);
    const int heightAdjustment = heightProduct / static_cast<int>(AnimDuration);
    Point32 interpolatedPosition;
    Point32* sampledPosition = GetInterpolatedPosition(&interpolatedPosition);
    const int layerHeight = g_world->SampleHeight(sampledPosition) - static_cast<unsigned int>(heightAdjustment);
    auto* entity = static_cast<CVXVisibleEntity*>(visibleObject);
    for (int layer = 0; layer < entity->resource->layerCount; ++layer)
    {
        const int sortValue = entity->layerSortNodes[layer].sortValue;
        const unsigned int sign = static_cast<unsigned int>(sortValue >> 31);
        const int magnitude = (static_cast<unsigned int>(sortValue) ^ sign) - sign;
        if (magnitude > ElevatedLayerSortThreshold)
            entity->SetLayerOffset(layer, 0, layerHeight);
        entity = static_cast<CVXVisibleEntity*>(visibleObject);
    }
}

void CVXArrowShot::UpdateVisibleObject()
{
    CVXMapObj::UpdateVisibleObject();
    if (targetz != -1)
        UpdateTargetHeightOffsets();
    if (!visibleObject)
        return;
    if (draw_it)
        visibleObject->SetSecondaryHiddenState(0);
    else
        visibleObject->SetHiddenState(1);
}

__declspec(noinline) void CVXArrowShot::UpdateFlightVisibility(void* context)
{
    UpdateTargetHeightOffsets();
    ScheduleThread(FlightVisibilityThread, FlightUpdateInterval);
    draw_it = true;
}

void CVXArrowShot::UpdateFogVisibility(void* context)
{
    if (!visibleObject)
    {
        return;
    }

    visibleObject->SetHiddenState(0);
    if (g_game->IsFogEnabled())
    {
        CObject* visibleBase = visibleObject;
        CVXVisibleObj* visible = visibleBase
            ? static_cast<CVXVisibleObj*>(visibleBase->CastTo(g_cvxVisibleObjClassName))
            : nullptr;
        const int hiddenByFog = g_game->fog->IsObjectHiddenByFog(visible);
        visibleObject->SetSecondaryHiddenState(hiddenByFog);
    }
}

void CVXArrowShot::OnAnimationFinished()
{
    CVXScriptObj* originalArcher = static_cast<CVXScriptObj*>(ResolveHandle(archerhandle));
    CVXScriptObj* target = static_cast<CVXScriptObj*>(ResolveHandle(targethandle));
    if (!IsNullOrDead(target))
    {
        CVXUnit* archerUnit = GetProjectileUnit(originalArcher);
        CVXUnit* targetUnit = GetProjectileUnit(target);

        if (target && (target->dwFlags & BuildingObjectFlag))
        {
            static_cast<CVXBuilding*>(target)->SetFireSmokeAtPoint(destx, desty, ImpactFireIntensity);
        }

        if (train)
        {
            int availableHealth = target->health - target->maxhealth / TrainingHealthDivisor;
            if (availableHealth < 0)
            {
                availableHealth = 0;
            }
            if (availableHealth < damage)
            {
                damage = availableHealth;
            }
            archerUnit->AddTrainingExperienceForDamage(targetUnit, damage);
        }
        else if (player >= 0)
        {
            g_game->gameStatistics.GetActivePlayerStatistics(player)->damageInflicted += damage;
            g_game->gameStatistics.GetActivePlayerStatistics(target->player->playerIndex)->damageTaken += damage;
        }

        int experienceAward = 0;
        if (targetUnit && archerUnit)
        {
            bool awardExperience = true;
            if (g_game->savedGameActionsEnabled)
            {
                int archerLevel = GetLevelFromExperience(archerUnit->experience);
                int targetLevel = GetLevelFromExperience(targetUnit->experience);
                awardExperience = archerLevel - targetLevel < MaximumExperienceLevelGap;
            }
            if (awardExperience)
            {
                experienceAward = ComputeArrowImpactExperienceAward(targetUnit);
            }
        }

        int targetPlayer = target->player->playerIndex;
        int targetMaxHealth = target->definition->health;
        if (target->ApplyDamage(damage))
        {
            ++g_game->gameStatistics.GetActivePlayerStatistics(player)->unitsKilled;
            g_game->gameStatistics.GetActivePlayerStatistics(player)->killHealths += targetMaxHealth;
            g_game->gameStatistics.GetActivePlayerStatistics(targetPlayer)->dieHealths += targetMaxHealth;
            if (archerUnit)
            {
                int experienceGain = ApplyRandomizedPercentageBonus(experienceAward,
                                                                   archerUnit->player->experienceModifier);
                archerUnit->AddExperience(archerUnit->experience + experienceGain, 1);
                CVXHero* hero = archerUnit->GetHero();
                if (hero)
                {
                    hero->AddArmyExperience(experienceGain);
                }
                originalArcher->NotifyKillScripts(target);
            }
        }
        if (archerUnit)
        {
            archerUnit->SetUnitFlags(AttackStateFlag, 0);
        }
    }
    if (visibleObject)
    {
        visibleObject->SetHiddenState(1);
    }
    ClearThreads();
    delete this;
}

void CVXArrowShot::Persist(CVXPersistStream* stream)
{
    PersistTagScope objectScope(stream, "ArrowShot");
    CVXMapObj::Persist(stream);
    XmlTagScope propertiesScope(stream, "properties");
    stream->SerializeUShort(&targethandle, "targethandle");
    stream->SerializeUShort(&archerhandle, "archerhandle");
    stream->SerializeUnsignedInt(&draw_it, "draw_it");
    stream->SerializeInt(&damage, "damage");
    stream->SerializeUnsignedInt(&train, "train");
    stream->SerializeLong(&player, "player");
    stream->SerializeLong(&launchPosition.x, "srcx");
    stream->SerializeLong(&launchPosition.y, "srcy");
    stream->SerializeLong(&destx, "destx");
    stream->SerializeLong(&desty, "desty");
    stream->SerializeLong(&targetz, "targetz");
}

const char* CVXCatapultShot::GetClassName()
{
    return g_catapultShotClassName;
}

void* CVXCatapultShot::CastTo(const char* className)
{
    if (className == g_catapultShotClassName)
    {
        return this;
    }
    return CVXMapObj::CastTo(className);
}

#pragma float_control(precise, off)
CVXCatapultShot::CVXCatapultShot(int startX, int startY, int heightOffset, int targetX, int targetY,
                               ScriptClassDefinition* shotDefinition)
    : CVXMapObj(FindProjectileAnimation(shotDefinition->projectileAnimationName.c_str()), 1, 1, nullptr),
      Shadow(0xffff)
{
    startY += heightOffset;
    Point32 start = {startX, startY};
    Point32 target = {targetX, targetY};
    int initialHeight = g_world->SampleHeight(&start) + heightOffset;
    int finalHeight = g_world->SampleHeight(&target);
    float slope = static_cast<float>(shotDefinition->projectileLaunchSlope) * kThousandthScale;
    int deltaX = target.x - start.x;
    int deltaY = target.y - start.y;
    int squaredDistance = deltaX * deltaX + deltaY * deltaY;
    traveledDistance = 0.0f;
    float distance = static_cast<float>(sqrt(static_cast<double>(squaredDistance)));
    flightDistance = distance;
    volatile float initialFlightHeight = static_cast<float>(initialHeight);
    launchHeight = initialFlightHeight;
    trajectoryQuadraticCoefficient = (static_cast<float>(finalHeight) - distance * slope - initialFlightHeight)
        / (distance * distance);
    launchSlope = slope;
    CVXMapObj* shadow;
    g_objectClassRegistry->CreateObjectByName(shotDefinition->projectileShadowName.c_str(), &shadow);
    Shadow = shadow->Handle;
    launchPosition = start;
    destination = target;
    projectileDefinition = shotDefinition;
    FireSteps = 0;
}

CVXCatapultShot::~CVXCatapultShot()
{
    delete static_cast<CVXMapObj*>(ResolveHandle(Shadow));
}

void CVXCatapultShot::SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible)
{
    CVXMapObj::SetPosition(newPosition, refreshVisible, 0);
    Point32 samplePosition = position;
    int elevation = g_world->SampleHeight(&samplePosition);
    int heightOffset = static_cast<int>(static_cast<unsigned int>(elevation)
        - static_cast<unsigned int>(static_cast<int>(ProjectileHeight(*this))));
    if (!visibleObject)
    {
        samplePosition = position;
        elevation = g_world->SampleHeight(&samplePosition);
        int projectedY = ProjectTerrainY(samplePosition.y, elevation);
        const Rect32& viewport = g_mapView->viewport;
        bool visible = true;
        if (samplePosition.x < viewport.left || samplePosition.x > viewport.right
            || projectedY < viewport.top || projectedY > viewport.bottom)
        {
            Rect32 bounds;
            bounds.left = samplePosition.x;
            bounds.top = projectedY;
            GetMapObjectMovementBounds(this, &bounds);
            int left = bounds.left;
            int top = static_cast<int>(static_cast<unsigned int>(bounds.top) + heightOffset);
            int right = bounds.right;
            int bottom = static_cast<int>(static_cast<unsigned int>(bounds.bottom) + heightOffset);
            if (left <= right && top <= bottom)
            {
                if (bounds.IsEmpty())
                {
                    bounds = Rect32(left, top, right, bottom);
                }
                else
                {
                    bounds.left = stl::min(left, bounds.left);
                    bounds.top = stl::min(top, bounds.top);
                    bounds.right = stl::max(right, bounds.right);
                    bounds.bottom = stl::max(bottom, bounds.bottom);
                }
            }
            visible = bounds.left <= viewport.right && bounds.right >= viewport.left
                && bounds.top <= viewport.bottom && bounds.bottom >= viewport.top;
        }
        if (visible)
        {
            CreateVisibleObject();
        }
    }
    if (updateVisible)
    {
        UpdateVisibleObject();
    }
    auto* shadow = static_cast<CVXMapObj*>(ResolveHandle(Shadow));
    if (shadow)
    {
        shadow->SetPosition(newPosition, refreshVisible, updateVisible);
    }
}

void CVXCatapultShot::Explode()
{
    CVXMapObj* effect;
    g_objectClassRegistry->CreateObjectByName(projectileDefinition->projectileImpactName.c_str(), &effect);
    Point32 impactPosition = position;
    int left = g_mapView->viewport.left - kExplosionViewMargin;
    int top = g_mapView->viewport.top - kExplosionViewMargin;
    int right = g_mapView->viewport.right + kExplosionViewMargin;
    int bottom = g_mapView->viewport.bottom + kExplosionViewMargin;
    int height = g_world->SampleHeight(&impactPosition);
    int projectedY = ProjectTerrainY(impactPosition.y, height);
    if (impactPosition.x >= left && impactPosition.x <= right && projectedY >= top && projectedY <= bottom)
    {
        if (IsVisibleTo(g_game->currentPlayer))
        {
            g_soundManager->PlaySound("GuleExplosion", 0, 0, position.x, position.y, 0, 100);
        }
    }
    if (effect)
    {
        impactPosition = position;
        effect->SetPosition(&impactPosition, 1, 1);
    }
    ApplyRadialDamage(projectileDefinition, position.x, position.y);
}

void CVXCatapultShot::UpdateVisibleObject()
{
    CVXMapObj::UpdateVisibleObject();
    Point32 samplePosition = position;
    int terrainHeight = g_world->SampleHeight(&samplePosition);
    int heightOffset = terrainHeight - static_cast<int>(ProjectileHeight(*this));
    SetVisiblePosition(position.x, position.y);
    if (visibleObject)
    {
        static_cast<CVXVisibleEntity*>(visibleObject)->SetLayerOffset(0, 0, heightOffset);
    }
}

void CVXCatapultShot::OnAnimationFinished()
{
    StartAnimation(0, g_invalidPosition, g_invalidPosition, 0, 0);
}

void CVXCatapultShot::AdvanceFlight(ThreadRecord* thread)
{
    if (FireSteps != 0)
    {
        --FireSteps;
    }
    else
    {
        CVXMapObj* trailObject;
        g_objectClassRegistry->CreateObjectByName(projectileDefinition->projectileTrailName.c_str(), &trailObject);
        Point32 samplePosition = position;
        const int terrainHeight = g_world->SampleHeight(&samplePosition);
        const int flightHeight = static_cast<int>(
            (trajectoryQuadraticCoefficient * static_cast<double>(traveledDistance) + launchSlope)
            * traveledDistance + launchHeight);
        static_cast<CVXFeedback*>(trailObject)->SetOffset(0, terrainHeight - flightHeight);
        Point32 trailPosition = InterpolateFlightPosition(
            launchPosition, destination, static_cast<double>(traveledDistance) / flightDistance);
        trailObject->SetPosition(&trailPosition, 1, 1);
        FireSteps = 0;
    }

    const double advancedDistance = static_cast<double>(traveledDistance) + kProgressIncrementAndPanelPadding;
    traveledDistance = static_cast<float>(advancedDistance);
    if (advancedDistance > flightDistance)
    {
        traveledDistance = flightDistance;
        Point32 impactPosition = InterpolateFlightPosition(
            launchPosition, destination, static_cast<double>(flightDistance) / flightDistance);
        SetPosition(&impactPosition, 1, 1);
        Explode();
        CVXMapObj* shadow = static_cast<CVXMapObj*>(ResolveHandle(Shadow));
        RefreshVisibleObject();
        shadow->RefreshVisibleObject();
        ClearThreads();
        delete this;
        return;
    }

    RescheduleThread(thread, kFlightInterval);
    Point32 nextPosition = InterpolateFlightPosition(
        launchPosition, destination, static_cast<double>(traveledDistance) / flightDistance);
    SetPosition(&nextPosition, 1, 1);
}

void CVXCatapultShot::Initialize()
{
    CVXMapObj::Initialize();
    SetPosition(&launchPosition, 1, 1);
    StartAnimation(0, g_invalidPosition, g_invalidPosition, 0, 0);
    ScheduleThread(kFlightThread, 1);
}

void CVXCatapultShot::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "CatapultShot");
    CVXMapObj::Persist(stream);
    {
        stl::string definitionName;
        if (!stream->loading)
        {
            definitionName.assign(projectileDefinition->className.begin(), projectileDefinition->className.end());
            stream->SerializeString(&definitionName, nullptr);
        }
        else
        {
            stream->SerializeString(&definitionName, nullptr);
            const auto found = g_objectClassRegistry->classes.find(stl::string(definitionName.c_str()));
            projectileDefinition = found == g_objectClassRegistry->classes.end()
                ? nullptr : reinterpret_cast<ScriptClassDefinition*>(found->second);
        }
    }
    stream->SerializeHandle(&Shadow, "Shadow");
    stream->Serialize32BitValue(&trajectoryQuadraticCoefficient, kFallbackNameAndArchiveTag);
    stream->Serialize32BitValue(&launchSlope, kLetterBFieldTag);
    stream->Serialize32BitValue(&launchHeight, kRacePrefixUppercaseC);
    stream->Serialize32BitValue(&flightDistance, kLetterDToken);
    stream->Serialize32BitValue(&traveledDistance, kUppercaseXText);
    stream->SerializeIntPair(&launchPosition.x, "Src");
    stream->SerializeIntPair(&destination.x, "Dest");
    stream->SerializeUChar(&FireSteps, "FireSteps");
}
