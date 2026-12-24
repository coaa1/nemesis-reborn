#include "game/Wagon.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AdventureGame.h"
#include "game/CommandRegistry.h"
#include "game/Item.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

namespace
{
enum WagonCargoType
{
    GoldCargo = 0,
    FoodCargo = 1
};

const unsigned int FoodSourceFlag = 0x20000000;

int ReadGameplaySetting(const char* name)
{
    int value;
    g_gameplayConfiguration->ReadInteger("GamePlay", name, &value);
    return value;
}

bool IsNamed(CommandDefinition* command, const char* name)
{
    return strcmp(command->GetName()->c_str(), name) == 0;
}

constexpr unsigned int FoodAvailableFlag = 0x20000000u;
constexpr unsigned int SelectedFlag = 0x10000u;
constexpr unsigned int LoadingSourceFlag = 1u << 23;
constexpr unsigned int SupplyPermission = 4u;
constexpr unsigned short InvalidHandle = 0xffffu;
constexpr unsigned int SelectionRefreshDelay = 1000;
constexpr unsigned int SelectionRefreshThread = 0x47;
constexpr int SpatialCellSize = 256;
constexpr unsigned int AdditionalWagonThreads = 7;

enum CircleRelation
{
    CircleIntersectsRectangle = 1,
    CircleContainsObject = 2
};

constexpr unsigned int SpatialRowWidth = 128;

enum WagonThreadId : unsigned int
{
    AccumulateLoyaltyThread = 9,
    ApplyLoyaltyThread = 10,
    AnimationThread = 0x1b,
    FoodSupplyThread = 0x1f,
    EnemySearchThread = 0x3f,
    DamageMagicThread = 0x173,
    InvalidThread = 0x12345678
};

void UpdateWagonFoodAvailability(CVXWagon& wagon)
{
    if (wagon.cargoAmount > 0 && wagon.cargoType == FoodCargo)
    {
        wagon.dwFlags |= FoodAvailableFlag;
        if (wagon.spatialCell)
            wagon.spatialCell->objectFlags |= FoodAvailableFlag;
        return;
    }

    wagon.dwFlags &= ~FoodAvailableFlag;
    if (wagon.spatialCell)
        RecalculateSpatialCellFlags(wagon.spatialCell);
}

CVXMapObj* SearchLoadingSourceCells(World& world, Circle& circle, WagonLoadingSourceSearch& search)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);
    const int firstColumn = bounds.left / SpatialCellSize;
    const int lastColumn = bounds.right / SpatialCellSize;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;

    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(
            static_cast<unsigned int>(firstColumn) * SpatialCellSize, row * SpatialCellSize,
            (static_cast<unsigned int>(firstColumn) + 1u) * SpatialCellSize, (row + 1u) * SpatialCellSize);

        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialRowWidth + static_cast<unsigned int>(column)];
            if (cell.objectFlags & search.objectMask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersectsRectangle || relation == CircleContainsObject)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersectsRectangle && circle.ClassifyPoint(&object->position) != CircleContainsObject)
                            continue;
                        if ((object->dwFlags & search.objectMask) && !search.VisitObject(object))
                            return search.loadingSource;
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
    return search.loadingSource;
}

const unsigned int LoadingSourceDiplomacyFlag = 4u;
const unsigned int CapturePersistenceVersion = 101u;
const unsigned int WagonLoyaltyChangeScale = 10u;
const int CircleIntersects = 1;
const int CircleContains = 2;

void InitializeWagonConfiguration(int setting = 1)
{
    g_gameplayConfiguration->ReadInteger("GamePlay", "WagonLoyaltyInterval", &setting);
    g_wagonLoyaltyInterval = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "WagonLoyaltyCapInterval", &setting);
    g_wagonLoyaltyCapInterval = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "WagonLoyaltyChangeCap", &setting);
    g_wagonLoyaltyChangeCap = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "WagonLoyaltyIncreasePerUnit", &setting);
    g_wagonLoyaltyIncreasePerUnit = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "LoyaltyWagonsInitial", &setting);
    g_defaultWagonLoyalty = setting;
    g_wagonConfigurationInitialized = true;
}

int ParseXmlInteger(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
}

const int XmlBufferCapacity = 65536;

void FormatIntegerAttribute(char* buffer, const char* name, int value)
{
    sprintf(buffer, "%d", value);
    sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
}

