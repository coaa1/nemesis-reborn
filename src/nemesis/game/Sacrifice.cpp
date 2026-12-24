#include "game/Sacrifice.h"

#include "base/Geometry.h"
#include "game/Command.h"
#include "game/Druid.h"
#include "game/GlobalSpells.h"
#include "game/PlayerState.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned short InvalidUnitId = 0xffff;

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

const unsigned int MercyProtectionFlag = 0x10000000;
const unsigned int PlayerMaskBits = 0xffff;
const int SpatialCellSize = 256;
const unsigned int SpatialRowCells = 128;

enum CircleRelation
{
    CircleOverlapsRectangle = 1,
    CircleContainsRectangle = 2,
    CircleContainsPoint = 2
};

void* CastToSacrificeClass(CVXSacrifice& sacrifice, const char* className)
{
    if (className == g_cvxSacrificeClassName)
        return &sacrifice;
    return sacrifice.CVXScriptObj::CastTo(className);
}

stl::list<SacrificeUnitTime>::iterator FindSacrificeDruid(
    stl::list<SacrificeUnitTime>& participants, unsigned short unitId)
{
    return stl::find_if(participants.begin(), participants.end(),
        [unitId](const SacrificeUnitTime& participant)
        {
            return participant.unitId == unitId;
        });
}

void ClearMercyProtection(stl::vector<unsigned short>& unitIds)
{
    for (auto unitId = unitIds.begin(); unitId != unitIds.end(); ++unitId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*unitId));
        if (unit)
            unit->SetUnitFlags(MercyProtectionFlag, 0);
    }
}

bool ProtectUnitsInCell(SpatialObjectCell& cell, Circle& circle, const Rect32& rectangle,
                              CoverOfMercyVisitor& visitor, ObjectPlayerQueryMasks& queryMasks,
                              unsigned int objectMask)
{
    if (!(cell.objectFlags & objectMask))
        return true;

    int relation = circle.ClassifyRectangle(&rectangle);
    if (relation != CircleOverlapsRectangle && relation != CircleContainsRectangle)
        return true;

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (relation == CircleOverlapsRectangle &&
            circle.ClassifyPoint(&object->position) != CircleContainsPoint)
            continue;
        if (!(object->dwFlags & objectMask))
            continue;
        if (!queryMasks.MatchesPlayerMask(object))
            continue;
        if (!visitor.ProtectUnit(object))
            return false;
    }
    return true;
}

void InitializeMercyQuery(CoverOfMercyVisitor& visitor, ObjectPlayerQueryMasks& queryMasks,
                                 const PlayerState& player)
{
    queryMasks.Initialize(player.playerIndex, ~player.enemyMask & PlayerMaskBits);
    visitor.objectMask = queryMasks.spatialMask;
    visitor.playerMask = queryMasks.playerMask;
}

void CollectMercyUnits(World& world, Circle& circle, CoverOfMercyVisitor& visitor,
                              ObjectPlayerQueryMasks& queryMasks)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    unsigned int objectMask = visitor.objectMask;
    int firstColumn = bounds.left / SpatialCellSize;
    int lastColumn = bounds.right / SpatialCellSize;
    unsigned int firstRow = bounds.top / SpatialCellSize;
    unsigned int lastRow = bounds.bottom / SpatialCellSize;
    bool stopped = false;

    for (unsigned int row = firstRow; row <= lastRow && !stopped; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
                         (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialRowCells + column];
            if (!ProtectUnitsInCell(cell, circle, cellBounds, visitor, queryMasks, objectMask))
            {
                stopped = true;
                break;
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

void PersistMercyUnitIds(stl::vector<unsigned short>& protectedUnitIds, CVXPersistStream* stream)
{
    PersistTagScope protectedScope(stream, "protected_units");
    int count;
    {
        XmlTagScope propertiesScope(stream, "properties");
        if (!stream->loading)
            count = protectedUnitIds.size();
        stream->SerializeInt(&count, "count");
        if (stream->loading)
            protectedUnitIds.clear();
    }

    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (!stream->loading)
        {
            stream->SerializeHandle(&protectedUnitIds[index], "unit");
            continue;
        }

        unsigned short unitId = InvalidUnitId;
        DoNothing();
        stream->SerializeHandle(&unitId, "unit");
        protectedUnitIds.push_back(unitId);
    }
}

const unsigned int MercyEligibleObjectFlag = 0x00400000u;
const unsigned int MercyExcludedObjectFlag = 0x08000000u;
const unsigned int MercyProtectionUnitFlag = 0x10000000u;
const int SacrificeHealthReserveDivisor = 10;
const unsigned int MillisecondsPerSecond = 1000;

struct SacrificeDamageBuckets
{
    stl::vector<stl::list<CVXScriptObj*>*> lists;

    ~SacrificeDamageBuckets()
    {
        for (stl::list<CVXScriptObj*>* bucket : lists)
        {
            delete bucket;
        }
    }
};

void ApplySacrificeDamage(CVXScriptObj* druid, int amount)
{
    druid->ApplyDamage(amount);
    PlayerGameStatistics* statistics = g_game->gameStatistics.GetActivePlayerStatistics(druid->player->playerIndex);
    statistics->healthSacrificed += amount;
}
}

