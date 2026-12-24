#include "game/Unit.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "engine/Environment.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/Command.h"
#include "game/Druid.h"
#include "game/Formation.h"
#include "game/FormationLibrary.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/GameSoundManager.h"
#include "game/GlobalAI.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/Party.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/Projectile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptUtilities.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/UnitBonuses.h"
#include "game/UnitTargetSearch.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "graphics/Bitmap.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/Path.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
const unsigned short kInvalidUnitHandle = 0xffff;
const unsigned int kAiTrackingExcludedMapFlag = 0x08000000;
const unsigned int kAiTrackingExcludedUnitFlag = 0x00800000;
const unsigned int kHasFoodMapFlag = 0x20000000;
const unsigned int kUnitMapFlag = 0x00400000;
const unsigned int kFeedingEnabledUnitFlag = 0x00020000;
const unsigned int kAnimalCategoryUnitFlags = 0x00380000;
const unsigned int kWolfUnitFlag = 0x00200000;
const unsigned int kDefinitionOptionUnitFlag = 0x02000000;
const int kUnsetDefinitionValue = -15000000;
const int kInitialUnitPercentage = 100;
const int kInitialUnitLevel = 1;
const unsigned int kUnitAdditionalThreadCount = 4;

enum UnitThreadId
{
    kAnimationThread = 0x1b,
    kFoodSupplyThread = 0x1f,
    kEnemySearchThread = 0x3f,
    kDamageMagicResetThread = 0x173,
    kInvalidThreadId = 0x12345678
};

void UpdateInitialFoodAvailability(CVXUnit* unit)
{
    if (unit->food < 1)
    {
        unit->dwFlags &= ~kHasFoodMapFlag;
        if (unit->spatialCell)
            RecalculateSpatialCellFlags(unit->spatialCell);
        return;
    }
    unit->dwFlags |= kHasFoodMapFlag;
    if (unit->spatialCell)
        unit->spatialCell->objectFlags |= kHasFoodMapFlag;
}

void SetInitialFeedingFlag(CVXUnit* unit, bool enabled)
{
    unit->unitFlags &= ~kFeedingEnabledUnitFlag;
    if (enabled)
        unit->unitFlags |= kFeedingEnabledUnitFlag;
}

const unsigned int kUntrackedMapFlag = 0x08000000;
const unsigned int kUntrackedUnitFlag = 0x00800000;
const unsigned short kInvalidHandle = 0xffff;

bool IsExcludedFromAI(CVXUnit* unit)
{
    return (unit->dwFlags & kUntrackedMapFlag) || unit->GetUnitFlags(kUntrackedUnitFlag);
}

// Kept out of line so that the null check survives in callers that have already used the unit.
__declspec(noinline) static CVXShip* AsShip(CVXUnit* unit)
{
    CObject* object = unit;
    return object ? static_cast<CVXShip*>(object->CastTo(g_cvxShipClassName)) : nullptr;
}

// A ship still inside a holder has no map position of its own, so its settlement's central building supplies the region.
unsigned int GetShipWaterRegion(CVXShip* ship)
{
    const unsigned short containingHolderId = ship->CVXUnit::holderId;
    if (containingHolderId == kInvalidHandle)
    {
        Point32 buffer;
        const Point32* position = ship->GetTargetPosition(&buffer);
        return g_globalAI->ReadRegionTagAtWorldPosition(position->x, position->y);
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(containingHolderId));
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
    CVXBuilding* centralBuilding = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
    return centralBuilding->waterSourceRegion;
}

void RegisterShipInRegion(CVXShip* ship)
{
    const unsigned int region = GetShipWaterRegion(ship);
    const unsigned int playerIndex = ship->player->playerIndex;
    const unsigned int shipCount = g_globalAI->ReadAIRegionCounter(playerIndex, region);
    g_globalAI->WriteAIRegionCounter(playerIndex, region, shipCount + 1);
    g_globalAI->AppendUnitIdentifierToRegionQueue(ship, region);
}

void QueueUnitUntilAIStarts(CVXUnit* unit)
{
    if (!g_pendingAIUnits)
        g_pendingAIUnits = new ScriptObjectList();
    g_pendingAIUnits->objectIds.push_back(unit->Handle);
}

void RemoveDeadUnitsFromStoreBin()
{
    stl::deque<unsigned short>& storeBin = g_scriptObjectStoreBin_8c6b30;
    stl::deque<unsigned short>::iterator entry = storeBin.begin();
    while (entry != storeBin.end())
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*entry));
        if (!object || object->IsDead())
            entry = storeBin.erase(entry);
        else
            ++entry;
    }
}

typedef stl::deque<unsigned short>::iterator StoreBinIterator;

// The library search over a random-access range, four elements per trip.
StoreBinIterator FindInStoreBin(StoreBinIterator first, StoreBinIterator last, const unsigned short& value)
{
    for (int trips = (last - first) >> 2; trips > 0; --trips)
    {
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
    }
    switch (last - first)
    {
    case 3:
        if (*first == value) return first;
        ++first;
    case 2:
        if (*first == value) return first;
        ++first;
    case 1:
        if (*first == value) return first;
        ++first;
    default:
        return last;
    }
}

bool IsInStoreBin(unsigned short unitHandle)
{
    stl::deque<unsigned short>& storeBin = g_scriptObjectStoreBin_8c6b30;
    StoreBinIterator end = storeBin.end();
    return FindInStoreBin(storeBin.begin(), storeBin.end(), unitHandle) != end;
}

stl::deque<unsigned short>::iterator FindHandle(stl::deque<unsigned short>& handles, unsigned short handle)
{
    auto position = handles.begin();
    for (int remaining = handles.end() - handles.begin(); remaining > 0; --remaining)
    {
        if (*position == handle)
        {
            return position;
        }
        ++position;
    }
    return handles.end();
}

// Drops the handles of objects that no longer exist or have died.
void PruneStoreBin()
{
    auto& handles = g_scriptObjectStoreBin.objectIds;
    auto position = handles.begin();
    while (position != handles.end())
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (!object || object->IsDead())
        {
            position = handles.erase(position);
        }
        else
        {
            ++position;
        }
    }
}

constexpr int kMaximumUnitLevel = 1000;
constexpr unsigned int kUnitObjectFlag = 0x00400000u;
constexpr unsigned int kExcludedFromAIFlag = 0x08000000u;
constexpr unsigned int kExcludedFromAIUnitFlag = 1u << 23;
constexpr unsigned short kInvalidObjectHandle = 0xffffu;
constexpr unsigned int kFoodSearchThread = 31;
constexpr int kFoodResource = 1;

int ClampUnitValue(int value, int minimum, int maximum)
{
    if (value < minimum)
        return minimum;
    if (value > maximum)
        return maximum;
    return value;
}

void ScheduleFoodSearch(CVXUnit* unit)
{
    CObject* object = unit;
    if (object && object->CastTo(g_cvxShipClassName))
        return;

    unsigned int variation = g_game->randomGenerators[0].NextInt(0, g_foodSearchIntervalVariation);
    unit->ScheduleThread(kFoodSearchThread, variation + static_cast<unsigned int>(g_foodSearchInterval));
}

constexpr unsigned int kPartyObjectFlag = 0x80000;
constexpr unsigned int kHideHealthBarNearDestinationFlag = 0x100000;
constexpr unsigned int kHasFoodFlag = 0x20000000;
constexpr unsigned int kFeedingEnabledFlag = 1u << 17;
constexpr unsigned int kDestinationHealthBarDistance = 150;
constexpr unsigned int kDangerDecayInterval = 1024;

stl::string TranslateUserText(const stl::string& text)
{
    if (!g_localAdventureLocalization)
    {
        const stl::string untranslated;
        return untranslated;
    }
    return stl::string(g_localAdventureLocalization->TranslateNoteText(text, ""));
}

constexpr unsigned int kFeedingEnabled = 0x20000;
constexpr int kSpatialCellSize = 256;
constexpr int kCircleContains = 2;
constexpr int kPercentScale = 100;
const unsigned int kVisibleRefreshFlag = 0x10000;
const int kMaximumDanger = 6;
const unsigned int kHeroFlag = 0x1000000;

int LevelForExperience(int experience)
{
    int level = 1;
    if (experience > 0)
    {
        for (unsigned int index = 0; index < 999; ++index)
        {
            if (kPositiveLevelExperienceThresholds[index] > experience)
            {
                break;
            }
            ++level;
        }
    }
    else if (experience < 0 && g_experienceThresholds[0] > experience)
    {
        --level;
    }
    return level;
}

const unsigned int kFoodSupplyFlag = 0x20000000;
const unsigned int kSettlementBuildingFlag = 1u << 23;
const unsigned int kSupplyDiplomacyFlag = 4;
const int kFoodSearchExtraRadius = 512;
const int kSpatialRowSize = 128;
const int kCircleIntersectsRectangle = 1;
const int kMaximumExperienceThresholdIndex = 1000;

int FindExperienceThresholdIndex(int experience)
{
    int thresholdIndex = 1;
    if (experience > 0)
    {
        while (thresholdIndex < kMaximumExperienceThresholdIndex &&
               g_experienceThresholds[thresholdIndex] <= experience)
        {
            ++thresholdIndex;
        }
    }
    else if (experience < 0 && g_experienceThresholds[0] > experience)
    {
        --thresholdIndex;
    }
    return thresholdIndex;
}

void UpdateUnitFoodAvailability(CVXUnit* unit)
{
    if (unit->food < 1)
        unit->ClearSpatialQueryFlags(kFoodSupplyFlag);
    else
        unit->AddFlags(kFoodSupplyFlag);
}

void SelectFoodSupplyCandidate(FoodSupplySearch& search, CVXMapObj* candidate)
{
    if (candidate->dwFlags & kSettlementBuildingFlag)
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(candidate);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse && (warehouse->cur_food >= search.needed || !search.warehouse ||
                          search.warehouse->cur_food < warehouse->cur_food))
        {
            search.warehouse = warehouse;
        }
        return;
    }

    CVXWagon* wagon = static_cast<CVXWagon*>(candidate->CastTo(g_cvxWagonClassName));
    if (wagon)
    {
        if (wagon->cargoType == kFoodResource && (!search.wagon || search.wagon->cargoAmount < wagon->cargoAmount))
        {
            search.wagon = wagon;
        }
        return;
    }

    if (search.hasEnoughFood)
        return;

    CVXUnit* donor = candidate->AsUnit();
    if (IsNullOrDead(donor) || donor->food <= 1)
        return;

    if (donor->food >= search.needed)
    {
        search.hasEnoughFood = true;
        search.donor = donor;
    }
    if (!search.donor || search.donor->food < donor->food)
        search.donor = donor;
}

