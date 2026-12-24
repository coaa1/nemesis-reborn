#include "game/Settlement.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "engine/Environment.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/Building.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/GameSettings.h"
#include "game/GlobalAI.h"
#include "game/Item.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectClassCollector.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/ScriptUnits.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "game/Warehouse.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "ui/NotificationMarker.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/TerrainPassability.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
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

enum SettlementThreadId
{
    ProduceResourcesThread = 3,
    RepairBuildingsThread = 4,
    GrowPopulationThread = 5,
    ReducePopulationThread = 7,
    CreateMapIconThread = 8,
    AccumulateLoyaltyThread = 9,
    UpdateLoyaltyThread = 10,
    SettlementThreadCount = 8
};

enum SettlementKind
{
    SettlementOutpost,
    SettlementTownhall,
    SettlementVillage,
    SettlementAlternateOutpost
};

const int SettlementPlayerCount = 16;
const unsigned short InvalidSettlementObjectId = 0xffff;
const int SettlementIconColumns = 1;
const int SettlementIconRows = 2;
const int SettlementIconFormat = 2;
const int UseSettlementDefinition = -1;

int IsSettlementDerivedFrom(
    CVXSettlement* settlement, ScriptClassDefinition*& cachedClass, const char* className)
{
    if (!settlement)
    {
        return 0;
    }

    if (!cachedClass)
    {
        const auto found = g_objectClassRegistry->classes.find(stl::string(className));
        cachedClass = found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
        if (!cachedClass)
        {
            return 0;
        }
    }

    CVXBuilding* centralBuilding = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
    return centralBuilding->GetSelectionClass()->IsDerivedFrom(cachedClass);
}

constexpr unsigned int kPointKindIndexMask = 31;
constexpr int kPlayerSlotCount = 16;
constexpr unsigned int kMutableSettlementPlayerValue = 5;

CVXBuilding* CastSettlementBuilding(CObject* object)
{
    return object ? static_cast<CVXBuilding*>(object->CastTo(g_buildingClassName)) : nullptr;
}

ScriptClassDefinition* FindSettlementClass(const char* className)
{
    const auto found = g_objectClassRegistry->classes.find(stl::string(className, className + strlen(className)));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

enum
{
    InvalidSettlementHandle = 0xffff,
    SettlementCellSize = 256,
    SettlementGridWidth = 128,
    LoyaltyRadiusPercent = 160,
    LoyaltyBaseline = 3,
    LoyaltyMaximumTenths = 1000,
    LoyaltyTenthsPerPoint = 10,
    PercentDenominator = 100
};

const unsigned int InitialSettlementThreadIds[] = {3, 4, 5, 7, 8, 9, 10};
constexpr int SpatialCellSize = 256;
constexpr int SpatialGridWidth = 128;
constexpr int CircleIntersects = 1;
constexpr int CircleContains = 2;
constexpr int LoyaltyRegionRadiusPercent = 160;
constexpr unsigned int BaseLoyaltyGain = 3;
constexpr int FirstProductionExemptPlayer = 14;
constexpr int SecondProductionExemptPlayer = 15;
constexpr int PlayerSlotCount = 16;
constexpr int GoldResource = 0;
constexpr int FoodResource = 1;
constexpr unsigned int MapIconThread = 8;
constexpr unsigned int PersistOwnedObject = 1;

ScriptClassDefinition* FindMilitaryClass(CVXSCRegistry& registry)
{
    const auto military = registry.classes.find("Military");
    return military == registry.classes.end() ? nullptr : military->second;
}

int SettlementProduction(int population, int rate, unsigned int playerIndex)
{
    if (playerIndex == FirstProductionExemptPlayer || playerIndex == SecondProductionExemptPlayer)
    {
        return 0;
    }
    return static_cast<int>(static_cast<unsigned int>(population) * static_cast<unsigned int>(rate)) / 100;
}

void CountNearbyMilitary(World& world, Circle& region, SettlementMilitaryCountVisitor& visitor)
{
    Rect32 bounds;
    region.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    const int firstColumn = bounds.left / SpatialCellSize;
    const int lastColumn = bounds.right / SpatialCellSize;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int top = row * SpatialCellSize;
        Rect32 tile(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                    top + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialGridWidth + column];
            if (cell.objectFlags & visitor.objectMask)
            {
                const int relation = region.ClassifyRectangle(&tile);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            region.ClassifyPoint(&object->position) != CircleContains)
                        {
                            continue;
                        }
                        if ((object->dwFlags & visitor.objectMask) && !visitor.Visit(object))
                        {
                            return;
                        }
                    }
                }
            }
            tile.Offset(SpatialCellSize, 0);
        }
    }
}

ScriptClassDefinition* GetObjectClass(const CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

const unsigned int CaptureQueryCooldown = 500;
const unsigned int UnsignedSpatialCellSize = 256;
const unsigned int SpatialRowCells = 128;
const unsigned int DefenderObjectFlag = 0x00400000;
const unsigned int ExcludedMilitaryCountFlag = 0x08000000;
const unsigned int CaptureHealthExemptPlayer = 14;
const int MaximumNonmilitaryAttackContribution = 10;
const int AttackIntervalScale = 1000;

void FindSettlementDefenders(World* world, SettlementDefenderSearch& search)
{
    Rect32 bounds;
    search.searchCircle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);

    const unsigned int firstColumn = bounds.left / static_cast<int>(UnsignedSpatialCellSize);
    const unsigned int lastRow = bounds.bottom / static_cast<int>(UnsignedSpatialCellSize);
    const unsigned int columnCount = bounds.right / static_cast<int>(UnsignedSpatialCellSize) - firstColumn + 1;
    for (unsigned int row = bounds.top / static_cast<int>(UnsignedSpatialCellSize); row <= lastRow; ++row)
    {
        Rect32 tile(firstColumn * UnsignedSpatialCellSize, row * UnsignedSpatialCellSize,
                    (firstColumn + 1) * UnsignedSpatialCellSize, (row + 1) * UnsignedSpatialCellSize);
        for (unsigned int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowCells + firstColumn + column];
            if (cell.objectFlags & search.objectMask)
            {
                const int relation = search.searchCircle.ClassifyRectangle(&tile);
                if (relation == 1 || relation == 2)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == 1 && search.searchCircle.ClassifyPoint(&object->position) != 2)
                            continue;
                        if ((object->dwFlags & search.objectMask) && !search.Visit(object))
                            return;
                    }
                }
            }
            tile.Offset(UnsignedSpatialCellSize, 0);
        }
    }
}

enum
{
    FirstPopulationExemptPlayer = 14,
    SecondPopulationExemptPlayer = 15,
    PercentageScale = 100
};

bool IsPopulationExempt(int playerIndex)
{
    return playerIndex == FirstPopulationExemptPlayer || playerIndex == SecondPopulationExemptPlayer;
}