void* CreateSacrifice()
{
    return new CVXSacrifice;
}

void* CreateProtectiveSacrifice()
{
    return new CVXProtectiveSacrifice;
}

const char* CVXSacrifice::GetClassName()
{
    return g_cvxSacrificeClassName;
}

void* CVXSacrifice::CastTo(const char* className)
{
    return CastToSacrificeClass(*this, className);
}

CVXSacrifice::CVXSacrifice(void* source)
    : CVXScriptObj(source)
{
    consumecount = 0;
    int configuredThroughput;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SacrificeThroughput", &configuredThroughput);
    throughput = configuredThroughput;
    empty = 0;
}

CVXSacrifice::~CVXSacrifice()
{
    ClearDamageMagicReferences(Handle);
    for (const SacrificeUnitTime& participant : druids)
    {
        CVXDruid* druid = static_cast<CVXDruid*>(ResolveHandle(participant.unitId));
        if (druid)
            druid->sacrifice_handle = InvalidUnitId;
    }
}

int CVXSacrifice::AddDruid(CVXDruid* druid, unsigned int expirationTime)
{
    CVXSacrifice* previousSacrifice = static_cast<CVXSacrifice*>(ResolveHandle(druid->sacrifice_handle));
    if (previousSacrifice && previousSacrifice != this)
        previousSacrifice->RemoveDruid(druid);

    unsigned short unitId = druid->Handle;
    druid->sacrifice_handle = Handle;
    auto participant = FindSacrificeDruid(druids, unitId);
    if (participant != druids.end())
    {
        participant->expirationTime = expirationTime;
        return 1;
    }

    druids.push_back(SacrificeUnitTime{unitId, expirationTime});
    return 1;
}

void CVXSacrifice::RemoveDruid(CVXDruid* druid)
{
    for (auto participant = druids.begin(); participant != druids.end(); ++participant)
    {
        if (participant->unitId == druid->Handle)
        {
            druids.erase(participant);
            druid->sacrifice_handle = InvalidUnitId;
            return;
        }
    }
}

void CVXSacrifice::PruneDruids(unsigned int currentTime)
{
    for (auto participant = druids.begin(); participant != druids.end();)
    {
        CVXDruid* druid = static_cast<CVXDruid*>(ResolveHandle(participant->unitId));
        if (!druid || druid->health <= druid->maxhealth / SacrificeHealthReserveDivisor ||
            participant->expirationTime < currentTime)
        {
            participant = druids.erase(participant);
            if (druid)
            {
                druid->sacrifice_handle = InvalidUnitId;
            }
        }
        else
        {
            ++participant;
        }
    }
    empty = druids.empty();
}