const char* WriteIntegerAttribute(CFile& file, const char* name, int value)
{
    char buffer[XmlBufferCapacity];

    sprintf(buffer, "\r\n");
    if (const char* error = file.Write(buffer, strlen(buffer), nullptr))
        return error;

    buffer[0] = '\t';
    if (const char* error = file.Write(buffer, 1, nullptr))
        return error;

    FormatIntegerAttribute(buffer, name, value);
    return file.Write(buffer, strlen(buffer), nullptr);
}

constexpr int SpatialGridWidth = 128;
constexpr int LoyaltyRegionRadiusPercent = 160;
constexpr unsigned int CaptureThread = 9;
constexpr unsigned int CaptureProgressThread = 10;

void CountNearbyMilitary(World& world, Circle& region, SettlementMilitaryCountVisitor& visitor)
{
    Rect32 bounds;
    region.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    const int firstColumn = bounds.left / SpatialCellSize;
    const unsigned int columnCount = bounds.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const int top = row * SpatialCellSize;
        Rect32 tile(firstColumn * SpatialCellSize, top, (firstColumn + 1) * SpatialCellSize,
                    top + SpatialCellSize);
        SpatialObjectCell* const rowEnd = &world.cells[row * SpatialGridWidth + firstColumn] + columnCount;
        for (SpatialObjectCell* cell = &world.cells[row * SpatialGridWidth + firstColumn]; cell < rowEnd; ++cell)
        {
            if (cell->objectFlags & visitor.objectMask)
            {
                const int relation = region.ClassifyRectangle(&tile);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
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

Circle LoyaltyRegion(const Point32& center, int sight)
{
    Circle region;
    region.center = center;
    region.radius = sight * LoyaltyRegionRadiusPercent / 100;
    region.radiusSquared = region.radius * region.radius;
    return region;
}
}

void* CreateWagon()
{
    return new CVXWagon;
}

unsigned int CVXWagon::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + AdditionalWagonThreads;
}

void CVXWagon::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case AccumulateLoyaltyThread:
        AccumulateLoyaltyChange(thread);
        return;
    case ApplyLoyaltyThread:
        ApplyLoyaltyChange(thread);
        return;
    case SelectionRefreshThread:
        RefreshSelection(thread);
        return;
    case FoodSupplyThread:
        FindFoodSupply(thread);
        return;
    case DamageMagicThread:
        ClearDamageMagic(thread);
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
        CVXScriptable::DispatchThread(context);
        return;
    }
}

const char* CVXWagon::GetClassName()
{
    return g_cvxWagonClassName;
}

void* CVXWagon::CastTo(const char* className)
{
    if (className == g_cvxWagonClassName)
        return this;
    return CVXUnit::CastTo(className);
}

CVXWagon::CVXWagon(ScriptClassDefinition* definition) : CVXUnit(definition)
{
    if (!g_wagonConfigurationInitialized)
    {
        g_wagonLoyaltyInterval = ReadGameplaySetting("WagonLoyaltyInterval");
        g_wagonLoyaltyCapInterval = ReadGameplaySetting("WagonLoyaltyCapInterval");
        g_wagonLoyaltyChangeCap = ReadGameplaySetting("WagonLoyaltyChangeCap");
        g_wagonLoyaltyIncreasePerUnit = ReadGameplaySetting("WagonLoyaltyIncreasePerUnit");
        g_defaultWagonLoyalty = ReadGameplaySetting("LoyaltyWagonsInitial");
        g_wagonConfigurationInitialized = true;
    }

    cargoType = GoldCargo;
    cargoAmount = 0;
    captureActive = false;
    SetFeedingEnabled(false);
}