int RepairSettlementBuilding(unsigned short buildingId, int availableRepair)
{
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(buildingId));
    return building ? building->Repair(availableRepair) : 0;
}

const unsigned int AllObjectTypes = ~0u;
const unsigned int kControlWithoutSettlements = 4;
const int kFullLoyaltyTenths = 1000;

// Kept out of line: inlined, its member accesses would let the compiler drop the null check of the caller's delete.
__declspec(noinline) static void TakeOffMap(CVXMapObj* building)
{
    const Point32 oldPosition = building->position;
    Point32 offMap(-1, -1);
    building->SetPosition(&offMap, 1, 1);
    RebuildTerrainBlockingForObject(building->GetSelectionClass()->GetEntityResource(), oldPosition.x, oldPosition.y);
}

void DestroySettlementBuildings(CVXSettlement* settlement)
{
    stl::deque<unsigned short>& buildingIds = settlement->buildings.objectIds;
    while (buildingIds.size() != 0)
    {
        const unsigned short& buildingId = buildingIds.front();
        settlement->RemoveBuilding(buildingId);
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(buildingId));
        TakeOffMap(building);
        delete building;
    }
}

enum
{
    ConfiguredSettlementPlayerCount = 8,
    SpatialGridColumns = 128,
    RectanglePartialOverlap = 1,
    RectangleFullOverlap = 2
};

const unsigned int AllSettlementObjectFlags = ~0u;

struct SettlementRaceOrigin
{
    Point32 position;
    unsigned int race;
};

void CollectMutableSettlements(MutableSettlementCollector& collector)
{
    RectangleArea area(g_world->bounds);
    World* world = g_world;
    Rect32 bounds;
    area.CopyViewBounds(&bounds);
    bounds.Intersect(&world->bounds);
    const unsigned int mask = collector.objectMask;
    const int firstColumn = bounds.left / SpatialCellSize;
    const int lastColumn = bounds.right / SpatialCellSize;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    unsigned int row = bounds.top / SpatialCellSize;
    for (; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
                          (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialGridColumns + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == RectanglePartialOverlap || overlap == RectangleFullOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == RectanglePartialOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !collector.VisitObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

ScriptClassDefinition* FindMutableSettlementClass(CVXSCRegistry* registry, const char* name)
{
    stl::string className(name);
    auto found = registry->classes.find(className);
    return found == registry->classes.end() ? nullptr : found->second;
}

const int kUnlimitedAffordCount = 0x7fffffff;
const int kPlayerCount = 16;
const int kPercentScale = 100;

ScriptClassDefinition* FindSettlementClass(CVXSCRegistry* registry, const char* className)
{
    if (registry->classes.empty())
    {
        return nullptr;
    }
    const stl::string name(className);
    const auto found = stl::find_if(registry->classes.begin(), registry->classes.end(),
        [&name](const stl::pair<const stl::string, ScriptClassDefinition*>& entry)
        {
            return entry.first.size() == name.size() &&
                stl::equal(entry.first.begin(), entry.first.end(), name.begin());
        });
    return found == registry->classes.end() ? nullptr : found->second;
}
}

void* CreateSettlement()
{
    return new CVXSettlement;
}

unsigned int CVXSettlement::GetThreadCount()
{
    return SettlementThreadCount;
}

void CVXSettlement::DispatchThread(void* context)
{
    auto* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case ProduceResourcesThread: ProduceResources(thread); return;
    case RepairBuildingsThread: RepairBuildings(thread); return;
    case GrowPopulationThread: GrowPopulation(thread); return;
    case ReducePopulationThread: ReduceExcessPopulation(thread); return;
    case CreateMapIconThread: CreateMapIcon(thread); return;
    case AccumulateLoyaltyThread: AccumulateLoyalty(thread); return;
    case UpdateLoyaltyThread: UpdateLoyalty(thread); return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

const char* CVXSettlement::GetClassName()
{
    return kSettlementRuntimeClassName;
}

void* CVXSettlement::CastTo(const char* className)
{
    if (className == kSettlementRuntimeClassName)
    {
        return this;
    }
    return CHandleObject::CastTo(className);
}

CVXSettlement::CVXSettlement(
    unsigned int unused, int number, int playerIndex, unsigned int kind,
    int populationLimit, unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood,
    unsigned int unusedOption, int initialPopulation, unsigned int currentGold, unsigned int currentFood,
    const char* iconName)
    : CVXThreadable(g_game->threadManagers[0], 1, 1),
      warehouseId(InvalidSettlementObjectId),
      unitHolderId(InvalidSettlementObjectId),
      buildings(1),
      centralBuildingId(InvalidSettlementObjectId)
{
    LoadSettlementConfiguration();
    loyaltyTenths = 0;

    switch (kind)
    {
    case SettlementOutpost:
    case SettlementAlternateOutpost:
        canBeCaptured = 1;
        canbeattacked = 1;
        goldProduction = 0;
        foodProduction = 0;
        firstBuildingClass = g_settlementOutpostClassName;
        break;
    case SettlementTownhall:
        canBeCaptured = 1;
        canbeattacked = 1;
        goldProduction = g_baseGoldProduction;
        foodProduction = 0;
        firstBuildingClass = g_settlementTownhallClassName;
        break;
    case SettlementVillage:
        canBeCaptured = 1;
        canbeattacked = 1;
        goldProduction = 0;
        foodProduction = g_baseFoodProduction;
        firstBuildingClass = g_settlementVillageClassName;
        break;
    }

    loanDebt = 0;
    firsttorepair = 0;
    settlementNumber = number;
    maxPopulation = populationLimit;
    population = initialPopulation;
    populationDied = 0;
    lastAttackTime = 0;

    CVXHolder* holder = new CVXHolder(Handle, maxGarrisonUnits);
    holder->LoadGameplayParameters();
    unitHolderId = holder->Handle;

    CVXWarehouse* warehouse = new CVXWarehouse(Handle, maxGold, maxFood, currentGold, currentFood);
    warehouse->UpdateInventory();
    warehouseId = warehouse->Handle;

    player = playerIndex < SettlementPlayerCount
        ? static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerIndex])) : nullptr;
    iconImage = nullptr;
    if (*iconName)
    {
        iconname.assign(iconName, iconName + strlen(iconName));
        if (LoadImage(iconName, SettlementIconColumns, SettlementIconRows, SettlementIconFormat, &iconImage))
        {
            delete iconImage;
            iconImage = nullptr;
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            if (g_logger->reportInvalidThread)
            {
                if (!g_logger)
                {
                    g_logger = new Logger;
                }
                LogFormatted(g_logger, "\r\n ");
                Logger* logger = g_logger;
                if (!logger)
                {
                    logger = new Logger;
                    g_logger = logger;
                }
                LogFormattedWithContinuationPrefix(logger, "Can't load Settlement Icon");
            }
        }
    }

    lastcapturequery = 0;
    lastexited = 0;
    exitinterval = 0;
    mapIcon = nullptr;
    deletebuildings = 1;
}