void SearchFoodSupplyCells(World* world, Circle& circle, FoodSupplySearch& search)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);

    const int left = bounds.left / kSpatialCellSize;
    const int right = bounds.right / kSpatialCellSize;
    const unsigned int top = bounds.top / kSpatialCellSize;
    const unsigned int bottom = bounds.bottom / kSpatialCellSize;
    const unsigned int objectMask = search.objectMask;

    for (unsigned int row = top; row <= bottom; ++row)
    {
        Rect32 tile(left * kSpatialCellSize, row * kSpatialCellSize,
                    (left + 1) * kSpatialCellSize, row * kSpatialCellSize + kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowSize + column];
            if (cell.objectFlags & objectMask)
            {
                const int relation = circle.ClassifyRectangle(&tile);
                if (relation == kCircleIntersectsRectangle || relation == kCircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if ((relation == kCircleContains || circle.ClassifyPoint(&object->position) == kCircleContains) &&
                            (object->dwFlags & objectMask) && !search.VisitObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            tile.Offset(kSpatialCellSize, 0);
        }
    }
}

constexpr unsigned int kSkipAITrackingFlag = 0x08000000u;
constexpr unsigned int kAIExcludedUnitFlag = 0x00800000u;
constexpr unsigned int kBuildingFlag = 1u << 23;
constexpr unsigned int kUnitFlag = 1u << 22;
constexpr unsigned int kEditorPropertyShift = 19;
constexpr int kMovementTimingScale = 1000;
constexpr int kPercentageScale = 100;

unsigned int CalculateFeedingBucketCount(unsigned int first, unsigned int second)
{
    unsigned int periodProduct = first * second;
    if (first < second)
        stl::swap(first, second);
    unsigned int divisor = second;
    if (second != 0)
    {
        unsigned int remainder = first % second;
        while (remainder != 0)
        {
            unsigned int nextRemainder = divisor % remainder;
            divisor = remainder;
            remainder = nextRemainder;
        }
    }
    return periodProduct / divisor;
}

constexpr unsigned short kSectionLoggedUnitHandle = 0x4f;

// Opens and closes a section in the hero's log for the one unit whose army changes are set apart there.
void MarkLogSection(unsigned short unitHandle, CVXHero* hero)
{
    if (unitHandle != kSectionLoggedUnitHandle)
    {
        return;
    }
    DebugLogSection section;
    section.BeginSection(hero->GetDebugLog());
    section.EndSection();
}

bool NeedsVisibleRefresh(const CVXUnit* unit, const CVXHero* hero)
{
    return ((unit->dwFlags | hero->dwFlags) & kVisibleRefreshFlag) != 0;
}

constexpr int kForagingDisabled = -15000000;
constexpr unsigned int kFoodResourceIndex = 1;
constexpr unsigned int kExcludedAIMapFlag = 0x08000000;
constexpr unsigned int kExcludedAIUnitFlag = 0x00800000;

int GetRecoveredUnitHealth(const CVXUnit& unit, int recoveryMultiplier)
{
    int recoveredHealth = static_cast<int>(static_cast<unsigned int>(g_unitHealthUpdateAmount) *
        static_cast<unsigned int>(recoveryMultiplier) + static_cast<unsigned int>(unit.health));
    return ClampUnitValue(recoveredHealth, 0, unit.maxhealth);
}

void* CastHandleObject(CHandleObject* volatile object, const char* className)
{
    CObject* interfaceObject = object ? static_cast<CObject*>(object) : nullptr;
    return interfaceObject ? interfaceObject->CastTo(className) : nullptr;
}

CVXWagon* FindFoodWagon(const CVXHolder& holder)
{
    for (auto unitHandle = holder.containedUnits.objectIds.begin();
        unitHandle != holder.containedUnits.objectIds.end(); ++unitHandle)
    {
        CHandleObject* candidate = static_cast<CHandleObject*>(ResolveHandle(*unitHandle));
        CVXWagon* wagon = static_cast<CVXWagon*>(CastHandleObject(candidate, g_cvxWagonClassName));
        if (wagon && wagon->cargoType == kFoodResourceIndex && wagon->cargoAmount > 0)
            return wagon;
    }
    return nullptr;
}

void CountUnitFoodConsumed(const PlayerState& player)
{
    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(player.playerIndex);
    ++statistics->foodUsed;
}

constexpr unsigned int kHasPathFlag = 0x20000;
constexpr unsigned int kSelectionColorFlag = 0x10000;
constexpr unsigned int kDamageMagicResetDelay = 500;
constexpr unsigned short kPathLoggingUnitHandle = 0x4f;
constexpr unsigned int kUnsetWalkingTime = ~0u;
constexpr unsigned int kUnsignedMovementTimingScale = 1000;
constexpr unsigned int kSpeedFactorScale = 100;

CVXHero* ResolveUnitHero(unsigned short heroId)
{
    return static_cast<CVXHero*>(ResolveHandle(heroId));
}

DebugLogOutput* GetHeroDebugLog(CVXHero* hero)
{
    return static_cast<DebugLogOutput*>(static_cast<void*>(hero->log));
}

PlayerGameStatistics* GetPlayerStatistics(int playerIndex)
{
    return g_game->gameStatistics.GetActivePlayerStatistics(playerIndex);
}

enum
{
    kAttackAnimation = 4,
    kInterruptibleAttackMode = 3,
    kCaptureCancelDistance = 1000,
    kMaxUnitLevel = 1000,
    kXmlTextCapacity = 65536
};

enum MapObjectFlag
{
    kCapturableFlag = 0x00800000,
    kOutsideSimulationFlag = 0x08000000
};

enum UnitFlagMask
{
    kRuntimeUnitFlags = 0x0000ffff,
    kStoredUnitFlags = 0xffff0000,
    kDefaultStoredUnitFlags = 0x00020000
};

CVXHero* FindCommandingHero(CVXUnit* unit)
{
    CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(unit->attachedHeroId));
    if (!hero && (unit->dwFlags & kHeroFlag))
    {
        hero = static_cast<CVXHero*>(unit);
    }
    return hero;
}

bool IsCaptureTarget(const CVXMapObj* target)
{
    return (target->dwFlags & kCapturableFlag) || target->GetSelectionClass()->IsDerivedFromName("Wagon");
}

// Replays the attack animation from its start and takes the time it uses off the script's current wait.
void RestartAttackAnimation(CVXUnit* unit, CVXScriptObj* attacker)
{
    int attackTime = attacker->SumBaseAndReferencedAnimationTiming(reinterpret_cast<int>(unit));
    ScriptAnimationCommand* pendingWait =
        reinterpret_cast<ScriptAnimationCommand*>(unit->GetScriptThreadState(0)->context->stackPointer);
    int animation = ChooseAnimationIndexFromPopulatedRun(unit->GetDefinitionData(), kAttackAnimation);
    const AnimationConfig* config = unit->GetDefinitionData()->animations[animation];

    int delay = attackTime - unit->threadManager->currentTime - config->durationOverride;
    int elapsed = unit->StartAnimation(animation, unit->position, g_invalidPosition, delay > 0 ? delay : 0, 0);

    int remaining = static_cast<int>(pendingWait->animation) - elapsed;
    pendingWait->animation = remaining > 0 ? remaining : 0;
}

int ParseInteger(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
}

void SetIcon(CVXUnit* unit, const char* bitmapName)
{
    if (!unit->icon)
    {
        unit->icon = new ConversationActorIcon;
    }
    unit->icon->name = bitmapName;
    unit->icon->portrait = AcquireSharedBitmap(bitmapName, nullptr);
}

// Walks an element's attributes; a matched attribute is consumed and the next one becomes current.
class XmlAttributeReader
{
public:
    explicit XmlAttributeReader(const XmlElement* element) : element(element), index(0), consumed(false)
    {
    }

    bool HasMore() const
    {
        return index < element->attributeCount;
    }

    // Consumes the current attribute if it has this name.
    bool Take(const char* name, const char*& value)
    {
        if (!HasMore() || _stricmp(element->attributes[index].name, name) != 0)
        {
            return false;
        }
        value = element->attributes[index].value;
        ++index;
        consumed = true;
        return true;
    }

    void SkipUnknown()
    {
        if (!consumed)
        {
            ++index;
        }
        consumed = false;
    }

private:
    const XmlElement* element;
    unsigned int index;
    bool consumed;
};

int GetLevelForExperience(int experience)
{
    if (experience < 0)
    {
        return experience < g_experienceThresholds[0] ? -1 : 0;
    }

    int level = 0;
    while (experience > 0 && level + 1 < kMaxUnitLevel && g_experienceThresholds[level + 1] <= experience)
    {
        ++level;
    }
    return level;
}

const unsigned int kUnitScriptCompletionFlags = 0x110000u;
const int kAiCellShift = 7;

// Replaces the plain value in `text` by the complete attribute.
void FormatXmlAttribute(char* text, const char* name)
{
    sprintf(text, "%s=\"%s\"", name, EscapeXmlText(text).c_str());
}

// Writes one attribute on a line of its own; `format` turns the value into text.
template <typename Value>
static const char* WriteXmlAttribute(CFile* file, const char* name, const char* format, Value value)
{
    char text[kXmlTextCapacity];
    sprintf(text, "\r\n");
    if (const char* error = file->Write(text, strlen(text), nullptr))
    {
        return error;
    }
    text[0] = '\t';
    if (const char* error = file->Write(text, 1, nullptr))
    {
        return error;
    }
    sprintf(text, format, value);
    FormatXmlAttribute(text, name);
    return file->Write(text, strlen(text), nullptr);
}

constexpr unsigned short InvalidUnitHandle = 0xffff;
constexpr int IdleAction = 1;
constexpr int AttackAction = 2;
constexpr int WalkingAction = 3;
constexpr int FirstContinuationAction = 4;
constexpr int SecondContinuationAction = 5;
constexpr int LayerSortLimitedAction = 8;
constexpr unsigned int SquadPlayerMask = 0xf;
constexpr unsigned int SquadIndexMask = 0xfff;
constexpr unsigned int SquadIndexShift = 4;

enum class PathDestinationMode : unsigned int
{
    Point,
    Object,
    FormationSample,
    Invalid
};

template<class... Arguments>
void WriteUnitDebugLine(CFile* output, char (&text)[1024], const char* format, Arguments... arguments)
{
    int length = sprintf(text, format, arguments...);
    output->Write(text, length, nullptr);
}

enum UnitAction
{
    UnitActionAttack = 2,
    UnitActionWalking = 3,
    UnitActionLayerSortLimited = 8
};

const unsigned int MinimumAudibleSquadSize = 5;
const unsigned int UnitSoundPriority = 4000;
const unsigned int UnitSoundCategory = 4;
const unsigned int SquadSoundPriority = 4750;
const unsigned int SquadSoundCategory = 10;
const unsigned int SoundVolume = 100;
const int SoundViewportMargin = 1024;
const int AnimationSoundCount = 28;
const int MaximumLayerSortValue = 999;
const unsigned int UnrestrictedLayerSortFlag = 0x400000;
const unsigned int AITrackingDisabledFlag = 0x08000000;
const unsigned int AIExcludedUnitFlag = 0x00800000;
const unsigned short InvalidHandle = 0xffff;

ArmySquad* GetSquadOf(const CVXUnit& unit)
{
    return GetPlayerSquad(unit.squadId & SquadPlayerMask, unit.squadId >> SquadIndexShift);
}

bool IsNearViewport(Point32 position)
{
    const Rect32& viewport = g_mapView->viewport;
    const int left = viewport.left - SoundViewportMargin;
    const int top = viewport.top - SoundViewportMargin;
    const int right = viewport.right + SoundViewportMargin;
    const int bottom = viewport.bottom + SoundViewportMargin;

    const int height = static_cast<int>(g_world->SampleHeight(&position));
    const int screenY = (position.y * 181 >> 8) - height;
    return position.x >= left && position.x <= right && screenY >= top && screenY <= bottom;
}

void LimitLayerSortValues(CVXVisibleEntity& entity)
{
    for (VisibleSortNode& layer : entity.layerSortNodes)
    {
        if (layer.sortValue > MaximumLayerSortValue)
            layer.sortValue = MaximumLayerSortValue;
    }
}

CVXUnit* CastToShip(CObject* object)
{
    return object ? static_cast<CVXUnit*>(object->CastTo(g_cvxShipClassName)) : nullptr;
}

unsigned short GetHolderWaterRegion(unsigned short holderId)
{
    const CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
    const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
    return static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId))->waterSourceRegion;
}

unsigned int GetShipRegion(CVXUnit& ship)
{
    if (ship.holderId != InvalidHandle)
        return GetHolderWaterRegion(ship.holderId);

    Point32 buffer;
    const Point32* target = ship.GetTargetPosition(&buffer);
    return g_globalAI->ReadRegionTagAtWorldPosition(target->x, target->y);
}

stl::deque<unsigned short>::iterator FindHandleByCount(stl::deque<unsigned short>& handles, unsigned short handle)
{
    auto position = handles.begin();
    for (int remaining = handles.size(); remaining > 0; --remaining, ++position)
    {
        if (*position == handle)
            return position;
    }
    return handles.end();
}

void RemoveShipFromRegion(CVXUnit& ship)
{
    const unsigned int region = GetShipRegion(ship);

    const int shipCount = g_globalAI->ReadAIRegionCounter(ship.player->playerIndex, region);
    g_globalAI->WriteAIRegionCounter(ship.player->playerIndex, region, shipCount > 0 ? shipCount - 1 : 0);

    if (!g_globalAI->FindRegionUnitQueue(region))
        return;

    stl::deque<unsigned short>& shipIds = g_globalAI->FindRegionUnitQueue(region)->objectIds;
    const auto found = FindHandleByCount(shipIds, ship.Handle);
    if (found != shipIds.end())
        shipIds.erase(found);
}

enum
{
    kNoHandle = 0xffff,
    kIdleAction = 0,
    kForagingAction = 4,
    kForagingAnimation = 12,
    kOtherActionAnimation = 19,
    kForagingAnimationChance = 15,
    kOtherAnimationChance = 3,
    kAnimationDelayStep = 100,
    kMovingPathRetained = 0x10000,
    kUnitObject = 0x400000,
    kAlternateProjectileTarget = 0x800000,
    kTrainingCombat = 0x10000000,
    kAttackFlagToClear = 0x08000000,
    kAttackRangeTolerance = 150,
    kHolderMovementThread = 31
};

enum AttackCompletion
{
    AttackPending = 0,
    AttackSucceeded = 1,
    AttackFailed = 2
};

struct AttackAnimationCommand
{
    unsigned char commandHeader[6];
    ScriptObjectReference target;
    unsigned int completion;
};

#pragma pack(push, 1)
struct TimedActionCommand
{
    unsigned char commandHeader[6];
    int remainingDuration;
};
#pragma pack(pop)

CVXScriptObj* ResolveAttackTarget(const ScriptObjectReference& reference)
{
    struct ReferenceStorage
    {
        ScriptObjectReference reference;
        unsigned char end;
    };
    ReferenceStorage storage = {reference, 0};
    ScriptStack stack = {&storage.end};
    return stack.PopObject<CVXScriptObj>();
}

const unsigned int FoodSearchThreadId = 31;