CVXMapObj* CVXWagon::Clone(CVXMapObj** result)
{
    *result = new CVXWagon(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

CVXMapObj* CVXWagon::CopyTo(CVXMapObj* target)
{
    CVXUnit::CopyTo(target);
    CObject* targetObject = target ? static_cast<CObject*>(target) : nullptr;
    CVXWagon* wagon = targetObject ? static_cast<CVXWagon*>(targetObject->CastTo(g_cvxWagonClassName)) : nullptr;
    wagon->cargoType = cargoType;
    wagon->cargoAmount = cargoAmount;
    wagon->loyalty = loyalty;
    wagon->accumulatedLoyaltyChange = accumulatedLoyaltyChange;
    wagon->captureActive = captureActive;
    UpdateWagonFoodAvailability(*this);
    return target;
}

void CVXWagon::Initialize()
{
    CVXUnit::Initialize();
    if (!g_editorMode && !g_scriptObjectLifecycleSuppressed)
        ScheduleThread(SelectionRefreshThread, SelectionRefreshDelay);
    loyalty = g_defaultWagonLoyalty;
    accumulatedLoyaltyChange = 0;
}

int CVXWagon::WriteDebugInfo(void* output)
{
    const int status = CVXScriptObj::WriteDebugInfo(output);
    if (status)
        return status;

    char buffer[1024];
    CFile* file = static_cast<CFile*>(output);
    int length = sprintf(buffer, "resource type=%s\n", cargoType ? "food" : "gold");
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "resource amount=%d\n", cargoAmount);
    file->Write(buffer, length, nullptr);
    return 0;
}

int CVXWagon::CanExecuteCommand(int command)
{
    CommandDefinition* definition = g_commandCatalog->GetCommandByIndex(command);
    if (definition)
    {
        if (IsNamed(definition, g_loadGoldCommandName) || IsNamed(definition, g_loadAllGoldCommandName))
        {
            if (cargoAmount > 0 && cargoType != GoldCargo)
                return false;
            return FindLoadingSource() != nullptr;
        }

        if (IsNamed(definition, g_loadFoodCommandName) || IsNamed(definition, g_loadAllFoodCommandName))
        {
            if (cargoAmount > 0 && cargoType != FoodCargo)
                return false;
            return FindLoadingSource() != nullptr;
        }
    }
    return CVXUnit::CanExecuteCommand(command);
}

__declspec(noinline) CVXMapObj* CVXWagon::FindLoadingSource()
{
    if (holderId != InvalidHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
        if (!holder)
            return nullptr;
        if (!ResolveHandle(holder->settlementId))
            return nullptr;
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        CObject* centralObject = centralBuilding ? static_cast<CObject*>(centralBuilding) : nullptr;
        if (!centralObject)
            return nullptr;
        CVXTownHall* townHall = static_cast<CVXTownHall*>(centralObject->CastTo(g_townHallClassName));
        if (townHall && (player->diplomacyFlags[townHall->player->playerIndex] & SupplyPermission))
            return townHall;
        return nullptr;
    }

    Circle circle;
    circle.center.x = position.x;
    circle.center.y = position.y;
    circle.radius = sight;
    circle.radiusSquared = static_cast<unsigned int>(sight) * static_cast<unsigned int>(sight);
    WagonLoadingSourceSearch search{LoadingSourceFlag, this, nullptr};
    CVXMapObj* loadingSource = SearchLoadingSourceCells(*g_world, circle, search);
    if (!loadingSource)
        return nullptr;
    CVXScriptObj* source = static_cast<CVXScriptObj*>(loadingSource);
    if ((player->diplomacyFlags[source->player->playerIndex] & SupplyPermission) && IsInSight(loadingSource))
        return loadingSource;
    return nullptr;
}

bool WagonLoadingSourceSearch::VisitObject(CVXMapObj* object)
{
    CObject* query = object;
    if (!query)
        return true;
    CVXTownHall* townHall = static_cast<CVXTownHall*>(query->CastTo(g_townHallClassName));
    if (townHall && wagon->IsInSight(townHall) && !loadingSource &&
        (wagon->player->diplomacyFlags[townHall->player->playerIndex] & LoadingSourceDiplomacyFlag))
    {
        loadingSource = townHall;
        return false;
    }
    return true;
}

void CVXWagon::SetAmount(int amount)
{
    cargoAmount = amount;
    UpdateWagonFoodAvailability(*this);
    if (cargoAmount == 0 && !g_editorMode && !IsDead())
        OnDeath();
}

__declspec(noinline) void CVXWagon::RefreshSelection(ThreadRecord* thread)
{
    if (dwFlags & SelectedFlag)
        g_userInput->RebuildAvailableActions();
    RescheduleThread(thread, SelectionRefreshDelay);
}

void CVXWagon::ReadXmlAttributes(void* attributes)
{
    CVXUnit::ReadXmlAttributes(attributes);

    const XmlElement* element = static_cast<const XmlElement*>(attributes);
    unsigned int index = 0;
    while (index < element->attributeCount)
    {
        bool consumed = false;
        if (_stricmp(element->attributes[index].name, "amount") == 0)
        {
            cargoAmount = ParseXmlInteger(element->attributes[index].value);
            consumed = true;
            if (++index >= element->attributeCount)
                break;
        }
        if (_stricmp(element->attributes[index].name, "type") == 0)
        {
            cargoType = ParseXmlInteger(element->attributes[index].value);
            consumed = true;
            if (++index >= element->attributeCount)
                break;
        }
        if (!consumed)
            ++index;
    }

    if (cargoAmount > 0 && cargoType == FoodCargo)
    {
        dwFlags |= FoodSourceFlag;
        if (spatialCell)
            spatialCell->objectFlags |= FoodSourceFlag;
    }
    else
    {
        dwFlags &= ~FoodSourceFlag;
        if (spatialCell)
            RecalculateSpatialCellFlags(spatialCell);
    }
}

const char* CVXWagon::WriteXmlAttributes(void* output)
{
    CFile& file = *static_cast<CFile*>(output);
    if (const char* error = WriteIntegerAttribute(file, "amount", cargoAmount))
        return error;
    if (const char* error = WriteIntegerAttribute(file, "type", cargoType))
        return error;
    return CVXUnit::WriteXmlAttributes(output);
}

void CVXWagon::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Wagon");
    if (stream->loading == 1 && !g_wagonConfigurationInitialized)
        InitializeWagonConfiguration();

    CVXUnit::Persist(stream);
    stream->SerializeLong(&cargoAmount, "amount");
    stream->SerializeUnsignedInt(&cargoType, "type");
    stream->SerializeLong(&loyalty, "loyalty");
    stream->SerializeLong(&accumulatedLoyaltyChange, "loyalty-cap");

    int capture = captureActive;
    if (stream->loading == 0 || g_persistenceVersion >= CapturePersistenceVersion)
        stream->SerializeLong(&capture, "capture");
    else
        capture = 0;
    captureActive = capture != 0;
}