CVXSettlement::CVXSettlement(
    unsigned int buildingClass, int playerIndex, ScriptClassDefinition* definition,
    int populationLimit, int maxGarrisonUnits, int maxGold, int maxFood, unsigned int unusedOption,
    int initialPopulation, int currentFood, int currentGold, stl::string iconName)
    : CVXThreadable(g_game->threadManagers[0], 1, 1),
      warehouseId(InvalidSettlementObjectId),
      unitHolderId(InvalidSettlementObjectId),
      buildings(1),
      centralBuildingId(InvalidSettlementObjectId)
{
    LoadSettlementConfiguration();

    loyaltyTenths = 0;
    loyalty = 0;
    firsttorepair = 0;
    loanDebt = 0;
    settlementNumber = buildingClass;
    firstBuildingClass = definition->className.c_str();
    canBeCaptured = definition->settlementCanBeCaptured;
    canbeattacked = definition->settlementCanBeAttacked;
    goldProduction = definition->producesSettlementGold ? g_baseGoldProduction : 0;
    foodProduction = definition->producesSettlementFood ? g_baseFoodProduction : 0;
    maxPopulation = populationLimit == UseSettlementDefinition
        ? definition->settlementMaxPopulation : populationLimit;
    population = initialPopulation == UseSettlementDefinition
        ? definition->settlementInitialPopulation : initialPopulation;
    populationDied = 0;
    lastAttackTime = 0;

    CVXHolder* holder = new CVXHolder(Handle, maxGarrisonUnits == UseSettlementDefinition
        ? definition->settlementMaxGarrisonUnits : maxGarrisonUnits);
    holder->LoadGameplayParameters();
    unitHolderId = holder->Handle;

    if (currentFood == UseSettlementDefinition)
    {
        currentFood = definition->settlementInitialFood;
    }
    if (currentGold == UseSettlementDefinition)
    {
        currentGold = definition->settlementInitialGold;
    }
    if (maxFood == UseSettlementDefinition)
    {
        maxFood = definition->settlementMaxFood;
    }
    if (maxGold == UseSettlementDefinition)
    {
        maxGold = definition->settlementMaxGold;
    }
    const unsigned int warehouseSettlement =
        (buildingClass & ~static_cast<unsigned int>(InvalidSettlementObjectId)) | Handle;
    CVXWarehouse* warehouse = new CVXWarehouse(warehouseSettlement, maxGold, maxFood, currentGold, currentFood);
    warehouse->UpdateInventory();
    warehouseId = warehouse->Handle;

    player = playerIndex < SettlementPlayerCount
        ? static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerIndex])) : nullptr;
    iconImage = nullptr;
    lastexited = 0;
    exitinterval = definition->garrisonExitInterval;
    lastcapturequery = 0;
    deletebuildings = 1;
    mapIcon = nullptr;
}

void LoadSettlementConfiguration()
{
    if (g_settlementConfigurationLoaded)
        return;

    int value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "PopulationDecreasePercent", &value);
    g_excessPopulationReductionPercent = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "PopulationDecreaseInterval", &value);
    g_excessPopulationReductionInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "PopulationGrowthRate", &value);
    g_populationGrowthAmount = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "PopulationGrowthInterval", &value);
    g_populationGrowthInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "MinPopulation", &value);
    g_minimumActivePopulation = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "RepairInterval", &value);
    g_settlementRepairInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ProductionGoldBase", &value);
    g_baseGoldProduction = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ProductionFoodBase", &value);
    g_baseFoodProduction = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ProductionInterval", &value);
    g_settlementProductionInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "BaseFireRate", &value);
    g_settlementBuildingAttackRatePercent = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "TimeProductionForLoan", &value);
    g_productionTimeForLoan = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoanInterestPercent", &value);
    g_loanInterestPercent = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoyaltyInterval", &value);
    g_loyaltyAccumulationInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoyaltyCapInterval", &value);
    g_loyaltyUpdateInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoyaltyChangeCap", &value);
    g_loyaltyChangeRate = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoyaltyIncreasePerUnit", &value);
    g_loyaltyPerMilitaryUnit = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "DamageAmplify", &value);
    g_garrisonDamagePercent = value;
    g_settlementConfigurationLoaded = 1;
}

int CVXSettlement::WriteDebugInfo(void* output)
{
    int status = CHandleObject::WriteDebugInfo(output);
    if (status)
        return status;

    CFile* file = static_cast<CFile*>(output);
    char buffer[1024];
    int length = sprintf(buffer, "ID=%d\n", settlementNumber);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "class=%s\n", firstBuildingClass.c_str());
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "capture/attack/gold/food=%d %d %d %d\n",
                     canBeCaptured, canbeattacked, goldProduction, foodProduction);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "pop/maxpop=%d %d\n", population, maxPopulation);
    file->Write(buffer, length, nullptr);
    int food = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId))->cur_food;
    int gold = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId))->cur_gold;
    length = sprintf(buffer, "gold/food=%d %d\n", gold, food);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "first to repair=%d\n", firsttorepair);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "last tower fire time=%d\n", lastAttackTime);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "last unit exit time=%d\n", lastexited);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "last capture query time=%d\n", lastcapturequery);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "exit interval=%d\n", exitinterval);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "loan=%d\n", loanDebt);
    file->Write(buffer, length, nullptr);
    return 0;
}

void CVXSettlement::InitializeThreads()
{
    CVXThreadable::InitializeThreads();
    if (g_editorMode)
        return;

    for (unsigned int threadId : InitialSettlementThreadIds)
        ScheduleThread(threadId, 0);
}

CVXSettlement::~CVXSettlement()
{
    if (deletebuildings)
    {
        stl::deque<unsigned short> remainingBuildings(areaObjectIds);
        for (unsigned short buildingId : remainingBuildings)
            delete static_cast<CVXBuilding*>(ResolveHandle(buildingId));
    }
    delete static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    delete static_cast<CVXWarehouse*>(ResolveHandle(warehouseId));
    delete iconImage;
}

void CVXSettlement::RemoveBuilding(unsigned short buildingId)
{
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(buildingId));
    if (!building)
    {
        return;
    }

    auto& buildingIds = buildings.objectIds;
    const auto found = stl::find(buildingIds.begin(), buildingIds.end(), buildingId);
    if (found == buildingIds.end())
    {
        buildingIds.pop_back();
    }
    else
    {
        buildingIds.erase(found);
    }
    building->settlementId = InvalidSettlementObjectId;
    for (unsigned short remainingBuildingId : buildingIds)
    {
        ResolveHandle(remainingBuildingId);
    }
}