void PersistFeedingBucket(stl::list<CVXUnit*>& bucket, CVXPersistStream* stream)
{
    PersistTagScope chainSection(stream, "unit_chain");
    int count;
    {
        XmlTagScope properties(stream, "properties");
        if (!stream->loading)
        {
            count = static_cast<int>(bucket.size());
            stream->SerializeInt(&count, "count");
        }
        else
        {
            stream->SerializeInt(&count, "count");
            bucket.clear();
        }
    }

    auto current = bucket.begin();
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        {
            XmlTagScope object(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeObject(*current, "unit", 0);
            }
            else
            {
                CVXPersistent* reference;
                PersistObjectReference(&reference, stream, "unit");
                bucket.push_back(static_cast<CVXUnit*>(reference));
            }
        }
        if (current == bucket.end())
        {
            current = bucket.begin();
        }
        else
        {
            ++current;
        }
    }
}

const unsigned short kSquadUpdateSuppressedFlag = 8;
const int kSquadPlayerBits = 4;
const int kSquadPlayerMask = (1 << kSquadPlayerBits) - 1;

bool IsSameAiCell(int oldX, int oldY, int newX, int newY)
{
    return (oldX >> kAiCellShift) == (newX >> kAiCellShift) && (oldY >> kAiCellShift) == (newY >> kAiCellShift);
}

unsigned short FindGaikaAt(int x, int y)
{
    return g_globalAI ? CVXGlobalAI::GetGaikaAtPosition(x, y) : 0;
}

void MoveSquadToGaika(unsigned short squadId, unsigned short oldGaika, unsigned short newGaika)
{
    ArmySquad* squad = GetPlayerSquad(squadId & kSquadPlayerMask, squadId >> kSquadPlayerBits);
    if (!squad)
    {
        return;
    }
    g_globalAI->UpdateObjectGaika(squadId, oldGaika, newGaika);
    if (!squad->sourceGaika)
    {
        squad->sourceGaika = squad->gaikaIn;
    }
}

void UpdatePassengerPosition(CVXUnit* passenger, int oldX, int oldY, int newX, int newY)
{
    ArmySquad* squad = GetUnitSquad(passenger);
    if (!squad)
    {
        UpdateAIUnitPosition(passenger, oldX, oldY, newX, newY);
        return;
    }
    const unsigned short savedFlags = squad->flags;
    squad->flags = savedFlags | kSquadUpdateSuppressedFlag;
    UpdateAIUnitPosition(passenger, oldX, oldY, newX, newY);
    squad->flags = savedFlags;
}

void UpdateGaikaVisibility(unsigned short gaika)
{
    if (!g_globalAI)
    {
        return;
    }
    if (GaikaRegion* region = g_globalAI->GetGaika(gaika))
    {
        region->UpdatePlayerVisibility();
    }
}

void PruneStoreBin(stl::deque<unsigned short>& handles)
{
    stl::deque<unsigned short>::iterator handle = handles.begin();
    while (handle != handles.end())
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*handle));
        if (!object || object->IsDead())
        {
            handle = handles.erase(handle, handle + 1);
        }
        else
        {
            ++handle;
        }
    }
}

const unsigned int kStrengthExcludedObjectFlag = 0x08000000;
const unsigned int kCaptureTargetUnitFlag = 0x00800000;
}

// Script objects ignore attacks unless a derived class reacts to them.
void CVXScriptObj::OnAttacked(CHandleObject* attacker)
{
}

unsigned int CVXUnit::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + kUnitAdditionalThreadCount;
}

void CVXUnit::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kFoodSupplyThread:
        FindFoodSupply(thread);
        break;
    case kDamageMagicResetThread:
        ClearDamageMagic(thread);
        break;
    case kInvalidThreadId:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            int threadId = thread->id;
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", threadId);
        }
        break;
    case kEnemySearchThread:
        SearchForEnemyUnit(thread);
        break;
    case kAnimationThread:
        ProcessAnimationThread(thread);
        break;
    default:
        CVXScriptable::DispatchThread(thread);
        break;
    }
}

unsigned int CVXUnit::GetLevel()
{
    return static_cast<unsigned int>(level);
}

bool CVXUnit::IsInFormation()
{
    return formation != nullptr;
}

unsigned short* CVXUnit::GetSacrificeHandle(unsigned short* output)
{
    *output = kInvalidUnitHandle;
    return output;
}

void CVXUnit::AddToStoreBin()
{
    RemoveDeadUnitsFromStoreBin();
    if (!IsInStoreBin(Handle))
        g_scriptObjectStoreBin_8c6b30.push_back(Handle);
}

void CVXUnit::RemoveFromStoreBin()
{
    auto& handles = g_scriptObjectStoreBin.objectIds;
    const auto position = FindHandle(handles, Handle);
    if (position != handles.end())
    {
        handles.erase(position);
    }
    PruneStoreBin();
}

void InitializeExperienceThresholds()
{
    int experienceSlope = 100;
    int baseExperience = 180;
    int linearLevels = 10;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ExpA", &experienceSlope);
    g_gameplayConfiguration->ReadInteger("GamePlay", "ExpB", &baseExperience);
    g_gameplayConfiguration->ReadInteger("GamePlay", "ExpT", &linearLevels);

    g_experienceThresholds[0] = 0;
    unsigned int linearThreshold = static_cast<unsigned int>(linearLevels) * experienceSlope;
    unsigned int scaledLevel = experienceSlope;
    for (int level = 1; level <= kMaximumUnitLevel; ++level)
    {
        unsigned int extra = level > linearLevels ? scaledLevel - linearThreshold : 0;
        g_experienceThresholds[level] = static_cast<int>(
            static_cast<unsigned int>(g_experienceThresholds[level - 1]) + extra + baseExperience);
        scaledLevel += experienceSlope;
    }
    for (int level = 1; level <= kMaximumUnitLevel; ++level)
        g_experienceThresholds[level] /= 100;
}

int ComputeArrowImpactExperienceAward(CVXMapObj* object)
{
    int level = static_cast<int>(static_cast<CVXUnit*>(object)->GetLevel());
    return level / g_levelExperienceDivider + 1;
}

const char* CVXUnit::GetClassName()
{
    return g_unitClassName;
}

void* CVXUnit::CastTo(const char* className)
{
    if (className == g_unitClassName)
        return this;
    return CVXScriptObj::CastTo(className);
}

CVXUnit::CVXUnit(void* source)
    : CVXScriptObj(source), username(), damage_magic(kInvalidUnitHandle), holderId(kInvalidUnitHandle),
      attachedHeroId(kInvalidUnitHandle), squadId(0), shiptoboard(kInvalidUnitHandle), foeHandle(kInvalidUnitHandle)
{
    if (g_maxTrain1Level == -1)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "MaxTrain1Level", &g_maxTrain1Level);
        g_gameplayConfiguration->ReadInteger("GamePlay", "LevelExpDivider", &g_levelExperienceDivider);
        g_gameplayConfiguration->ReadInteger("GamePlay", "HealthPerLevel", &g_healthPerLevel);
        g_gameplayConfiguration->ReadInteger("GamePlay", "HeroHealthPerLevel", &g_heroHealthPerLevel);
    }

    energy = kInitialUnitPercentage;
    speedFactor = kInitialUnitPercentage;
    path = nullptr;
    attachedHeroId = kInvalidUnitHandle;
    icon = nullptr;
    targetSelectionPenalty = 0;
    targetSelectionPenaltyUpdateTime = 0;
    experience = 0;
    level = kInitialUnitLevel;
    food = definition->foodRequired;
    speed = 0;
    user = 0;
    UpdateInitialFoodAvailability(this);

    repair_rate = definition->repairRate;
    unitFlags = static_cast<unsigned short>(definition->initialUnitFlags);
    if (definition->foodConsumptionEnabled == kUnsetDefinitionValue)
        definition->foodConsumptionEnabled = 1;
    SetInitialFeedingFlag(this, definition->foodConsumptionEnabled != 0);
    unitFlags &= ~kAnimalCategoryUnitFlags;
    if (static_cast<ScriptClassDefinition*>(source)->IsDerivedFromName("Wolf"))
        unitFlags |= kWolfUnitFlag;
    const int unitFlagOption = definition->unitFlagOption;
    if (unitFlagOption != kUnsetDefinitionValue && unitFlagOption)
        unitFlags |= kDefinitionOptionUnitFlag;
    else
        unitFlags &= ~kDefinitionOptionUnitFlag;
    forceIdleRequested = 0;
    lastAttackTime = 0;
    attacks = 0;
    lastWalkingTime = static_cast<unsigned int>(-1);
    carryAnimation = 0;
    g_world->auxiliaryLists->AddUnit(this);
    dwFlags |= kUnitMapFlag;
    formation = nullptr;
    if (spatialCell)
        spatialCell->objectFlags |= kUnitMapFlag;
    damage_magic = kInvalidUnitHandle;
}

CVXUnit::~CVXUnit()
{
    if (reinterpret_cast<ScriptClassDefinition*>(definition)->IsDerivedFromName("Military"))
    {
        ++g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex)->unitsLost;
    }
    if (g_unitBonuses)
    {
        g_unitBonuses->RemoveUnitBonuses(Handle);
    }
    g_world->auxiliaryLists->RemoveUnit(this);
    if (dwFlags & kPartyObjectFlag)
    {
        g_game->RemovePartyUnit(this);
    }
    if (holderId != kInvalidUnitHandle)
    {
        stl::deque<unsigned short>::iterator removedPosition;
        static_cast<CVXHolder*>(ResolveHandle(holderId))->RemoveUnit(&removedPosition, Handle);
    }
    if (attachedHeroId != kInvalidUnitHandle)
    {
        DetachHero();
    }
    if (path)
    {
        SetPath(nullptr);
    }
    if (formation)
    {
        delete formation;
        formation = nullptr;
    }
    if (icon)
    {
        delete icon;
        icon = nullptr;
    }
}

void CVXUnit::UpdateVisibleObject()
{
    CVXScriptObj::UpdateVisibleObject();
    if (visibleObject && g_activeConversation && g_activeConversation->HasActor(this))
    {
        const Point32& center = g_activeConversation->actorCenter;
        if (center.x != position.x || center.y != position.y)
        {
            const Point32 savedDirection = direction;
            direction.x = static_cast<unsigned int>(center.x) - static_cast<unsigned int>(position.x);
            direction.y = static_cast<unsigned int>(center.y) - static_cast<unsigned int>(position.y);
            UpdateVisibleDirection();
            direction = savedDirection;
        }
        Point32 interpolatedPosition;
        SetVisibleAnimation(0, GetInterpolatedPosition(&interpolatedPosition));
    }
    if (!(unitFlags & kHideHealthBarNearDestinationFlag) || !path)
    {
        return;
    }
    const Point32 currentPosition = position;
    Point32 destinationStorage;
    const Point32* destination = static_cast<CVXPathRetry*>(path)->GetDestinationPosition(&destinationStorage);
    const unsigned int distanceX =
        static_cast<unsigned int>(currentPosition.x) - static_cast<unsigned int>(destination->x);
    const unsigned int distanceY =
        static_cast<unsigned int>(currentPosition.y) - static_cast<unsigned int>(destination->y);
    if (IntegerSquareRoot(distanceX * distanceX + distanceY * distanceY) >= kDestinationHealthBarDistance)
    {
        return;
    }
    CObject* visibleBase = visibleObject;
    if (visibleBase)
    {
        CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(visibleBase->CastTo(g_cvxVisibleObjClassName));
        if (visible)
        {
            visible->healthBarColor = -1;
        }
    }
}

void CVXUnit::SetUserName(stl::string userName)
{
    username = userName;
}

stl::string CVXUnit::GetDisplayName()
{
    if (username.empty())
    {
        return definition->mapName;
    }
    const stl::string translated = TranslateUserText(username);
    return translated.empty() ? username : translated;
}

unsigned int CVXUnit::GetUnitFlags(unsigned int mask)
{
    return unitFlags & mask;
}

__declspec(noinline) unsigned int CVXUnit::SetUnitFlags(unsigned int mask, int enabled)
{
    unitFlags &= ~mask;
    if (enabled != 0)
    {
        unitFlags |= mask;
    }
    return unitFlags;
}

bool CVXUnit::IsFeedingEnabled()
{
    return (unitFlags & kFeedingEnabledFlag) != 0;
}

void CVXUnit::SetFeedingEnabled(int enabled)
{
    unitFlags &= ~kFeedingEnabled;
    if (enabled)
    {
        unitFlags |= kFeedingEnabled;
    }
}

