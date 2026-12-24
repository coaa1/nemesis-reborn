#include "game/Formation.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "game/Command.h"
#include "game/FormationLibrary.h"
#include "game/Gate.h"
#include "game/Hero.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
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

enum FormationUnitSelection
{
    AllFormationUnits,
    AssignedFormationUnits,
    PendingFormationUnits
};

const int FormationGroupCount = 4;
const int UnplacedFormationCoordinate = -1;

class FormationLayoutLogScope
{
public:
    explicit FormationLayoutLogScope(DebugLogOutput* output)
    {
        section.BeginSection(output);
    }

    ~FormationLayoutLogScope()
    {
        section.EndSection();
    }

private:
    DebugLogSection section;
};

void ExtractUnitsForReassignment(
    CVXFormObj& formation, stl::vector<CVXUnit*>& units, stl::list<FormationEntry*>& slots)
{
    for (FormationEntry* entry : formation.unitEntries)
    {
        CVXUnit* unit = entry->GetAssignedUnit();
        units.push_back(unit);
        slots.push_back(entry);
        unit->formation = nullptr;
        entry->unitType = unit->GetSelectionClass();
    }
    formation.unitEntries.clear();
}

const int BlockedCell = (-2147483647 - 1);
const int UnreachableCell = 2147483647;
const int CellSize = 16;
const int StraightStepCost = 65536;
const int DiagonalStepCost = 92681;
const int UnselectedCoordinate = -7;

enum FormationGroup
{
    PerimeterGroup = 0,
    CenterGroup = 1,
    LeftFlankGroup = 2,
    RightFlankGroup = 3
};

const unsigned char FormationListDestroyed = 1;
const int GateSearchRadius = 1600;

void ExpandFormationBounds(Rect32& bounds, Rect32& addition)
{
    if (addition.IsEmpty())
    {
        return;
    }
    if (bounds.IsEmpty())
    {
        bounds = addition;
        return;
    }
    bounds.left = stl::min(bounds.left, addition.left);
    bounds.top = stl::min(bounds.top, addition.top);
    bounds.right = stl::max(bounds.right, addition.right);
    bounds.bottom = stl::max(bounds.bottom, addition.bottom);
}

void SetJitteredFormationPosition(FormationEntry* entry, int centerX, int centerY, int jitter)
{
    const int range = static_cast<int>(static_cast<unsigned int>(jitter) * 2u);
    const int offsetX = g_game->randomGenerators[0].NextInt(0, range);
    entry->x = static_cast<int>(static_cast<unsigned int>(offsetX) + centerX - jitter);
    const int offsetY = g_game->randomGenerators[0].NextInt(0, range);
    entry->y = static_cast<int>(static_cast<unsigned int>(centerY) - jitter + offsetY);
    const unsigned int x = entry->x;
    const unsigned int y = entry->y;
    const int distanceSquared = static_cast<int>(x * x + y * y);
    if (g_formationMaxDistanceSquared < distanceSquared)
    {
        g_formationMaxDistanceSquared = distanceSquared;
    }
}

int MaximumFormationRadius(const stl::list<FormationEntry*>& entries)
{
    int maximum = 0;
    for (FormationEntry* entry : entries)
    {
        int radius = entry->unitType->formationRadiusOverride;
        if (radius < 0)
            radius = entry->unitType->formationRadius;
        if (radius > maximum)
            maximum = radius;
    }
    return maximum;
}

void PlaceJitteredEntry(FormationEntry* entry, int x, int y, int jitter)
{
    entry->x = g_game->randomGenerators[0].NextInt(0, jitter * 2) + x - jitter;
    entry->y = g_game->randomGenerators[0].NextInt(0, jitter * 2) + y - jitter;
    int distanceSquared = entry->x * entry->x + entry->y * entry->y;
    if (g_formationMaxDistanceSquared < distanceSquared)
        g_formationMaxDistanceSquared = distanceSquared;
}

enum
{
    RatioPercentScale = 100,
    FirstRatioDivisorScale = 50,
    SecondRatioDivisorScale = 250
};

enum
{
    InvalidFormationCoordinate = -1,
    MinimumCollisionRadius = 1024,
    InvalidGateHandle = 65535
};

DebugLogOutput* FormationLog(CVXHero* hero)
{
    return reinterpret_cast<DebugLogOutput*>(hero->log);
}

class FormationLogSection
{
public:
    explicit FormationLogSection(DebugLogOutput* log)
    {
        section.BeginSection(log);
    }

    ~FormationLogSection()
    {
        section.EndSection();
    }

private:
    DebugLogSection section;
};

int FormationRadius(CVXFormObj& formation)
{
    if (!formation.unitEntries.empty() && formation.formationRadius != 0)
        return formation.formationRadius;
    return formation.owner->definition->stepLength;
}

constexpr unsigned int FormationCellShift = 4;
constexpr int FormationCellSize = 1 << FormationCellShift;
constexpr unsigned int CoverageBitsPerWord = 32;
constexpr int FormationCellCenter = FormationCellSize / 2;
constexpr int ReservedFormationCell = 0x7fffffff;
constexpr unsigned int HeroObjectFlag = 0x01000000u;
constexpr unsigned int FormationDestinationMode = 2;
constexpr unsigned short InvalidUnitHandle = 0xffff;

void RestoreFormationPathOwner(CVXUnit* unit, CVXFormObj* formation)
{
    CVXPathRetry* retry = static_cast<CVXPathRetry*>(unit->path);
    if (retry && retry->destinationMode == FormationDestinationMode)
    {
        retry->formationOwner = formation;
    }
}

DebugLogOutput* GetCollisionLog(CVXUnit* unit)
{
    return static_cast<DebugLogOutput*>(static_cast<void*>(static_cast<CVXHero*>(unit)->log));
}

// A closed gate in this state is not treated as an obstacle.
const unsigned int NonBlockingGateState = 1;

Rect32 GetGateSearchArea(int x, int y)
{
    return Rect32(x - GateSearchRadius, y - GateSearchRadius, x + GateSearchRadius, y + GateSearchRadius);
}

bool Contains(const Rect32& area, const Point32& position)
{
    return area.left <= position.x && position.x <= area.right && area.top <= position.y && position.y <= area.bottom;
}

CVXGate* AsGate(CObject* object)
{
    return object ? static_cast<CVXGate*>(object->CastTo(kGateRuntimeClassName)) : nullptr;
}

bool IsBlocking(CVXGate* gate, CVXScriptObj* reference)
{
    return gate->IsEnemy(reference) || (!gate->IsPassable() && gate->state != NonBlockingGateState);
}

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

DebugLogOutput* GetHeroDebugLog(CVXHero* hero)
{
    return static_cast<DebugLogOutput*>(static_cast<void*>(hero->log));
}

const int MinimumSampleCollisionRadius = 1024;
const int InvalidFormationWorldCoordinate = -1;

class HeroDebugLogSection
{
public:
    explicit HeroDebugLogSection(DebugLogOutput* output)
    {
        section.BeginSection(output);
    }

    ~HeroDebugLogSection()
    {
        section.EndSection();
    }

private:
    DebugLogSection section;
};

DebugLogOutput* GetFormationLog(const CVXHero& hero)
{
    return static_cast<DebugLogOutput*>(static_cast<void*>(hero.log));
}

enum FormationUnitCollectionMode
{
    CollectAllFormationUnits = 0,
    CollectAssignedFormationUnits = 1,
    CollectPendingFormationUnits = 2
};

const int FormationSpeedLimitNumerator = 3;
const int FormationSpeedLimitDenominator = 2;

class FormationLogScope
{
public:
    explicit FormationLogScope(DebugLogOutput* output)
    {
        section.BeginSection(output);
    }

    ~FormationLogScope()
    {
        section.EndSection();
    }

private:
    DebugLogSection section;
};

void RefreshFormationMinSpeed(CVXFormObj& formation, bool forceUpdate)
{
    FormationLogScope scope(GetFormationLog(*formation.owner));
    PrintIndentedDebugLog(GetFormationLog(*formation.owner), "CVXFormObj :: UpdateMinSpeed\n");
    if (forceUpdate || !formation.minSpeed || !formation.fastestUnit)
    {
        formation.RecalcMinSpeed();
    }
}

constexpr int FormationMovementAllowance = 133;
constexpr unsigned short NoBlockingGate = 0xffff;

class FormationDestinationLogSection
{
public:
    explicit FormationDestinationLogSection(DebugLogOutput* output)
    {
        section.BeginSection(output);
    }