void CVXSettlement::AddBuilding(unsigned short buildingId)
{
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(buildingId));
    if (!building)
        return;

    if (building->settlementId != InvalidSettlementHandle)
    {
        CVXSettlement* previous = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        previous->RemoveBuilding(buildingId);
    }
    areaObjectIds.push_back(buildingId);
    if (building->definition->requiresGroupedDeletion)
        centralBuildingId = buildingId;
    building->settlementId = Handle;
}

CVXBuilding* CVXSettlement::FindBuildingByClass(const char* className)
{
    for (unsigned short buildingId : areaObjectIds)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(buildingId));
        if (building && building->CastTo(className))
            return building;
    }
    return nullptr;
}

Point32* CVXSettlement::GetPosition(Point32* output)
{
    CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(centralBuildingId));
    *output = building->position;
    return output;
}

void CVXSettlement::DamageRandomGarrisonUnit(int damage)
{
    const int scaledDamage = static_cast<int>(static_cast<unsigned int>(g_garrisonDamagePercent) *
                                              static_cast<unsigned int>(damage)) / PercentDenominator;
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    if (holder->units <= 0)
        return;

    const int index = g_game->randomGenerators[0].NextInt(0, holder->units - 1);
    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(holder->containedUnits.objectIds[index]));
    unit->ApplyDamage(scaledDamage);
}

void CVXSettlement::AccumulateLoyalty(ThreadRecord* thread)
{
    int militaryCount = 0;
    SettlementMilitaryCountVisitor visitor;
    visitor.objectMask = player->playerMask;
    visitor.count = &militaryCount;
    visitor.militaryClass = FindMilitaryClass(*g_objectClassRegistry);

    CVXScriptObj* centralBuilding = static_cast<CVXScriptObj*>(ResolveHandle(centralBuildingId));
    Circle region;
    region.center.x = centralBuilding->position.x;
    region.center.y = centralBuilding->position.y;
    region.radius = centralBuilding->sight * LoyaltyRegionRadiusPercent / 100;
    region.radiusSquared = region.radius * region.radius;
    CountNearbyMilitary(*g_world, region, visitor);

    if (!g_militaryClass)
    {
        const auto military = g_objectClassRegistry->classes.find("Military");
        g_militaryClass = military == g_objectClassRegistry->classes.end() ? nullptr : military->second;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    ScriptObjectList garrison(holder->containedUnits);
    for (unsigned short unitId : garrison.objectIds)
    {
        CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(unitId));
        if (unit && !unit->IsDead() && unit->GetSelectionClass()->IsDerivedFrom(g_militaryClass))
        {
            ++militaryCount;
        }
    }
    loyalty += g_loyaltyPerMilitaryUnit * militaryCount + BaseLoyaltyGain;
    RescheduleThread(thread, g_loyaltyAccumulationInterval);
}

int SettlementMilitaryCountVisitor::Visit(CVXMapObj* object)
{
    CObject* sharedObject = object;
    CVXScriptObj* script = sharedObject ?
        static_cast<CVXScriptObj*>(sharedObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (!IsNullOrDead(script) && GetObjectClass(object)->IsDerivedFrom(militaryClass) &&
        !(object->dwFlags & ExcludedMilitaryCountFlag))
        ++*count;
    return 1;
}

ThreadRecord* CVXSettlement::UpdateLoyalty(ThreadRecord* thread)
{
    const unsigned int rate = static_cast<unsigned int>(g_loyaltyChangeRate);
    int change = static_cast<int>(0u - rate * static_cast<unsigned int>(LoyaltyTenthsPerPoint));
    if (loyalty >= change)
    {
        change = static_cast<int>(rate * static_cast<unsigned int>(LoyaltyTenthsPerPoint));
        if (loyalty <= change)
            change = loyalty;
    }
    loyaltyTenths = static_cast<int>(static_cast<unsigned int>(loyaltyTenths) +
                                     static_cast<unsigned int>(change));
    if (loyaltyTenths < 0)
        loyaltyTenths = 0;
    else if (loyaltyTenths > LoyaltyMaximumTenths)
        loyaltyTenths = LoyaltyMaximumTenths;
    loyalty = 0;
    return RescheduleThread(thread, g_loyaltyUpdateInterval);
}

void CVXSettlement::CreateMapIcon(ThreadRecord* thread)
{
    CVXBuilding* central = static_cast<CVXBuilding*>(ResolveHandle(centralBuildingId));
    bool outline = central && central->definition->settlementIconColor == "black";
    if (!outline)
        outline = central->definition->settlementIconColor == "color";
    if (outline)
    {
        new CVXZoomMapOutlineIcon(this);
        mapIcon = nullptr;
        return;
    }
    if (iconImage)
    {
        central = static_cast<CVXBuilding*>(ResolveHandle(centralBuildingId));
        mapIcon = new SettlementMapIconControl(central->position.x, central->position.y, iconImage, this);
    }
}

ThreadRecord* CVXSettlement::GrowPopulation(ThreadRecord* thread)
{
    if (IsPopulationExempt(player->playerIndex) ||
        population >= maxPopulation || population < g_minimumActivePopulation)
    {
        return RescheduleThread(thread, g_populationGrowthInterval);
    }

    int increased = static_cast<int>(static_cast<unsigned int>(population) +
                                     static_cast<unsigned int>(g_populationGrowthAmount));
    population = stl::min(increased, maxPopulation);
    return RescheduleThread(thread, g_populationGrowthInterval);
}

ThreadRecord* CVXSettlement::ReduceExcessPopulation(ThreadRecord* thread)
{
    if (population > maxPopulation)
    {
        int reduction = static_cast<int>((static_cast<unsigned int>(population) -
                                         static_cast<unsigned int>(maxPopulation)) *
                                        static_cast<unsigned int>(g_excessPopulationReductionPercent)) / PercentageScale;
        reduction = stl::max(reduction, 1);
        population = static_cast<int>(static_cast<unsigned int>(population) -
                                      static_cast<unsigned int>(reduction));
    }
    return RescheduleThread(thread, g_excessPopulationReductionInterval);
}

bool CVXSettlement::HasLoan()
{
    return loanDebt != 0;
}

ThreadRecord* CVXSettlement::ProduceResources(ThreadRecord* thread)
{
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId));
    if (goldProduction && population >= g_minimumActivePopulation)
    {
        const int producedGold = SettlementProduction(population, goldProduction, player->playerIndex);
        int availableGold = 0;
        if (loanDebt < producedGold)
        {
            availableGold = static_cast<int>(static_cast<unsigned int>(producedGold) -
                                             static_cast<unsigned int>(loanDebt));
            loanDebt = 0;
            g_userInput->RebuildAvailableActions();
        }
        else
        {
            loanDebt = static_cast<int>(static_cast<unsigned int>(loanDebt) -
                                       static_cast<unsigned int>(producedGold));
        }
        warehouse->AddResource(availableGold, GoldResource);

        PlayerGameStatistics* statistics =
            g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
        const int contribution = SettlementProduction(population, goldProduction, player->playerIndex);
        statistics->townHallGold = static_cast<int>(static_cast<unsigned int>(statistics->townHallGold) +
                                                    static_cast<unsigned int>(contribution));
    }

    if (foodProduction && population >= g_minimumActivePopulation)
    {
        const int producedFood = SettlementProduction(population, foodProduction, player->playerIndex);
        warehouse->AddResource(producedFood, FoodResource);
    }
    return RescheduleThread(thread, g_settlementProductionInterval);
}

