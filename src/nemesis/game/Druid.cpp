#include "game/Druid.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Item.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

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

const unsigned int UnitObjectFlag = 0x00400000u;
const unsigned int ExcludedObjectFlag = 0x08000000u;
const unsigned int CursedUnitFlag = 0x08000000u;
const unsigned short InvalidSacrificeHandle = 0xffff;
const unsigned int InsufficientHealingDeficitScore = 1000;
const unsigned int HealingHealthWeight = 300;

template<class Object>
static void* QueryAreaRelatedClass(Object* object, const char* className)
{
    CObject* base = object;
    return base ? base->CastTo(className) : nullptr;
}

bool UsesGlobalSpellMethod(const CVXScriptObj* object)
{
    return object->method == "globalspell";
}

constexpr unsigned short InvalidObjectHandle = 0xffff;
constexpr unsigned int SacrificeExcludedFlag = 0x08000000;
constexpr int AcceptedCandidateScore = 0x55555555;
constexpr int SpatialCellSize = 256;
constexpr int SpatialGridWidth = 128;
constexpr int CircleIntersects = 1;
constexpr int CircleContains = 2;

#pragma pack(push, 1)
struct DruidUnitSelectionContext
{
    unsigned char mode;
    unsigned char reserved;
    CVXDruid* druid;
};
#pragma pack(pop)

ScriptClassDefinition* GetScriptClass(CVXMapObj* object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object->definition);
}

constexpr int HealTargetMode = 1;

// Returns false when the selection wants no further candidates.
bool ConsiderHealTargetsInCell(const SpatialObjectCell& cell, int coverage, Circle& circle,
    HealTargetSelection& selection)
{
    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (coverage == CircleIntersects && circle.ClassifyPoint(&object->position) != CircleContains)
            continue;
        if (!(object->dwFlags & selection.masks.spatialMask) || !selection.masks.MatchesPlayerMask(object))
            continue;
        if (!selection.ConsiderTarget(static_cast<CVXUnit*>(object)))
            return false;
    }
    return true;
}

void ConsiderHealTargetsInCircle(Circle& circle, HealTargetSelection& selection)
{
    World* world = g_world;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    const int firstColumn = bounds.left / SpatialCellSize;
    const int columns = bounds.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    const unsigned int mask = selection.masks.spatialMask;

    for (unsigned int row = bounds.top / SpatialCellSize; row <= lastRow; ++row)
    {
        const SpatialObjectCell* cell = &world->cells[row * SpatialGridWidth + firstColumn];
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
            (firstColumn + 1) * SpatialCellSize - 1, (row + 1) * SpatialCellSize - 1);
        for (int column = 0; column < columns; ++column, ++cell, cellBounds.Offset(SpatialCellSize, 0))
        {
            if (!(cell->objectFlags & mask))
                continue;

            const int coverage = circle.ClassifyRectangle(&cellBounds);
            if (coverage != CircleIntersects && coverage != CircleContains)
                continue;
            if (!ConsiderHealTargetsInCell(*cell, coverage, circle, selection))
                return;
        }
    }
}

constexpr unsigned short InvalidDruidTargetHandle = 0xffff;
constexpr unsigned int DruidTargetUnitFlag = 0x00400000;
}

void* CreateDruid()
{
    return new CVXDruid;
}

unsigned short* CVXDruid::GetSacrificeHandle(unsigned short* output)
{
    *output = sacrifice_handle;
    return output;
}

bool FinalSacrificeCollector::CollectUnit(CVXMapObj* volatile candidate)
{
    const unsigned int excludedObjectFlag = 0x08000000;
    ScriptClassDefinition* candidateClass =
        static_cast<ScriptClassDefinition*>(static_cast<void*>(candidate->definition));
    if (!candidateClass->IsDerivedFrom(mageClass))
    {
        return true;
    }

    CObject* volatile queryObject = candidate;
    if (!queryObject)
    {
        return true;
    }

    CVXDruid* druid = static_cast<CVXDruid*>(queryObject->CastTo(g_cvxDruidClassName));
    if (!druid || (druid->dwFlags & excludedObjectFlag))
    {
        return true;
    }

    if (druid->method == "globalspell" &&
        druid->stonehengeId == static_cast<unsigned short>(building->Handle))
    {
        return true;
    }

    unsigned short unitId = static_cast<unsigned short>(druid->Handle);
    collectedUnits->objectIds.push_back(unitId);
    return true;
}