CVXMapObj* CVXUnit::Clone(CVXMapObj** result)
{
    *result = new CVXUnit(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

CVXMapObj* CVXUnit::CopyTo(CVXMapObj* target)
{
    CVXScriptObj::CopyTo(target);
    CVXUnit* destination = target && (target->dwFlags & kUnitObjectFlag)
        ? static_cast<CVXUnit*>(target) : nullptr;
    destination->holderId = holderId;
    destination->food = food;
    if (food < 1)
    {
        destination->dwFlags &= ~kHasFoodFlag;
        if (destination->spatialCell)
        {
            RecalculateSpatialCellFlags(destination->spatialCell);
        }
    }
    else
    {
        destination->dwFlags |= kHasFoodFlag;
        if (destination->spatialCell)
        {
            destination->spatialCell->objectFlags |= kHasFoodFlag;
        }
    }
    destination->experience = experience;
    destination->level = level;
    destination->unitFlags = unitFlags;
    destination->username = username;
    const char* portraitName = icon ? icon->name.c_str() : kEmptyTextLiteral;
    if (!destination->icon)
    {
        destination->icon = new ConversationActorIcon();
    }
    destination->icon->name = portraitName;
    destination->icon->portrait = AcquireSharedBitmap(portraitName, nullptr);
    return target;
}

unsigned int CVXUnit::GetDanger()
{
    const unsigned int previousUpdate = targetSelectionPenaltyUpdateTime;
    const unsigned int elapsed = threadManager->currentTime - previousUpdate;
    if (elapsed <= kDangerDecayInterval)
    {
        return targetSelectionPenalty;
    }
    unsigned int remaining = static_cast<unsigned int>(targetSelectionPenalty) - elapsed / kDangerDecayInterval;
    if (static_cast<int>(remaining) < 0)
    {
        remaining = 0;
    }
    targetSelectionPenaltyUpdateTime = previousUpdate + elapsed;
    targetSelectionPenalty = remaining;
    return remaining;
}

int CVXUnit::AdjustDanger(int adjustment)
{
    const unsigned int elapsed = threadManager->currentTime - targetSelectionPenaltyUpdateTime;
    if (elapsed > kDangerDecayInterval)
    {
        const int decayed = static_cast<int>(static_cast<unsigned int>(targetSelectionPenalty) -
                                             elapsed / kDangerDecayInterval);
        targetSelectionPenalty = decayed < 0 ? 0 : decayed;
        targetSelectionPenaltyUpdateTime += elapsed;
    }
    const int adjusted = static_cast<int>(static_cast<unsigned int>(targetSelectionPenalty) +
                                          static_cast<unsigned int>(adjustment));
    targetSelectionPenalty = adjusted < 0 ? 0 : adjusted > kMaximumDanger ? kMaximumDanger : adjusted;
    return targetSelectionPenalty;
}

void CVXUnit::FindFoodSupply(ThreadRecord* thread)
{
    if (!(unitFlags & kFeedingEnabledFlag))
        return;

    CVXCatapult* catapult = nullptr;
    if (holderId != kInvalidUnitHandle)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
        if (!holder || !ResolveHandle(holder->settlementId))
        {
            ScheduleUnitFoodSearch(this);
            return;
        }

        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CObject* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        catapult = building ? static_cast<CVXCatapult*>(building->CastTo(g_cvxCatapultClassName)) : nullptr;
        if (!catapult || !catapult->HasFoodSearchDelayElapsed())
        {
            ScheduleUnitFoodSearch(this);
            return;
        }
    }

    if (food)
        return;

    CVXScriptObj* center = catapult ? static_cast<CVXScriptObj*>(catapult) : this;
    const Point32 origin = center->position;
    FoodSupplySearch search;
    search.center = center;
    search.needed = definition->foodRequired;
    search.objectMask = kFoodSupplyFlag;
    search.requester = this;
    search.playerMask = player->supplyMask;
    search.donor = nullptr;
    search.warehouse = nullptr;
    search.wagon = nullptr;
    search.hasEnoughFood = false;

    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || !(settlement->player->diplomacyFlags[player->playerIndex] & kSupplyDiplomacyFlag))
            continue;

        for (unsigned short handle : settlement->areaObjectIds)
        {
            CVXScriptObj* candidate = static_cast<CVXScriptObj*>(ResolveHandle(handle));
            if (!candidate || candidate->GetDistanceToPoint(origin.x, origin.y) > sight + kFoodSearchExtraRadius)
                continue;

            CVXScriptObj* script = static_cast<CVXScriptObj*>(candidate->CastTo(g_scriptObjClassName));
            if ((script->dwFlags & search.playerMask) && search.center->IsInSight(script))
                SelectFoodSupplyCandidate(search, candidate);
        }
        world = g_world;
    }

    Circle circle;
    circle.center.x = origin.x;
    circle.center.y = origin.y;
    circle.radius = sight + kFoodSearchExtraRadius;
    circle.radiusSquared = circle.radius * circle.radius;
    SearchFoodSupplyCells(world, circle, search);

    int received = 0;
    if (search.warehouse && search.warehouse->cur_food)
    {
        received = search.warehouse->TakeResource(search.needed, kFoodResource);
    }
    else if (search.wagon && search.wagon->cargoAmount)
    {
        if (search.needed > search.wagon->cargoAmount)
            search.needed = search.wagon->cargoAmount;
        search.wagon->SetAmount(search.wagon->cargoAmount - search.needed);
        received = search.needed;
    }
    else if (search.donor)
    {
        search.needed = ClampInt(search.needed, 0, search.donor->food / 2);
        search.donor->food -= search.needed;
        search.donor->UpdateFoodAvailabilityFlag();
        received = search.needed;
    }

    if (received)
    {
        food += received;
        UpdateUnitFoodAvailability(this);
    }
    else
    {
        if (catapult)
            catapult->RestartFoodSearchDelay();
        ScheduleUnitFoodSearch(this);
    }

    if (!food && player->playerIndex == g_game->currentPlayer->playerIndex)
        ShowObjectNotification(stl::string("army starving"), stl::string(""), this);
}

bool FoodSupplySearch::VisitObject(CVXMapObj* object)
{
    CObject* castObject = object;
    CVXScriptObj* scriptObject = castObject
        ? static_cast<CVXScriptObj*>(castObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (!(playerMask & scriptObject->dwFlags))
        return true;
    if (!center->IsInSight(scriptObject))
        return true;

    if (object && (object->dwFlags & kBuildingFlag))
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(object);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        CVXWarehouse* candidate = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (!candidate)
            return true;
        if (candidate->cur_food >= needed)
        {
            warehouse = candidate;
            return false;
        }
        if (!warehouse || warehouse->cur_food < candidate->cur_food)
            warehouse = candidate;
        return true;
    }

    castObject = object;
    CVXWagon* candidateWagon = castObject
        ? static_cast<CVXWagon*>(castObject->CastTo(g_cvxWagonClassName)) : nullptr;
    if (candidateWagon)
    {
        if (candidateWagon->cargoType == kFoodResource && (!wagon || wagon->cargoAmount < candidateWagon->cargoAmount))
            wagon = candidateWagon;
        return true;
    }

    if (!hasEnoughFood)
    {
        CVXUnit* candidate = object && (object->dwFlags & kUnitFlag) ? static_cast<CVXUnit*>(object) : nullptr;
        if (!IsNullOrDead(candidate) && candidate->food > 1)
        {
            if (candidate->food >= needed)
            {
                donor = candidate;
                hasEnoughFood = true;
            }
            if (!donor || donor->food < candidate->food)
                donor = candidate;
        }
    }
    return true;
}

int CVXUnit::AttachHero(CVXHero* hero)
{
    MarkLogSection(Handle, hero);
    PrintIndentedDebugLog(hero->GetDebugLog(), "CVXUnit :: AttachHero\n");
    auto& army = hero->army.objectIds;
    if (army.size() == static_cast<unsigned int>(hero->maxarmy) || !hero->IsInSight(this))
    {
        return 0;
    }
    if (FindHandle(army, Handle) != army.end())
    {
        return 1;
    }
    if (attachedHeroId != kInvalidUnitHandle)
    {
        DetachHero();
    }
    attachedHeroId = hero->Handle;
    army.push_back(Handle);
    RecalculateStats();
    if (NeedsVisibleRefresh(this, hero))
    {
        RefreshVisibleObject();
    }
    hero->AddUnitToFormation(this);
    return 1;
}

void CVXUnit::DetachHero()
{
    CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(attachedHeroId));
    if (!hero)
    {
        return;
    }
    MarkLogSection(Handle, hero);
    PrintIndentedDebugLog(hero->GetDebugLog(), "CVXUnit :: DetachHero\n");
    auto& army = hero->army.objectIds;
    const auto member = FindHandle(army, Handle);
    if (member != army.end())
    {
        army.erase(member);
    }
    attachedHeroId = kInvalidUnitHandle;
    RecalculateStats();
    if (NeedsVisibleRefresh(this, hero))
    {
        RefreshVisibleObject();
    }
    hero->RemoveUnitFromFormation(this);
}

CVXHero* CVXUnit::GetHero()
{
    return static_cast<CVXHero*>(ResolveHandle(attachedHeroId));
}

int UpdateLevelFromExperience(int previousExperience, int level, int experience)
{
    if (experience > previousExperience && level < kMaximumUnitLevel)
    {
        const int* threshold = &g_experienceThresholds[level];
        do
        {
            if (*threshold > experience)
                return level;
            ++level;
            ++threshold;
        } while (threshold < &g_levelExperienceTableEndBoundary);
    }
    else if (experience < previousExperience)
    {
        for (; level > 0; --level)
        {
            if (g_experienceThresholds[level - 1] <= experience)
                break;
        }
    }
    return level;
}

int GetLevelFromExperience(int experience)
{
    int level = 1;
    if (experience > 0)
    {
        for (; level < kMaximumUnitLevel; ++level)
        {
            if (g_experienceThresholds[level] > experience)
                break;
        }
    }
    else if (experience < 0 && g_experienceThresholds[0] > experience)
    {
        --level;
    }
    return level;
}

unsigned int GetLevelExperienceThreshold(int level)
{
    return g_experienceThresholds[level - 1];
}

void CVXUnit::RecalculateStats()
{
    if (g_editorMode || IsDead())
    {
        return;
    }
    const int previousMaxHealth = maxhealth;
    RemoveAIUnitStrengthContribution(this);
    const int experienceLevel = LevelForExperience(experience);
    const bool isHero = (dwFlags & kHeroFlag) != 0;
    const int healthPerLevel = isHero ? g_heroHealthPerLevel : g_healthPerLevel;
    maxhealth = (experienceLevel - 1) * healthPerLevel + definition->health;
    minattack = definition->minAttack;
    maxattack = definition->maxAttack;
    defensemelee = definition->meleeDefense;
    defenserange = definition->rangedDefense;
    attackRating = 0;
    range = definition->attackRange;

    CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(attachedHeroId));
    if ((hero || isHero) && strcmp(method.c_str(), "stand_position") == 0)
    {
        CVXHero* formationHero = hero ? hero : static_cast<CVXHero*>(this);
        FormationDefinition* bonuses = formationHero->formObject->formationDefinition;
        attackRating += bonuses->bonusAttack;
        defensemelee += bonuses->bonusDefenceSlash * defensemelee / 100;
        defenserange += bonuses->bonusDefencePierce * defenserange / 100;
        range += bonuses->bonusRange * range / 100;
    }

    UnitBonusStatRecord* bonuses = g_unitBonuses->FindBonus(Handle);
    if (bonuses)
    {
        minattack += bonuses->minAttack;
        maxattack += bonuses->maxAttack;
        defensemelee += bonuses->meleeDefense;
        defenserange += bonuses->rangedDefense;
        maxhealth += bonuses->maxHealth;
    }

    int adjustedExperience = experience + (hero ? hero->lastarmyexpbonus : 0);
    int levelBonus = 0;
    for (unsigned int index = 0; index < GetItemCount(); ++index)
    {
        CVXItem* item = GetItem(index);
        bool duplicate = false;
        for (unsigned int previousIndex = 0; previousIndex < index; ++previousIndex)
        {
            CVXItem* previousItem = GetItem(previousIndex);
            if (item->definition->id == previousItem->definition->id)
            {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
        {
            continue;
        }
        ItemDefinition* itemBonuses = item->definition;
        minattack += itemBonuses->minAttackBonus;
        maxattack += itemBonuses->maxAttackBonus + itemBonuses->minAttackBonus;
        defensemelee += itemBonuses->meleeDefenseBonus;
        defenserange += itemBonuses->rangedDefenseBonus;
        maxhealth += itemBonuses->healthBonus;
        levelBonus += itemBonuses->levelBonus;
        adjustedExperience += itemBonuses->experienceBonus;
    }
    level = LevelForExperience(adjustedExperience) + levelBonus;
    AddAIUnitStrengthContribution(this);
    SetHealth(health * maxhealth / previousMaxHealth);
}

void CVXUnit::AddTrainingExperienceForDamage(const CVXScriptObj* target, int damage)
{
    const int previousExperience = experience;
    int thresholdIndex = FindExperienceThresholdIndex(previousExperience);

    const int trainingStep = g_maxTrain1Level;
    thresholdIndex = thresholdIndex / trainingStep * trainingStep;
    const unsigned int interval =
        static_cast<unsigned int>(g_experienceThresholds[thresholdIndex + trainingStep - (thresholdIndex == 0)]) -
        static_cast<unsigned int>(g_experienceThresholds[thresholdIndex]);
    const unsigned int currentHealth = target->health;
    const unsigned int maximumHealth = target->maxhealth;
    const unsigned int remaining = (currentHealth - static_cast<unsigned int>(damage)) * interval / maximumHealth;
    const unsigned int increment = currentHealth * interval / maximumHealth - remaining;
    AddExperience(static_cast<unsigned int>(previousExperience) + increment, 1);
}

void CVXUnit::AddExperience(unsigned int amount, int notify)
{
    if (static_cast<unsigned int>(experience) == amount)
        return;

    const unsigned int previousLevel = GetLevel();
    experience = static_cast<int>(amount);
    if (notify)
        RecalculateStats();
    unsigned int currentLevel = GetLevel();
    if (currentLevel == previousLevel)
        return;

    UpdateVisibleObject();
    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
    currentLevel = GetLevel();
    if (statistics->highestLevel >= currentLevel)
        return;
    if (!definition->IsDerivedFromName("Military"))
        return;

    const unsigned int playerIndex = player->playerIndex;
    currentLevel = GetLevel();
    statistics = g_game->gameStatistics.GetActivePlayerStatistics(playerIndex);
    statistics->highestLevel = currentLevel;
    statistics = g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex);
    statistics->highestLevelUnit = definition->mapName;
}

