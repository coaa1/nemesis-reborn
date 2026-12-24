#include "game/Building.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/TextParsing.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Barrack.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/ObjectSelection.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/ScriptUtilities.h"
#include "game/Settlement.h"
#include "game/Warehouse.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/MapView.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/EntityResource.h"
#include "world/FireSmoke.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/SpacedPointList.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned short NoObjectId = 0xffff;

struct PersistentPointVector : public CVXPersistent
{
    stl::vector<Point32> points;
};

bool IsDefinitionNamed(const ScriptClassDefinition& scriptClass, const stl::string& name)
{
    return scriptClass.className == name || scriptClass.alias == name;
}

enum
{
    BuildingHealthThread = 0x3a,
    EnemySearchThread = 0x3f,
    AnimationThread = 0x1b,
    InvalidThread = 0x12345678,
    InvalidObjectId = 0xffff,
    WaterTerrain = 13,
    TerrainPointSpacing = 16,
    TerrainCellSize = 64,
    TerrainSampleBias = 32,
    SmokePointKind = 4,
    MaximumSmokePoints = 128,
    InitialBuildingNameCapacity = 8
};

Logger* EnsureBuildingLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ReportBuildingConfigurationError(const char* message)
{
    if (EnsureBuildingLogger()->reportInvalidThread)
    {
        LogFormatted(EnsureBuildingLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(EnsureBuildingLogger(), message);
    }
}

const unsigned int BuildingObjectFlag = 1u << 23;
const int UseDefinitionDefault = -1;

CVXBuilding* ToBuilding(CVXMapObj* object)
{
    return object && (object->dwFlags & BuildingObjectFlag) ? static_cast<CVXBuilding*>(object) : nullptr;
}

constexpr unsigned short InvalidObjectHandle = 0xffff;
constexpr int WaterTerrainType = 13;
constexpr int SpawnPointKind = 1;
constexpr int ApproachPointKind = 2;
constexpr int TerrainTileCenterOffset = 32;
constexpr int ProjectedYScale = 181;
constexpr int ProjectionFractionBits = 8;
constexpr int EntityPointCapacity = 64;

bool ContainsPoint(const Rect32& bounds, const Point32& point)
{
    return point.x >= bounds.left && point.x <= bounds.right &&
           point.y >= bounds.top && point.y <= bounds.bottom;
}

bool IsWaterAccessPoint(const World& world, const Point32& point)
{
    const unsigned int x = static_cast<unsigned int>(point.x) + TerrainTileCenterOffset;
    const unsigned int y = static_cast<unsigned int>(point.y) + TerrainTileCenterOffset;
    const PackedGrid64x8& terrain = world.terrainView->terrainGrid;
    const unsigned int word = terrain.data[(y >> 6) * terrain.rowStrideWords + (x >> 8)];
    return static_cast<unsigned char>(word >> (((x >> 6) & 3) * 8)) == WaterTerrainType;
}

bool IsAccessPointAvailable(const World& world, const Point32& point)
{
    const unsigned int x = static_cast<unsigned int>(point.x);
    const unsigned int y = static_cast<unsigned int>(point.y);
    const SpatialBitGrid& coverage = world.coverageGrid;
    const unsigned int word = coverage.words[(y >> 4) * coverage.wordsPerRow + (x >> 9)];
    return ((~word >> ((x >> 4) & 31)) & 1) != 0;
}

const int kUnsearchedDamageLayer = -1;
const int kMissingDamageLayer = -2;
const int kDamageLayerSortValue = 500;
constexpr unsigned int BrokenBuildingState = 3;
constexpr unsigned int SecondDamageThresholdState = 2;
constexpr int FullHealthPercent = 100;
constexpr int MinimumBuildingDamage = 1;
constexpr int PopulationAdjustmentScale = 2;
constexpr unsigned int XmlAttributeBufferSize = 65536;
constexpr int BrokenEffectPointKind = 4;
constexpr int BrokenEffectFireAmount = 0;
constexpr int MaximumBrokenEffectPoints = 64;
constexpr unsigned int ProjectionScale = 181;
constexpr int ProjectionShift = 8;

int AddWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int SubtractWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int MultiplyWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) * static_cast<unsigned int>(right));
}

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

const int NoSettlement = -1;