ThreadRecord* CVXSettlement::RepairBuildings(ThreadRecord* thread)
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    int remaining = holder->CalculateRepairRate();
    firsttorepair %= areaObjectIds.size();
    if (remaining == 0)
        return RescheduleThread(thread, g_settlementRepairInterval);

    unsigned int index = firsttorepair;
    for (; index < areaObjectIds.size(); ++index)
    {
        remaining -= RepairSettlementBuilding(areaObjectIds[index], remaining);
        if (remaining == 0)
            break;
    }
    if (remaining != 0)
    {
        for (index = 0; index < firsttorepair; ++index)
        {
            remaining -= RepairSettlementBuilding(areaObjectIds[index], remaining);
            if (remaining == 0)
                break;
        }
    }
    firsttorepair = (index + 1) % areaObjectIds.size();
    return RescheduleThread(thread, g_settlementRepairInterval);
}

void CVXSettlement::Persist(CVXPersistStream* stream)
{
    PersistTagScope settlementScope(stream, "Settlement");
    if (stream->loading == 1)
    {
        LoadSettlementConfiguration();
    }
    CVXThreadable::Persist(stream);
    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeLong(&settlementNumber, "id");
        stream->SerializeHandle(&centralBuildingId, "centralbuilding");
        stream->SerializeLong(&population, "population");
        stream->SerializeInt(&firsttorepair, "firsttorepair");
        stream->SerializeLong(&maxPopulation, "maxpop");
        stream->SerializeInt(&lastAttackTime, "lastfired");
        stream->SerializeInt(&lastcapturequery, "lastcapturequery");
        stream->SerializeUnsignedInt(&deletebuildings, "deletebuildings");
        stream->SerializeString(&name, "name");
        stream->SerializeLong(&loanDebt, "loan");
        stream->SerializeString(&firstBuildingClass, "classoffirstbuilding");
        stream->SerializeUnsignedInt(&canBeCaptured, "canbecaptured");
        stream->SerializeUnsignedInt(&canbeattacked, "canbeattacked");
        stream->SerializeLong(&goldProduction, "goldproduction");
        stream->SerializeLong(&foodProduction, "foodproduction");
        stream->SerializeLong(&loyaltyTenths, "loyalty");
        stream->SerializeLong(&loyalty, "loyaltycap");
        stream->SerializeInt(&lastexited, "lastexited");
        stream->SerializeLong(&exitinterval, "exitinterval");
        stream->SerializeLong(&populationDied, "popdied");

        int playerIndex;
        if (!stream->loading)
        {
            stream->SerializeString(&iconname, "iconname");
            playerIndex = static_cast<int>(player - g_game->players);
            stream->SerializeInt(&playerIndex, "player");
        }
        else
        {
            stl::string savedIconName;
            stream->SerializeString(&savedIconName, "iconname");
            if (savedIconName.empty())
            {
                iconImage = nullptr;
            }
            else
            {
                iconname = savedIconName.c_str();
                if (LoadImage(savedIconName.c_str(), 1, 2, 2, &iconImage) && iconImage)
                {
                    delete iconImage;
                    iconImage = nullptr;
                }
            }

            CVXBuilding* centralBuilding = static_cast<CVXBuilding*>(ResolveHandle(centralBuildingId));
            if (iconImage || centralBuilding->definition->settlementIconColor == "black" ||
                centralBuilding->definition->settlementIconColor == "color")
            {
                ScheduleThread(MapIconThread, 0);
            }
            stream->SerializeInt(&playerIndex, "player");
            player = static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerIndex]));
        }
    }
    {
        PersistTagScope buildingListScope(stream, "BuildingList");
        stream->SerializeObjectReference(&buildings, "buildinglist");
    }
    if (!stream->loading)
    {
        CHandleObject* holder = static_cast<CHandleObject*>(ResolveHandle(unitHolderId));
        CHandleObject* warehouse = static_cast<CHandleObject*>(ResolveHandle(warehouseId));
        stream->SerializeObject(holder, "pholder", PersistOwnedObject);
        stream->SerializeObject(warehouse, "pwarehouse", PersistOwnedObject);
    }
    else
    {
        CHandleObject* holder =
            static_cast<CHandleObject*>(stream->SerializeObject(nullptr, "pholder", PersistOwnedObject));
        CHandleObject* warehouse =
            static_cast<CHandleObject*>(stream->SerializeObject(nullptr, "pwarehouse", PersistOwnedObject));
        unitHolderId = holder->Handle;
        warehouseId = warehouse->Handle;
    }
}

void CVXSettlement::SetPlayer(int playerId)
{
    if (playerId == player->playerIndex)
    {
        return;
    }

    const unsigned int capturedGold = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId))->cur_gold;
    PlayerGameStatistics* oldStatistics =
        g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
    oldStatistics->goldCaptured -= capturedGold;
    PlayerGameStatistics* newStatistics =
        g_game->gameStatistics.GetActivePlayerStatistics(playerId);
    newStatistics->goldCaptured += capturedGold;

    PlayerState* previousPlayer = player;
    if (ResolveHandle(warehouseId))
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(warehouseId));
        warehouse->ResetSupplyState(playerId);
    }

    player = playerId < PlayerSlotCount
        ? static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerId])) : nullptr;
    for (unsigned short buildingId : buildings.objectIds)
    {
        CVXScriptObj* building = static_cast<CVXScriptObj*>(ResolveHandle(buildingId));
        if (building)
        {
            building->CVXScriptObj::SetPlayer(playerId);
        }
    }
    RefreshSettlementGaikaPlayerVisibility(this, previousPlayer, player);
}