unsigned int CVXUnit::SetPath(CVXPath* newPath)
{
    if (!newPath && !path)
    {
        return 0;
    }

    if (formation)
    {
        CVXHero* hero = ResolveUnitHero(attachedHeroId);
        if (hero && Handle == kPathLoggingUnitHandle)
        {
            PrintIndentedDebugLog(GetHeroDebugLog(hero), "CXVUnit :: SetPath - %u\n", newPath);
        }
    }

    delete path;
    path = newPath;
    if (newPath)
    {
        dwFlags |= kHasPathFlag;
        if (spatialCell)
        {
            spatialCell->objectFlags |= kHasPathFlag;
        }
        return kHasPathFlag;
    }

    dwFlags &= ~kHasPathFlag;
    if (spatialCell)
    {
        RecalculateSpatialCellFlags(spatialCell);
    }
    Point32 target;
    Point32* destination = GetTargetPosition(&target);
    return UpdateAIUnitSquadForDestination(this, destination->x, destination->y);
}

unsigned int CVXUnit::GetPathMovementTiming()
{
    return GetDefinitionData()->animations[carryAnimation]->pathMovementTiming;
}

int CVXUnit::ComputeScaledPathMovementTiming()
{
    int scaledTiming = static_cast<int>(
        static_cast<unsigned int>(GetDefinitionData()->animations[carryAnimation]->pathMovementTiming) *
        kUnsignedMovementTimingScale);
    int normalizedTiming = scaledTiming / definition->movementSpeed;
    return static_cast<int>(static_cast<unsigned int>(normalizedTiming) * kSpeedFactorScale) / speedFactor;
}

void CVXUnit::OnAttacked(CHandleObject* attacker)
{
    NotifyAIOfAttack(this, attacker);

    if (CVXHero* hero = FindCommandingHero(this))
    {
        hero->lastAttackerId = Handle;
        hero->lastAttackTime = threadManager->currentTime;
    }

    CVXScriptObj* attackingObject = static_cast<CVXScriptObj*>(attacker);
    if (definition->attackMode == kInterruptibleAttackMode && action == kAttackAnimation &&
        GetDefinitionData()->animations[kAttackAnimation])
    {
        RestartAttackAnimation(this, attackingObject);
    }

    bool isLocalPlayer = static_cast<void*>(player) == static_cast<void*>(g_game->currentPlayer);
    if (isLocalPlayer && player != attackingObject->player)
    {
        ShowObjectNotification("unit attacked", "", this);
    }

    if (method == "capture")
    {
        CVXCmdObject* captureCommand = static_cast<CVXCmdObject*>(GetCommand(0));
        CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(captureCommand->targetObjectId));
        if (target && IsCaptureTarget(target) && target->GetSeparationDistance(this) < kCaptureCancelDistance)
        {
            AddCommand(DispatchCommandBySignatureType(this, "idle", 0), 0);
            RemoveCommand(0);
        }
    }

    CVXScriptObj::OnAttacked(attacker);
}

void CVXUnit::OnScriptFinished(int scriptId, unsigned int result)
{
    unitFlags &= ~kUnitScriptCompletionFlags;
    lastWalkingTime = kUnsetWalkingTime;
    CVXScriptObj::OnScriptFinished(scriptId, result);
}

bool CVXUnit::GiveCommand(CVXCmd* command, int activate)
{
    if (formation)
    {
        CVXHero* hero = ResolveUnitHero(attachedHeroId);
        if (hero)
        {
            if (Handle == kPathLoggingUnitHandle)
            {
                DebugLogSection section;
                section.BeginSection(GetHeroDebugLog(hero));
                section.EndSection();
            }
            PrintIndentedDebugLog(GetHeroDebugLog(hero), "CVXUnit :: GiveCommand - cmd: %s  replaceq: %d\n",
                command->method.c_str(), activate);
        }
    }
    return CVXScriptObj::GiveCommand(command, activate);
}

void CVXUnit::Destroy()
{
    HandleScriptObjectDeath(this);
    if (!g_deferredObjectDestruction)
    {
        DetachHero();
        SetPath(nullptr);
    }
    UnregisterFromAI(this);
    CVXScriptObj::Destroy();
}

void CVXUnit::OnDeath()
{
    HandleScriptObjectDeath(this);
    if (holderId != kInvalidObjectHandle)
    {
        Destroy();
        return;
    }
    g_world->auxiliaryLists->RemoveUnit(this);
    DetachHero();
    SetPath(nullptr);
    UnregisterFromAI(this);
    CVXScriptObj::OnDeath();
}

// Compiler gap: not proven equal to the original (different: 30 of 49 trials agree. First difference: call #1 to 004e9940: stack argument 2 is 0x10020014 in the original, 0x14 in the rebuilt). The game runs the original machine code for this function.
void CVXUnit::SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible)
{
    Point32 previousPosition;
    GetTargetPosition(&previousPosition);
    if (holderId != kInvalidObjectHandle &&
        (newPosition->x != g_invalidPosition.x || newPosition->y != g_invalidPosition.y))
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
        holder->RemoveUnit(Handle);
        holderId = kInvalidObjectHandle;
    }
    CVXScriptObj::SetPosition(newPosition, refreshVisible, updateVisible);
    Point32 currentPosition;
    Point32* target = GetTargetPosition(&currentPosition);
    UpdateAIUnitPosition(this, previousPosition.x, previousPosition.y, target->x, target->y);
}

void CVXUnit::SetPlayer(int playerIndex)
{
    PlayerState* previousPlayer = player;
    unsigned int previousPlayerIndex = previousPlayer ? previousPlayer->playerIndex : ~0u;
    unsigned int savedTracking = g_aiUnitTrackingEnabled;
    bool changingPlayer = previousPlayerIndex != static_cast<unsigned int>(playerIndex);
    if (changingPlayer)
    {
        UnregisterFromAI(this);
        g_aiUnitTrackingEnabled = 0;
    }
    CVXScriptObj::SetPlayer(playerIndex);
    if (!changingPlayer)
    {
        return;
    }

    g_aiUnitTrackingEnabled = savedTracking;
    RegisterPositionedUnitWithAI(this, previousPlayer, player);
    PlayerGameStatistics* statistics = GetPlayerStatistics(playerIndex);
    unsigned int currentLevel = GetLevel();
    if (static_cast<unsigned int>(statistics->highestLevel) < currentLevel)
    {
        currentLevel = GetLevel();
        statistics = GetPlayerStatistics(playerIndex);
        statistics->highestLevel = currentLevel;
        stl::string* unitName = &definition->mapName;
        statistics = GetPlayerStatistics(playerIndex);
        statistics->highestLevelUnit = *unitName;
    }

    ScriptClassDefinition* classDefinition = static_cast<ScriptClassDefinition*>(static_cast<void*>(definition));
    if (classDefinition->IsDerivedFromName("Military"))
    {
        statistics = GetPlayerStatistics(playerIndex);
        ++statistics->unitsProduced;
        PlayerGameStatistics* thresholdStatistics = GetPlayerStatistics(playerIndex);
        statistics = GetPlayerStatistics(playerIndex);
        if (static_cast<unsigned int>(statistics->unitsProduced) >=
            static_cast<unsigned int>(thresholdStatistics->unitsLost))
        {
            thresholdStatistics = GetPlayerStatistics(playerIndex);
            statistics = GetPlayerStatistics(playerIndex);
            unsigned int excess = static_cast<unsigned int>(statistics->unitsProduced) - thresholdStatistics->unitsLost;
            statistics = GetPlayerStatistics(playerIndex);
            if (excess > static_cast<unsigned int>(statistics->maximumUnits))
            {
                statistics = GetPlayerStatistics(playerIndex);
                ++statistics->maximumUnits;
            }
        }
    }
    if (CastTo(g_cvxDruidClassName))
    {
        statistics = GetPlayerStatistics(playerIndex);
        ++statistics->priests;
    }
}

void CVXUnit::SetHealth(int newHealth)
{
    if (newHealth == health)
    {
        return;
    }
    RemoveAIUnitStrengthContribution(this);
    CVXScriptObj::SetHealth(newHealth);
    AddAIUnitStrengthContribution(this);
}

void CVXUnit::ScheduleDamageMagicReset()
{
    ScheduleThread(kDamageMagicResetThread, kDamageMagicResetDelay);
}

void CVXUnit::ClearDamageMagic(ThreadRecord* thread)
{
    damage_magic = kInvalidObjectHandle;
}

int CVXUnit::GetSelectionCircleColor()
{
    if (this == g_conversationSpeaker)
    {
        return GetGreenSelectionCircleColor();
    }

    CVXUnit* hero = static_cast<CVXUnit*>(ResolveHandle(attachedHeroId));
    unsigned int flags = dwFlags;
    if (flags & kSelectionColorFlag)
    {
        if (hero)
        {
            return GetYellowSelectionCircleColor();
        }
        return g_game->GetDefaultSelectionCircleColor();
    }
    if (hero && (hero->dwFlags & kSelectionColorFlag))
    {
        return GetYellowSelectionCircleColor();
    }
    return -1;
}

void CVXUnit::ReadXmlAttributes(void* attributes)
{
    CVXScriptObj::ReadXmlAttributes(attributes);
    username.clear();

    unsigned int storedFlags = kDefaultStoredUnitFlags;
    XmlAttributeReader reader(static_cast<const XmlElement*>(attributes));
    while (reader.HasMore())
    {
        const char* value;
        if (reader.Take("display_name", value))
        {
            username = UnescapeXmlText(value).c_str();
        }
        if (reader.Take("Level", value))
        {
            AddExperience(g_experienceThresholds[ParseInteger(UnescapeXmlText(value).c_str())], 1);
        }
        if (reader.Take("Icon", value))
        {
            SetIcon(this, UnescapeXmlText(value).c_str());
        }
        if (reader.Take("UnitFlags", value))
        {
            storedFlags = ParseInteger(UnescapeXmlText(value).c_str());
        }
        reader.SkipUnknown();
    }

    unitFlags = (unitFlags & kRuntimeUnitFlags) | (storedFlags & kStoredUnitFlags);
    if (!g_editorMode && !g_scriptObjectLifecycleSuppressed && (dwFlags & kOutsideSimulationFlag))
    {
        StopScript(0, 0, 0);
        g_world->auxiliaryLists->RemoveUnit(this);
    }
}

const char* CVXUnit::WriteXmlAttributes(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    if (!username.empty())
    {
        if (const char* error = WriteXmlAttribute(file, "display_name", "%s", username.c_str()))
        {
            return error;
        }
    }
    if (const char* error = WriteXmlAttribute(file, "Level", "%d", GetLevelForExperience(experience)))
    {
        return error;
    }
    if (const char* error = WriteXmlAttribute(file, "UnitFlags", "%d", unitFlags))
    {
        return error;
    }
    if (icon && icon->name.c_str()[0])
    {
        if (const char* error = WriteXmlAttribute(file, "Icon", "%s", icon->name.c_str()))
        {
            return error;
        }
    }
    return CVXScriptObj::WriteXmlAttributes(output);
}

void CVXUnit::Persist(CVXPersistStream* stream)
{
    PersistTagScope unitScope(stream, "Unit");
    CVXScriptObj::Persist(stream);
    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeLong(&speed, "speed");
        stream->SerializeLong(&speedFactor, "speedfactor");
        stream->SerializeLong(&energy, "energy");
        stream->SerializeLong(&user, "user");
        stream->SerializeHandle(&attachedHeroId, "hero");
        stream->SerializeHandle(&damage_magic, "damage_magic");
        stream->SerializeLong(&targetSelectionPenalty, "danger");
        stream->SerializeInt(&targetSelectionPenaltyUpdateTime, "lastdangertime");
        stream->SerializeLong(&repair_rate, "repair_rate");
        stream->SerializeInt(&lastWalkingTime, "firstpathfail");
        stream->SerializeLong(&experience, "experience");
        stream->SerializeLong(&level, "level");
        stream->SerializeLong(&food, "food");
        stream->SerializeHandle(&holderId, "holder");
        stream->SerializeUShort(&squadId, "squad");
        stream->SerializeHandle(&shiptoboard, "shiptoboard");
        stream->SerializeUShort(&carryAnimation, "walkanim");
        stream->SerializeInt(&unitFlags, "dwUnitFlags");
        stream->SerializeInt(&lastAttackTime, "lastattack");
        stream->SerializeInt(&attacks, "attacks");
        stream->SerializeHandle(&foeHandle, "target");
        stream->SerializeUnsignedInt(&forceIdleRequested, "force-idle-anim");
        stream->SerializeString(&username, "username");
    }
    path = static_cast<CVXPath*>(stream->SerializeObject(path, "path", 0));

    unsigned char hasIcon;
    if (!stream->loading)
    {
        if (!icon)
        {
            hasIcon = 0;
            stream->SerializeUChar(&hasIcon, "icons");
            return;
        }
        hasIcon = 1;
        stl::string iconName;
        stream->SerializeUChar(&hasIcon, "icons");
        iconName = icon ? icon->name.c_str() : "";
        stream->SerializeString(&iconName, "icon");
        return;
    }

    formation = nullptr;
    icon = nullptr;
    stream->SerializeUChar(&hasIcon, "icons");
    if (hasIcon)
    {
        stl::string iconName;
        stream->SerializeString(&iconName, "icon");
        if (!icon)
            icon = new ConversationActorIcon;
        icon->name = iconName.c_str();
        icon->portrait = AcquireSharedBitmap(iconName.c_str(), nullptr);
    }
}