int ReadSettlementIndex(const XmlElement& element)
{
    int settlementIndex = NoSettlement;
    if (_stricmp(element.name, "settlement") != 0)
        return settlementIndex;

    for (unsigned int index = 0; index < element.attributeCount; ++index)
    {
        const XmlAttribute& attribute = element.attributes[index];
        if (_stricmp(attribute.name, "id") == 0)
        {
            settlementIndex = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
        }
    }
    return settlementIndex;
}

constexpr int kGoldResource = 0;
constexpr int kFoodResource = 1;
constexpr unsigned int kNotificationFlags = static_cast<unsigned int>(-1);
constexpr unsigned int kDirectVisibilityMask = 0xffff;
constexpr unsigned int kExcludedFromVisibilityQueries = 0x200000;
constexpr int kBuildingVisibilityPadding = 1024;
constexpr int kBuildingVisibilitySampleCount = 10;
}

void* CreateBuildingWithReservedNameBuffer()
{
    return new CVXBarrack;
}

void CVXBuilding::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case BuildingHealthThread:
        RestoreDefaultHealth(thread);
        return;
    case EnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case AnimationThread:
        ProcessAnimationThread(thread);
        return;
    case InvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    default:
        CVXScriptable::DispatchThread(thread);
        return;
    }
}

void* CVXBuilding::ResolveContainingObject()
{
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    return ResolveHandle(settlement->unitHolderId);
}

void __fastcall ReleaseVectorStorageAndRestoreBaseDispatch(void* object)
{
    PersistentPointVector* pointVector = static_cast<PersistentPointVector*>(object);
    pointVector->PersistentPointVector::~PersistentPointVector();
}

const char* CVXBuilding::GetClassName()
{
    return g_buildingClassName;
}

void* CVXBuilding::CastTo(const char* className)
{
    if (className == g_buildingClassName)
    {
        return this;
    }
    return CVXScriptObj::CastTo(className);
}

CVXBuilding::CVXBuilding(ScriptClassDefinition* definition)
    : CVXScriptObj(definition), settlementId(NoObjectId),
      landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0),
      uiTarget(NoObjectId)
{
    gt_lastfired = g_game->commandTime;
    buildingState = 0;
    UpdateDamageState();
    accessPointsInitialized = 0;

    dwFlags |= BuildingObjectFlag;
    if (spatialCell)
        spatialCell->objectFlags |= BuildingObjectFlag;

    LoadBuildingDamageConfiguration();
    damageState = -1;
    damageTaken = 0;

    if (IsDefinitionNamed(*GetSelectionClass(), kFakeTowerClassName))
        g_fakeTowerType = GetSelectionClass();

    waterSourceRegion = NoObjectId;
    landSourceRegion = NoObjectId;
}

void CVXBuilding::Initialize()
{
    CVXScriptObj::Initialize();
    ScheduleThread(BuildingHealthThread, 0);
}

void CVXBuilding::RestoreDefaultHealth(void* context)
{
    if (g_editorMode == 0)
    {
        const unsigned int difference = static_cast<unsigned int>(definition->health)
            - static_cast<unsigned int>(health);
        DistributeBuildingFireSmoke(this, static_cast<int>(difference));
    }
}

void CVXBuilding::SetUserName(stl::string userName)
{
    username = userName;
}

stl::string CVXBuilding::GetDisplayName()
{
    if (username.empty())
    {
        return definition->mapName;
    }

    stl::string translatedName;
    if (g_localAdventureLocalization)
    {
        translatedName = g_localAdventureLocalization->TranslateNoteText(username, "");
    }

    return translatedName.empty() ? username : translatedName;
}