int CVXSettlement::CanBeCapturedBy(CVXUnit* unit)
{
    if (!canBeCaptured)
        return 0;
    if (lastcapturequery && g_game->commandTime - lastcapturequery < CaptureQueryCooldown)
        return 0;
    if (!unit || unit->player == player)
        return 0;

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    if (!holder || holder->containedUnits.objectIds.size() != 0)
        return 0;

    CVXUnit* centralBuilding = static_cast<CVXUnit*>(ResolveHandle(centralBuildingId));
    if (!centralBuilding)
        return 1;

    if (player->playerIndex != CaptureHealthExemptPlayer &&
        centralBuilding->health > static_cast<int>(
            static_cast<unsigned int>(GetObjectClass(centralBuilding)->captureHealthPercent) *
            static_cast<unsigned int>(centralBuilding->maxhealth)) / 100)
        return 0;

    SettlementDefenderSearch search;
    search.objectMask = ~0u;
    search.player = player;
    search.found = 0;
    search.searchCircle.center.x = centralBuilding->position.x;
    search.searchCircle.center.y = centralBuilding->position.y;
    search.searchCircle.radius = centralBuilding->sight;
    search.searchCircle.radiusSquared = static_cast<unsigned int>(centralBuilding->sight) *
                                        static_cast<unsigned int>(centralBuilding->sight);
    FindSettlementDefenders(g_world, search);
    if (search.found)
        return 0;
    if (!GetObjectClass(unit)->IsDerivedFromName("Catapult"))
        return 1;
    return centralBuilding->GetSeparationDistance(unit) <= unit->sight;
}

int SettlementDefenderSearch::Visit(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & DefenderObjectFlag))
        return 1;
    CVXScriptObj* script = static_cast<CVXScriptObj*>(object);
    if (script->IsDead() || script->player != player || !GetObjectClass(object)->IsDerivedFromName("Military"))
        return 1;
    found = 1;
    return 0;
}

void CVXSettlement::SetLastAttackTime(unsigned int time)
{
    lastAttackTime = time;
}

unsigned int CVXSettlement::GetBuildingAttackRate()
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
    if (!holder)
        return 0;

    int militaryCount = 0;
    int otherCount = 0;
    for (auto unitId = holder->containedUnits.objectIds.begin();
         unitId != holder->containedUnits.objectIds.end(); ++unitId)
    {
        CVXMapObj* unit = static_cast<CVXMapObj*>(ResolveHandle(*unitId));
        if (!unit)
            continue;
        if (GetObjectClass(unit)->IsDerivedFromName("Military"))
            ++militaryCount;
        else
            ++otherCount;
    }
    if (otherCount > MaximumNonmilitaryAttackContribution)
        otherCount = MaximumNonmilitaryAttackContribution;
    return IntegerSquareRoot(otherCount + militaryCount) * g_settlementBuildingAttackRatePercent / 100u;
}

unsigned int CVXSettlement::GetBuildingAttackCooldown()
{
    if (g_game->commandTime < lastAttackTime)
        lastAttackTime = 0;
    const unsigned int elapsed = g_game->commandTime - lastAttackTime;
    const int rate = static_cast<int>(GetBuildingAttackRate());
    const unsigned int interval = static_cast<unsigned int>(AttackIntervalScale / rate);
    return elapsed > interval ? 0 : interval - elapsed;
}

void CVXSettlement::NotifyUnitAdded(unsigned int unitId)
{
    for (auto buildingId = areaObjectIds.begin(); buildingId != areaObjectIds.end(); ++buildingId)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(*buildingId));
        if (building)
            building->SetSettlementLinkedState(unitId);
    }
}

void CVXSettlement::NotifyUnitRemoved(unsigned int unitId)
{
    for (auto buildingId = areaObjectIds.begin(); buildingId != areaObjectIds.end(); ++buildingId)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(*buildingId));
        if (building)
            building->DieIfSettlementLinkedStateIsZero(unitId);
    }
}

void CVXSettlement::CollectObjects(bool includeUnits, bool includeSurroundingObjects,
                                  ScriptClassDefinition* filter, ScriptObjectList* output)
{
    stl::deque<unsigned short>& objectIds = output->objectIds;
    objectIds.clear();

    if (includeUnits)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unitHolderId));
        ScriptObjectList units(holder->containedUnits);
        for (stl::deque<unsigned short>::const_iterator unit = units.objectIds.begin();
             unit != units.objectIds.end(); ++unit)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*unit));
            if (object->GetSelectionClass()->IsDerivedFrom(filter))
            {
                objectIds.push_back(*unit);
            }
        }
    }

    if (!includeSurroundingObjects)
    {
        return;
    }

    for (stl::deque<unsigned short>::iterator building = buildings.objectIds.begin();
         building != buildings.objectIds.end(); ++building)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*building));
        if (!object)
        {
            continue;
        }

        ScriptObjectClassCollector collector = {AllObjectTypes, output, filter};
        unsigned int radius = static_cast<unsigned int>(object->sight);
        Circle circle = {{object->position.x, object->position.y}, object->sight,
                         static_cast<int>(radius * radius)};
        g_world->CollectScriptObjectsInCircle(&circle, &collector);
    }

    stl::sort(objectIds.begin(), objectIds.end());
    objectIds.erase(stl::unique(objectIds.begin(), objectIds.end()), objectIds.end());
}

CVXBuilding* GetRandomSettlementBuildingWithPointKind(CVXSettlement* settlement, unsigned char pointKind)
{
    int matchCount = 0;
    const unsigned int pointMask = 1u << (pointKind & kPointKindIndexMask);
    for (int index = 0; index < static_cast<int>(settlement->buildings.objectIds.size()); ++index)
    {
        auto* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->buildings.objectIds[index]));
        if (building->GetDefinitionData()->pointTypeMask & pointMask)
            ++matchCount;
    }
    if (matchCount == 0)
        return nullptr;

    int remaining = g_game->randomGenerators[0].NextInt(0, matchCount - 1);
    for (int index = 0; index < static_cast<int>(settlement->buildings.objectIds.size()); ++index)
    {
        auto* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->buildings.objectIds[index]));
        if (building->GetDefinitionData()->pointTypeMask & pointMask)
        {
            if (remaining == 0)
                return building;
            --remaining;
        }
    }
    return nullptr;
}

void MarkPlayersWithMutableSettlements(PlayerData* players)
{
    ScriptClassDefinition* strongholdClass = FindSettlementClass(g_mutableStrongholdClassName);
    ScriptClassDefinition* villageClass = FindSettlementClass(g_mutableVillageClassName);
    for (int playerIndex = 0; playerIndex < kPlayerSlotCount; ++playerIndex)
    {
        MutableSettlementSearchContext search;
        search.objectMask = 1u << playerIndex;
        search.strongholdClass = strongholdClass;
        search.villageClass = villageClass;
        search.found = false;
        {
            RectangleArea area(&g_world->bounds);
            g_world->FindMutableSettlement(&area, &search);
        }
        if (search.found)
            players[playerIndex].race = kMutableSettlementPlayerValue;
    }
}