int CVXUnit::WriteDebugInfo(void* output)
{
    int error = CVXScriptObj::WriteDebugInfo(output);
    if (error)
        return error;

    CFile* file = static_cast<CFile*>(output);
    char text[1024];
    if (path)
    {
        CVXPathRetry* retryPath = static_cast<CVXPathRetry*>(path);
        int length = 0;
        switch (static_cast<PathDestinationMode>(retryPath->destinationMode))
        {
        case PathDestinationMode::Point:
            length = sprintf(text, "PathType point=(%d,%d)\nMin Range=%d\nRange=%d\n",
                             retryPath->destinationXOrMaximumRange, retryPath->destinationYOrMinimumRange,
                             retryPath->minrange, retryPath->destinationRangeOrTarget);
            break;
        case PathDestinationMode::Object:
            length = sprintf(text, "PathType handle=%d\nMin Range=%d\nRange=%d\n",
                             static_cast<unsigned short>(retryPath->destinationRangeOrTarget),
                             retryPath->destinationYOrMinimumRange, retryPath->destinationXOrMaximumRange);
            break;
        case PathDestinationMode::FormationSample:
            length = sprintf(text, "PathType formation sample\n");
            break;
        case PathDestinationMode::Invalid:
            length = sprintf(text, "PathType invalid\n");
            break;
        }
        if (length)
            file->Write(text, length, nullptr);
    }

    WriteUnitDebugLine(file, text, "hero handle=%d\n", attachedHeroId);
    WriteUnitDebugLine(file, text, "holder handle=%d\n", holderId);
    WriteUnitDebugLine(file, text, "damage magic handle=%d\n", damage_magic);
    WriteUnitDebugLine(file, text, "food=%d\n", food);
    WriteUnitDebugLine(file, text, "squad=%d(%d)\n", (squadId >> SquadIndexShift) & SquadIndexMask,
                       squadId & SquadPlayerMask);
    WriteUnitDebugLine(file, text, "experience=%d\n", experience);
    WriteUnitDebugLine(file, text, "level=%d\n", static_cast<int>(GetLevel()));
    WriteUnitDebugLine(file, text, "unit flags=%x\n", static_cast<unsigned int>(unitFlags));
    WriteUnitDebugLine(file, text, "last attack time=%d\n", lastAttackTime);
    WriteUnitDebugLine(file, text, "target handle=%x\n", foeHandle);
    WriteUnitDebugLine(file, text, "number of attacks=%d\n", attacks);
    WriteUnitDebugLine(file, text, "danger=%d\n", targetSelectionPenalty);
    return 0;
}

void CVXUnit::PlayAnimationSound()
{
    if (action == UnitActionAttack)
        OnAttack();

    unsigned int priority = UnitSoundPriority;
    unsigned int category = UnitSoundCategory;
    bool audible = true;
    if (action == UnitActionWalking)
    {
        // A marching squad makes one common sound, played by its first unit.
        audible = GetSquadOf(*this)->units.objectIds[0] == Handle
            && GetSquadOf(*this)->units.objectIds.size() >= MinimumAudibleSquadSize;
        priority = SquadSoundPriority;
        category = SquadSoundCategory;
    }

    if (audible && Anim >= 0 && Anim < AnimationSoundCount)
    {
        const stl::string& sound = GetSelectionClass()->GetAnimationSound(Anim);
        if (!sound.empty() && IsNearViewport(position) && IsVisibleTo(g_game->currentPlayer))
            g_soundManager->PlaySound(sound.c_str(), priority, category, position.x, position.y, 0, SoundVolume);
    }

    if (action == UnitActionLayerSortLimited && visibleObject && !(unitFlags & UnrestrictedLayerSortFlag))
        LimitLayerSortValues(*visibleObject);

    CVXMapObj::PlayAnimationSound();
}

void CVXUnit::OnAnimationFinished()
{
    if (holderId != InvalidUnitHandle)
        return;
    if (IsDead() && action != LayerSortLimitedAction)
        action = IdleAction;

    switch (action)
    {
    case AttackAction:
        ProcessAttack();
        break;
    case WalkingAction:
        AdvanceAlongPath();
        break;
    case FirstContinuationAction:
    case SecondContinuationAction:
        ContinueActionAnimation();
        break;
    }
    CVXScriptObj::OnAnimationFinished();
}

void CVXUnit::AdvanceAlongPath()
{
    Point32 destination = position;
    EntityResource* animationDefinition = GetDefinitionData();
    int duration = static_cast<int>(
        static_cast<unsigned int>(animationDefinition->animations[carryAnimation]->pathMovementTiming) * 1000u)
        / definition->movementSpeed;
    duration = static_cast<int>(static_cast<unsigned int>(duration) * 100u) / speedFactor;

    if (!path)
        return;

    unsigned int stepDuration = static_cast<unsigned int>(duration);
    if (path->GetNextStep(&destination, &stepDuration))
    {
        if (destination.x == position.x && destination.y == position.y)
            ScheduleAnimationThread(stepDuration);
        else
            StartAnimation(carryAnimation, destination, destination, 0, static_cast<int>(stepDuration));

        path->AdvanceStepCallback(reinterpret_cast<int>(&destination));
        return;
    }

    if (!(unitFlags & kMovingPathRetained))
    {
        SetPath(nullptr);
        return;
    }

    if (static_cast<CVXPathRetry*>(path)->HasReachedDestination())
    {
        if (TestScriptThreadZeroStatus(0))
            SuspendScript(0);
        ResumeScript(0);
    }
}

void CVXUnit::ProcessAttack()
{
    AttackAnimationCommand* command =
        reinterpret_cast<AttackAnimationCommand*>(GetScriptThreadState(0)->context->stackPointer);
    if (command->completion == AttackPending)
    {
        if (!ResolveAttackTarget(command->target))
        {
            command->completion = AttackFailed;
        }
        else
        {
            int animation = ChooseAnimationIndexFromPopulatedRun(GetDefinitionData(), kAttackAnimation);
            CVXScriptObj* target = ResolveAttackTarget(command->target);
            Point32 targetPosition = target->position;
            Point32 sourcePosition = position;
            EntityResource* animationDefinition = GetDefinitionData();
            unsigned int duration =
                (static_cast<unsigned int>(animationDefinition->animations[animation]->totalDuration) * 100u)
                / static_cast<unsigned int>(speedFactor);
            StartAnimation(animation, sourcePosition, targetPosition, 0, static_cast<int>(duration));
            target = ResolveAttackTarget(command->target);
            target->OnAttacked(this);
        }

        if (command->completion == AttackPending)
            return;
    }

    ScriptInterpreter* script = GetScriptThreadState(0)->context;
    ScriptStack& stack = reinterpret_cast<ScriptStack&>(script->stackPointer);
    bool succeeded = false;
    if (command->completion == AttackSucceeded)
        succeeded = IsNullOrDead(ResolveAttackTarget(command->target)) == 0;
    stack.Push(succeeded);
    ResumeScript(0);
    action = kIdleAction;
}

void CVXUnit::SetAttackTarget(const short* targetId)
{
    unsigned short newTarget = static_cast<unsigned short>(*targetId);
    if (foeHandle == newTarget)
        return;
    foeHandle = newTarget;
    attacks = 0;
}

bool CVXUnit::TryAttackTarget(CVXScriptObj* target)
{
    if (!CanAttackTarget(target))
        return false;
    if (GetSeparationDistance(target) > range + kAttackRangeTolerance)
        return false;

    bool alternateProjectile = (target && (target->dwFlags & kAlternateProjectileTarget))
        || (target && target->CastTo(g_cvxShipClassName));
    const stl::string* projectileName = &definition->projectileAnimationName;
    if (alternateProjectile)
    {
        projectileName = &definition->alternateProjectileAnimationName;
        if (*projectileName == "**Invalid**")
            projectileName = &definition->projectileAnimationName;
    }

    int targetHealthDelta = *projectileName != "**Invalid**";
    if (targetHealthDelta)
    {
        auto projectileClass = g_objectClassRegistry->classes.find(stl::string(projectileName->c_str()));
        ScriptClassDefinition* projectileDefinition =
            projectileClass == g_objectClassRegistry->classes.end() ? nullptr : projectileClass->second;
        Point32 launchPosition;
        Point32 impactPosition;
        FindClosestAttackPoints(this, target, &launchPosition, &impactPosition);
        CVXArrowShot* projectile = new CVXArrowShot(
            projectileDefinition, this, target, launchPosition.x, launchPosition.y, impactPosition.x, impactPosition.y);
        projectile->Initialize();
        return true;
    }

    int attackerHealthDelta;
    int attackerEffect = 0;
    int targetEffect = 0;
    CalculateCombatDamage(this, target, &attackerHealthDelta, &targetHealthDelta, &attackerEffect, &targetEffect, 0);

    if (attackerEffect)
    {
        CVXMapObj* effect;
        g_objectClassRegistry->CreateObject(reinterpret_cast<ScriptClassDefinition*>(attackerEffect), &effect);
        CVXFeedback* feedback = effect ? static_cast<CVXFeedback*>(effect->CastTo(kFeedbackRuntimeClassName)) : nullptr;
        if (feedback)
            feedback->FollowObject(this);
    }

    CVXUnit* targetUnit = target && (target->dwFlags & kUnitObject) ? static_cast<CVXUnit*>(target) : nullptr;
    if (targetEffect)
    {
        CVXMapObj* effect;
        g_objectClassRegistry->CreateObject(reinterpret_cast<ScriptClassDefinition*>(targetEffect), &effect);
        CVXFeedback* feedback = effect ? static_cast<CVXFeedback*>(effect->CastTo(kFeedbackRuntimeClassName)) : nullptr;
        if (feedback)
            feedback->FollowObject(targetUnit);
    }

    int experienceBonus = 0;
    if (targetUnit)
    {
        if ((dwFlags & kTrainingCombat) && (targetUnit->dwFlags & kTrainingCombat))
        {
            int trainingLevel = UpdateLevelFromExperience(0, 1, experience);
            int levelInterval = g_maxTrain1Level;
            trainingLevel = (trainingLevel / levelInterval) * levelInterval;
            unsigned int thresholdRange = static_cast<unsigned int>(
                g_experienceThresholds[trainingLevel - (trainingLevel == 0) + levelInterval])
                - static_cast<unsigned int>(g_experienceThresholds[trainingLevel]);
            unsigned int adjustedExperience =
                (static_cast<unsigned int>(targetUnit->health) + static_cast<unsigned int>(targetHealthDelta))
                * thresholdRange / static_cast<unsigned int>(targetUnit->maxhealth);
            unsigned int currentExperience = static_cast<unsigned int>(targetUnit->health)
                * thresholdRange / static_cast<unsigned int>(targetUnit->maxhealth);
            AddExperience(static_cast<unsigned int>(experience) + currentExperience - adjustedExperience, 1);
        }
        else if (targetHealthDelta < 0)
        {
            g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex)->damageInflicted -= targetHealthDelta;
            g_game->gameStatistics.GetActivePlayerStatistics(targetUnit->player->playerIndex)->damageTaken
                -= targetHealthDelta;
        }

        bool eligibleForExperience = true;
        if (g_game->savedGameActionsEnabled)
        {
            int targetLevel = UpdateLevelFromExperience(0, 1, targetUnit->experience);
            int attackerLevel = UpdateLevelFromExperience(0, 1, experience);
            eligibleForExperience = attackerLevel - targetLevel < 20;
        }
        if (eligibleForExperience)
            experienceBonus = static_cast<int>(targetUnit->GetLevel()) / g_levelExperienceDivider + 1;
    }

    int targetBaseHealth = target->definition->health;
    int targetPlayer = target->player->playerIndex;
    if (target->AddHealth(targetHealthDelta))
    {
        ++g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex)->unitsKilled;
        g_game->gameStatistics.GetActivePlayerStatistics(player->playerIndex)->killHealths += targetBaseHealth;
        g_game->gameStatistics.GetActivePlayerStatistics(targetPlayer)->dieHealths += targetBaseHealth;
        if (targetUnit)
        {
            int modifier = player->experienceModifier;
            int gainedExperience = experienceBonus;
            if (modifier > 0)
            {
                int extraExperience = (modifier / 100) * gainedExperience;
                int remainder = modifier % 100;
                if (remainder > 0 && g_game->randomGenerators[0].NextInt(0, 99) < remainder)
                    gainedExperience += gainedExperience;
                gainedExperience += extraExperience;
            }
            else if (g_game->randomGenerators[0].NextInt(0, 99) < -modifier)
            {
                gainedExperience = 0;
            }

            AddExperience(static_cast<unsigned int>(experience) + static_cast<unsigned int>(gainedExperience), 1);
            CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(attachedHeroId));
            if (hero)
                hero->AddArmyExperience(gainedExperience);
        }
        NotifyKillScripts(target);
    }

    AddHealth(attackerHealthDelta);
    unitFlags &= ~kAttackFlagToClear;
    return true;
}