void FindAdjacentTerrainPoint(SpacedPointList* destination, SpacedPointList* sources, int selectWater)
{
    if (!destination->points.empty() || static_cast<int>(sources->points.size()) <= 0)
    {
        return;
    }
    World* world = g_world;
    for (unsigned int sourceIndex = 0; static_cast<int>(sourceIndex) < static_cast<int>(sources->points.size()); ++sourceIndex)
    {
        const Point32 source = sources->points[sourceIndex];
        for (int direction = 0; direction < 8; ++direction)
        {
            const int x = static_cast<int>(static_cast<unsigned int>(source.x)
                + static_cast<unsigned int>(kAdjacentTerrainOffsets[direction].x) * TerrainPointSpacing);
            const int y = static_cast<int>(static_cast<unsigned int>(source.y)
                + static_cast<unsigned int>(kAdjacentTerrainOffsets[direction].y) * TerrainPointSpacing);
            if (x <= 0 || y <= 0 || x >= world->bounds.right || y >= world->bounds.bottom)
            {
                continue;
            }
            const PackedGrid64x8& terrain = world->terrainView->terrainGrid;
            const unsigned int gridX = (static_cast<unsigned int>(x) + TerrainSampleBias) / TerrainCellSize;
            const unsigned int gridY = (static_cast<unsigned int>(y) + TerrainSampleBias) / TerrainCellSize;
            const unsigned int packed = terrain.data[gridY * terrain.rowStrideWords + gridX / 4];
            const unsigned int type = (packed >> ((gridX % 4) * 8)) & 0xff;
            if (selectWater ? type == WaterTerrain : type != WaterTerrain)
            {
                destination->TryAddPoint(x, y);
                return;
            }
            world = g_world;
        }
    }
}

void CVXBuilding::InitializeAccessPoints()
{
    accessPointsInitialized = 1;
    EntityResource* resource = definition->GetEntityResource();
    if (!resource)
    {
        return;
    }

    SpacedPointList sourcePoints(0);
    for (int index = 0; index < EntityPointCapacity; ++index)
    {
        Point32 origin = position;
        const int height = g_world->SampleHeight(&origin);
        const EntityPoint& entry = resource->points[index];
        const Point32 projected
        {
            entry.position.x + origin.x,
            entry.position.y + ((origin.y * ProjectedYScale >> ProjectionFractionBits) - height)
        };
        if (!ContainsPoint(g_mapView->projectedMapBounds, projected))
        {
            continue;
        }

        Point32 point;
        UnprojectTerrainPoint(&point, projected.x, projected.y);
        if (!ContainsPoint(g_world->bounds, point))
        {
            continue;
        }

        sourcePoints.TryAddPoint(point.x, point.y);
        World* world = g_world;
        const bool water = IsWaterAccessPoint(*world, point);
        if (!IsAccessPointAvailable(*world, point))
        {
            continue;
        }

        if (entry.kind == SpawnPointKind)
        {
            SpacedPointList& destinations = water ? landApproachPoints : landSpawnPoints;
            destinations.TryAddPoint(point.x, point.y);
        }
        else if (entry.kind == ApproachPointKind)
        {
            SpacedPointList& destinations = water ? waterApproachPoints : waterSpawnPoints;
            destinations.TryAddPoint(point.x, point.y);
        }
    }

    if (definition->IsDerivedFromName("BaseShipyard"))
    {
        FindAdjacentTerrainPoint(&landApproachPoints, &sourcePoints, 1);
        FindAdjacentTerrainPoint(&landSpawnPoints, &sourcePoints, 0);
        FindAdjacentTerrainPoint(&waterApproachPoints, &sourcePoints, 1);
        FindAdjacentTerrainPoint(&waterSpawnPoints, &sourcePoints, 0);
    }
}

void CVXBuilding::UpdateVisibleObject()
{
    CVXScriptObj::UpdateVisibleObject();
    if (!visibleObject)
        return;

    if (damageState == kUnsearchedDamageLayer)
    {
        for (int layer = 0;
             layer < static_cast<int>(static_cast<unsigned int>(GetSelectionClass()->GetEntityResource()->layerCount) + 1u);
             ++layer)
        {
            if (visibleObject->layerSortNodes[layer].sortValue == kDamageLayerSortValue)
            {
                damageState = layer;
                break;
            }
        }
        if (damageState == kUnsearchedDamageLayer)
            damageState = kMissingDamageLayer;
    }
    if (static_cast<int>(damageState) >= 0)
        visibleObject->SetLayerEffectsBit(damageState, 0);
}

CVXBuilding::~CVXBuilding()
{
    if (settlementId != InvalidObjectHandle)
    {
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        if (settlement)
        {
            settlement->RemoveBuilding(Handle);
        }
    }

    while (!relatedObjectIds.empty())
    {
        delete relatedObjectIds.front();
    }
}