    ~FormationDestinationLogSection()
    {
        section.EndSection();
    }

private:
    DebugLogSection section;
};

void StopFormationMovement(CVXUnit* unit)
{
    if (unit->method != "form_move")
    {
        return;
    }

    unit->SetPath(nullptr);
    unit->StopScript(0, 1, 0);
}

int GetFormationCompletionDelay(CVXUnit* unit, const CVXFormObj& formation, int allowance)
{
    const Point32 previous = unit->formation->exitPosition;
    Point32 targetStorage;
    const Point32* target = unit->GetTargetPosition(&targetStorage);
    const int dx = target->x - previous.x;
    const int dy = target->y - previous.y;
    const int distance = static_cast<int>(IntegerSquareRoot(static_cast<unsigned int>(dx * dx + dy * dy)))
        - allowance;
    unsigned int animationTimes[4];
    unit->GetAnimationTimes(animationTimes);
    const int animationDelay = animationTimes[0] == static_cast<unsigned int>(-1)
        ? 0
        : static_cast<int>(animationTimes[3]) - g_game->threadManagers[0]->currentTime;
    return distance * formation.speedDenominator / formation.speedNumerator + animationDelay;
}
}

void* CreateCVXFormObj()
{
    return new CVXFormObj;
}

void CVXFormObj::RebuildLayout()
{
    if (unitEntries.size() == 0 && pendingUnits.size() == 0)
    {
        formationRadius = 0;
        return;
    }

    stl::vector<CVXUnit*> units;
    stl::list<FormationEntry*> remaining;
    stl::list<FormationEntry*> groups[FormationGroupCount];
    ExtractUnits(&units, &remaining);

    for (auto pending = pendingUnits.begin(); pending != pendingUnits.end(); ++pending)
    {
        CVXUnit* unit = *pending;
        FormationEntry* entry = new FormationEntry;
        entry->unitType = unit->GetSelectionClass();
        entry->formation = this;
        entry->worldX = UnplacedFormationCoordinate;
        entry->worldY = UnplacedFormationCoordinate;
        units.push_back(unit);
        remaining.push_back(entry);
    }

    pendingUnits.clear();
    DistributeFormationEntries(groups, &remaining, formationDefinition);
    g_formationMaxDistanceSquared = 0;
    ArrangeFormationGroups(groups, formationDefinition, owner->definition->stepLength, shape_dist, shape_chaos);
    formationRadius = IntegerSquareRoot(g_formationMaxDistanceSquared);

    for (int group = 0; group < FormationGroupCount; ++group)
    {
        unitEntries.insert(unitEntries.begin(), groups[group].begin(), groups[group].end());
    }

    units_alive = unitEntries.size();
    units_died = 0;
    rebuildPending = 0;
    InitializeUnitSlotAssignments(&units, &unitEntries);
    reassignPending = 1;
}

FormationEntry::FormationEntry()
    : unitType(nullptr), formation(nullptr), x(-1), y(-1), worldX(-1), worldY(-1)
{
}

void DistributeFormationEntries(stl::list<FormationEntry*>* destinationGroups,
    stl::list<FormationEntry*>* remaining, FormationDefinition* rules)
{
    stl::map<int, stl::list<FormationEntry*>*> groups[FormationGroupCount];
    float assigned[FormationGroupCount] = {};
    for (FormationRule* rule : rules->classRules)
    {
        const float weights[FormationGroupCount] = {
            static_cast<float>(rule->perimeterWeight),
            static_cast<float>(rule->centerWeight),
            static_cast<float>(rule->flankWeight) * 0.5f,
            static_cast<float>(rule->flankWeight) * 0.5f
        };
        for (;;)
        {
            ScriptClassDefinition* selectedType = nullptr;
            for (FormationEntry* entry : *remaining)
            {
                if (rule->unitClass->IsBaseOf(entry->unitType))
                {
                    selectedType = entry->unitType;
                    break;
                }
            }
            stl::list<FormationEntry*> batch;
            if (!selectedType)
            {
                break;
            }
            for (auto entry = remaining->begin(); entry != remaining->end();)
            {
                if ((*entry)->unitType == selectedType)
                {
                    batch.push_back(*entry);
                    entry = remaining->erase(entry);
                }
                else
                {
                    ++entry;
                }
            }
            while (!batch.empty())
            {
                int bestGroup = -1;
                float bestRatio = 0.0f;
                for (int group = 0; group < FormationGroupCount; ++group)
                {
                    if (weights[group] < 0.0f || weights[group] > 0.0f)
                    {
                        const float ratio = assigned[group] / weights[group];
                        if (bestGroup == -1 || !(ratio >= bestRatio))
                        {
                            bestRatio = ratio;
                            bestGroup = group;
                        }
                    }
                }
                FormationEntry* entry = batch.front();
                const int key = entry->unitType->formationGroupKey;
                assigned[bestGroup] += 1.0f;
                auto& group = groups[bestGroup];
                auto found = group.find(key);
                stl::list<FormationEntry*>* entries;
                if (found == group.end())
                {
                    entries = new stl::list<FormationEntry*>;
                    group[key] = entries;
                }
                else
                {
                    entries = found->second;
                }
                entries->push_front(entry);
                batch.pop_front();
            }
        }
    }
    FlattenFormationGroups(destinationGroups, groups);
}

// Compiler gap: not proven equal to the original (different: 18 of 33 trials agree. First difference: call #1 to 00552c70: stack argument 5 is 0xc in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void ArrangeFormationGroups(stl::list<FormationEntry*>* groups, FormationDefinition* settings,
    int margin, int spacing, int jitter)
{
    int halfWidth = jitter;
    int depth = 0;
    ArrangeFormationPerimeters(groups, &halfWidth, &depth, !groups[CenterGroup].empty(),
        margin, spacing, jitter);
    ArrangeFormationRows(&groups[CenterGroup], settings->width, settings->height,
        halfWidth, depth, &halfWidth, &depth, spacing, jitter, settings);
    ArrangeFormationFlank(&groups[LeftFlankGroup], -halfWidth, depth, spacing, jitter, true, settings);
    ArrangeFormationFlank(&groups[RightFlankGroup], halfWidth, depth, spacing, jitter, false, settings);
}

void FlattenFormationGroups(stl::list<FormationEntry*>* destinationGroups,
    stl::map<int, stl::list<FormationEntry*>*>* groupedEntryTrees)
{
    for (int group = 0; group < FormationGroupCount; ++group)
    {
        for (const auto& keyedEntries : groupedEntryTrees[group])
        {
            stl::list<FormationEntry*>* entries = keyedEntries.second;
            auto position = group == PerimeterGroup
                ? destinationGroups[group].end() : destinationGroups[group].begin();
            destinationGroups[group].insert(position, entries->begin(), entries->end());
            delete entries;
        }
    }
}

void PlaceFormationEntry(const stl::list<FormationEntry*>::iterator& position,
    int centerX, int centerY, int jitter)
{
    SetJitteredFormationPosition(*position, centerX, centerY, jitter);
}