void CVXUnit::OnAttack()
{
    AttackAnimationCommand* command =
        reinterpret_cast<AttackAnimationCommand*>(GetScriptThreadState(0)->context->stackPointer);
    command->completion = TryAttackTarget(ResolveAttackTarget(command->target)) ? AttackSucceeded : AttackFailed;
    ++attacks;
    lastAttackTime = g_game->commandTime;
}

void CVXUnit::ContinueActionAnimation()
{
    TimedActionCommand* command =
        reinterpret_cast<TimedActionCommand*>(GetScriptThreadState(0)->context->stackPointer);
    int category = action == kForagingAction ? kForagingAnimation : kOtherActionAnimation;
    if (!GetDefinitionData())
        return;

    if (GetDefinitionData()->animations[category])
    {
        int chance = action == kForagingAction ? kForagingAnimationChance : kOtherAnimationChance;
        int animation = action == kForagingAction
            ? ChooseAnimationIndexFromPopulatedRun(GetDefinitionData(), category) : category;
        int duration = GetDefinitionData()->animations[animation]->totalDuration;
        if (duration <= command->remainingDuration)
        {
            unsigned int delay = 0;
            do
            {
                if (carryAnimation == 0)
                {
                    if (g_game->randomGenerators[0].NextInt(1, chance) == 1 || forceIdleRequested)
                    {
                        forceIdleRequested = 0;
                        int usedDuration = StartAnimation(animation, position, g_invalidPosition, delay, 0);
                        command->remainingDuration -= usedDuration;
                        return;
                    }
                }
                delay += kAnimationDelayStep;
            }
            while (delay <= static_cast<unsigned int>(command->remainingDuration - duration));
        }
    }

    if (command->remainingDuration > 0)
    {
        ScheduleAnimationThread(command->remainingDuration);
        command->remainingDuration = 0;
        return;
    }
    if (TestScriptThreadZeroStatus(0) == 0)
        ResumeScript(0);
    action = kIdleAction;
}

Point32* CVXUnit::GetTargetPosition(Point32* output)
{
    if (holderId == kNoHandle)
    {
        *output = position;
        return output;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
    if (settlement)
    {
        settlement->GetPosition(output);
    }
    else
    {
        holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
        CVXShip* ship = holder->GetShip();
        *output = ship->position;
    }
    return output;
}

int CVXUnit::EnterHolder(unsigned int newHolderId, int argument)
{
    Point32 previousPosition;
    GetTargetPosition(&previousPosition);
    if (holderId != kNoHandle)
    {
        CVXHolder* previousHolder = static_cast<CVXHolder*>(ResolveHandle(holderId));
        if (previousHolder)
            previousHolder->RemoveUnit(Handle);
    }

    CVXHolder* newHolder = static_cast<CVXHolder*>(ResolveHandle(newHolderId));
    int entered = newHolder->AddUnit((newHolderId & 0xffff0000u) | Handle, argument);
    if (!entered)
        return entered;

    DeleteThread(kHolderMovementThread);
    action = kIdleAction;
    SetPath(nullptr);
    if (visibleObject)
        static_cast<CVXVisibleEntity*>(visibleObject)->InvalidateView();
    StopAnimation();
    holderId = static_cast<unsigned short>(newHolderId);
    Point32 currentPosition;
    Point32* resolvedPosition = GetTargetPosition(&currentPosition);
    UpdateAIUnitPosition(this, previousPosition.x, previousPosition.y, resolvedPosition->x, resolvedPosition->y);
    currentPosition = {-1, -1};
    SetPosition(&currentPosition, 1, 1);
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(newHolder->settlementId));
    definition->RunOnEnterScript(this, settlement);
    return entered;
}

int CVXUnit::ExitHolder(int x, int y)
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(holderId));
    unsigned int now = threadManager->currentTime;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
    if (settlement)
    {
        unsigned int previousExit = settlement->lastexited;
        unsigned int exitInterval = settlement->exitinterval;
        if (now < previousExit + exitInterval)
            return exitInterval - previousExit + now;

        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        if (warehouse)
        {
            int deficit = definition->foodRequired - food;
            food += warehouse->TakeResource(deficit, kFoodResource);
            UpdateInitialFoodAvailability(this);
        }
    }

    if (food == 0)
        ScheduleUnitFoodSearch(this);

    Point32 destination;
    if (ResolveHandle(holder->settlementId))
    {
        CVXSettlement* destinationSettlement =
            static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        CVXBuilding* building =
            static_cast<CVXBuilding*>(ResolveHandle(destinationSettlement->centralBuildingId));
        Point32 approachPoint;
        destination = *building->GetApproachPoint(&approachPoint, definition->usesWaterApproach, x, y);
    }
    else
    {
        destination = {x, y};
    }

    SetPosition(&destination, 1, 1);
    if (settlement)
        settlement->lastexited = now;
    if (visibleObject)
        static_cast<CVXVisibleObj*>(visibleObject)->lastTranslucentTime = g_game->commandTime;
    return 0;
}

void CVXUnit::LeaveFormation()
{
    if (!formation)
        return;

    formation->pathResetOption->RemoveUnit(this);
    if (formation)
    {
        delete formation;
        formation = nullptr;
    }
}

void CVXUnit::GetBaseAndAdjustedMovementSpeed(int* baseSpeed, int* adjustedSpeed)
{
    EntityResource* animationDefinition = GetDefinitionData();
    *baseSpeed = animationDefinition->animations[carryAnimation]->pathMovementTiming;

    animationDefinition = GetDefinitionData();
    int numerator = static_cast<int>(
        static_cast<unsigned int>(animationDefinition->animations[carryAnimation]->pathMovementTiming)
        * kMovementTimingScale);
    int normalizedTiming = numerator / definition->movementSpeed;
    int scaledTiming = static_cast<int>(
        static_cast<unsigned int>(speedFactor) * static_cast<unsigned int>(normalizedTiming));
    *adjustedSpeed = scaledTiming / kPercentageScale;
}

void CVXUnit::RemoveFromGame()
{
    SetPosition(&g_invalidPosition, 1, 1);
    g_world->auxiliaryLists->RemoveUnit(this);
    ClearCommands(false);
    StopAnimation();
    RemoveCommand(0);
    SetPath(nullptr);
    UnregisterFromAI(this);
    CVXScriptObj::RemoveFromGame();
}

void CVXUnit::AddToGame()
{
    CVXScriptObj::AddToGame();
    g_world->auxiliaryLists->AddUnit(this);
}

unsigned int CVXUnit::ExtractEditorPropertyFlag()
{
    return (dwFlags >> kEditorPropertyShift) & 1u;
}

int HaveMatchingUnitAttachmentKeys(const CVXUnit* first, const CVXUnit* second)
{
    return first->formation && second->formation &&
        first->formation->pathResetOption == second->formation->pathResetOption;
}

void CVXUnit::Initialize()
{
    RecalculateStats();
    CVXScriptObj::Initialize();
}

void CVXUnit::UpdateFoodAvailabilityFlag()
{
    UpdateInitialFoodAvailability(this);
}

UnitFeeder::UnitFeeder()
    : feedingBuckets(), currentQuant(0), foodUpdateBucket(0), healthUpdateBucket(0),
      registeredUnitCount(0), nextTick(0)
{
    int value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "FeedinQuantIvl", &value);
    g_unitFeederTickInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "DropFoodByOneIvl", &value);
    g_foodConsumptionInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "HealthDropIvl", &value);
    g_unitHealthUpdateInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "HealthDecrease", &value);
    g_unitHealthUpdateAmount = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "HealthInHolderFactor", &value);
    g_suppliedHealthRecoveryMultiplier = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "HealthDropBoundPercent", &value);
    g_starvationHealthFloorPercent = value < 0 ? 0 : (value > kPercentageScale ? kPercentageScale : value);
    g_gameplayConfiguration->ReadInteger("GamePlay", "FoodSearchFreq", &value);
    g_foodSearchInterval = value;
    g_gameplayConfiguration->ReadInteger("GamePlay", "FoodSearchFreqVar", &value);
    g_foodSearchIntervalVariation = value;

    int quantum = g_unitFeederTickInterval;
    unsigned int foodPeriod = static_cast<int>(
        static_cast<unsigned int>(g_foodConsumptionInterval) + static_cast<unsigned int>(quantum) - 1) / quantum;
    unsigned int healthPeriod = static_cast<int>(
        static_cast<unsigned int>(g_unitHealthUpdateInterval) + static_cast<unsigned int>(quantum) - 1) / quantum;
    g_foodConsumptionPeriodTicks = foodPeriod;
    g_unitHealthUpdatePeriodTicks = healthPeriod;
    unsigned int period = CalculateFeedingBucketCount(foodPeriod, healthPeriod);
    g_unitFeederBucketCount = period;
    feedingBuckets.resize(period);
}

void UnitFeeder::AddUnit(CVXUnit* unit)
{
    ++registeredUnitCount;

    const ScriptClassDefinition* definition = unit->definition;
    const int entryCount = definition->feedingEntries;
    if (!definition->foodConsumptionEnabled || entryCount <= 0)
        return;

    for (const stl::list<CVXUnit*>& bucket : feedingBuckets)
    {
        if (stl::find(bucket.begin(), bucket.end(), unit) != bucket.end())
            return;
    }

    unsigned int bucketIndex = 0;
    unsigned int smallestSize = static_cast<unsigned int>(-1);
    for (unsigned int index = 0; index < feedingBuckets.size(); ++index)
    {
        const unsigned int size = feedingBuckets[index].size();
        if (size < smallestSize)
        {
            smallestSize = size;
            bucketIndex = index;
        }
    }

    // Spread the unit's meals evenly over the feeding cycle.
    const unsigned int bucketStep = g_unitFeederBucketCount / entryCount;
    for (int entry = 0; entry < entryCount; ++entry)
    {
        feedingBuckets[bucketIndex].push_back(unit);
        bucketIndex = (bucketIndex + bucketStep) % g_unitFeederBucketCount;
    }
}

void UnitFeeder::RemoveUnit(CVXUnit* unit)
{
    if (registeredUnitCount != 0)
    {
        --registeredUnitCount;
    }
    if (!unit->definition->foodConsumptionEnabled)
    {
        return;
    }

    unsigned int remaining = unit->definition->feedingEntries;
    for (auto& bucket : feedingBuckets)
    {
        auto current = bucket.begin();
        while ((current = stl::find(current, bucket.end(), unit)) != bucket.end())
        {
            current = bucket.erase(current);
            if (--remaining == 0)
            {
                unit->DeleteThread(FoodSearchThreadId);
                return;
            }
        }
    }
}