Point32* CVXBuilding::GetSpawnPoint(Point32* result, int selectWater, unsigned int x, unsigned int y)
{
    if (!accessPointsInitialized)
    {
        InitializeAccessPoints();
    }

    SpacedPointList& spawnPoints = selectWater ? landApproachPoints : landSpawnPoints;
    if (spawnPoints.points.size() == 0)
    {
        *result = position;
    }
    else
    {
        spawnPoints.GetNearestPoint(result, static_cast<int>(x), static_cast<int>(y));
    }
    return result;
}

Point32* CVXBuilding::GetApproachPoint(Point32* result, int selectWater, unsigned int x, unsigned int y)
{
    if (!accessPointsInitialized)
    {
        InitializeAccessPoints();
    }

    SpacedPointList& approachPoints = selectWater ? waterApproachPoints : waterSpawnPoints;
    if (approachPoints.points.size() == 0)
    {
        *result = position;
    }
    else
    {
        const Point32 origin{static_cast<int>(x), static_cast<int>(y)};
        approachPoints.SelectDistanceWeightedPoint(result, &origin);
    }
    return result;
}

void CVXBuilding::SetFireSmokeAtPoint(int x, int y, int value)
{
    for (unsigned int index = 0; index < relatedObjectIds.size(); ++index)
    {
        CVXFireSmokePoint* effect = relatedObjectIds[index];
        if (effect->firePoint.x == x && effect->firePoint.y == y)
        {
            effect->AdjustFireAmount(value);
            return;
        }
    }

    auto fireEntry = g_objectClassRegistry->classes.find("Fire");
    ScriptClassDefinition* fireClass = fireEntry == g_objectClassRegistry->classes.end()
        ? nullptr : fireEntry->second;

    auto smokeEntry = g_objectClassRegistry->classes.find("FireSmoke");
    ScriptClassDefinition* smokeClass = smokeEntry == g_objectClassRegistry->classes.end()
        ? nullptr : smokeEntry->second;

    CVXFireSmokePoint* effect = new CVXFireSmokePoint(x, y, fireClass, smokeClass, this);
    effect->Initialize();
    effect->AdjustFireAmount(value);
    relatedObjectIds.push_back(effect);
}

void LoadBuildingDamageConfiguration()
{
    int value;
    if (g_buildingStateThresholds[0] == -1)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingStateThreshold0", &value);
        g_buildingStateThresholds[0] = value;
        if (value < 0 || value > 100)
        {
            ReportBuildingConfigurationError("Error reading required value : BuildingStateThreshold0");
        }
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingStateThreshold1", &value);
        g_buildingStateMiddleThreshold = value;
        if (value < 0 || value > 100)
        {
            ReportBuildingConfigurationError("Error reading required value : BuildingStateThreshold0");
        }
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingStateThreshold2", &value);
        g_buildingStateUpperThreshold = value;
        if (g_buildingStateThresholds[0] < 2 || value > 100)
        {
            ReportBuildingConfigurationError("Error reading required value : BuildingStateThreshold0");
        }
    }
    if (g_buildingStateHysteresis == -1)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingStateHysteresis", &value);
        g_buildingStateHysteresis = value;
        if (value < 0 || value > 100)
        {
            ReportBuildingConfigurationError("Error reading required value : BuildingStateHysteresis");
        }
    }
    if (g_bestTargetBuildingTriggerPercent == -1)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "BestTargetBuildingTriggerPercent", &value);
        g_bestTargetBuildingTriggerPercent = value;
        if ((value < 0 || value > 100) && EnsureBuildingLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureBuildingLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(EnsureBuildingLogger(),
                "Incorrect param in ConstIni : BestTargetBuildingTriggerPercent");
        }
    }
}