unsigned char MageCountVisitor::Visit(CVXMapObj* object)
{
    CObject* volatile queryObject = object;
    CVXScriptObj* scriptObject = queryObject
        ? static_cast<CVXScriptObj*>(queryObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (!IsNullOrDead(scriptObject) && !(scriptObject->dwFlags & ExcludedObjectFlag))
    {
        ScriptClassDefinition* objectClass =
            static_cast<ScriptClassDefinition*>(static_cast<void*>(scriptObject->definition));
        if (objectClass->IsDerivedFrom(mageClass))
        {
            ++count;
        }
    }
    return 1;
}

void CollectHeldFinalSacrificeTargets(void* context)
{
    constexpr unsigned int SacrificeExcludedFlag = 0x08000000;
    FinalSacrificeCollector& collector = *static_cast<FinalSacrificeCollector*>(context);
    const unsigned int mask = collector.objectMask;
    for (unsigned short holderId : g_holderHandles)
    {
        CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(holderId));
        CVXHolder* holder = static_cast<CVXHolder*>(QueryAreaRelatedClass(object, g_holderClassName));
        if (!holder)
        {
            continue;
        }
        for (unsigned short unitId : holder->containedUnits.objectIds)
        {
            CHandleObject* entry = static_cast<CHandleObject*>(ResolveHandle(unitId));
            CVXScriptObj* script = static_cast<CVXScriptObj*>(QueryAreaRelatedClass(entry, g_scriptObjClassName));
            if (IsNullOrDead(script) || !(script->dwFlags & mask) ||
                !script->GetSelectionClass()->IsDerivedFrom(collector.mageClass))
            {
                continue;
            }
            CVXDruid* druid = static_cast<CVXDruid*>(QueryAreaRelatedClass(script, g_cvxDruidClassName));
            if (!druid || (druid->dwFlags & SacrificeExcludedFlag))
            {
                continue;
            }
            if (druid->method == "globalspell" && druid->stonehengeId == collector.building->Handle)
            {
                continue;
            }
            collector.collectedUnits->objectIds.push_back(druid->Handle);
        }
    }
}

const char* CVXDruid::GetClassName()
{
    return g_cvxDruidClassName;
}

void* CVXDruid::CastTo(const char* className)
{
    if (className == g_cvxDruidClassName)
    {
        return this;
    }
    return CVXUnit::CastTo(className);
}

CVXDruid::~CVXDruid()
{
}

void CVXDruid::OnAttacked(CHandleObject* attacker)
{
    jupiterAngerTargetId = attacker->Handle;
}

int CVXDruid::CanExecuteCommand(int command)
{
    if (UsesGlobalSpellMethod(this))
        return 0;
    return CVXScriptObj::CanExecuteCommand(command);
}