int __stdcall ConsumeUnitFood(CVXUnit* unit)
{
    if (unit->definition->foragingFoodRecovery != kForagingDisabled)
    {
        char researchPath[256];
        sprintf(researchPath, "/%s/Player%d/Foraging", g_game->name.c_str(), unit->player->playerIndex + 1);
        bool researched = g_environment->GetString(researchPath) == "researched";
        if (researched)
        {
            int recoveredFood = static_cast<int>(static_cast<unsigned int>(unit->food) +
                static_cast<unsigned int>(unit->definition->foragingFoodRecovery));
            unit->food = recoveredFood;
            unit->food = ClampUnitValue(recoveredFood, 0, unit->definition->foodRequired);
        }
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
    if (holder)
    {
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
        if (settlement)
        {
            CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            if (warehouse && warehouse->TakeResource(1, kFoodResourceIndex))
            {
                CountUnitFoodConsumed(*settlement->player);
                return 0;
            }
        }
    }

    if (unit->food != 0)
    {
        CountUnitFoodConsumed(*unit->player);
        if (--unit->food != 0)
            return 0;

        if (!CastHandleObject(unit, g_cvxShipClassName))
        {
            int variation = g_game->randomGenerators[0].NextInt(0, g_foodSearchIntervalVariation);
            unit->ScheduleThread(kFoodSearchThread,
                static_cast<unsigned int>(variation) + static_cast<unsigned int>(g_foodSearchInterval));
        }
        unit->UpdateFoodAvailabilityFlag();
        return 1;
    }

    if (!holder)
        return 0;

    CVXWagon* wagon = FindFoodWagon(*holder);
    if (wagon)
    {
        wagon->SetAmount(wagon->cargoAmount - 1);
        CountUnitFoodConsumed(*unit->player);
    }
    return 0;
}

int __stdcall UpdateUnitHealth(CVXUnit* unit)
{
    CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
    int nextHealth;
    if (unit->food == 0 && unit->definition->foragingFoodRecovery == kForagingDisabled)
    {
        bool supplied = false;
        if (holder)
        {
            CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(holder->settlementId));
            if (settlement)
            {
                CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
                supplied = warehouse && warehouse->resourceValues[kFoodResourceIndex] != 0;
            }

            if (!supplied)
                supplied = FindFoodWagon(*holder) != nullptr;
        }

        if (supplied)
        {
            nextHealth = GetRecoveredUnitHealth(*unit, g_suppliedHealthRecoveryMultiplier);
        }
        else
        {
            int healthFloor = static_cast<int>(static_cast<unsigned int>(g_starvationHealthFloorPercent) *
                static_cast<unsigned int>(unit->maxhealth)) / kPercentScale;
            if (unit->health <= healthFloor || !unit->IsFeedingEnabled())
                return 1;

            int maximumHealth = unit->maxhealth;
            int decrement = g_unitHealthUpdateAmount;
            healthFloor = static_cast<int>(static_cast<unsigned int>(maximumHealth) *
                static_cast<unsigned int>(g_starvationHealthFloorPercent)) / kPercentScale;
            nextHealth = static_cast<int>(static_cast<unsigned int>(unit->health) -
                static_cast<unsigned int>(decrement));
            nextHealth = ClampUnitValue(nextHealth, healthFloor, maximumHealth);
        }
    }
    else
    {
        CVXDruid* druid = static_cast<CVXDruid*>(CastHandleObject(unit, g_cvxDruidClassName));
        if (druid && ResolveHandle(druid->sacrifice_handle))
            return 1;

        int recoveryMultiplier = holder ? g_suppliedHealthRecoveryMultiplier : 1;
        nextHealth = GetRecoveredUnitHealth(*unit, recoveryMultiplier);
    }

    unit->SetHealth(nextHealth);
    return 1;
}

void UnitFeeder::BalanceAdjacentBuckets(unsigned int index)
{
    auto* larger = &feedingBuckets[index];
    auto* smaller = &feedingBuckets[(index + 1u) % g_unitFeederBucketCount];
    unsigned int largerCount = larger->size();
    unsigned int smallerCount = smaller->size();
    if (largerCount < smallerCount)
    {
        stl::swap(largerCount, smallerCount);
        stl::swap(larger, smaller);
    }

    int transfers = static_cast<int>(largerCount - smallerCount) / 2;
    for (; transfers > 0; --transfers)
    {
        smaller->push_back(larger->front());
        larger->pop_front();
    }
}

unsigned int UnitFeeder::Advance()
{
    nextTick += g_unitFeederTickInterval;
    currentQuant = (currentQuant + 1u) % g_unitFeederBucketCount;
    for (unsigned int remaining = g_unitFeederBucketCount / g_foodConsumptionPeriodTicks; remaining != 0; --remaining)
    {
        BalanceAdjacentBuckets(foodUpdateBucket);
        for (CVXUnit* unit : feedingBuckets[foodUpdateBucket])
        {
            ConsumeUnitFood(unit);
        }
        foodUpdateBucket = (foodUpdateBucket + 1u) % g_unitFeederBucketCount;
    }

    unsigned int remaining = g_unitFeederBucketCount / g_unitHealthUpdatePeriodTicks;
    unsigned int quotient = remaining;
    for (; remaining != 0; --remaining)
    {
        for (CVXUnit* unit : feedingBuckets[healthUpdateBucket])
        {
            UpdateUnitHealth(unit);
        }
        unsigned int nextBucket = healthUpdateBucket + 1u;
        quotient = nextBucket / g_unitFeederBucketCount;
        healthUpdateBucket = nextBucket % g_unitFeederBucketCount;
    }
    return quotient;
}

void UnitFeeder::Persist(CVXPersistStream* stream)
{
    PersistTagScope feederSection(stream, "Feeder");
    stream->SerializeInt(&currentQuant, "curr_quant");
    stream->SerializeInt(&foodUpdateBucket, "cf_quant");
    stream->SerializeInt(&healthUpdateBucket, "ch_quant");
    stream->SerializeInt(&nextTick, "next_tick");
    stream->SerializeInt(&registeredUnitCount, "total_unit_count");
    if (!stream->loading)
    {
        for (auto& bucket : feedingBuckets)
        {
            PersistFeedingBucket(bucket, stream);
        }
        return;
    }

    for (unsigned int remaining = g_unitFeederBucketCount; remaining != 0; --remaining)
    {
        stl::list<CVXUnit*> bucket;
        PersistFeedingBucket(bucket, stream);
        feedingBuckets[g_unitFeederBucketCount - remaining] = bucket;
    }
}

void __stdcall ScheduleUnitFoodSearch(CVXUnit* unit)
{
    ScheduleFoodSearch(unit);
}

int IsLivingUnit(CVXMapObj* object)
{
    return object && (object->dwFlags & kUnitObjectFlag) && !static_cast<CVXUnit*>(object)->IsDead();
}

void RegisterUnitWithAI(CVXUnit* unit)
{
    if (g_editorMode || !g_aiEnabled || IsExcludedFromAI(unit))
        return;

    if (g_globalAI)
    {
        if (CVXShip* ship = AsShip(unit))
            RegisterShipInRegion(ship);
    }

    if (!unit->player)
        return;

    if (!g_globalAI)
    {
        QueueUnitUntilAIStarts(unit);
        return;
    }

    if (!g_aiUnitTrackingEnabled)
        return;

    if (!unit->squadId)
        unit->player->army->RegisterUnit(unit);

    const unsigned short region = GetObjectGaika(unit);
    if (region)
        g_globalAI->GetGaika(region)->UpdatePlayerVisibility();
}

void CVXUnit::UnregisterFromAI(CVXUnit* unit)
{
    if (!g_aiUnitTrackingEnabled || (unit->dwFlags & AITrackingDisabledFlag)
        || unit->GetUnitFlags(AIExcludedUnitFlag) || !unit->player || !unit->squadId)
        return;

    unit->player->army->UnregisterUnit(unit);

    if (g_globalAI)
    {
        if (CVXUnit* ship = CastToShip(unit))
            RemoveShipFromRegion(*ship);
    }

    const unsigned int regionIndex = GetObjectGaika(unit);
    if (static_cast<unsigned short>(regionIndex))
    {
        GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionIndex) : nullptr;
        region->UpdatePlayerVisibility();
    }
}

void CVXUnit::NotifyAIOfAttack(CVXUnit* unit, const CHandleObject* attacker)
{
    if (!g_aiUnitTrackingEnabled || IsNullOrDead(unit) || (unit->dwFlags & kSkipAITrackingFlag)
        || unit->GetUnitFlags(kAIExcludedUnitFlag))
        return;

    ArmySquad* squad = GetUnitSquad(unit);
    unsigned int now = g_game->commandTime;
    if (!squad || squad->lastFight == now)
        return;
    squad->lastFight = now;
    squad->lastAttackerId = attacker->Handle;

    if (!g_globalAI || !squad->sourceGaika || !squad->gaikaIn || squad->gaikaIn == squad->sourceGaika)
        return;

    unsigned short destination = squad->GetAssignmentType();
    if (!destination)
        destination = squad->destinationGaika;
    if (destination && destination != squad->gaikaIn && destination != squad->sourceGaika)
        g_globalAI->RecordMaika(squad->sourceGaika, destination, squad->gaikaIn);
}

void RegisterPositionedUnitWithAI(CVXUnit* unit)
{
    if (!g_aiUnitTrackingEnabled || (unit->dwFlags & kExcludedFromAIFlag) ||
        unit->GetUnitFlags(kExcludedFromAIUnitFlag))
        return;

    Point32 position;
    unit->GetTargetPosition(&position);
    if (position.x >= 0 && position.y >= 0)
        RegisterUnitWithAI(unit);
}

// Compiler gap: not proven equal to the original (different: 52 of 270 trials agree. First difference: return value: original 0xd, rebuilt 0x0 (the original is void in effect: EAX holds leftovers, read only by ). The game runs the original machine code for this function.
unsigned int UpdateAIUnitPosition(CVXUnit* unit, int oldX, int oldY, int newX, int newY)
{
    if (!g_aiUnitTrackingEnabled || IsNullOrDead(unit) || (unit->dwFlags & kAiTrackingExcludedMapFlag))
        return 0;
    if (unit->GetUnitFlags(kAiTrackingExcludedUnitFlag) || !unit->player)
        return 0;
    if (!unit->squadId)
    {
        RegisterUnitWithAI(unit);
        return 0;
    }
    if (IsSameAiCell(oldX, oldY, newX, newY))
        return 0;

    const unsigned short oldGaika = FindGaikaAt(oldX, oldY);
    const unsigned short newGaika = FindGaikaAt(newX, newY);
    ArmySquad* squad = GetUnitSquad(unit);
    const bool followsSquad = squad && unit->holderId == kInvalidHandle;
    const unsigned short targetGaika = followsSquad ? squad->destinationGaika : newGaika;
    const bool wasLeader = squad && squad->GetLeader() == unit;
    const unsigned short previousSquadId = unit->squadId;
    AssignUnitToSquad(unit, targetGaika);

    if (g_globalAI && oldGaika != newGaika && previousSquadId == unit->squadId && wasLeader)
        MoveSquadToGaika(unit->squadId, oldGaika, newGaika);

    if (CVXShip* ship = static_cast<CVXShip*>(unit->CastTo(g_cvxShipClassName)))
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(ship->holderId));
        stl::deque<unsigned short>& passengers = holder->containedUnits.objectIds;
        for (stl::deque<unsigned short>::iterator handle = passengers.begin(); handle != passengers.end(); ++handle)
            UpdatePassengerPosition(static_cast<CVXUnit*>(ResolveHandle(*handle)), oldX, oldY, newX, newY);
    }

    if (oldGaika != newGaika)
    {
        UpdateGaikaVisibility(oldGaika);
        UpdateGaikaVisibility(newGaika);
    }
    return 0;
}

int UpdateAIUnitSquadForDestination(CVXUnit* unit, unsigned int x, unsigned int y)
{
    if (!g_aiUnitTrackingEnabled)
        return 0;
    int availability = IsNullOrDead(unit);
    if (availability)
        return availability;
    if (unit->dwFlags & kExcludedAIMapFlag)
        return 0;
    unsigned int flags = unit->GetUnitFlags(kExcludedAIUnitFlag);
    if (flags)
        return flags;
    if (!unit->squadId || !unit->player)
        return 0;

    unsigned int region = g_globalAI ? CVXGlobalAI::GetGaikaAtPosition(x, y) : 0;
    return reinterpret_cast<int>(AssignUnitToSquad(unit, region));
}

void RefreshAIUnitSquad(CVXUnit* unit)
{
    if (!g_aiUnitTrackingEnabled || IsNullOrDead(unit))
        return;
    if (unit->dwFlags & kAiTrackingExcludedMapFlag)
        return;
    if (unit->GetUnitFlags(kAiTrackingExcludedUnitFlag) || !unit->player)
        return;
    ArmySquad* squad = GetUnitSquad(unit);
    if (squad)
    {
        AssignUnitToSquad(unit, squad->destinationGaika);
        return;
    }
    unsigned int region = GetObjectGaika(unit);
    AssignUnitToSquad(unit, region);
}

void RemoveAIUnitStrengthContribution(CVXUnit* unit)
{
    if (!g_aiUnitTrackingEnabled || (unit->dwFlags & kStrengthExcludedObjectFlag) || unit->GetUnitFlags(kCaptureTargetUnitFlag))
        return;
    ArmySquad* squad = GetUnitSquad(unit);
    if (!squad)
        return;
    // Strength is kept as a 16-bit quantity.
    unsigned int strength = static_cast<unsigned short>(CalculateUnitStrengthById(unit->Handle));
    squad->evaluation -= strength;
    CVXArmy* army = unit->player->army;
    if (IsPeacefulOrAnimal(unit))
        army->CivEval -= strength;
    else
        army->MilEval -= strength;
}

void AddAIUnitStrengthContribution(CVXUnit* unit)
{
    if (!g_aiUnitTrackingEnabled || (unit->dwFlags & kStrengthExcludedObjectFlag) || unit->GetUnitFlags(kCaptureTargetUnitFlag))
        return;
    ArmySquad* squad = GetUnitSquad(unit);
    if (!squad)
        return;
    // Strength is kept as a 16-bit quantity.
    unsigned int strength = static_cast<unsigned short>(CalculateUnitStrengthById(unit->Handle));
    squad->evaluation += strength;
    CVXArmy* army = unit->player->army;
    if (IsPeacefulOrAnimal(unit))
        army->CivEval += strength;
    else
        army->MilEval += strength;
}

int HasTrainingCommand(CVXScriptObj* object)
{
    const unsigned int commandCount = object->GetCommandCount();
    for (unsigned int index = 0; index < commandCount; ++index)
    {
        CVXCmd* command = object->GetCommand(index);
        if (command->method == "train" || command->method == "waitarmytrain" || command->method == "unittrain")
            return 1;
    }
    return 0;
}