void ArrangeFormationPerimeters(stl::list<FormationEntry*>* entries, int* halfWidth, int* halfHeight,
    bool preferHorizontal, int margin, int spacing, int jitter)
{
    const int cornersPerRectangle = 4;
    const int capacityIncrement = 8;
    int capacity = capacityIncrement;
    int remaining = static_cast<int>(entries->size());
    auto current = entries->begin();
    int largestRadius = 0;
    for (FormationEntry* entry : *entries)
    {
        int radius = entry->unitType->formationRadiusOverride;
        if (radius < 0)
        {
            radius = entry->unitType->formationRadius;
        }
        if (largestRadius < radius)
        {
            largestRadius = radius;
        }
    }
    const int step = spacing + 2 * largestRadius;
    int right = margin + step;
    int bottom = right;
    int left = -right;
    int top = left;
    int horizontalSpan = 2 * right;
    int verticalSpan = horizontalSpan;
    if (!remaining)
    {
        *halfWidth = right;
        *halfHeight = right;
        return;
    }
    for (;;)
    {
        const int count = remaining < capacity ? remaining : capacity;
        remaining -= count;
        if (count >= cornersPerRectangle)
        {
            const int extra = count - cornersPerRectangle;
            if (extra)
            {
                int horizontalCount = extra / cornersPerRectangle;
                int sideCount = horizontalCount;
                int lowerCount = horizontalCount;
                switch (extra % cornersPerRectangle)
                {
                case 1:
                    ++lowerCount;
                    break;
                case 2:
                    if (preferHorizontal)
                    {
                        ++sideCount;
                    }
                    else
                    {
                        ++horizontalCount;
                        ++lowerCount;
                    }
                    break;
                case 3:
                    ++sideCount;
                    ++lowerCount;
                    break;
                }
                int numerator = horizontalSpan;
                for (int index = 0; index < horizontalCount; ++index)
                {
                    SetJitteredFormationPosition(*current++, numerator / (horizontalCount + 1) - right,
                        bottom, jitter);
                    numerator += horizontalSpan;
                }
                numerator = verticalSpan;
                for (int index = 0; index < sideCount; ++index)
                {
                    const int y = numerator / (sideCount + 1) - bottom;
                    SetJitteredFormationPosition(*current++, -right, y, jitter);
                    SetJitteredFormationPosition(*current++, right, y, jitter);
                    numerator += verticalSpan;
                }
                numerator = horizontalSpan;
                for (int index = 0; index < lowerCount; ++index)
                {
                    SetJitteredFormationPosition(*current++, numerator / (lowerCount + 1) - right,
                        -bottom, jitter);
                    numerator += horizontalSpan;
                }
            }
            SetJitteredFormationPosition(*current++, -right, bottom, jitter);
            SetJitteredFormationPosition(*current++, right, bottom, jitter);
            PlaceFormationEntry(current++, left, top, jitter);
            PlaceFormationEntry(current++, right, top, jitter);
        }
        else if (count == 3)
        {
            PlaceFormationEntry(current++, left, top, jitter);
            PlaceFormationEntry(current++, right, top, jitter);
            PlaceFormationEntry(current++, 0, bottom, jitter);
        }
        else if (count == 2)
        {
            if (preferHorizontal)
            {
                PlaceFormationEntry(current++, left, 0, jitter);
                PlaceFormationEntry(current++, right, 0, jitter);
                bottom -= step;
                verticalSpan -= 2 * step;
                top += step;
            }
            else
            {
                PlaceFormationEntry(current++, 0, top, jitter);
                PlaceFormationEntry(current++, 0, bottom, jitter);
                horizontalSpan -= 2 * step;
                right -= step;
                left += step;
            }
        }
        else if (count == 1)
        {
            PlaceFormationEntry(current++, 0, top, jitter);
            horizontalSpan -= 2 * step;
            right -= step;
            left += step;
        }
        if (!remaining)
        {
            *halfWidth = right;
            *halfHeight = bottom;
            return;
        }
        horizontalSpan += 2 * step;
        verticalSpan += 2 * step;
        left -= step;
        top -= step;
        bottom += step;
        right += step;
        capacity += capacityIncrement;
    }
}

void ArrangeFormationRows(stl::list<FormationEntry*>* entries, int columnIncrement, int rowIncrement,
    int minimumHalfWidth, int baseDepth, int* halfWidth, int* depth, int spacing, int jitter,
    FormationDefinition* settings)
{
    int remaining = static_cast<int>(entries->size());
    auto current = entries->begin();
    spacing += 2 * MaximumFormationRadius(*entries);
    baseDepth += settings->offsetFrontLineByY;
    if (remaining == 0)
    {
        *halfWidth = minimumHalfWidth;
        *depth = baseDepth;
        return;
    }

    int columns = columnIncrement;
    int rows = rowIncrement;
    while (columns * rows < remaining)
    {
        columns += columnIncrement;
        rows += rowIncrement;
    }
    while ((columns - 1) * rows >= remaining)
        --columns;
    while ((rows - 1) * columns >= remaining)
        --rows;

    *halfWidth = (columns / 2) * spacing;
    if ((columns & 1) == 0)
        *halfWidth -= spacing / 2;
    if (*halfWidth < 0)
        *halfWidth = 0;
    if (*halfWidth < minimumHalfWidth)
        *halfWidth = minimumHalfWidth;
    int rowDepth = rows * spacing + baseDepth;
    *depth = rowDepth;
    for (; rows > 0; --rows, rowDepth -= spacing)
    {
        int count = remaining < columns ? remaining : columns;
        remaining -= count;
        int leftStart;
        int rightStart;
        if (count & 1)
        {
            FormationEntry* entry = *current++;
            PlaceJitteredEntry(entry, 0, -rowDepth, jitter);
            --count;
            leftStart = -spacing;
            rightStart = spacing;
        }
        else
        {
            leftStart = -(spacing / 2);
            rightStart = spacing + leftStart;
        }
        int pairs = count / 2;
        if (pairs == 1)
        {
            FormationEntry* entry = *current++;
            int width = *halfWidth;
            PlaceJitteredEntry(entry, -width, -rowDepth, jitter);
            auto position = current++;
            PlaceFormationEntry(position, *halfWidth, -rowDepth, jitter);
            continue;
        }
        for (int pair = 0; pair < pairs; ++pair)
        {
            auto position = current++;
            PlaceFormationEntry(position,
                leftStart - ((*halfWidth + leftStart) * pair) / (pairs - 1), -rowDepth, jitter);
            int x = ((*halfWidth - rightStart) * pair) / (pairs - 1) + rightStart;
            position = current++;
            PlaceFormationEntry(position, x, -rowDepth, jitter);
        }
    }
}

void ArrangeFormationFlank(stl::list<FormationEntry*>* entries, int horizontalPosition, int depth,
    int spacing, int jitter, int reversed, FormationDefinition* settings)
{
    int remaining = static_cast<int>(entries->size());
    if (remaining == 0)
        return;

    spacing += MaximumFormationRadius(*entries) * 2;
    depth += settings->offsetWingsByY;
    int horizontalOffset = settings->offsetWingsByX;
    if (reversed)
        horizontalOffset = -horizontalOffset;
    horizontalPosition += horizontalOffset;

    int rows = static_cast<int>(IntegerSquareRoot(remaining));
    if (rows == 0)
        rows = 1;
    int columns = rows;
    if (rows * columns < remaining)
    {
        ++columns;
        int previousColumns = columns - 1;
        ++rows;
        if (previousColumns * rows >= remaining)
            columns = previousColumns;
    }

    auto current = entries->begin();
    for (; rows > 0; --rows, depth -= spacing)
    {
        int rowCount = remaining < columns ? remaining : columns;
        remaining -= rowCount;
        int x = horizontalPosition;
        for (; rowCount > 0; --rowCount)
        {
            x += reversed ? -spacing : spacing;
            FormationEntry* entry = *current++;
            entry->x = g_game->randomGenerators[0].NextInt(0, jitter * 2) + (x - jitter);
            int y = g_game->randomGenerators[0].NextInt(0, jitter * 2) - depth - jitter;
            entry->y = y;
            int distanceSquared = entry->x * entry->x + y * y;
            if (g_formationMaxDistanceSquared < distanceSquared)
                g_formationMaxDistanceSquared = distanceSquared;
        }
    }
}

void InitializeFormationList()
{
    new (&g_formationList) stl::list<CVXFormObj*>();
    atexit(DestroyFormationList);
}

// Compiler gap: not proven equal to the original (different: 51 of 52 trials agree. First difference: original: return ; rebuilt: still running (a loop the original does not have, such as clearing a buffer it l). The game runs the original machine code for this function.
void DestroyFormationList()
{
    if (g_formationListDestructionFlags & FormationListDestroyed)
    {
        return;
    }
    g_formationListDestructionFlags |= FormationListDestroyed;
    g_formationList.~list();
}

unsigned int BoundSampleAmountByScaledRatios(int amount, unsigned int limit,
    int secondDivisor, int secondFactor, int firstDivisor, int firstFactor)
{
    unsigned int firstRatio = static_cast<unsigned int>(
        static_cast<int>(static_cast<unsigned int>(amount) *
            static_cast<unsigned int>(firstFactor) * RatioPercentScale) /
        static_cast<int>(static_cast<unsigned int>(firstDivisor) * FirstRatioDivisorScale));
    if (limit > firstRatio)
        limit = firstRatio;
    unsigned int secondRatio = static_cast<unsigned int>(
        static_cast<int>(static_cast<unsigned int>(amount) *
            static_cast<unsigned int>(secondFactor) * RatioPercentScale) /
        static_cast<int>(static_cast<unsigned int>(secondDivisor) * SecondRatioDivisorScale));
    return limit >= secondRatio ? limit : secondRatio;
}