void CVXWagon::AccumulateLoyaltyChange(ThreadRecord* thread)
{
    int ownMilitaryCount = 0;
    SettlementMilitaryCountVisitor ownMilitary;
    ownMilitary.objectMask = player->playerMask;
    ownMilitary.count = &ownMilitaryCount;
    ownMilitary.militaryClass = g_objectClassRegistry->FindClass(kMilitaryClassName);
    Circle ownRegion = LoyaltyRegion(position, sight);
    CountNearbyMilitary(*g_world, ownRegion, ownMilitary);

    SettlementMilitaryCountVisitor enemyMilitary;
    enemyMilitary.objectMask = player->enemyMask;
    int enemyMilitaryCount = 0;
    enemyMilitary.count = &enemyMilitaryCount;
    enemyMilitary.militaryClass = g_objectClassRegistry->FindClass(kMilitaryClassName);
    Circle enemyRegion = LoyaltyRegion(position, sight);
    g_world->CountMilitaryInCircle(&enemyRegion, &enemyMilitary);

    if (enemyMilitaryCount)
    {
        accumulatedLoyaltyChange += g_wagonLoyaltyIncreasePerUnit * ownMilitaryCount;
        RescheduleThread(thread, g_wagonLoyaltyInterval);
    }
    else
    {
        DeleteThread(CaptureThread);
        DeleteThread(CaptureProgressThread);
        loyalty = g_defaultWagonLoyalty;
        captureActive = false;
    }
}

ThreadRecord* CVXWagon::ApplyLoyaltyChange(ThreadRecord* thread)
{
    const unsigned int limit = static_cast<unsigned int>(g_wagonLoyaltyChangeCap) * WagonLoyaltyChangeScale;
    int change = static_cast<int>(0u - limit);
    if (accumulatedLoyaltyChange >= change)
    {
        change = static_cast<int>(limit);
        if (accumulatedLoyaltyChange <= change)
            change = accumulatedLoyaltyChange;
    }
    int updatedLoyalty = static_cast<int>(static_cast<unsigned int>(loyalty) +
        static_cast<unsigned int>(change));
    loyalty = updatedLoyalty;
    if (updatedLoyalty < 0)
        updatedLoyalty = 0;
    else if (updatedLoyalty > g_defaultWagonLoyalty)
        updatedLoyalty = g_defaultWagonLoyalty;
    loyalty = updatedLoyalty;
    accumulatedLoyaltyChange = 0;
    return RescheduleThread(thread, g_wagonLoyaltyCapInterval);
}