CVXMapObj* CVXBuilding::Clone(CVXMapObj** result)
{
    *result = new CVXBuilding(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

CVXMapObj* CVXBuilding::CopyTo(CVXMapObj* target)
{
    CVXScriptObj::CopyTo(target);
    CVXBuilding* building = ToBuilding(target);

    if (definition->requiresGroupedDeletion)
    {
        CVXSettlement* created = g_world->GetOrCreateSettlementFromString(
            g_world->settlements.size(), GetPlayerMask(), GetSelectionClass(),
            UseDefinitionDefault, UseDefinitionDefault, UseDefinitionDefault, UseDefinitionDefault,
            UseDefinitionDefault, UseDefinitionDefault, UseDefinitionDefault, UseDefinitionDefault,
            stl::string(kEmptyTextLiteral, kEmptyTextLiteral + strlen(kEmptyTextLiteral)));
        CVXBuilding* copiedBuilding = ToBuilding(target);
        CVXSettlement* settlement = g_world->settlements[created->settlementNumber];
        if (settlement)
            settlement->AddBuilding(copiedBuilding->Handle);
    }
    else
    {
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        settlement->AddBuilding(building->Handle);
    }

    building->buildingState = buildingState;
    return target;
}

void CVXBuilding::UpdateDamageState()
{
    const int healthPercent = MultiplyWrapped(health, FullHealthPercent) / maxhealth;
    const unsigned int previousState = buildingState;
    unsigned int nextState;
    if (healthPercent < g_buildingStateThresholds[2])
        nextState = BrokenBuildingState;
    else if (healthPercent < g_buildingStateThresholds[1])
        nextState = SecondDamageThresholdState;
    else
        nextState = healthPercent < g_buildingStateThresholds[0];

    if (nextState == previousState + 1)
    {
        if (healthPercent > SubtractWrapped(g_buildingStateThresholds[previousState],
                                            g_buildingStateHysteresis))
            return;
    }
    else if (nextState == previousState - 1)
    {
        if (healthPercent < AddWrapped(g_buildingStateThresholds[nextState], g_buildingStateHysteresis))
            return;
    }
    if (nextState == previousState)
        return;

    EntityResource* animationDefinition = GetDefinitionData();
    buildingState = nextState;
    const int lastAnimationState = SubtractWrapped(animationDefinition->stateCount, 1);
    const int animationState = stl::min(lastAnimationState, static_cast<int>(nextState));
    SetAnimationState(animationState, true);

    unsigned short buildingId = Handle;
    ObjectSelection* selection = g_userInput->GetSelection();
    if (selection->IsObjectSelected(&buildingId))
        g_userInput->RebuildAvailableActions();

    if (nextState == BrokenBuildingState)
    {
        if (previousState != BrokenBuildingState && g_editorMode == 0)
            OnBroken();
    }
    else if (previousState == BrokenBuildingState && g_editorMode == 0)
    {
        RefreshAppearance();
    }
}

void CVXBuilding::OnBroken()
{
    CVXCmd* brokenCommand = DispatchCommandBySignatureType(this, "broken", NoCommandTarget);
    GiveCommand(brokenCommand, true);
    if (buildingState != BrokenBuildingState || !g_mapView)
    {
        return;
    }

    Point32 effectOffsets[MaximumBrokenEffectPoints];
    EntityResource* resource = GetSelectionClass()->GetEntityResource();
    const int pointCount = resource->GetPointsByKind(BrokenEffectPointKind, effectOffsets,
                                                    MaximumBrokenEffectPoints);
    for (int pointIndex = 0; pointIndex < pointCount; ++pointIndex)
    {
        Point32 buildingPosition = position;
        const int terrainHeight = g_world->SampleHeight(&buildingPosition);
        const int screenX = AddWrapped(effectOffsets[pointIndex].x, buildingPosition.x);
        const int projectedY = MultiplyWrapped(buildingPosition.y, ProjectionScale) >> ProjectionShift;
        const int screenY = SubtractWrapped(AddWrapped(effectOffsets[pointIndex].y, projectedY), terrainHeight);
        const Rect32& viewBounds = g_mapView->projectedMapBounds;
        if (screenX < viewBounds.left || screenX > viewBounds.right ||
            screenY < viewBounds.top || screenY > viewBounds.bottom)
        {
            continue;
        }

        Point32 effectPosition;
        UnprojectTerrainPoint(&effectPosition, screenX, screenY);
        SetFireSmokeAtPoint(effectPosition.x, effectPosition.y, BrokenEffectFireAmount);
    }
}

int CVXBuilding::ApplyDamage(int amount)
{
    if (definition == g_fakeTowerType)
        return 0;

    int buildingDamage = amount;
    if (definition->requiresGroupedDeletion)
    {
        const int garrisonDamage = SubtractWrapped(amount, MultiplyWrapped(health, amount) / maxhealth);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        settlement->DamageRandomGarrisonUnit(garrisonDamage);
        buildingDamage = stl::max(SubtractWrapped(amount, garrisonDamage), MinimumBuildingDamage);
    }

    const int previousHealth = health;
    CVXScriptObj::ApplyDamage(buildingDamage);
    damageTaken = AddWrapped(damageTaken, buildingDamage);

    const int populationContribution = definition->settlementPopulationContribution;
    if (populationContribution)
    {
        const int previousPopulation = MultiplyWrapped(populationContribution, previousHealth) / maxhealth;
        const int currentPopulation = MultiplyWrapped(populationContribution, health) / maxhealth;
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        const int populationAdjustment = MultiplyWrapped(SubtractWrapped(currentPopulation, previousPopulation), PopulationAdjustmentScale);
        int nextPopulation = 0;
        if (AddWrapped(settlement->population, populationAdjustment) >= 0)
        {
            nextPopulation = AddWrapped(static_cast<CVXSettlement*>(ResolveHandle(settlementId))->population,
                                        populationAdjustment);
        }
        CVXSettlement* deathCounterOwner = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        const int population = static_cast<CVXSettlement*>(ResolveHandle(settlementId))->population;
        deathCounterOwner->populationDied =
            AddWrapped(deathCounterOwner->populationDied, SubtractWrapped(population, nextPopulation));
        static_cast<CVXSettlement*>(ResolveHandle(settlementId))->population = nextPopulation;
    }

    UpdateDamageState();
    return 0;
}

int CVXBuilding::Repair(int amount)
{
    if (buildingState == BrokenBuildingState && definition->damageStateRepairDisabled == 0)
        return 0;

    ResolveHandle(settlementId);
    const int missingHealth = SubtractWrapped(maxhealth, health);
    amount = stl::min(amount, missingHealth);
    SetHealth(AddWrapped(health, amount));
    UpdateDamageState();
    return amount;
}

void CVXBuilding::RegisterWithSettlement(unsigned int settlementIndex)
{
    CVXSettlement* settlement = g_world->settlements[settlementIndex];
    if (settlement)
        settlement->AddBuilding(Handle);
}

int CVXBuilding::CanExecuteCommand(int command)
{
    CommandDefinition* commandDefinition = g_commandCatalog->GetCommandByIndex(command);
    if (!commandDefinition)
        return false;

    const int brokenBuildingState = 3;
    const bool isRepair = commandDefinition->CompareNameToRepair() != 0;
    if (buildingState != brokenBuildingState)
        return !isRepair && CVXScriptObj::CanExecuteCommand(command) != 0;

    if (!isRepair || definition->damageStateRepairDisabled)
        return false;
    if (method == "repair")
        return false;
    return CVXScriptObj::CanExecuteCommand(command) != 0;
}

const char* CVXBuilding::WriteXmlAttributes(void* output)
{
    if (!username.empty())
    {
        CFile* file = static_cast<CFile*>(output);
        char buffer[XmlAttributeBufferSize];

        sprintf(buffer, "\r\n");
        const char* error = file->Write(buffer, strlen(buffer), nullptr);
        if (error)
            return error;

        buffer[0] = '\t';
        error = file->Write(buffer, 1, nullptr);
        if (error)
            return error;

        sprintf(buffer, "%s", username.c_str());
        sprintf(buffer, "%s=\"%s\"", "display_name", EscapeXmlText(buffer).c_str());
        error = file->Write(buffer, strlen(buffer), nullptr);
        if (error)
            return error;
    }
    return CVXScriptObj::WriteXmlAttributes(output);
}

void CVXBuilding::ReadXmlAttributes(void* attributes)
{
    CVXScriptObj::ReadXmlAttributes(attributes);
    buildingState = 0;
    UpdateDamageState();

    const XmlElement* element = static_cast<XmlElement*>(attributes);
    const int settlementIndex = ReadSettlementIndex(*element->previous);

    username.clear();
    for (unsigned int index = 0; index < element->attributeCount; ++index)
    {
        const XmlAttribute& attribute = element->attributes[index];
        if (_stricmp(attribute.name, "display_name") == 0)
            username = UnescapeXmlText(attribute.value).c_str();
    }

    if (settlementIndex == NoSettlement)
        return;
    CVXSettlement* settlement = g_world->settlements[settlementIndex];
    if (settlement)
        settlement->AddBuilding(Handle);
}

void CVXBuilding::Persist(CVXPersistStream* stream)
{
    PersistTagScope buildingScope(stream, "building");
    CVXScriptObj::Persist(stream);
    stream->SerializeUShort(&settlementId, "settlement_handle");
    stream->SerializeInt(&gt_lastfired, "gt_lastfired");
    stream->SerializeLong(&buildingState, "damagestate");
    stream->SerializeUnsignedInt(&damageState, "padlayer");
    stream->SerializeUShort(&landSourceRegion, "lsa-ground");
    stream->SerializeUShort(&waterSourceRegion, "lsa-water");
    stream->SerializeLong(&damageTaken, "damagetaken");
    stream->SerializeString(&username, "username");

    {
        PersistTagScope fireSmokeScope(stream, "firesmokes");
        int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (stream->loading == 0)
            {
                count = static_cast<int>(relatedObjectIds.size());
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                relatedObjectIds.clear();
            }
        }

        CVXFireSmokePoint* fireSmoke;
        for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (stream->loading == 0)
            {
                stream->SerializeObject(relatedObjectIds[index], "firesmoke", 0);
            }
            else
            {
                fireSmoke = static_cast<CVXFireSmokePoint*>(
                    stream->SerializeObject(fireSmoke, "firesmoke", 0));
                relatedObjectIds.push_back(fireSmoke);
            }
        }
    }

    if (stream->loading == 1)
    {
        LoadBuildingDamageConfiguration();
        accessPointsInitialized = 0;
    }
}