const char* CVXFormObj::GetClassName()
{
    return g_cvxFormObjClassName;
}

void* CVXFormObj::CastTo(const char* className)
{
    if (className == g_cvxFormObjClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

CVXFormObj::CVXFormObj(CVXHero* hero, const char* formationName,
    unsigned int shapeDistance, unsigned int shapeChaos)
    : owner(hero), formationDefinition(nullptr), reassignPending(1), rebuildPending(0),
      units_alive(0), units_died(0), shape_dist(shapeDistance), shape_chaos(shapeChaos),
      formationRadius(0), sampleCount(0), sample_start_time(-1), sampleTime(-1),
      minSpeed(0), fastestUnit(nullptr), path(nullptr), should_lock(1), blocking_gate(InvalidGateHandle)
{
    samplePosition = {InvalidFormationCoordinate, InvalidFormationCoordinate};
    sampleDirection = {InvalidFormationCoordinate, InvalidFormationCoordinate};
    speedNumerator = 0;
    speedDenominator = 0;
    hero->LeaveFormation();
    hero->formation = new UnitFormationMovement;
    hero->formation->localX = 0;
    hero->formation->localY = 0;
    hero->formation->exitPosition = {InvalidFormationCoordinate, InvalidFormationCoordinate};
    hero->formation->unit = hero;
    hero->formation->pathResetOption = this;
    formationDefinition = g_formationLibrary->FindFormation(formationName);
    sampleDirection = hero->direction;
    g_formationList.push_back(this);
    pathActive = 0;
}

CVXFormObj::~CVXFormObj()
{
    delete path;
    g_formationList.remove(this);
}

Point32* CVXFormObj::ComputeAverageUnitPosition(Point32* result)
{
    Point32 sum = {0, 0};
    int count = 0;
    Point32 position;
    for (FormationEntry* entry : unitEntries)
    {
        Point32* interpolated = reinterpret_cast<CVXUnit*>(entry->unitType)->GetInterpolatedPosition(&position);
        sum.x += interpolated->x;
        sum.y += interpolated->y;
        ++count;
    }
    for (CVXUnit* unit : pendingUnits)
    {
        Point32* interpolated = unit->GetInterpolatedPosition(&position);
        sum.x += interpolated->x;
        sum.y += interpolated->y;
        ++count;
    }
    result->x = sum.x / count;
    result->y = sum.y / count;
    return result;
}

Point32* CVXFormObj::GetCenterPosition(Point32* result)
{
    Point32 position;
    const Point32* center = sampleCount ? &samplePosition : owner->GetInterpolatedPosition(&position);
    *result = *center;
    return result;
}

int CVXFormObj::GetRadius()
{
    return FormationRadius(*this);
}

void CVXFormObj::SetShapeClass(const char* name)
{
    FormationLogSection section(FormationLog(owner));
    PrintIndentedDebugLog(FormationLog(owner), "CVXFormObj :: SetShapeClass - %s\n", name);
    formationDefinition = g_formationLibrary->FindFormation(name);
    rebuildPending = 1;
}

void CVXFormObj::ExtractUnits(stl::vector<CVXUnit*>* output, stl::list<FormationEntry*>* slots)
{
    for (FormationEntry* entry : unitEntries)
    {
        CVXUnit* unit = reinterpret_cast<CVXUnit*>(entry->unitType);
        output->push_back(unit);
        slots->push_back(entry);
        unit->formation = nullptr;
        entry->unitType = reinterpret_cast<ScriptClassDefinition*>(unit->definition);
    }
    unitEntries.clear();
}

void TransformFormationSlots(stl::list<FormationEntry*>* slots, int originX, int originY,
    int directionX, int directionY)
{
    double negativeY = static_cast<int>(0u - static_cast<unsigned int>(directionY));
    double x = directionX;
    double length = sqrt(x * x + negativeY * negativeY);
    float sine = static_cast<float>(negativeY / length);
    float cosine = static_cast<float>(x / length);
    for (FormationEntry* slot : *slots)
    {
        slot->worldX = static_cast<int>(slot->x * static_cast<double>(sine) -
            slot->y * static_cast<double>(cosine)) + originX;
        slot->worldY = static_cast<int>(slot->y * static_cast<double>(sine) +
            slot->x * static_cast<double>(cosine)) + originY;
    }
}

Rect32* ComputeCollidedRect(int x, int y, int radius, int width, int height, Rect32* bounds)
{
    int left = static_cast<int>(static_cast<unsigned int>(x) - static_cast<unsigned int>(radius));
    int top = static_cast<int>(static_cast<unsigned int>(y) - static_cast<unsigned int>(radius));
    int right = static_cast<int>(static_cast<unsigned int>(x) + static_cast<unsigned int>(radius));
    int bottom = static_cast<int>(static_cast<unsigned int>(y) + static_cast<unsigned int>(radius));
    bounds->left = left < 0 ? 0 : left;
    bounds->top = top < 0 ? 0 : top;
    bounds->right = right >= width ? static_cast<int>(static_cast<unsigned int>(width) - 1u) : right;
    bounds->bottom = bottom >= height ? static_cast<int>(static_cast<unsigned int>(height) - 1u) : bottom;
    return bounds;
}

void TVXFormUnitCollisionSystem::ComputeDistances()
{
    const int maxX = bounds.right - bounds.left;
    const int maxY = bounds.bottom - bounds.top;
    const Point32 source = {centerCell.x - bounds.left, centerCell.y - bounds.top};
    const int sourceIndex = stride * source.y + source.x;
    const bool sourceBlocked = distances[sourceIndex] == BlockedCell;
    stl::deque<Point32> queue;
    queue.push_front(source);
    distances[sourceIndex] = 0;
    const int limit = static_cast<int>(static_cast<unsigned int>(radiusCells) << 16);
    const Point32 offsets[] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1},
                               {0, 1}, {1, -1}, {1, 0}, {1, 1}};
    while (!queue.empty())
    {
        const Point32 current = queue.front();
        const int distance = distances[stride * current.y + current.x];
        const int straight = static_cast<int>(static_cast<unsigned int>(distance) + StraightStepCost);
        const int diagonal = static_cast<int>(static_cast<unsigned int>(distance) + DiagonalStepCost);
        queue.pop_front();
        if (diagonal >= limit)
            continue;
        for (const Point32& offset : offsets)
        {
            const Point32 next = {current.x + offset.x, current.y + offset.y};
            if ((offset.x < 0 && current.x <= 0) || (offset.x > 0 && current.x >= maxX) ||
                (offset.y < 0 && current.y <= 0) || (offset.y > 0 && current.y >= maxY))
                continue;
            const int cost = offset.x && offset.y ? diagonal : straight;
            int& destination = distances[stride * next.y + next.x];
            if (destination <= cost)
                continue;
            destination = cost;
            queue.push_back(next);
        }
    }
    if (sourceBlocked)
        distances[sourceIndex] = BlockedCell;
    const int cellCount = (bounds.bottom - bounds.top + 1) * stride;
    for (int index = 0; index < cellCount; ++index)
    {
        if (distances[index] == BlockedCell)
            distances[index] = UnreachableCell;
    }
}

int TVXFormUnitCollisionSystem::FindBestLockInRect(
    int originX, int originY, int unusedPointX, int unusedPointY,
    int left, int top, int right, int bottom, Point32* result)
{
    left = stl::max(left, bounds.left);
    right = stl::min(right, bounds.right);
    top = stl::max(top, bounds.top);
    bottom = stl::min(bottom, bounds.bottom);
    if (left > right || top > bottom)
        return BlockedCell;

    int bestScore = UnreachableCell;
    Point32 best;
    for (int y = top; y <= bottom; ++y)
    {
        for (int x = left; x <= right; ++x)
        {
            const int value = distances[(y - bounds.top) * stride + x - bounds.left];
            if (value == UnreachableCell)
                continue;
            int dx = static_cast<int>(static_cast<unsigned int>(x) - static_cast<unsigned int>(originX));
            int dy = static_cast<int>(static_cast<unsigned int>(y) - static_cast<unsigned int>(originY));
            if (dx < 0)
                dx = static_cast<int>(0u - static_cast<unsigned int>(dx));
            if (dy < 0)
                dy = static_cast<int>(0u - static_cast<unsigned int>(dy));
            const unsigned int distance = dx > dy
                ? static_cast<unsigned int>(dx) + dy / 2
                : static_cast<unsigned int>(dy) + dx / 2;
            const int score = static_cast<int>(static_cast<unsigned int>(value >> 17) + distance * distance);
            if (score < bestScore)
            {
                bestScore = score;
                best = {x, y};
            }
        }
    }
    if (bestScore == UnreachableCell)
        return BlockedCell;
    *result = best;
    return bestScore;
}