int CVXSacrifice::ConsumeDruidHealth(int amount, int elapsedMilliseconds)
{
    SacrificeDamageBuckets damageBuckets;
    const int requestedAmount = amount;
    PruneDruids(threadManager->currentTime);
    if (empty)
    {
        return 0;
    }

    ++consumecount;
    const int maximumDamage = static_cast<unsigned int>(throughput) *
        static_cast<unsigned int>(elapsedMilliseconds) / MillisecondsPerSecond;
    for (int damage = 0; damage <= maximumDamage; ++damage)
    {
        damageBuckets.lists.push_back(new stl::list<CVXScriptObj*>);
    }

    for (const SacrificeUnitTime& participant : druids)
    {
        CVXScriptObj* druid = static_cast<CVXScriptObj*>(ResolveHandle(participant.unitId));
        int availableHealth = druid->health - druid->maxhealth / SacrificeHealthReserveDivisor;
        if (availableHealth > maximumDamage)
        {
            availableHealth = maximumDamage;
        }
        damageBuckets.lists[availableHealth]->push_back(druid);
    }

    int remainingDruids = static_cast<int>(druids.size());
    int share = amount / remainingDruids;
    int remainder = amount % remainingDruids;
    int damage = 1;
    auto participant = damageBuckets.lists[damage]->begin();

    while (remainingDruids)
    {
        if (damage >= share + (remainder != 0))
        {
            break;
        }
        if (participant == damageBuckets.lists[damage]->end())
        {
            if (++damage > maximumDamage)
            {
                break;
            }
            participant = damageBuckets.lists[damage]->begin();
            continue;
        }

        ApplySacrificeDamage(*participant, damage);
        amount -= damage;
        --remainingDruids;
        if (remainingDruids)
        {
            share = amount / remainingDruids;
            remainder = amount % remainingDruids;
        }
        ++participant;
    }

    if (remainingDruids && damage <= maximumDamage)
    {
        int ordinal = 0;
        while (amount > 0)
        {
            if (participant == damageBuckets.lists[damage]->end())
            {
                if (++damage > maximumDamage)
                {
                    break;
                }
                participant = damageBuckets.lists[damage]->begin();
                continue;
            }

            const bool extra = (consumecount + ordinal) % remainingDruids < remainder;
            const int contribution = share + extra;
            ApplySacrificeDamage(*participant, contribution);
            ++participant;
            amount -= contribution;
            ++ordinal;
        }
    }
    return requestedAmount - amount;
}

void CVXSacrifice::Persist(CVXPersistStream* stream)
{
    CVXScriptObj::Persist(stream);
    PersistTagScope sacrificeScope(stream, "Sacrifice");
    stream->SerializeLong(&consumecount, "consumecount");
    stream->SerializeUnsignedInt(&empty, "empty");
    stream->SerializeLong(&throughput, "throughput");
    PersistTagScope unitsScope(stream, "Units");
    int count = static_cast<int>(druids.size());
    stream->SerializeLong(&count, "count");

    if (!stream->loading)
    {
        for (SacrificeUnitTime& participant : druids)
        {
            XmlTagScope entryScope(stream, "UnitTime");
            stream->SerializeHandle(&participant.unitId, "unit");
            int expirationTime = static_cast<int>(participant.expirationTime);
            stream->SerializeInt(&expirationTime, "time");
            participant.expirationTime = static_cast<unsigned int>(expirationTime);
        }
        return;
    }

    int expirationTime = 0;
    while (count--)
    {
        XmlTagScope entryScope(stream, "UnitTime");
        SacrificeUnitTime participant;
        participant.unitId = InvalidUnitId;
        stream->SerializeHandle(&participant.unitId, "unit");
        stream->SerializeInt(&expirationTime, "time");
        participant.expirationTime = static_cast<unsigned int>(expirationTime);
        druids.push_back(participant);
    }
}

const char* CVXProtectiveSacrifice::GetClassName()
{
    return g_cvxProtectiveSacrificeClassName;
}

void* CVXProtectiveSacrifice::CastTo(const char* className)
{
    if (className == g_cvxProtectiveSacrificeClassName)
        return this;
    return CastToSacrificeClass(*this, className);
}

CVXProtectiveSacrifice::~CVXProtectiveSacrifice()
{
    ClearMercyProtection(protectedUnitIds);
}

void CVXProtectiveSacrifice::UpdateCoverOfMercy()
{
    ClearMercyProtection(protectedUnitIds);

    CoverOfMercyVisitor visitor;
    ObjectPlayerQueryMasks queryMasks;
    InitializeMercyQuery(visitor, queryMasks, *player);

    Circle circle;
    circle.radius = definition->stepLength;
    circle.center.x = position.x;
    circle.center.y = position.y;
    circle.radiusSquared = static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius);

    CollectMercyUnits(*g_world, circle, visitor, queryMasks);
    protectedUnitIds = visitor.protectedUnitIds;
}

bool CoverOfMercyVisitor::ProtectUnit(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & MercyEligibleObjectFlag) || (object->dwFlags & MercyExcludedObjectFlag))
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object);
    unit->SetUnitFlags(MercyProtectionUnitFlag, true);
    protectedUnitIds.push_back(unit->Handle);
    return true;
}

void CVXProtectiveSacrifice::Persist(CVXPersistStream* stream)
{
    CVXSacrifice::Persist(stream);
    PersistMercyUnitIds(protectedUnitIds, stream);
}