int CVXBuilding::TryPayItemCost(void* item)
{
    CVXCmd* command = static_cast<CVXCmd*>(item);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    CVXSettlement* population = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    const char* failure = "gold lack";

    if (warehouse && command && warehouse->cur_gold >= command->command->goldCost)
    {
        if (warehouse->cur_food < command->command->foodCost)
        {
            failure = "food lack";
        }
        else if (command->command->populationCost != 0 &&
                 population->population < static_cast<int>(
                     static_cast<unsigned int>(command->command->populationCost) +
                     static_cast<unsigned int>(g_minimumActivePopulation)))
        {
            failure = "pop lack";
        }
        else
        {
            warehouse->TakeResource(command->command->goldCost, kGoldResource);
            warehouse->TakeResource(command->command->foodCost, kFoodResource);
            PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
            statistics->goldUsed += command->command->goldCost;
            statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
            statistics->foodUsed += command->command->foodCost;
            if (population)
            {
                population->population -= command->command->populationCost;
            }
            if (!command->command->objectClassName.empty())
            {
                CVXSCRegistry* registry = g_objectClassRegistry;
                const auto found = registry->classes.find(stl::string(command->command->objectClassName.c_str()));
                if (found != registry->classes.end() && found->second)
                {
                    ScriptClassDefinition* objectClass = found->second;
                    int goldCost = command->command->goldCost;
                    statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
                    statistics->AddClassGoldSpent(objectClass, goldCost);
                }
            }
            return 1;
        }
    }

    int currentPlayerIndex = stl::distance(g_game->players, g_game->currentPlayer);
    if (player->playerIndex == currentPlayerIndex)
    {
        ShowNotification(stl::string(failure), stl::string(""), position.x, position.y, kNotificationFlags);
    }
    return 0;
}