void TVXFormUnitCollisionSystem::FindNearestLock(
    int desiredX, int desiredY, int fallbackX, int fallbackY, Point32* output)
{
    desiredX /= CellSize;
    desiredY /= CellSize;
    fallbackX /= CellSize;
    fallbackY /= CellSize;
    Rect32 area(centerCell.x, centerCell.y, centerCell.x, centerCell.y);
    if (area.IsEmpty())
        area = Rect32(desiredX, desiredY, desiredX, desiredY);
    else
    {
        area.left = stl::min(area.left, desiredX);
        area.top = stl::min(area.top, desiredY);
        area.right = stl::max(area.right, desiredX);
        area.bottom = stl::max(area.bottom, desiredY);
    }
    Point32 selected;
    int score = FindBestLockInRect(desiredX, desiredY, fallbackX, fallbackY,
                                  area.left, area.top, area.right, area.bottom, &selected);
    if (score == BlockedCell)
    {
        Point32 candidate = {UnselectedCoordinate, UnselectedCoordinate};
        int bestScore = UnreachableCell;
        if (bounds.left < area.left)
        {
            score = FindBestLockInRect(desiredX, desiredY, fallbackX, fallbackY,
                                      bounds.left, bounds.top, area.left - 1, bounds.bottom, &candidate);
            if (score < bestScore)
            {
                selected = candidate;
                bestScore = score;
            }
        }
        if (area.right < bounds.right)
        {
            score = FindBestLockInRect(desiredX, desiredY, fallbackX, fallbackY,
                                      area.right + 1, bounds.top, bounds.right, bounds.bottom, &candidate);
            if (score < bestScore)
            {
                selected = candidate;
                bestScore = score;
            }
        }
        if (bounds.top < area.top)
        {
            score = FindBestLockInRect(desiredX, desiredY, fallbackX, fallbackY,
                                      area.left, bounds.top, area.right, area.top - 1, &candidate);
            if (score < bestScore)
            {
                selected = candidate;
                bestScore = score;
            }
        }
        if (area.bottom < bounds.bottom)
        {
            score = FindBestLockInRect(desiredX, desiredY, fallbackX, fallbackY,
                                      area.left, area.bottom + 1, area.right, bounds.bottom, &candidate);
            if (score < bestScore)
                selected = candidate;
        }
        if (selected.x == UnselectedCoordinate)
        {
            *output = {fallbackX, fallbackY};
            return;
        }
    }
    *output = selected;
}

void TVXFormUnitCollisionSystem::ResolveSlotCollisions(stl::list<FormationEntry*>* slots)
{
    for (auto position = slots->begin(); position != slots->end(); ++position)
    {
        UnitFormationMovement* slot = static_cast<UnitFormationMovement*>(static_cast<void*>(*position));
        int cellX = slot->exitPosition.x / FormationCellSize;
        int cellY = slot->exitPosition.y / FormationCellSize;
        if (cellX >= bounds.left && cellX <= bounds.right &&
            cellY >= bounds.top && cellY <= bounds.bottom)
        {
            int index = stride * (cellY - bounds.top) + cellX - bounds.left;
            if (distances[index] != ReservedFormationCell)
            {
                distances[index] = ReservedFormationCell;
                continue;
            }
        }

        DebugLogSection section;
        section.BeginSection(GetCollisionLog(unit));
        PrintIndentedDebugLog(GetCollisionLog(unit), "FindNearestLock - pt: %d,%d is ",
            slot->exitPosition.x, slot->exitPosition.y);

        slot = static_cast<UnitFormationMovement*>(static_cast<void*>(*position));
        Point32 cellOrigin;
        slot->unit->GetInterpolatedPosition(&cellOrigin);
        cellOrigin.x /= FormationCellSize;
        cellOrigin.y /= FormationCellSize;

        Point32 origin;
        Point32* returnedOrigin = slot->unit->GetInterpolatedPosition(&origin);
        FindNearestLock(slot->exitPosition.x, slot->exitPosition.y,
            returnedOrigin->x, returnedOrigin->y, &slot->exitPosition);
        slot->exitPosition.x = static_cast<int>(
            static_cast<unsigned int>(slot->exitPosition.x) * FormationCellSize + FormationCellCenter);
        slot->exitPosition.y = static_cast<int>(
            static_cast<unsigned int>(slot->exitPosition.y) * FormationCellSize + FormationCellCenter);
        PrintIndentedDebugLog(GetCollisionLog(unit), "pt: %d,%d  orig: %d,%d\n",
            slot->exitPosition.x, slot->exitPosition.y, slot->localX, slot->localY);
        section.EndSection();
    }
}

TVXFormUnitCollisionSystem* TVXFormUnitCollisionSystem::ResolveCollisions(
    int x, int y, int radius, stl::list<FormationEntry*>* slots)
{
    if (slots->empty())
    {
        return this;
    }

    unit = slots->front()->formation->owner;
    if (!unit || !(unit->dwFlags & HeroObjectFlag))
    {
        unit = nullptr;
    }

    DebugLogOutput* log = reinterpret_cast<DebugLogOutput*>(static_cast<CVXHero*>(unit)->log);
    DebugLogSection section;
    section.BeginSection(log);
    PrintIndentedDebugLog(log, "TVXFormUnitCollisionSystem\n");
    PrintIndentedDebugLog(log, "Radius: %d\n", unit->definition->stepLength);

    centerCell.x = x / FormationCellSize;
    centerCell.y = y / FormationCellSize;
    radiusCells = radius;
    int remainder = radius % FormationCellSize;
    if (remainder)
    {
        radiusCells = static_cast<unsigned int>(radius) - static_cast<unsigned int>(remainder) + FormationCellSize;
    }
    radiusCells /= FormationCellSize;

    unsigned int maxY = g_world->coverageGrid.height / FormationCellSize;
    unsigned int maxX = g_world->coverageGrid.width / FormationCellSize;
    PrintIndentedDebugLog(log,
        "ComputeCollidedRect - center: %d,%d  radius: %d  maxX: %d  maxY: %d\n",
        centerCell.x, centerCell.y, radiusCells, maxX, maxY);
    ComputeCollidedRect(centerCell.x, centerCell.y, radiusCells, maxX, maxY, &bounds);
    PrintIndentedDebugLog(log, "rect bound: %d,%d,%d,%d\n",
        bounds.left, bounds.top, bounds.right, bounds.bottom);

    stride = bounds.right - bounds.left + 1;
    {
        unsigned int cellCount = static_cast<unsigned int>(bounds.bottom - bounds.top + 1) *
            static_cast<unsigned int>(stride);
        unsigned int storageBytes = cellCount * sizeof(int);
        distances = static_cast<int*>(static_cast<void*>(new unsigned char[storageBytes]));
        unsigned int index = 0;
        for (int row = bounds.top; row <= bounds.bottom; ++row)
        {
            unsigned int worldY = static_cast<unsigned int>(row) * FormationCellSize;
            for (int column = bounds.left; column <= bounds.right; ++column)
            {
                unsigned int worldX = static_cast<unsigned int>(column) * FormationCellSize;
                unsigned int wordIndex = g_world->coverageGrid.wordsPerRow * (worldY >> FormationCellShift) +
                    (worldX >> FormationCellShift) / CoverageBitsPerWord;
                unsigned int bitIndex = (worldX >> FormationCellShift) % CoverageBitsPerWord;
                unsigned int occupied = (g_world->coverageGrid.words[wordIndex] >> bitIndex) & 1;
                distances[index++] = static_cast<int>(static_cast<unsigned int>(ReservedFormationCell) + occupied);
            }
        }
        ComputeDistances();
        ResolveSlotCollisions(slots);
        delete[] static_cast<unsigned char*>(static_cast<void*>(distances));
    }
    distances = nullptr;
    section.EndSection();
    return this;
}