CVXMapObj* CVXDruid::Clone(CVXMapObj** result)
{
    *result = new CVXDruid(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

void CVXDruid::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Druid");
    stream->SerializeHandle(&sacrifice_handle, "sacrifice_handle");
    stream->SerializeHandle(&stonehengeId, "stonehenge_handle");
    stream->SerializeHandle(&jupiterAngerTargetId, "last_attacker");
    CVXUnit::Persist(stream);
}

int ScoreDruidUnitCandidate(CVXMapObj* object, CVXMapObj* unused, unsigned int context)
{
    CVXUnit* candidate = static_cast<CVXUnit*>(object);
    DruidUnitSelectionContext& selection = *reinterpret_cast<DruidUnitSelectionContext*>(context);
    if (!candidate || !(candidate->dwFlags & UnitObjectFlag) || candidate->IsDead())
        return -1;
    if (selection.druid->IsEnemy(candidate) || selection.mode == 1)
        return -1;

    if (selection.mode == 2)
    {
        if (GetScriptClass(candidate)->IsDerivedFromName("Military") &&
            candidate->experience < selection.druid->experience / 2)
            return AcceptedCandidateScore;
    }
    else if (candidate->experience > selection.druid->experience)
    {
        return AcceptedCandidateScore;
    }
    return -1;
}

unsigned short* FindDruidUnit2HTL(unsigned short* result, int mode, CVXDruid* druid, unsigned int range)
{
    Point32 position;
    if (mode != HealTargetMode)
    {
        DruidUnitSelectionContext selection;
        selection.mode = static_cast<unsigned char>(mode);
        selection.druid = druid;
        const unsigned int context = reinterpret_cast<unsigned int>(&selection);
        CVXMapObj* unit = g_world->SelectObjectInCircle(druid->GetTargetPosition(&position), range, ~0u,
            ScoreDruidUnitCandidate, context, druid->player->playerIndex);
        const bool accepted = ScoreDruidUnitCandidate(unit, nullptr, context) == AcceptedCandidateScore;
        *result = accepted ? static_cast<unsigned short>(unit->Handle) : InvalidObjectHandle;
        return result;
    }

    HealTargetSelection selection;
    selection.masks.Initialize(druid->player->playerIndex, druid->player->enemyMask ^ 0xffff);
    selection.druid = druid;
    selection.bestScore = ~0u;
    selection.selectedTarget = nullptr;
    int healAmount;
    g_gameplayConfiguration->ReadInteger("GamePlay", "HealAmount", &healAmount);
    selection.healAmount = druid->GetLevel() + healAmount;

    const Point32* center = druid->GetTargetPosition(&position);
    Circle circle;
    circle.center.x = center->x;
    circle.center.y = center->y;
    circle.radius = druid->sight;
    circle.radiusSquared = circle.radius * circle.radius;
    ConsiderHealTargetsInCircle(circle, selection);

    const CVXUnit* target = selection.selectedTarget;
    *result = target ? static_cast<unsigned short>(target->Handle) : InvalidObjectHandle;
    return result;
}

int HealTargetSelection::ConsiderTarget(CVXUnit* volatile candidate)
{
    if (!candidate || !(candidate->dwFlags & UnitObjectFlag))
    {
        candidate = nullptr;
    }

    CVXDruid* healingDruid = druid;
    if (IsNullOrDead(candidate) || candidate->health == candidate->maxhealth)
    {
        return 1;
    }

    CObject* volatile queryObject = static_cast<CVXMapObj*>(candidate);
    if (queryObject)
    {
        CVXDruid* targetDruid = static_cast<CVXDruid*>(queryObject->CastTo(g_cvxDruidClassName));
        if (targetDruid && (targetDruid->sacrifice_handle != InvalidSacrificeHandle || targetDruid == healingDruid))
        {
            return 1;
        }
    }

    queryObject = static_cast<CVXMapObj*>(candidate);
    if (queryObject && queryObject->CastTo(g_cvxShipClassName))
    {
        return 1;
    }

    healingDruid = druid;
    unsigned int score = InsufficientHealingDeficitScore;
    if (static_cast<unsigned int>(candidate->maxhealth) - static_cast<unsigned int>(candidate->health) >=
        static_cast<unsigned int>(healAmount))
    {
        int distancePenalty = static_cast<int>(
            static_cast<unsigned int>(healingDruid->GetSeparationDistance(candidate)) -
            static_cast<unsigned int>(healingDruid->range));
        if (distancePenalty > 0)
        {
            distancePenalty = static_cast<int>(
                static_cast<unsigned int>(healingDruid->GetSeparationDistance(candidate)) -
                static_cast<unsigned int>(healingDruid->range));
        }
        else
        {
            distancePenalty = 0;
        }

        int weightedHealth = static_cast<int>(static_cast<unsigned int>(candidate->health) * HealingHealthWeight);
        score = static_cast<unsigned int>(weightedHealth / candidate->maxhealth) +
                static_cast<unsigned int>(distancePenalty);
    }

    if (score < bestScore)
    {
        bestScore = score;
        selectedTarget = candidate;
    }
    return 1;
}

int FilterUnitBelowILevel(CVXMapObj* object, CVXMapObj* unused, unsigned int context)
{
    const int limit = static_cast<int>(context);
    if (!object || !(object->dwFlags & UnitObjectFlag))
        return -1;
    CVXUnit* unit = static_cast<CVXUnit*>(object);
    if (unit->IsDead() || GetLevelFromExperience(unit->experience) >= limit)
        return -1;
    if (GetScriptClass(unit)->IsDerivedFromName("Military") ||
        GetScriptClass(unit)->IsDerivedFromName("BaseMage"))
        return AcceptedCandidateScore;
    return -1;
}

unsigned short* FindDruidUnitBelowILevel(unsigned short* result, int limit, CVXDruid* druid, unsigned int range)
{
    Point32 position;
    CVXMapObj* candidate = g_world->SelectObjectInCircle(
        druid->GetTargetPosition(&position), range, ~druid->player->enemyMask & 0xffff,
        FilterUnitBelowILevel, limit, druid->player->playerIndex);
    if (candidate && (candidate->dwFlags & DruidTargetUnitFlag) && candidate != druid)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(candidate);
        if (!druid->IsEnemy(unit) && GetLevelFromExperience(unit->experience) < limit &&
            (unit->GetSelectionClass()->IsDerivedFromName("Military") ||
             unit->GetSelectionClass()->IsDerivedFromName("BaseMage")))
        {
            *result = unit->Handle;
            return result;
        }
    }

    *result = InvalidDruidTargetHandle;
    return result;
}

bool CurseTargetSelection::ConsiderTarget(CVXUnit* candidate)
{
    if (!candidate || !(candidate->dwFlags & UnitObjectFlag) ||
        (candidate->dwFlags & ExcludedObjectFlag) || (candidate->unitFlags & CursedUnitFlag))
    {
        return true;
    }

    int score = static_cast<int>(static_cast<unsigned int>(candidate->maxattack) -
                                 static_cast<unsigned int>(candidate->minattack));
    if (score > bestScore)
    {
        bestTarget = candidate;
        bestScore = score;
    }
    return true;
}