void CVXBuilding::RefundItemCost(void* item)
{
    CVXCmd* command = static_cast<CVXCmd*>(item);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    if (!warehouse)
    {
        return;
    }
    settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    if (!settlement)
    {
        return;
    }

    warehouse->AddResource(command->command->goldCost, kGoldResource);
    warehouse->AddResource(command->command->foodCost, kFoodResource);
    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
    if (static_cast<unsigned int>(statistics->goldUsed) >= static_cast<unsigned int>(command->command->goldCost))
    {
        statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
        statistics->goldUsed -= command->command->goldCost;
    }
    statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
    if (static_cast<unsigned int>(statistics->foodUsed) >= static_cast<unsigned int>(command->command->foodCost))
    {
        statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
        statistics->foodUsed -= command->command->foodCost;
    }
    settlement->population += command->command->populationCost;
    if (!command->command->objectClassName.empty())
    {
        CVXSCRegistry* registry = g_objectClassRegistry;
        const auto found = registry->classes.find(stl::string(command->command->objectClassName.c_str()));
        if (found != registry->classes.end() && found->second)
        {
            ScriptClassDefinition* objectClass = found->second;
            int goldCost = command->command->goldCost;
            statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
            statistics->SubtractItemCost(objectClass, goldCost);
        }
    }
}