void CollectBlockingGates(int x, int y, CVXScriptObj* reference, stl::deque<CHandleObject*>* output)
{
    Rect32 destinationArea = GetGateSearchArea(x, y);
    Rect32 searchArea = GetGateSearchArea(reference->position.x, reference->position.y);
    ExpandFormationBounds(searchArea, destinationArea);

    output->clear();

    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
        {
            continue;
        }
        const stl::deque<unsigned short>& buildingIds = settlement->buildings.objectIds;
        for (auto buildingId = buildingIds.begin(); buildingId != buildingIds.end(); ++buildingId)
        {
            CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(*buildingId));
            CVXGate* gate = AsGate(object);
            if (gate && Contains(searchArea, gate->position) && IsBlocking(gate, reference))
            {
                output->push_back(object);
                AsGate(object)->SaveAndBlockPassage();
            }
        }
    }
}

void CVXFormObj::PlaceSample(Point32 position, Point32 direction)
{
    HeroDebugLogSection placeSection(GetHeroDebugLog(owner));
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: PlaceSample - pt: %d,%d  dir: %d,%d\n",
        position.x, position.y, direction.x, direction.y);
    owner->formation->exitPosition = position;
    samplePosition = position;
    if (rebuildPending)
    {
        HeroDebugLogSection rebuildSection(GetHeroDebugLog(owner));
        PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: UpdateRebuild\n");
        stl::vector<CVXUnit*> units = pendingUnits;
        RebuildLayout();
        for (CVXUnit* unit : units)
        {
            CVXCmd* command = DispatchCommandBySignatureType(unit, "form_move", NoCommandTarget);
            unit->CVXScriptObj::GiveCommand(command, true);
        }
    }
    TransformFormationSlots(&unitEntries, position.x, position.y, direction.x, direction.y);
    int radius = FormationRadius(*this);
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "radius before clipping: %d\n", radius);
    radius = FormationRadius(*this);
    radius = radius < MinimumSampleCollisionRadius ? MinimumSampleCollisionRadius : FormationRadius(*this);
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "radius after clipping: %d\n", radius);
    stl::deque<CHandleObject*> gates;
    CollectBlockingGates(samplePosition.x, samplePosition.y, owner, &gates);
    TVXFormUnitCollisionSystem collisions;
    collisions.ResolveCollisions(samplePosition.x, samplePosition.y, radius, &unitEntries);
    for (CHandleObject* gate : gates)
    {
        static_cast<CVXGate*>(gate)->RestoreSavedPassageBits();
    }
    UpdateReassign();
}

int CVXFormObj::CreateNextSample()
{
    FormationLogScope scope(GetFormationLog(*owner));
    PrintIndentedDebugLog(GetFormationLog(*owner), "CVXFormObj :: CreateNextSample\n");
    RefreshFormationMinSpeed(*this, false);

    int timeRemaining = 0;
    if (sampleCount != 0)
    {
        int difference = static_cast<int>(
            static_cast<unsigned int>(sampleTime) - g_game->threadManagers[0]->currentTime);
        timeRemaining = difference > 0 ? difference : 0;
    }

    Point32 previousPosition = samplePosition;
    unsigned int duration;
    bool sampled = path->GetNextStep(&samplePosition, &duration) != 0;
    if (sampled && (previousPosition.x != samplePosition.x || previousPosition.y != samplePosition.y))
    {
        path->AdvanceStep();
        if (!path->path)
        {
            pathActive = 1;
        }
        else
        {
            if (path->path->GetRemainingLength() == 0)
            {
                path->RecastPathfind(samplePosition.x, samplePosition.y);
            }
            pathActive = path->path->GetRemainingLength() != 0;
        }

        unsigned int changeX = static_cast<unsigned int>(samplePosition.x) - previousPosition.x;
        unsigned int changeY = static_cast<unsigned int>(samplePosition.y) - previousPosition.y;
        unsigned int directionDot =
            static_cast<unsigned int>(sampleDirection.x) * changeX +
            static_cast<unsigned int>(sampleDirection.y) * changeY;
        if (static_cast<int>(directionDot) < 0)
        {
            PrintIndentedDebugLog(GetFormationLog(*owner),
                "Reassign forced because of too radical change in direction\n");
            reassignPending = 1;
        }

        Point32 movement(
            static_cast<int>(static_cast<unsigned int>(samplePosition.x) - previousPosition.x),
            static_cast<int>(static_cast<unsigned int>(samplePosition.y) - previousPosition.y));
        sampleDirection = movement;
        PlaceSample(samplePosition, movement);
        ++sampleCount;
        UpdateSampleCompletionTime(previousPosition.x, previousPosition.y, timeRemaining);
        return 1;
    }

    if (sampleCount == 0)
    {
        for (FormationEntry* slot : unitEntries)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(static_cast<void*>(slot->unitType));
            if (unit->method == "form_move")
            {
                unit->SetPath(nullptr);
                unit->StopScript(0, 1, 0);
            }
        }
    }

    PrintIndentedDebugLog(GetFormationLog(*owner), "Sample path finished!\n");
    pathActive = 0;
    return 0;
}

void CVXFormObj::RecalcMinSpeed()
{
    FormationLogScope scope(GetFormationLog(*owner));
    PrintIndentedDebugLog(GetFormationLog(*owner), "CVXFormObj :: RecalcMinSpeed\n");

    stl::vector<CVXUnit*> units;
    int minimumNumerator;
    int minimumDenominator;
    int maximumNumerator;
    int maximumDenominator;
    owner->GetBaseAndAdjustedMovementSpeed(&minimumNumerator, &minimumDenominator);
    owner->GetBaseAndAdjustedMovementSpeed(&maximumNumerator, &maximumDenominator);
    float speedSum = static_cast<float>(maximumNumerator) / static_cast<float>(maximumDenominator);

    fastestUnit = owner;
    minSpeed = owner;
    CollectUnits(&units, CollectAllFormationUnits);

    for (CVXUnit* unit : units)
    {
        int numerator;
        int denominator;
        unit->GetBaseAndAdjustedMovementSpeed(&numerator, &denominator);

        if (minimumNumerator == 0 || denominator * minimumNumerator > numerator * minimumDenominator)
        {
            minimumNumerator = numerator;
            minSpeed = unit;
        }

        if (maximumNumerator == 0 || denominator * maximumNumerator < numerator * maximumDenominator)
        {
            maximumNumerator = numerator;
            maximumDenominator = denominator;
            fastestUnit = unit;
        }

        if (denominator != 0)
        {
            speedSum = static_cast<float>(numerator) / static_cast<float>(denominator) + speedSum;
        }
    }

    int averageDenominator = (maximumDenominator + minimumDenominator) / 2;
    unsigned int count = units.size() + 1;
    speedDenominator = averageDenominator;
    speedNumerator = static_cast<int>(
        (static_cast<long double>(speedSum) / static_cast<unsigned __int64>(count)) * averageDenominator);

    if (speedNumerator * minimumDenominator >
        (averageDenominator * minimumNumerator * FormationSpeedLimitNumerator) / FormationSpeedLimitDenominator)
    {
        speedNumerator = (minimumNumerator * FormationSpeedLimitNumerator) / FormationSpeedLimitDenominator;
        speedDenominator = minimumDenominator;
    }
}

void CVXFormObj::UpdateMinSpeed(int forceUpdate)
{
    RefreshFormationMinSpeed(*this, forceUpdate != 0);
}

// Compiler gap: not proven equal to the original (different: 44 of 52 trials agree. First difference: original: return ; rebuilt: fault access to 0x1000 (after 0 calls)). The game runs the original machine code for this function.
void CVXFormObj::CollectUnits(stl::vector<CVXUnit*>* output, unsigned int mode)
{
    if (mode == AllFormationUnits || mode == AssignedFormationUnits)
    {
        output->push_back(owner);
        for (FormationEntry* entry : unitEntries)
        {
            output->push_back(entry->GetAssignedUnit());
        }
    }

    if ((mode == AllFormationUnits || mode == PendingFormationUnits) && !pendingUnits.empty())
    {
        const unsigned int collectedCount = output->size();
        output->insert(output->end(), pendingUnits.size(), nullptr);
        stl::copy(pendingUnits.begin(), pendingUnits.end(), output->begin() + collectedCount);
    }
}