void ReplaceMutableSettlement(CVXScriptObj* object, RandomMapSettlementLibrary* library, unsigned int race)
{
    CVXBuilding* building = CastSettlementBuilding(object);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    const bool isVillage = !building->GetSelectionClass()->IsDerivedFromName(g_baseTownhallClassName)
        && building->GetSelectionClass()->IsDerivedFromName(g_baseVillageClassName);

    const Point32 position = building->position;
    const stl::string objectName(building->GetName() ? building->GetName() : kEmptyTextLiteral);
    const stl::string displayName = building->GetDisplayName();
    const stl::string settlementName = settlement->name;
    const int playerIndex = settlement->player->playerIndex;
    const CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    const int gold = warehouse->cur_gold;
    const int food = warehouse->cur_food;
    const int population = settlement->population;
    const int maxPopulation = settlement->maxPopulation;

    DestroySettlementBuildings(settlement);
    g_world->DestroySettlement(settlement->settlementNumber);

    if (g_editableGameSettings->players[playerIndex].control == kControlWithoutSettlements)
        return;

    const int templateIndex = isVillage ? library->SelectRandomVillageTemplate(race)
                                        : library->SelectRandomTownTemplate(race);
    CVXMapObj* replacement = nullptr;
    library->PlaceSettlementOrObject(nullptr, 0.0f, templateIndex, position.x, position.y, playerIndex + 1,
                                     &replacement, nullptr, nullptr);

    settlement = static_cast<CVXSettlement*>(ResolveHandle(CastSettlementBuilding(replacement)->settlementId));
    CVXWarehouse* newWarehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
    newWarehouse->cur_gold = gold;
    newWarehouse->cur_food = food;
    settlement->name = settlementName;
    if (!objectName.empty())
    {
        CVXScriptObj* centralBuilding = static_cast<CVXScriptObj*>(ResolveHandle(settlement->centralBuildingId));
        centralBuilding->SetName(objectName.c_str());
    }
    settlement->population = population;
    settlement->maxPopulation = maxPopulation;
    settlement->loyaltyTenths = kFullLoyaltyTenths;
}

void ReplaceMutableSettlements()
{
    ScriptClassDefinition* strongholdClass = FindMutableSettlementClass(g_objectClassRegistry, g_mutableStrongholdClassName);
    ScriptClassDefinition* villageClass = FindMutableSettlementClass(g_objectClassRegistry, g_mutableVillageClassName);
    MutableSettlementCollector collector;
    collector.villageClass = villageClass;
    collector.objectMask = AllSettlementObjectFlags;
    collector.strongholdClass = strongholdClass;
    CollectMutableSettlements(collector);
    if (collector.objects.empty())
    {
        return;
    }

    RandomMapSettlementLibrary library;
    library.Load();
    stl::vector<SettlementRaceOrigin> origins;
    SettlementRaceOrigin origin;
    for (unsigned int index = 0; index < collector.objects.size(); ++index)
    {
        CVXScriptObj* object = collector.objects[index];
        const int playerIndex = static_cast<int>(object->player->playerIndex);
        if (playerIndex < ConfiguredSettlementPlayerCount)
        {
            const unsigned int race = g_editableGameSettings->players[playerIndex].race;
            origin.position = object->position;
            origin.race = race;
            origins.push_back(origin);
            ReplaceMutableSettlement(object, &library, race);
        }
    }

    collector.objects.clear();
    RectangleScriptObjectQuery query;
    query.objectMask = collector.objectMask;
    query.firstClassFilter = collector.strongholdClass;
    query.secondClassFilter = collector.villageClass;
    query.results.swap(collector.objects);
    {
        RectangleArea area(&g_world->bounds);
        g_world->CollectScriptObjectsInRectangle(&area, &query);
    }
    query.results.swap(collector.objects);
    if (collector.objects.empty())
    {
        const Rect32& bounds = g_world->bounds;
        RebuildTerrainBlockingInRect(bounds.left, bounds.top, bounds.right, bounds.bottom);
        return;
    }
    for (unsigned int index = 0; index < collector.objects.size(); ++index)
    {
        CVXScriptObj* object = collector.objects[index];
        if (static_cast<int>(object->player->playerIndex) < ConfiguredSettlementPlayerCount)
        {
            continue;
        }
        object->GetPosition(&origin.position);
        unsigned int nearestRace = 0;
        unsigned int nearestDistance = ~0u;
        for (unsigned int originIndex = 0; originIndex < origins.size(); ++originIndex)
        {
            SettlementRaceOrigin& candidate = origins[originIndex];
            const unsigned int distance = candidate.position.DistanceTo(origin.position.x, origin.position.y);
            if (distance < nearestDistance)
            {
                nearestDistance = distance;
                nearestRace = candidate.race;
            }
        }
        ReplaceMutableSettlement(object, &library, nearestRace);
    }
    if (!collector.objects.empty())
    {
        const Rect32& bounds = g_world->bounds;
        RebuildTerrainBlockingInRect(bounds.left, bounds.top, bounds.right, bounds.bottom);
    }
}

bool MutableSettlementCollector::VisitObject(CVXMapObj* object)
{
    CObject* sharedObject = object;
    CVXScriptObj* script = sharedObject ?
        static_cast<CVXScriptObj*>(sharedObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (script && (GetObjectClass(object)->IsDerivedFrom(strongholdClass) ||
                   GetObjectClass(object)->IsDerivedFrom(villageClass)))
        objects.push_back(script);
    return true;
}

unsigned int CVXSettlement::GetPlayerId()
{
    return player->playerIndex;
}

void RefreshSettlementGaikaPlayerVisibility(CVXSettlement* settlement)
{
    if (!g_aiUnitTrackingEnabled || !settlement)
    {
        return;
    }
    if (!GetSettlementGaika(settlement))
    {
        return;
    }
    const unsigned int gaikaId = GetSettlementGaika(settlement);
    GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(gaikaId) : nullptr;
    region->UpdatePlayerVisibility();
}

void DumpAISettlement(unsigned int settlementId)
{
    if (!g_globalAI)
    {
        return;
    }
    GaikaRegion* region = g_globalAI->GetGaika(settlementId);
    if (!region)
    {
        return;
    }

    const char* settlementName = "<empty>";
    if (region->settlement)
    {
        settlementName = region->settlement->firstBuildingClass.c_str();
        if (!*settlementName)
        {
            settlementName = "<unknown settlement type>";
        }
    }
    const unsigned int squadCount = region->squads ? region->squads->size() : 0;
    char buffer[512];
    sprintf(buffer, "%s GAIKA %d at (%d,%d): squads: %d", settlementName, settlementId & 0xffff,
            region->seedPosition.x, region->seedPosition.y, squadCount);
    PrintConsoleFormatted(g_game->console, buffer);
    FormatSharedString("%s\n", buffer);
    for (int playerIndex = 0; playerIndex < kPlayerCount; ++playerIndex)
    {
        // The player record exposes the AI through its knowledge-table view.
        CVXAI* ai = static_cast<CVXAI*>(static_cast<void*>(g_game->players[playerIndex].ai));
        if (!ai)
        {
            continue;
        }
        const unsigned int strategy = ai->GetGaikaStrategy(settlementId);
        if (static_cast<unsigned short>(strategy))
        {
            const char* description = GetAIStateConstantName(strategy);
            sprintf(buffer, "  Player %d: %s", playerIndex + 1, description);
            PrintConsoleFormatted(g_game->console, buffer);
            FormatSharedString("%s\n", buffer);
        }
    }
}

CVXSettlement* FindNearestSupplySettlement(CVXSettlement* settlement)
{
    CVXSettlement* nearest = nullptr;
    int nearestDistance = kUnlimitedAffordCount;
    const unsigned int category = ReadGaikaRegionCodeById(GetSettlementGaika(settlement) & 0xffffu);
    if (!category)
    {
        return nullptr;
    }
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* candidate = g_world->settlements[index];
        if (!candidate || candidate->player != settlement->player)
        {
            continue;
        }
        if (!IsSettlementStronghold(candidate))
        {
            continue;
        }
        if (ReadGaikaRegionCodeById(GetSettlementGaika(candidate) & 0xffffu) != category)
        {
            continue;
        }

        Point32 candidatePosition;
        Point32 settlementPosition;
        Point32* position = candidate->GetPosition(&candidatePosition);
        const unsigned int candidateX = position->x;
        const unsigned int candidateY = position->y;
        position = settlement->GetPosition(&settlementPosition);
        const unsigned int dx = static_cast<unsigned int>(position->x) - candidateX;
        const unsigned int dy = static_cast<unsigned int>(position->y) - candidateY;
        const int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
        if (distance < nearestDistance)
        {
            nearestDistance = distance;
            nearest = candidate;
        }
    }
    return nearest;
}