void CVXBuilding::SetPlayer(int playerIndex)
{
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    if (settlement)
    {
        settlement->SetPlayer(playerIndex);
        return;
    }
    CVXScriptObj::SetPlayer(playerIndex);
}

bool CVXBuilding::IsVisibleTo(PlayerState* viewer)
{
    if ((dwFlags & viewer->visibilityMask & kDirectVisibilityMask) != 0)
    {
        return true;
    }
    if ((dwFlags & kExcludedFromVisibilityQueries) != 0)
    {
        return false;
    }
    if (position.x == g_invalidPosition.x && position.y == kInvalidPositionY)
    {
        return false;
    }

    if (g_game->fog->visibilityFogEnabled != 0)
    {
        BuildingVisibilitySearchContext context;
        context.objectMask = static_cast<unsigned int>(-1);
        context.building = this;
        Point32 buildingPosition;
        context.position = *GetPosition(&buildingPosition);
        context.objectMask = viewer->explorationMask;
        context.found = false;
        Circle circle;
        Circle* searchCircle = circle.Initialize(
            &context.position, context.building->definition->stepLength + kBuildingVisibilityPadding);
        g_world->FindVisibilityQueryMatchInCircle(searchCircle, &context);
        return context.found;
    }

    int radius = definition->stepLength;
    const int centerX = position.x;
    const int centerY = position.y;
    Point32 center = {centerX, centerY};
    if (g_world->explorationMap->IsPointExplored(&center, viewer->playerIndex))
    {
        return true;
    }

    double distance = radius;
    World* world = g_world;
    for (int sampleIndex = 0; sampleIndex < kBuildingVisibilitySampleCount; ++sampleIndex)
    {
        double angle = sampleIndex * kBuildingRadialSampleAngleStep;
        Point32 sample;
        sample.x = centerX + static_cast<int>(sin(angle) * distance);
        sample.y = centerY + static_cast<int>(cos(angle) * distance);
        if (sample.x >= world->bounds.left && sample.x <= world->bounds.right &&
            sample.y >= world->bounds.top && sample.y <= world->bounds.bottom)
        {
            if (world->explorationMap->IsPointExplored(&sample, viewer->playerIndex))
            {
                return true;
            }
            world = g_world;
        }
    }
    return false;
}

void CVXBuilding::OnAttacked(CHandleObject* attacker)
{
    if (player->playerIndex == g_game->currentPlayer->playerIndex)
    {
        ShowNotification(stl::string("building attacked"), stl::string(""),
                         position.x, position.y, kNotificationFlags);
    }
}

void DistributeBuildingFireSmoke(CVXBuilding* building, int amount)
{
    if (amount == 0)
    {
        return;
    }
    Point32 points[MaximumSmokePoints];
    EntityResource* resource = building->definition->GetEntityResource();
    const int count = resource->GetPointsByKind(SmokePointKind, points, MaximumSmokePoints);
    ConvertEntityOffsetsToWorldPoints(points, count, building->position.x, building->position.y);
    if (count <= 0)
    {
        return;
    }
    const int amountPerPoint = stl::max(1, amount / count);
    for (int index = 0; index < count; ++index)
    {
        building->SetFireSmokeAtPoint(points[index].x, points[index].y, amountPerPoint);
    }
}

int BuildingSupportsResearch(const CVXBuilding* building, const CommandDefinition* research)
{
    if (!building || !building->definition)
        return 0;

    const auto& supportedCommands = building->definition->commonCommands;
    return stl::find(supportedCommands.begin(), supportedCommands.end(), research->index) != supportedCommands.end();
}