void CVXFormObj::UpdateReassign()
{
    if (!reassignPending || unitEntries.empty())
    {
        return;
    }

    FormationLayoutLogScope scope(owner->GetDebugLog());
    PrintIndentedDebugLog(owner->GetDebugLog(), "CVXFormObj :: UpdateReassign\n");
    stl::vector<CVXUnit*> units;
    stl::list<FormationEntry*> slots;
    Point32 averagePosition;
    ComputeAverageUnitPosition(&averagePosition);
    ExtractUnitsForReassignment(*this, units, slots);

    unsigned int sumX = 0;
    unsigned int sumY = 0;
    int count = 0;
    for (FormationEntry* slot : slots)
    {
        sumX += slot->worldX;
        sumY += slot->worldY;
        ++count;
    }

    int centerX = static_cast<int>(sumX) / count;
    int centerY = static_cast<int>(sumY) / count;
    AssignUnitsToFormationSlotsByClass(&units, averagePosition.x, averagePosition.y, &slots, centerX, centerY);
    unitEntries.assign(slots.begin(), slots.end());
    reassignPending = 0;
}

void CVXFormObj::AddUnit(CVXUnit* unit)
{
    FormationLogScope scope(GetFormationLog(*owner));
    PrintIndentedDebugLog(GetFormationLog(*owner), "CVXFormObj :: AddUnit - %u(%s)\n",
        static_cast<unsigned int>(unit->Handle), unit->GetSelectionClass()->className.c_str());
    unit->LeaveFormation();
    pendingUnits.push_back(unit);
    rebuildPending = 1;
    minSpeed = nullptr;
    fastestUnit = nullptr;
}

void CVXFormObj::RemoveUnit(CVXUnit* unit)
{
    if (!unit)
    {
        return;
    }

    FormationLogScope scope(GetFormationLog(*owner));
    PrintIndentedDebugLog(GetFormationLog(*owner), "CVXFormObj :: RemoveUnit - %u(%s)\n",
        static_cast<unsigned int>(unit->Handle), unit->GetSelectionClass()->className.c_str());

    auto entry = stl::find_if(unitEntries.begin(), unitEntries.end(),
        [unit](FormationEntry* slot)
        {
            return slot == static_cast<void*>(unit->formation);
        });
    if (entry != unitEntries.end())
    {
        unitEntries.erase(entry);
        --units_alive;
        ++units_died;
    }
    else
    {
        auto pending = stl::find(pendingUnits.begin(), pendingUnits.end(), unit);
        if (pending != pendingUnits.end())
        {
            auto following = pending;
            ++following;
            stl::copy(following, pendingUnits.end(), pending);
            pendingUnits.pop_back();
        }
    }

    if (minSpeed == unit)
    {
        minSpeed = nullptr;
    }
    if (fastestUnit == unit)
    {
        fastestUnit = nullptr;
    }
    if (unit->formation)
    {
        delete unit->formation;
        unit->formation = nullptr;
    }
    unit->SetPath(nullptr);
    rebuildPending = 1;
}

void CVXFormObj::AllUnitsRunScript(const char* script)
{
    HeroDebugLogSection section(GetHeroDebugLog(owner));
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: AllUnitsRunScript - unit_form_move.vs\n");
    for (FormationEntry* entry : unitEntries)
    {
        entry->GetAssignedUnit()->SetPath(nullptr);
        entry->worldX = InvalidFormationWorldCoordinate;
        entry->worldY = InvalidFormationWorldCoordinate;
        CVXUnit* unit = entry->GetAssignedUnit();
        CVXCmd* command = DispatchCommandBySignatureType(unit, script, NoCommandTarget);
        unit->CVXScriptObj::GiveCommand(command, 1);
    }
}

int CVXFormObj::ChangeDest(int x, int y, int range, int minRange, int option)
{
    FormationDestinationLogSection section(GetHeroDebugLog(owner));
    PrintIndentedDebugLog(GetHeroDebugLog(owner),
        "CVXFormObj :: ChangeDest - pt: %d,%d  range: %d  minrange: %d\n", x, y, range, minRange);
    Point32 positionStorage;
    samplePosition = *owner->GetInterpolatedPosition(&positionStorage);
    should_lock = option;
    sampleCount = 0;
    blocking_gate = NoBlockingGate;
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "sample initial center - pt: %d,%d\n", samplePosition.x, samplePosition.y);
    if (!path)
    {
        path = new CVXPathRetry(nullptr);
    }
    if (path->UpdatePathToPoint(0, x, y, range, minRange, this, 1))
    {
        const int length = path->GetRemainingLength();
        PrintIndentedDebugLog(GetHeroDebugLog(owner), "formation path length is %d\n", length);
        PrintIndentedDebugLog(GetHeroDebugLog(owner), "formation path type is %d\n", path->destinationMode);
        pathActive = 1;
        AllUnitsRunScript("form_move");
        return 1;
    }

    pathActive = 0;
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "unable to change dest for the formation path!\n");
    for (FormationEntry* entry : unitEntries)
    {
        StopFormationMovement(entry->GetAssignedUnit());
    }
    delete path;
    path = nullptr;
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "unable to change dest - returning\n");
    return 0;
}

int CVXFormObj::ChangeDestToObject(CVXMapObj* target, int range, int minRange, int option)
{
    Point32 positionStorage;
    samplePosition = *owner->GetInterpolatedPosition(&positionStorage);
    should_lock = option;
    sampleCount = 0;
    blocking_gate = NoBlockingGate;
    if (!path)
    {
        path = new CVXPathRetry(nullptr);
    }
    if (path->UpdatePathToObject(0, static_cast<CVXScriptObj*>(target), range, minRange, this, 1))
    {
        pathActive = 1;
        AllUnitsRunScript("form_move");
        return 1;
    }

    pathActive = 0;
    for (FormationEntry* entry : unitEntries)
    {
        StopFormationMovement(entry->GetAssignedUnit());
    }
    delete path;
    path = nullptr;
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "unable to change dest - returning\n");
    return 0;
}

void CVXFormObj::UpdateMove()
{
    HeroDebugLogSection section(GetHeroDebugLog(owner));
    PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: UpdateMove\n");
    if (!path)
    {
        return;
    }

    const bool rebuild = rebuildPending != 0;
    if (rebuild)
    {
        HeroDebugLogSection rebuildSection(GetHeroDebugLog(owner));
        PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: UpdateRebuild\n");
        const stl::vector<CVXUnit*> units = pendingUnits;
        RebuildLayout();
        for (CVXUnit* unit : units)
        {
            CVXCmd* command = DispatchCommandBySignatureType(unit, "form_move", NoCommandTarget);
            unit->CVXScriptObj::GiveCommand(command, 1);
        }
    }

    if (static_cast<int>(sampleCount) > 0 && rebuild)
    {
        PlaceSample(samplePosition, sampleDirection);
        for (FormationEntry* entry : unitEntries)
        {
            if (entry->GetAssignedUnit()->path)
            {
                static_cast<CVXPathRetry*>(entry->GetAssignedUnit()->path)->RecastPathfind(
                    InvalidFormationWorldCoordinate, InvalidFormationWorldCoordinate);
            }
        }
        return;
    }

    UpdateReassign();
}

void AssignUnitsToNearestFormationSlots(stl::vector<CVXUnit*>* units, int originX, int originY,
    stl::list<UnitFormationMovement*>* availableSlots, int offsetX, int offsetY)
{
    for (CVXUnit* unit : *units)
    {
        Point32 storage;
        Point32* position = unit->GetInterpolatedPosition(&storage);
        int relativeX = position->x - originX;
        int relativeY = position->y - originY;
        auto nearest = availableSlots->end();
        double nearestDistance = 1e36;
        for (auto current = availableSlots->begin(); current != availableSlots->end(); ++current)
        {
            UnitFormationMovement* slot = *current;
            double dx = (relativeX - slot->exitPosition.x) + offsetX;
            double dy = (offsetY - slot->exitPosition.y) + relativeY;
            double distance = dx * dx + dy * dy;
            if (distance < nearestDistance)
            {
                nearest = current;
                nearestDistance = distance;
            }
        }
        if (nearest == availableSlots->end())
            continue;
        UnitFormationMovement* slot = *nearest;
        availableSlots->erase(nearest);
        slot->unit = unit;
        unit->formation = slot;
    }
}

void AssignUnitsToFormationSlotsByClass(stl::vector<CVXUnit*>* units, int originX, int originY,
    stl::list<UnitFormationMovement*>* slots, int offsetX, int offsetY)
{
    stl::vector<CVXUnit*> remaining(*units);
    stl::list<UnitFormationMovement*> unmatched(*slots);
    while (!remaining.empty())
    {
        ScriptClassDefinition* definition = remaining.front()->definition;
        stl::vector<CVXUnit*> selected;
        stl::list<UnitFormationMovement*> matched;
        for (auto current = remaining.begin(); current != remaining.end();)
        {
            if ((*current)->definition == definition)
            {
                selected.push_back(*current);
                current = remaining.erase(current);
            }
            else
                ++current;
        }
        for (auto current = unmatched.begin(); current != unmatched.end();)
        {
            UnitFormationMovement* slot = *current;
            if (static_cast<void*>(slot->unit) == static_cast<void*>(definition))
            {
                matched.push_front(slot);
                current = unmatched.erase(current);
            }
            else
                ++current;
        }
        AssignUnitsToNearestFormationSlots(&selected, originX, originY, &matched, offsetX, offsetY);
    }
}