int GetSettlementMaxAffordCount(CVXSettlement* settlement, int populationCost, int goldCost, int foodCost,
                               int useReserve)
{
    int limit = kUnlimitedAffordCount;
    if (populationCost > 0)
    {
        limit = static_cast<int>(static_cast<unsigned int>(settlement->population) - 1u) / populationCost;
        if (limit <= 0)
        {
            return 0;
        }
    }
    if (foodCost > 0)
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        limit = stl::min(limit, warehouse->resourceValues[1] / foodCost);
    }
    if (limit <= 0)
    {
        return 0;
    }
    if (goldCost > 0)
    {
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        int gold = warehouse->resourceValues[0];
        if (useReserve)
        {
            char reserveKey[256];
            sprintf(reserveKey, "/%s/Settlement%d/Reserve%d", g_game->name.c_str(),
                    settlement->settlementNumber, settlement->player->playerIndex);
            const int reserve = g_environment->GetInt(reserveKey);
            int reservedGold = 0;
            if (reserve > 0)
            {
                char spentKey[256];
                sprintf(spentKey, "/%s/Settlement%d/GoldSpentOnArmy%d", g_game->name.c_str(),
                        settlement->settlementNumber, settlement->player->playerIndex);
                const int spent = g_environment->GetInt(spentKey);
                char reservedAtKey[256];
                sprintf(reservedAtKey, "/%s/Settlement%d/ReservedAt%d", g_game->name.c_str(),
                        settlement->settlementNumber, settlement->player->playerIndex);
                const int reservedAt = g_environment->GetInt(reservedAtKey);
                reservedGold = static_cast<int>((static_cast<unsigned int>(spent) -
                    static_cast<unsigned int>(reservedAt)) * static_cast<unsigned int>(reserve)) / kPercentScale;
            }
            gold = static_cast<int>(static_cast<unsigned int>(gold) - static_cast<unsigned int>(reservedGold));
        }
        limit = stl::min(limit, gold / goldCost);
    }
    return limit > 0 ? limit : 0;
}

int GetSettlementReservationValue(CVXSettlement* settlement)
{
    char path[256];
    sprintf(path, "/%s/Settlement%d/ReservedAt%d", g_game->name.c_str(),
            settlement->settlementNumber, settlement->player->playerIndex);
    return g_environment->GetInt(path);
}

CVXSettlement* FindNearestStronghold(int x, int y, int playerIndex, unsigned int playerFilter)
{
    CVXSettlement* nearest = nullptr;
    unsigned int nearestDistance = 0;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* candidate = g_world->settlements[index];
        if (!IsSettlementStronghold(candidate))
        {
            continue;
        }
        if (playerIndex >= 0 && !(playerFilter & GetPlayerRelationMask(playerIndex, candidate->player->playerIndex)))
        {
            continue;
        }
        Point32 position;
        Point32* point = candidate->GetPosition(&position);
        const unsigned int dx = static_cast<unsigned int>(x) - static_cast<unsigned int>(point->x);
        const unsigned int dy = static_cast<unsigned int>(y) - static_cast<unsigned int>(point->y);
        const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
        if (!nearest || distance < nearestDistance)
        {
            nearest = candidate;
            nearestDistance = distance;
        }
    }
    return nearest;
}

CVXSettlement* FindNearestSettlementByClass(int x, int y, const char* className, int playerIndex,
                                          unsigned int playerFilter)
{
    CVXSettlement* nearest = nullptr;
    unsigned int nearestDistance = 0;
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* candidate = g_world->settlements[index];
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(candidate->centralBuildingId));
        if (!building->GetSelectionClass()->IsDerivedFromName(className))
        {
            continue;
        }
        if (playerIndex >= 0 && !(playerFilter & GetPlayerRelationMask(playerIndex, candidate->player->playerIndex)))
        {
            continue;
        }
        Point32 position;
        Point32* point = candidate->GetPosition(&position);
        const unsigned int dx = static_cast<unsigned int>(x) - static_cast<unsigned int>(point->x);
        const unsigned int dy = static_cast<unsigned int>(y) - static_cast<unsigned int>(point->y);
        const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
        if (!nearest || distance < nearestDistance)
        {
            nearest = candidate;
            nearestDistance = distance;
        }
    }
    return nearest;
}

__declspec(noinline) int IsSettlementStronghold(CVXSettlement* settlement)
{
    if (!settlement)
    {
        return 0;
    }
    if (!g_baseTownhallClass)
    {
        auto found = g_objectClassRegistry->classes.find(g_baseTownhallClassName);
        if (found == g_objectClassRegistry->classes.end())
        {
            g_baseTownhallClass = nullptr;
            return 0;
        }
        g_baseTownhallClass = found->second;
        if (!g_baseTownhallClass)
        {
            return 0;
        }
    }
    CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    return building->GetSelectionClass()->IsDerivedFrom(g_baseTownhallClass);
}

int IsSettlementVillage(CVXSettlement* settlement)
{
    return IsSettlementDerivedFrom(settlement, g_baseVillageClass, g_baseVillageClassName);
}

int IsSettlementOutpost(CVXSettlement* settlement)
{
    return IsSettlementDerivedFrom(settlement, g_outpostClass, g_settlementOutpostClassName);
}

int IsSettlementShipyard(CVXSettlement* settlement)
{
    return IsSettlementDerivedFrom(settlement, g_baseShipyardClass, g_settlementShipyardClassName);
}