__declspec(noinline) void CVXFormObj::InitializeUnitSlotAssignments(
    stl::vector<CVXUnit*>* units, stl::list<FormationEntry*>* slots)
{
    for (FormationEntry* slot : *slots)
    {
        slot->worldX = 0;
        slot->worldY = 0;
    }

    AssignUnitsToFormationSlotsByClass(units, 0, 0, slots, 0, 0);
    reassignPending = 1;
}

int CVXFormObj::HasNoUnresolvedRetry()
{
    return !path || pathActive != 0;
}

Point32 CVXFormObj::GetDestinationPosition()
{
    return path ? path->GetDestinationPosition() : samplePosition;
}

void CVXFormObj::UpdateSampleCompletionTime(int, int, int)
{
    {
        FormationDestinationLogSection section(GetHeroDebugLog(owner));
        PrintIndentedDebugLog(GetHeroDebugLog(owner), "CVXFormObj :: UpdateMinSpeed\n");
        if (!minSpeed || !fastestUnit)
        {
            RecalcMinSpeed();
        }
    }

    const int allowance = !path || pathActive ? FormationMovementAllowance : 0;
    int count = 0;
    int totalDelay = 0;
    for (FormationEntry* entry : unitEntries)
    {
        totalDelay += GetFormationCompletionDelay(entry->GetAssignedUnit(), *this, allowance);
        ++count;
    }

    const int ownerDelay = GetFormationCompletionDelay(owner, *this, allowance);
    const int now = g_game->threadManagers[0]->currentTime;
    ++count;
    sample_start_time = now;
    sampleTime = (count / 2 + ownerDelay + totalDelay) / count + now;
}

void CVXFormObj::Persist(CVXPersistStream* stream)
{
    PersistTagScope formationScope(stream, "formation");
    stl::string formationName;
    int count;
    unsigned short handle;

    owner = static_cast<CVXHero*>(stream->SerializeObject(owner, "hero", 0));
    minSpeed = static_cast<CVXUnit*>(stream->SerializeObject(minSpeed, "minunit", 0));
    fastestUnit = static_cast<CVXUnit*>(stream->SerializeObject(fastestUnit, "maxunit", 0));
    path = static_cast<CVXPathRetry*>(stream->SerializeObject(path, "samplepath", 0));
    pathActive = !path || !path->path || path->path->GetRemainingLength() != 0;

    if (!stream->loading)
    {
        stream->SerializeString(&formationDefinition->name, "class");
        {
            PersistTagScope cacheScope(stream, "UnitCacheList");
            count = static_cast<int>(pendingUnits.size());
            stream->SerializeLong(&count, "size");
            for (auto current = pendingUnits.begin(); current != pendingUnits.end(); ++current)
            {
                handle = (*current)->Handle;
                stream->SerializeHandle(&handle, "unit");
            }
        }
        {
            PersistTagScope unitsScope(stream, "UnitList");
            count = static_cast<int>(unitEntries.size());
            stream->SerializeLong(&count, "size");
            for (auto current = unitEntries.begin(); current != unitEntries.end(); ++current)
            {
                FormationEntry* entry = *current;
                stream->SerializeIntPair(&entry->x, "orig");
                stream->SerializeIntPair(&entry->worldX, "sample");
                handle = entry->GetAssignedUnit()->Handle;
                stream->SerializeHandle(&handle, "unit");
            }
        }
        {
            PersistTagScope heroScope(stream, "Hero");
            stream->SerializeIntPair(&owner->formation->localX, "orig");
            stream->SerializeIntPair(&owner->formation->exitPosition.x, "sample");
        }
    }
    else
    {
        if (owner)
        {
            owner->formObject = this;
            RestoreFormationPathOwner(owner, this);
        }
        if (path)
        {
            path->formationOwner = this;
        }

        stream->SerializeString(&formationName, "class");
        formationDefinition = g_formationLibrary->FindFormation(formationName.c_str());

        handle = InvalidUnitHandle;
        {
            PersistTagScope cacheScope(stream, "UnitCacheList");
            stream->SerializeLong(&count, "size");
            for (; count != 0; --count)
            {
                stream->SerializeHandle(&handle, "unit");
                pendingUnits.push_back(static_cast<CVXUnit*>(ResolveHandle(handle)));
            }
        }
        {
            PersistTagScope unitsScope(stream, "UnitList");
            stream->SerializeLong(&count, "size");
            for (; count != 0; --count)
            {
                unsigned short unitHandle = InvalidUnitHandle;
                UnitFormationMovement* slot = new UnitFormationMovement;
                stream->SerializeIntPair(&slot->localX, "orig");
                stream->SerializeIntPair(&slot->exitPosition.x, "sample");
                stream->SerializeHandle(&unitHandle, "unit");
                slot->unit = static_cast<CVXUnit*>(ResolveHandle(unitHandle));
                slot->unit->formation = slot;
                slot->pathResetOption = this;
                RestoreFormationPathOwner(slot->unit, this);
                unitEntries.push_back(static_cast<FormationEntry*>(static_cast<void*>(slot)));
            }
        }
        {
            PersistTagScope heroScope(stream, "Hero");
            owner->formation = new UnitFormationMovement;
            stream->SerializeIntPair(&owner->formation->localX, "orig");
            stream->SerializeIntPair(&owner->formation->exitPosition.x, "sample");
            owner->formation->unit = owner;
            owner->formation->pathResetOption = this;
        }
    }

    stream->SerializeUnsignedInt(&rebuildPending, "rebuild_flag");
    stream->SerializeUnsignedInt(&reassignPending, "reassign_flag");
    stream->SerializeUnsignedInt(&units_alive, "units_alive");
    stream->SerializeUnsignedInt(&units_died, "units_died");
    stream->SerializeUnsignedInt(&shape_dist, "shape_dist");
    stream->SerializeUnsignedInt(&shape_chaos, "shape_chaos");
    stream->SerializeLong(&formationRadius, "radius");
    stream->SerializeLong(&sampleDirection.x, "sample_dir_x");
    stream->SerializeLong(&sampleDirection.y, "sample_dir_y");
    stream->SerializeLong(&samplePosition.x, "sample_center_x");
    stream->SerializeLong(&samplePosition.y, "sample_center_y");
    stream->SerializeLong(&sampleCount, "sample_num");
    stream->SerializeInt(&sample_start_time, "sample_start_time");
    stream->SerializeInt(&sampleTime, "sample_end_time");
    stream->SerializeLong(&speedNumerator, "min_step");
    stream->SerializeLong(&speedDenominator, "min_duration");
    stream->SerializeUnsignedInt(&should_lock, "should_lock");
    stream->SerializeHandle(&blocking_gate, "blocking_gate");
}

// Compiler gap: not proven equal to the original (different: 33 of 56 trials agree. First difference: call #68: original calls 00487b60, rebuilt calls 00487c60). The game runs the original machine code for this function.
void PersistFormations(CVXPersistStream* archive)
{
    PersistTagScope outer(archive, "formations");
    PersistTagScope inner(archive, "formations");
    unsigned int count;
    {
        XmlTagScope properties(archive, "properties");
        if (!archive->loading)
        {
            count = 0;
            for (auto formation = g_formationList.begin(); formation != g_formationList.end(); ++formation)
                ++count;
            archive->SerializeInt(&count, "count");
        }
        else
        {
            archive->SerializeInt(&count, "count");
            g_formationList.clear();
        }
    }

    auto current = g_formationList.begin();
    CVXPersistent* formation = static_cast<CVXPersistent*>(static_cast<void*>(archive));
    for (unsigned int index = 0; index < count; ++index)
    {
        {
            XmlTagScope object(archive, "object");
            if (!archive->loading)
            {
                archive->SerializeObject(*current, "formation", 0);
            }
            else
            {
                formation = archive->SerializeObject(formation, "formation", 0);
                g_formationList.push_back(static_cast<CVXFormObj*>(formation));
            }
        }
        ++current;
    }
}
