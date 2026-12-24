#include "game/GaikaManager.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/SortRecords.h"
#include "game/AIRegionFlood.h"
#include "game/AIRegionGrid.h"
#include "game/Building.h"
#include "game/Gaika.h"
#include "game/GlobalAI.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Settlement.h"
#include "game/SiegePlan.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/vector.h"

namespace
{
enum
{
    RegionCellSize = 128,
    RegionCellCenter = 64,
    SmallRegionBoundingArea = 30,
    NoCompatibleRegion = 0xffff,
    PreservedHandleBits = 0xffff0000u
};

void EnqueueAdjacentCells(stl::deque<Point16>& pending, Point16 point)
{
    --point.x;
    pending.push_back(point);
    point.x += 2;
    pending.push_back(point);
    --point.x;
    --point.y;
    pending.push_back(point);
    point.y += 2;
    pending.push_back(point);
}

unsigned short GlobalRegionIndex(const GaikaRegion& region)
{
    return g_globalAI ? static_cast<unsigned short>(&region - g_globalAI->regions) : 0;
}

constexpr int RegionCellShift = 7;
constexpr int ShiftedRegionCellSize = 1 << RegionCellShift;
constexpr short InvalidRegionCoordinate = -1;
constexpr unsigned int SeedWordBits = 16;
constexpr int ShiftedRegionCellCenter = ShiftedRegionCellSize / 2;
constexpr int SettlementRegionRadius = 10;
constexpr unsigned int OrdinaryBuildingSeed = 2;
constexpr unsigned int CentralOrTowerSeed = 3;
constexpr int RegionRecordPlayerCount = 16;

Rect16 MakeSeedBounds(Point16 center, short radius)
{
    return Rect16{
        static_cast<short>(center.x - radius),
        static_cast<short>(center.y - radius),
        static_cast<short>(center.x + radius),
        static_cast<short>(center.y + radius)
    };
}

void StoreSeedBounds(RegionSeed& seed, const Rect16& bounds)
{
    seed.minimum = Point16{bounds.left, bounds.top};
    seed.maximum = Point16{bounds.right, bounds.bottom};
}

int PackFloodRadiusAndLeftBound(const RegionSeed& seed)
{
    // The flood entry point receives both words from the seed record.
    return static_cast<int>(static_cast<unsigned short>(seed.radius) |
        (static_cast<unsigned int>(static_cast<unsigned short>(seed.minimum.x)) << SeedWordBits));
}

bool IsSettlementRegionClass(ScriptClassDefinition* definition)
{
    return definition->IsDerivedFromName("BaseTownhall") ||
        definition->IsDerivedFromName("BaseShipyard") ||
        definition->IsDerivedFromName("TTent") ||
        definition->IsDerivedFromName("BaseVillage") ||
        definition->IsDerivedFromName("Outpost");
}

enum RequiredRegionCategory
{
    RegionCategoryFlagged = 1,
    RegionCategoryUnflagged = 2
};

const int kNearbyRegionRings = 3;
const int kRegionSampleSpacing = 128;

unsigned int FindRegionIndexAt(int x, int y)
{
    return g_globalAI ? CVXGlobalAI::GetGaikaAtPosition(x, y) : 0;
}

GaikaRegion* FindRegion(unsigned int regionIndex)
{
    return g_globalAI ? g_globalAI->GetGaika(regionIndex) : nullptr;
}

// Only the low word of a region index is significant.
unsigned short ToRegionId(unsigned int regionIndex)
{
    return static_cast<unsigned short>(regionIndex);
}

bool IsEligibleRegion(unsigned int regionIndex, int requiredCategory, short excludedOwner)
{
    const unsigned short owner = FindRegion(regionIndex)->sourceRegion;
    if (owner == 0 || g_globalAI->regionCategories[owner].category != requiredCategory || ToRegionId(regionIndex) == 0)
    {
        return false;
    }
    return FindRegion(regionIndex)->sourceRegion != static_cast<unsigned short>(excludedOwner);
}

enum
{
    LandRegionCategory = 2
};

constexpr int RegionPlacementCellSize = 128;
constexpr int RegionPlacementCellCenter = 64;
constexpr int PlacementSearchRadius = 5;
constexpr int NoPlacementDistance = 9999999;
constexpr unsigned short UnassignedRegion = 0xffff;
constexpr int PositionScoreExtent = 15;

unsigned int GridAllocationCellCount(unsigned short width, unsigned short height)
{
    const unsigned int byteCount = static_cast<unsigned int>(
        static_cast<int>(static_cast<short>(width)) * static_cast<int>(static_cast<short>(height)))
        * sizeof(unsigned short);
    return byteCount / sizeof(unsigned short);
}

unsigned int PackRegionPoint(Point16 point)
{
    return static_cast<unsigned short>(point.x)
        | (static_cast<unsigned int>(static_cast<unsigned short>(point.y)) << 16);
}

bool AssignRegionCell(Point16 position, RegionWorkspaceGrid& context)
{
    if (!Rect16_ContainsPoint(&context.region->minimum, &position)
        || context.owner->sourceImage.regionIds[
            static_cast<unsigned int>(context.owner->sourceImage.columns)
                * static_cast<unsigned short>(position.y) + static_cast<unsigned short>(position.x)]
            != context.region->terrain)
        return false;

    Point16 relative;
    Point16* translated = position.Subtract(&relative, &context.origin);
    if (*context.visited.GetCellAddress(PackRegionPoint(*translated)) != 0)
        return false;
    Point16 relativeAgain;
    translated = position.Subtract(&relativeAgain, &context.origin);
    *context.visited.GetCellAddress(PackRegionPoint(*translated)) = 1;

    RegionLabelGrid& owners = context.owner->sourceLabels;
    bool assign = *owners.GetCellAddress(PackRegionPoint(position)) == UnassignedRegion;
    if (!assign)
    {
        const unsigned short owner = *owners.GetCellAddress(PackRegionPoint(position));
        const unsigned int previousScore = ComputeWeightedPositionScore(&context.owner->seeds[owner], position);
        const unsigned int currentScore = ComputeWeightedPositionScore(context.region, position);
        assign = previousScore <= currentScore;
    }
    if (assign)
        *owners.GetCellAddress(PackRegionPoint(position)) = context.regionIndex;
    return true;
}

struct RegionAdjacencyMatrix
{
    explicit RegionAdjacencyMatrix(unsigned int size) : cells(new unsigned char[size])
    {
        stl::fill(cells, cells + size, 0);
    }

    ~RegionAdjacencyMatrix()
    {
        delete[] cells;
    }

    unsigned char& operator[](unsigned int index)
    {
        return cells[index];
    }

    unsigned char* cells;
};

const short kRegionSeedRadius = 15;
const unsigned short kUnassignedRegion = 0xffff;

void ExpandRegionBoundsInline(Rect16& bounds, Rect16& added)
{
    if (added.IsEmpty())
        return;
    if (bounds.IsEmpty())
    {
        bounds = added;
        return;
    }
    bounds.left = stl::min(bounds.left, added.left);
    bounds.top = stl::min(bounds.top, added.top);
    bounds.right = stl::max(bounds.right, added.right);
    bounds.bottom = stl::max(bounds.bottom, added.bottom);
}

void SwapRegionFrequency(unsigned short* ids, unsigned short* counts,
    unsigned short* sources, int first, int second)
{
    stl::swap(ids[first], ids[second]);
    stl::swap(counts[first], counts[second]);
    stl::swap(sources[first], sources[second]);
}
}

unsigned int GetGaikaRegionAtPoint(unsigned int x, unsigned int y)
{
    return g_globalAI ? CVXGlobalAI::GetGaikaAtPosition(x, y) : 0;
}

void BuildSeededRegions(RegionBuildContext* context)
{
    for (unsigned int index = 1; index < context->seeds.size(); ++index)
    {
        const RegionSeed& seed = context->seeds[index];
        if (!seed.firstState)
            continue;

        RegionSelectionFlood flood;
        flood.context = context;
        flood.destinationRegion = static_cast<unsigned short>(context->regions->size());
        flood.acceptedCellCount = 0;
        Rect16 pointBounds;
        flood.changedBounds = *pointBounds.Set(seed.center.x, seed.center.y, seed.center.x, seed.center.y);
        Rect16 mapBounds;
        flood.limits = *mapBounds.Set(0, 0, static_cast<short>(context->sourceLabels.width - 1),
                                     static_cast<short>(context->sourceLabels.height - 1));
        flood.sourceRegion = context->seeds[index].terrain;
        flood.settlement = context->seeds[index].secondState;
        {
            stl::deque<Point16> pending;
            pending.push_back(context->seeds[index].center);
            while (!pending.empty())
            {
                Point16 point = pending.front();
                pending.pop_front();
                if (flood.TryRelabelCell(point))
                    EnqueueAdjacentCells(pending, point);
            }
        }

        GaikaRegion region;
        const RegionSeed seedCopy = context->seeds[index];
        region.seedPosition.x = seedCopy.center.x * RegionCellSize + RegionCellCenter;
        region.seedPosition.y = seedCopy.center.y * RegionCellSize + RegionCellCenter;
        region.bounds = flood.changedBounds;
        region.coverage = flood.acceptedCellCount;
        region.sourceRegion = seedCopy.terrain;
        region.settlement = seedCopy.secondState;
        unsigned int regionIndex = context->regions->size();
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(seedCopy.secondState->centralBuildingId));
        *context->outputLabels.GetCell(building->position.x >> 7, building->position.y >> 7) =
            static_cast<unsigned short>(regionIndex);
        context->owner->objectRegionIndices[seedCopy.secondState->settlementNumber] = context->regions->size();
        context->regions->push_back(region);
    }
}

void BuildConnectedRegions(RegionBuildContext* context)
{
    for (unsigned int sourceIndex = 1;
         static_cast<unsigned short>(sourceIndex) < context->seeds.size(); ++sourceIndex)
    {
        const RegionSeed& seed = context->seeds[static_cast<unsigned short>(sourceIndex)];
        GaikaRegion region;
        region.settlement = nullptr;

        for (unsigned int row = static_cast<unsigned short>(seed.minimum.y);
             static_cast<short>(row) <= seed.maximum.y; ++row)
        {
            unsigned int column = static_cast<unsigned short>(seed.minimum.x);
            unsigned int cell = static_cast<unsigned short>(context->sourceLabels.width *
                static_cast<short>(row)) + column;
            for (; static_cast<short>(column) <= seed.maximum.x; ++column, ++cell)
            {
                if (context->sourceLabels.cells[static_cast<unsigned short>(cell)] !=
                    static_cast<unsigned short>(sourceIndex))
                {
                    continue;
                }

                RegionComponentFlood flood;
                flood.sourceRegion = static_cast<unsigned short>(sourceIndex);
                flood.destinationRegion = static_cast<unsigned short>(context->regions->size());
                flood.context = context;
                flood.limits = Rect16{0, 0,
                    static_cast<short>(context->sourceLabels.width - 1),
                    static_cast<short>(context->sourceLabels.height - 1)};
                Rect32 emptyBounds(-1, -1, -1, -1);
                flood.changedBounds.AssignStridedWords(&emptyBounds);

                region.seedPosition = Point32(static_cast<short>(column) * ShiftedRegionCellSize + ShiftedRegionCellCenter,
                    static_cast<short>(row) * ShiftedRegionCellSize + ShiftedRegionCellCenter);
                region.sourceRegion = seed.terrain;

                {
                    stl::deque<Point16> pending;
                    pending.push_back(Point16{static_cast<short>(column), static_cast<short>(row)});
                    while (!pending.empty())
                    {
                        Point16 position = pending.front();
                        pending.pop_front();
                        if (!flood.TryRelabelCell(position))
                        {
                            continue;
                        }

                        --position.x;
                        pending.push_back(position);
                        position.x += 2;
                        pending.push_back(position);
                        --position.x;
                        --position.y;
                        pending.push_back(position);
                        position.y += 2;
                        pending.push_back(position);
                    }
                }

                region.bounds = flood.changedBounds;
                context->regions->push_back(region);
            }
        }
    }
}

unsigned int FindMostContactedCompatibleRegion(
    RegionBuildContext* context, unsigned int regionId, stl::vector<IntPair>* contacts)
{
    static const Point16 directions[] = {{-1, -1}, {1, 1}, {-1, 0}, {1, 0},
                                          {-1, 1}, {1, -1}, {0, -1}, {0, 1}};
    const GaikaRegion& region = (*context->regions)[regionId];
    short lastX = static_cast<short>(context->outputLabels.width - 1);
    short lastY = static_cast<short>(context->outputLabels.height - 1);
    contacts->clear();
    for (int y = region.bounds.top; y <= region.bounds.bottom; ++y)
    {
        unsigned int cell = static_cast<unsigned short>(context->sourceLabels.width * y)
                         + static_cast<unsigned short>(region.bounds.left);
        for (int x = region.bounds.left; x <= region.bounds.right; ++x, ++cell)
        {
            if (context->outputLabels.cells[static_cast<unsigned short>(cell)] != regionId)
                continue;
            for (const Point16& direction : directions)
            {
                short neighborX = static_cast<short>(x + direction.x);
                short neighborY = static_cast<short>(y + direction.y);
                if (neighborX < 0 || neighborX > lastX || neighborY < 0 || neighborY > lastY)
                    continue;
                unsigned short neighbor = context->outputLabels.cells[
                    context->outputLabels.width * static_cast<unsigned short>(neighborY)
                    + static_cast<unsigned short>(neighborX)];
                if (!neighbor || neighbor == static_cast<unsigned short>(regionId))
                    continue;
                auto contact = contacts->begin();
                for (; contact != contacts->end(); ++contact)
                {
                    if (static_cast<unsigned short>(contact->x) == neighbor)
                    {
                        ++contact->y;
                        break;
                    }
                }
                if (contact == contacts->end() &&
                    region.sourceRegion == (*context->regions)[neighbor].sourceRegion)
                    contacts->push_back({neighbor, 1});
            }
        }
    }
    int bestCount = 0;
    unsigned int bestRegion = NoCompatibleRegion;
    for (const IntPair& contact : *contacts)
    {
        if (contact.y > bestCount)
        {
            bestRegion = static_cast<unsigned short>(contact.x);
            bestCount = contact.y;
        }
    }
    return bestRegion;
}

void ReplaceRegionLabels(RegionBuildContext* context, int regionIndex, unsigned short replacement)
{
    const Rect16 bounds = (*context->regions)[regionIndex].bounds;
    for (int y = bounds.top; y <= bounds.bottom; ++y)
    {
        for (int x = bounds.left; x <= bounds.right; ++x)
        {
            unsigned short& label = context->outputLabels.cells[
                context->outputLabels.width * static_cast<unsigned short>(y) + static_cast<unsigned short>(x)];
            if (label == static_cast<unsigned short>(regionIndex))
                label = replacement;
        }
    }
}

void MergeSmallUnassociatedRegions(RegionBuildContext* context)
{
    stl::vector<IntPair> contacts;
    for (unsigned int position = 1; position < context->regions->size(); ++position)
    {
        GaikaRegion& region = (*context->regions)[position];
        int height = static_cast<short>(region.bounds.bottom - region.bounds.top + 1);
        int width = static_cast<short>(region.bounds.right - region.bounds.left + 1);
        if (height * width >= SmallRegionBoundingArea || region.settlement)
            continue;
        unsigned int index = GlobalRegionIndex(region);
        unsigned short destination = static_cast<unsigned short>(
            FindMostContactedCompatibleRegion(context, index, &contacts));
        if (contacts.empty())
            continue;
        index = GlobalRegionIndex(region);
        ReplaceRegionLabels(context, index, destination);
        (*context->regions)[destination].bounds.ExpandToInclude(&region.bounds);
        index = GlobalRegionIndex(region);
        if (index < context->regions->size() - 1)
        {
            index = GlobalRegionIndex(region);
            int last = context->regions->size() - 1;
            ReplaceRegionLabels(context, last, static_cast<unsigned short>(index));
            const GaikaRegion& source = (*context->regions)[last];
            if (source.settlement)
                context->owner->objectRegionIndices[source.settlement->settlementNumber] = index;
            (*context->regions)[index] = source;
        }
        context->regions->pop_back();
        position = 1;
    }
}

void InitializeShipyardRegionLinks()
{
    World* world = g_world;
    for (int index = 0; index < static_cast<int>(world->settlements.size()); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;
        CVXBuilding* shipyard = static_cast<CVXBuilding*>(ResolveHandle((reinterpret_cast<unsigned int>(settlement) & PreservedHandleBits) |
            settlement->centralBuildingId));
        if (static_cast<ScriptClassDefinition*>(static_cast<void*>(shipyard->definition))->IsDerivedFromName("BaseShipyard"))
        {
            shipyard->landSourceRegion =
                g_globalAI->regions[g_globalAI->objectRegionIndices[index]].sourceRegion;
            if (!shipyard->accessPointsInitialized)
                shipyard->InitializeAccessPoints();
            const Point32& position = shipyard->waterApproachPoints.points.front();
            unsigned int regionIndex = FindNearbyRegionByCategory(
                position.x, position.y, 1, shipyard->landSourceRegion);
            GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(regionIndex) : nullptr;
            shipyard->waterSourceRegion = region->sourceRegion;
        }
        world = g_world;
    }
}

unsigned short FindNearbyRegionByCategory(int x, int y, int categoryFlag, short excludedOwner)
{
    const int requiredCategory = categoryFlag ? RegionCategoryFlagged : RegionCategoryUnflagged;
    const unsigned int currentRegion = FindRegionIndexAt(x, y);
    if (IsEligibleRegion(currentRegion, requiredCategory, excludedOwner))
    {
        return currentRegion;
    }

    unsigned int bestRegion = 0;
    unsigned int bestCoverage = 0;
    const auto considerRegionAt = [&](int sampleX, int sampleY)
    {
        const unsigned int candidate = FindRegionIndexAt(sampleX, sampleY);
        if (!IsEligibleRegion(candidate, requiredCategory, excludedOwner) || FindRegion(candidate)->settlement)
        {
            return;
        }
        const unsigned int coverage = g_globalAI->GetRegion(ToRegionId(candidate)).coverage;
        if (coverage > bestCoverage)
        {
            bestCoverage = coverage;
            bestRegion = candidate;
        }
    };

    for (int ring = 1; ring <= kNearbyRegionRings; ++ring)
    {
        const int reach = ring * kRegionSampleSpacing;
        for (int offset = -reach; offset <= reach; offset += kRegionSampleSpacing)
        {
            considerRegionAt(x - reach, y + offset);
            considerRegionAt(x + reach, y + offset);
        }
        for (int offset = -reach; offset <= reach; offset += kRegionSampleSpacing)
        {
            considerRegionAt(x + offset, y - reach);
            considerRegionAt(x + offset, y + reach);
        }
    }

    if (ToRegionId(bestRegion) == 0)
    {
        return FindRegionIndexAt(x, y);
    }
    return bestRegion;
}

void VisitSettlementGaikas()
{
    World* world = g_world;
    for (int index = 0; index < stl::distance(world->settlements.begin(), world->settlements.end()); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;
        CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        ScriptClassDefinition* definition = reinterpret_cast<ScriptClassDefinition*>(building->definition);
        if (definition->IsDerivedFromName("BaseTownhall") ||
            definition->IsDerivedFromName("BaseShipyard") ||
            definition->IsDerivedFromName("TTent") ||
            definition->IsDerivedFromName("BaseVillage") ||
            definition->IsDerivedFromName("Outpost"))
        {
            unsigned int region = GetSettlementGaika(g_world->settlements[index]);
            if (static_cast<unsigned short>(region) != 0 && g_globalAI)
                g_globalAI->GetGaika(region);
        }
        world = g_world;
    }
}

void GaikaManager::BuildRegions()
{
    RegionBuildContext context;
    context.regions = &regions;
    context.sourceLabels.cells = nullptr;
    context.outputLabels.cells = nullptr;
    context.owner = this;

    objectRegionIndices.clear();
    objectRegionIndices.resize(g_world->settlements.size(), 0);
    stl::fill(objectRegionIndices.begin(), objectRegionIndices.end(), 0);
    context.sourceImage.BuildRegions("SlotLSA.bmp", "DetailLSA.bmp");
    context.sourceImage.ReleaseRegionBuildBuffers();

    width = context.sourceImage.columns;
    height = context.sourceImage.rows;
    context.sourceLabels.width = width;
    context.sourceLabels.height = height;
    context.sourceLabels.cells = new unsigned short[GridAllocationCellCount(width, height)];
    context.outputLabels.width = width;
    context.outputLabels.height = height;
    context.outputLabels.cells = new unsigned short[GridAllocationCellCount(width, height)];
    context.sourceLabels.Fill(UnassignedRegion);
    context.outputLabels.Fill(0);

    unsigned int index = 0;
    for (unsigned int row = 0; static_cast<unsigned short>(row) < context.sourceLabels.height; ++row)
    {
        for (unsigned int column = 0; static_cast<unsigned short>(column) < context.sourceLabels.width;
            ++column, ++index)
        {
            const unsigned short terrain = static_cast<unsigned short>(context.sourceImage.GetCell(column, row));
            if (!terrain)
                context.sourceLabels.cells[static_cast<unsigned short>(index)] = terrain;
        }
    }
    SeedSettlementRegions(&context);
    SeedUnassignedRegions(&context);
    const unsigned int cellCount = static_cast<unsigned int>(
        static_cast<int>(static_cast<short>(context.sourceLabels.width))
        * static_cast<int>(static_cast<short>(context.sourceLabels.height)));
    for (unsigned int cell = 0; cell < cellCount; ++cell)
    {
        unsigned short& label = context.sourceLabels.cells[static_cast<unsigned short>(cell)];
        if (label)
            label = UnassignedRegion;
    }
    for (unsigned int seedIndex = 1; seedIndex < context.seeds.size(); ++seedIndex)
    {
        RegionSeed& seed = context.seeds[seedIndex];
        RegionWorkspaceGrid workspace(&context, &seed, static_cast<unsigned short>(seedIndex));
        FloodFillRegionOwnership(seed.center, &workspace);
    }
    BuildSeededRegions(&context);
    BuildConnectedRegions(&context);
    SmoothRegionBoundaries(&context);
    MergeSmallUnassociatedRegions(&context);
    BuildRegionAdjacency(&context);
    EnumerateGridColumnsAndReturnHeight(&context);
    for (int regionIndex = 1; regionIndex < static_cast<int>(context.regions->size()); ++regionIndex)
        FindRegionPlacementPosition(&context, regionIndex);
    regionLabels = context.outputLabels.cells;
    context.outputLabels.cells = nullptr;
    InitializeShipyardRegionLinks();
    VisitSettlementGaikas();
    delete[] context.outputLabels.cells;
    delete[] context.sourceLabels.cells;
}

void SeedSettlementRegions(RegionBuildContext* context)
{
    GaikaRegion finalRegion;
    RegionSeed seed;
    {
        GaikaRegion initialRegion;
        initialRegion.seedPosition = Point32(-1, -1);
        initialRegion.settlement = nullptr;
        initialRegion.sourceRegion = 0;
        context->regions->clear();
        context->regions->push_back(initialRegion);

        seed.firstState = 0;
        seed.secondState = nullptr;
        seed.terrain = 0;
        context->seeds.push_back(seed);
        g_game->CVXBasicGame::VisitDirtyRegionMask();
    }

    for (unsigned int settlementIndex = 0; settlementIndex < g_world->settlements.size(); ++settlementIndex)
    {
        CVXSettlement* settlement = g_world->settlements[settlementIndex];
        if (!settlement)
        {
            continue;
        }

        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (!IsSettlementRegionClass(centralBuilding->GetSelectionClass()))
        {
            continue;
        }

        for (auto buildingId = settlement->areaObjectIds.begin();
             buildingId != settlement->areaObjectIds.end(); ++buildingId)
        {
            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(*buildingId));
            Point32 verticalPosition;
            const unsigned int row =
                static_cast<unsigned int>(building->GetPosition(&verticalPosition)->y) >> RegionCellShift;
            Point32 horizontalPosition;
            const unsigned int column =
                static_cast<unsigned int>(building->GetPosition(&horizontalPosition)->x) >> RegionCellShift;
            Point16 position{static_cast<short>(column), static_cast<short>(row)};

            Point32 spawnProbe;
            if (building->GetSelectionClass()->IsDerivedFromName("BaseShipyard") ||
                building->GetSpawnPoint(&spawnProbe, 0, -1, -1)->x != -1)
            {
                Point32 alternateSpawn;
                position.AssignFromPoint32(building->GetSpawnPoint(&alternateSpawn, 0, -1, -1));
                position.x = static_cast<short>(static_cast<unsigned int>(position.x) >> RegionCellShift);
                position.y = static_cast<short>(static_cast<unsigned int>(position.y) >> RegionCellShift);
            }

            Point16 nearbyCell;
            Point32 snappedPosition;
            snappedPosition.Assign(FindNearbyLargestRegionCell(&nearbyCell, context, position));
            seed.center = Point16{static_cast<short>(snappedPosition.x), static_cast<short>(snappedPosition.y)};
            seed.firstState = ResolveHandle(settlement->centralBuildingId) == building;
            if (seed.center.x == InvalidRegionCoordinate)
            {
                continue;
            }

            seed.secondState = settlement;
            seed.radius = SettlementRegionRadius;
            if (seed.firstState)
            {
                seed.stateFlags = CentralOrTowerSeed;
            }
            else
            {
                const bool tower = IsTower(building) != 0;
                seed.stateFlags = tower ? CentralOrTowerSeed : OrdinaryBuildingSeed;
            }
            seed.terrain = context->sourceImage.regionIds[
                static_cast<unsigned short>(context->sourceImage.columns) *
                static_cast<unsigned short>(seed.center.y) + static_cast<unsigned short>(seed.center.x)];

            Rect16 bounds = MakeSeedBounds(seed.center, seed.radius);
            const short maximumX = static_cast<short>(context->sourceLabels.width - 1);
            const short maximumY = static_cast<short>(context->sourceLabels.height - 1);
            if (bounds.left < 0)
            {
                bounds.left = 0;
            }
            if (bounds.top < 0)
            {
                bounds.top = 0;
            }
            if (maximumX < bounds.right)
            {
                bounds.right = maximumX;
            }
            if (maximumY < bounds.bottom)
            {
                bounds.bottom = maximumY;
            }
            StoreSeedBounds(seed, bounds);
            FloodFillRegionWithinRadius(context, seed.center, PackFloodRadiusAndLeftBound(seed), context->seeds.size());
            context->seeds.push_back(seed);

            if (seed.firstState && building->GetSelectionClass()->IsDerivedFromName("Outpost"))
            {
                Point32 extraCell;
                const Point32* selectedCell = FindRegionCellAlongBuildingPath(
                    &extraCell, context, building, Point32(seed.center.x, seed.center.y));
                seed.center = Point16{static_cast<short>(selectedCell->x), static_cast<short>(selectedCell->y)};
                if (seed.center.x != InvalidRegionCoordinate)
                {
                    bounds = MakeSeedBounds(seed.center, seed.radius);
                    Rect16 mapBounds{0, 0,
                        static_cast<short>(context->sourceLabels.width - 1),
                        static_cast<short>(context->sourceLabels.height - 1)};
                    seed.firstState = 0;
                    bounds.Intersect(&mapBounds);
                    StoreSeedBounds(seed, bounds);
                    FloodFillRegionWithinRadius(
                        context, seed.center, PackFloodRadiusAndLeftBound(seed), context->seeds.size());
                    context->seeds.push_back(seed);
                }
            }

            g_game->CVXBasicGame::VisitDirtyRegionMask();
        }
    }

    g_game->CVXBasicGame::VisitDirtyRegionMask();
}

void FloodFillRegionWithinRadius(RegionBuildContext* map, Point16 center, int radius, int regionIndex)
{
    Rect16 bounds;
    bounds.left = static_cast<short>(center.x - radius);
    bounds.top = static_cast<short>(center.y - radius);
    bounds.right = static_cast<short>(center.x + radius);
    bounds.bottom = static_cast<short>(center.y + radius);
    const short lastX = static_cast<short>(map->sourceLabels.width - 1);
    const short lastY = static_cast<short>(map->sourceLabels.height - 1);
    if (bounds.left < 0) bounds.left = 0;
    if (bounds.top < 0) bounds.top = 0;
    if (bounds.right > lastX) bounds.right = lastX;
    if (bounds.bottom > lastY) bounds.bottom = lastY;

    RegionFloodFillContext context;
    context.map = map;
    context.bounds = &bounds;
    context.sourceValue = map->sourceImage.regionIds[static_cast<unsigned int>(map->sourceImage.columns) *
        static_cast<unsigned short>(center.y) + static_cast<unsigned short>(center.x)];
    context.regionIndex = static_cast<unsigned short>(regionIndex);
    stl::deque<Point16> pending;
    pending.push_back(center);
    while (!pending.empty())
    {
        Point16 position = pending.front();
        pending.pop_front();
        if (!context.TryAssignCell(position))
            continue;
        --position.x;
        pending.push_back(position);
        position.x = static_cast<short>(position.x + 2);
        pending.push_back(position);
        --position.x;
        --position.y;
        pending.push_back(position);
        position.y = static_cast<short>(position.y + 2);
        pending.push_back(position);
    }
}

Point16* FindNearbyLargestRegionCell(Point16* result, RegionBuildContext* map, Point16 origin)
{
    const Point16 offsets[] = {
        {0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1},
        {-1, 1}, {1, -1}, {-1, -1}, {1, 1},
        {-2, 0}, {2, 0}, {0, -2}, {0, 2},
        {1, 2}, {-1, 2}, {1, -2}, {-1, -2},
        {2, 1}, {2, -1}, {-2, 1}, {-2, -1}
    };
    const short lastX = static_cast<short>(map->sourceLabels.width - 1);
    const short lastY = static_cast<short>(map->sourceLabels.height - 1);
    unsigned int largestSize = 0;
    Point16 best = {-1, -1};
    for (const Point16& offset : offsets)
    {
        const short x = static_cast<short>(origin.x + offset.x);
        const short y = static_cast<short>(origin.y + offset.y);
        if (x < 0 || x > lastX || y < 0 || y > lastY)
            continue;
        unsigned short region = map->sourceImage.regionIds[static_cast<unsigned int>(map->sourceImage.columns) *
            static_cast<unsigned short>(y) + static_cast<unsigned short>(x)];
        if (region != 0 && g_globalAI->regionCategories[region].category == LandRegionCategory &&
            map->sourceImage.regions[region]->repeatedCoarseCellVisits > largestSize)
        {
            largestSize = map->sourceImage.regions[region]->repeatedCoarseCellVisits;
            best = {x, y};
        }
    }
    *result = best;
    return result;
}

Point32* FindRegionCellAlongBuildingPath(Point32* result, RegionBuildContext* context,
    CVXBuilding* building, Point32 target)
{
    if (!building->accessPointsInitialized)
    {
        building->InitializeAccessPoints();
    }

    unsigned int column = target.x;
    unsigned int row = target.y;
    const stl::vector<Point32>& points = building->landSpawnPoints.points;
    for (int index = 0; index < static_cast<int>(points.size()); ++index)
    {
        column = static_cast<unsigned int>(points[index].x) >> RegionCellShift;
        row = static_cast<unsigned int>(points[index].y) >> RegionCellShift;
        if (column != static_cast<unsigned int>(target.x) || row != static_cast<unsigned int>(target.y))
        {
            break;
        }
    }

    if (column == static_cast<unsigned int>(target.x) && row == static_cast<unsigned int>(target.y))
    {
        *result = Point32(-1, -1);
        return result;
    }

    Point16 nearbyCell;
    const Point16 position{static_cast<short>(column), static_cast<short>(row)};
    const Point16* selected = FindNearbyLargestRegionCell(&nearbyCell, context, position);
    *result = Point32(selected->x, selected->y);
    return result;
}

void SeedUnassignedRegions(RegionBuildContext* map)
{
    unsigned int cellIndex = 0;
    for (int y = 0; static_cast<short>(y) < static_cast<short>(map->sourceLabels.height); ++y)
    {
        for (int x = 0; static_cast<short>(x) < static_cast<short>(map->sourceLabels.width); ++x, ++cellIndex)
        {
            if (map->sourceLabels.cells[static_cast<unsigned short>(cellIndex)] != kUnassignedRegion)
                continue;

            RegionSeed seed;
            seed.center = {static_cast<short>(x), static_cast<short>(y)};
            seed.radius = kRegionSeedRadius;
            seed.minimum = {static_cast<short>(x - kRegionSeedRadius),
                static_cast<short>(y - kRegionSeedRadius)};
            seed.maximum = {static_cast<short>(x + kRegionSeedRadius),
                static_cast<short>(y + kRegionSeedRadius)};
            seed.firstState = 0;
            seed.secondState = 0;
            seed.stateFlags = 1;
            seed.minimum.x = stl::max(seed.minimum.x, static_cast<short>(0));
            seed.minimum.y = stl::max(seed.minimum.y, static_cast<short>(0));
            seed.maximum.x = stl::min(seed.maximum.x, static_cast<short>(map->sourceLabels.width - 1));
            seed.maximum.y = stl::min(seed.maximum.y, static_cast<short>(map->sourceLabels.height - 1));
            seed.terrain = map->sourceImage.regionIds[map->sourceImage.columns * static_cast<unsigned int>(
                static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)];
            FloodFillRegionWithinRadius(map, seed.center, kRegionSeedRadius, map->seeds.size());
            map->seeds.push_back(seed);
        }
    }
}

void SmoothRegionBoundaries(RegionBuildContext* map)
{
    int width = map->outputLabels.width;
    int lastRow = map->outputLabels.height - 1;
    stl::deque<Point16> pending;
    unsigned short cardinalIds[4], cardinalCounts[4], cardinalSources[4];
    unsigned short eightWayIds[8], eightWayCounts[8], eightWaySources[8];

    for (int y = 1; y < lastRow; ++y)
    {
        for (int x = 1; x < width - 1; ++x)
        {
            if (map->outputLabels.cells[y * width + x] == 0)
                continue;
            Point16 position = {static_cast<short>(x), static_cast<short>(y)};
            CountCardinalNeighborRegions(map, position, cardinalIds, cardinalCounts, cardinalSources);
            bool changed = TrySmoothRegionCellFromCardinalNeighbors(
                map, position, cardinalIds, cardinalCounts, cardinalSources);
            if (!changed && cardinalCounts[3] == 1)
            {
                CountEightNeighborRegions(map, position, eightWayIds, eightWayCounts, eightWaySources);
                changed = TrySmoothRegionCellFromEightNeighbors(
                    map, position, eightWayIds, eightWayCounts, eightWaySources);
            }
            if (changed)
                pending.push_back(position);
        }
    }
    while (!pending.empty())
    {
        Point16 current = pending.front();
        pending.pop_front();
        for (int direction = 0; direction < 4; ++direction)
        {
            Point16 next = {
                static_cast<short>(current.x + kCardinalRegionNeighborOffsets[direction].x),
                static_cast<short>(current.y + kCardinalRegionNeighborOffsets[direction].y)};
            if (next.x <= 0 || current.y <= 0 || current.x >= width - 1 || current.y >= lastRow)
                continue;
            if (map->outputLabels.cells[static_cast<unsigned short>(map->outputLabels.width) *
                static_cast<unsigned int>(static_cast<unsigned short>(next.y)) +
                static_cast<unsigned short>(next.x)] == 0)
                continue;
            CountCardinalNeighborRegions(map, next, cardinalIds, cardinalCounts, cardinalSources);
            if (TrySmoothRegionCellFromCardinalNeighbors(
                map, next, cardinalIds, cardinalCounts, cardinalSources))
            {
                pending.push_back(next);
                break;
            }
            if (cardinalCounts[3] == 1)
            {
                CountEightNeighborRegions(map, next, eightWayIds, eightWayCounts, eightWaySources);
                if (TrySmoothRegionCellFromEightNeighbors(
                    map, next, eightWayIds, eightWayCounts, eightWaySources))
                {
                    pending.push_back(next);
                    break;
                }
            }
        }
    }
}

void CountCardinalNeighborRegions(RegionBuildContext* map, Point16 position,
    unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues)
{
    stl::fill(counts, counts + 4, 0);
    for (int direction = 0; direction < 4; ++direction)
    {
        short x = static_cast<short>(position.x + kCardinalRegionNeighborOffsets[direction].x);
        short y = static_cast<short>(position.y + kCardinalRegionNeighborOffsets[direction].y);
        if (x < 0 || y < 0 || x >= static_cast<short>(map->outputLabels.width) || y >= static_cast<short>(map->outputLabels.height))
            continue;

        for (int slot = 0; slot < 4; ++slot)
        {
            if (counts[slot] == 0)
            {
                counts[slot] = 1;
                regionIds[slot] = map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                    static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)];
                sourceValues[slot] = map->sourceImage.regionIds[map->sourceImage.columns *
                    static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)];
                break;
            }
            if (regionIds[slot] == map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)])
            {
                ++counts[slot];
                break;
            }
        }
    }
}

bool TrySmoothRegionCellFromCardinalNeighbors(RegionBuildContext* map, Point16 position,
    unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues)
{
    if (counts[0] < counts[1])
        SwapRegionFrequency(regionIds, counts, sourceValues, 0, 1);
    if (counts[0] < counts[2])
        SwapRegionFrequency(regionIds, counts, sourceValues, 0, 2);

    unsigned short winner = regionIds[0];
    unsigned short x = static_cast<unsigned short>(position.x);
    unsigned short y = static_cast<unsigned short>(position.y);
    if (winner == 0 || map->sourceImage.regionIds[map->sourceImage.columns * static_cast<unsigned int>(y) + x] != sourceValues[0])
        return false;

    unsigned short& cell = map->outputLabels.cells[static_cast<unsigned short>(map->outputLabels.width) *
        static_cast<unsigned int>(y) + x];
    if (counts[0] == 3)
    {
        if (cell == winner)
            return false;
        cell = winner;
        Rect16 pointBounds = {position.x, position.y, position.x, position.y};
        (*map->regions)[winner].bounds.ExpandToInclude(&pointBounds);
        return true;
    }
    if (counts[0] != 2 || cell == winner || (counts[1] == 2 && cell == regionIds[1]))
        return false;

    cell = winner;
    Rect16 added = {position.x, position.y, position.y, position.y};
    ExpandRegionBoundsInline((*map->regions)[winner].bounds, added);
    return true;
}

void CountEightNeighborRegions(RegionBuildContext* map, Point16 position,
    unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues)
{
    stl::fill(counts, counts + 8, 0);
    for (int direction = 0; direction < 8; ++direction)
    {
        short x = static_cast<short>(position.x + kEightWayRegionNeighborOffsets[direction].x);
        short y = static_cast<short>(position.y + kEightWayRegionNeighborOffsets[direction].y);
        if (x < 0 || y < 0 || x >= static_cast<short>(map->outputLabels.width) || y >= static_cast<short>(map->outputLabels.height))
            continue;

        for (int slot = 0; slot < 8; ++slot)
        {
            if (counts[slot] == 0)
            {
                counts[slot] = 1;
                regionIds[slot] = map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                    static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)];
                sourceValues[slot] = map->sourceImage.regionIds[map->sourceImage.columns *
                    static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)];
                break;
            }
            if (regionIds[slot] == map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                static_cast<unsigned int>(static_cast<unsigned short>(y)) + static_cast<unsigned short>(x)])
            {
                ++counts[slot];
                break;
            }
        }
    }
}

bool TrySmoothRegionCellFromEightNeighbors(RegionBuildContext* map, Point16 position,
    unsigned short* regionIds, unsigned short* counts, unsigned short* sourceValues)
{
    for (int first = 0; first < 7; ++first)
    {
        for (int second = first + 1; second < 8; ++second)
        {
            if (counts[second] > counts[first])
                SwapRegionFrequency(regionIds, counts, sourceValues, first, second);
        }
    }
    unsigned short winner = regionIds[0];
    unsigned short x = static_cast<unsigned short>(position.x);
    unsigned short y = static_cast<unsigned short>(position.y);
    if (winner == 0 || map->sourceImage.regionIds[map->sourceImage.columns * static_cast<unsigned int>(y) + x] != sourceValues[0])
        return false;

    unsigned short& cell = map->outputLabels.cells[static_cast<unsigned short>(map->outputLabels.width) *
        static_cast<unsigned int>(y) + x];
    if (counts[0] <= counts[1] || cell == winner)
        return false;

    cell = winner;
    Rect16 pointBounds = {position.x, position.y, position.x, position.y};
    ExpandRegionBoundsInline((*map->regions)[winner].bounds, pointBounds);
    return true;
}

void BuildRegionAdjacency(RegionBuildContext* map)
{
    int regionCount = map->regions->size();
    RegionAdjacencyMatrix adjacency(
        static_cast<unsigned int>(regionCount) * static_cast<unsigned int>(regionCount));
    for (int index = 0; index < regionCount; ++index)
    {
        GaikaRegion& region = (*map->regions)[index];
        region.adjacentCount = 0;
        if (index != 0)
            delete[] region.adjacentRegions;
        region.adjacentRegions = nullptr;
        region.coverage = 0;
    }
    for (int y = 0; y < static_cast<short>(map->outputLabels.height); ++y)
    {
        for (int x = 0; x < static_cast<short>(map->outputLabels.width); ++x)
        {
            unsigned short regionId = map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                static_cast<unsigned short>(y) + static_cast<unsigned short>(x)];
            if (regionId == 0)
                continue;
            ++(*map->regions)[regionId].coverage;
            for (int direction = 0; direction < 8; ++direction)
            {
                int neighborX = x + kConnectedRegionNeighborOffsets[direction].x;
                int neighborY = y + kConnectedRegionNeighborOffsets[direction].y;
                if (neighborX < 0 || neighborY < 0 || neighborX >= static_cast<short>(map->outputLabels.width) || neighborY >= static_cast<short>(map->outputLabels.height))
                    continue;
                unsigned short neighbor = map->outputLabels.cells[static_cast<unsigned short>(static_cast<short>(map->outputLabels.width)) *
                    static_cast<unsigned short>(neighborY) + static_cast<unsigned short>(neighborX)];
                if (neighbor == 0 || neighbor == regionId)
                    continue;
                unsigned char& connected = adjacency[neighbor * regionCount + regionId];
                if (connected == 0)
                {
                    ++(*map->regions)[regionId].adjacentCount;
                    ++(*map->regions)[neighbor].adjacentCount;
                    connected = 1;
                    adjacency[regionId * regionCount + neighbor] = 1;
                }
            }
        }
    }
    for (int index = 1; index < regionCount; ++index)
    {
        GaikaRegion& region = (*map->regions)[index];
        region.adjacentRegions = region.adjacentCount ? new unsigned short[region.adjacentCount] : nullptr;
        unsigned int next = 0;
        for (int neighbor = 0; neighbor < regionCount; ++neighbor)
        {
            if (adjacency[index * regionCount + neighbor] == 1)
                region.adjacentRegions[static_cast<unsigned short>(next++)] = static_cast<unsigned short>(neighbor);
        }
    }
}

void FindRegionPlacementPosition(RegionBuildContext* map, int regionIndex)
{
    GaikaRegion& region = (*map->regions)[regionIndex];
    if (region.settlement)
        return;

    RegionLabelGrid& grid = map->outputLabels;
    const int centerX = static_cast<short>((static_cast<int>(region.bounds.left) + region.bounds.right) / 2);
    const int centerY = static_cast<short>((static_cast<int>(region.bounds.top) + region.bounds.bottom) / 2);
    const short gridWidth = static_cast<short>(grid.width);
    const short gridHeight = static_cast<short>(grid.height);
    if (centerX >= 0 && centerY >= 0 && centerX < gridWidth && centerY < gridHeight
        && *grid.GetCell(centerX, centerY) == static_cast<unsigned short>(regionIndex)
        && IsTerrainBlockClear(map, centerX, centerY))
    {
        region.seedPosition = {centerX * RegionPlacementCellSize, centerY * RegionPlacementCellSize};
        return;
    }

    int bestDistance = NoPlacementDistance;
    for (int dx = -PlacementSearchRadius; dx <= PlacementSearchRadius; ++dx)
    {
        const int column = centerX + dx;
        const int worldX = column * RegionPlacementCellSize + RegionPlacementCellCenter;
        for (int dy = -PlacementSearchRadius; dy <= PlacementSearchRadius; ++dy)
        {
            const int row = centerY + dy;
            const int distance = dx * dx + dy * dy;
            if (distance < bestDistance && worldX >= RegionPlacementCellCenter && row >= 0
                && column < gridWidth && row < gridHeight
                && *grid.GetCell(static_cast<short>(column), static_cast<short>(row))
                    == static_cast<unsigned short>(regionIndex)
                && IsTerrainBlockClear(map, column, row))
            {
                region.seedPosition = {worldX, centerY * RegionPlacementCellSize + RegionPlacementCellCenter};
                bestDistance = distance;
            }
        }
    }
    if (bestDistance < NoPlacementDistance)
        return;

    for (int row = region.bounds.top; row <= region.bounds.bottom; ++row)
    {
        unsigned int index = static_cast<unsigned short>(row * gridWidth)
            + static_cast<unsigned short>(region.bounds.left);
        for (int column = region.bounds.left; column <= region.bounds.right; ++column, ++index)
        {
            if (grid.cells[static_cast<unsigned short>(index)] != static_cast<unsigned short>(regionIndex))
                continue;
            bool valid = true;
            for (int dy = -1; dy <= 1 && valid; ++dy)
            {
                const short neighborY = static_cast<short>(row + dy);
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const short neighborX = static_cast<short>(column + dx);
                    if (neighborX >= 0 && neighborY >= 0 && neighborX < gridWidth && neighborY < gridHeight
                        && (*grid.GetCell(neighborX, neighborY) != static_cast<unsigned short>(regionIndex)
                            || !IsTerrainBlockClear(map, neighborX, neighborY)))
                    {
                        valid = false;
                        break;
                    }
                }
            }
            if (valid)
            {
                region.seedPosition = {column * RegionPlacementCellSize, row * RegionPlacementCellSize};
                return;
            }
        }
    }
}

void FloodFillRegionOwnership(Point16 seed, RegionWorkspaceGrid* context)
{
    stl::deque<Point16> pending;
    pending.push_back(seed);
    while (!pending.empty())
    {
        Point16 next = pending.front();
        pending.pop_front();
        if (!AssignRegionCell(next, *context))
            continue;
        --next.x;
        pending.push_back(next);
        next.x += 2;
        pending.push_back(next);
        --next.x;
        --next.y;
        pending.push_back(next);
        next.y += 2;
        pending.push_back(next);
        --next.y;
    }
}

int ComputeWeightedPositionScore(const RegionSeed* position, Point16 target)
{
    int distanceX = static_cast<int>(position->center.x) - target.x;
    int distanceY = static_cast<int>(position->center.y) - target.y;
    if (distanceX < 0)
        distanceX = -distanceX;
    if (distanceY < 0)
        distanceY = -distanceY;
    const int factorX = static_cast<short>(PositionScoreExtent - distanceX);
    const int factorY = static_cast<short>(PositionScoreExtent - distanceY);
    const unsigned int squaredSum = static_cast<unsigned int>(factorX * factorX)
        + static_cast<unsigned int>(factorY * factorY);
    return static_cast<int>(squaredSum * position->stateFlags);
}

LsaRegion::LsaRegion()
{
    position = {0, 0};
    terrain = 0;
    firstValue = nullptr;
    secondValue = nullptr;
    for (unsigned int index = 0; index < 16; ++index)
        categoryValues[index] = 0;
    for (unsigned int index = 0; index < 16; ++index)
        unitCounters[index] = 0;
    stl::deque<unsigned short> emptyUnitIds;
}

unsigned int GetObjectGaika(CVXMapObj* object)
{
    if (!object)
        return 0;
    if (object->position.x < 0)
    {
        Point32 position;
        position.y = object->position.y;
        CObject* base = object;
        CVXUnit* unit = base ? static_cast<CVXUnit*>(base->CastTo(g_unitClassName)) : nullptr;
        const Point32* target = unit->GetTargetPosition(&position);
        if (g_globalAI)
            return CVXGlobalAI::GetGaikaAtPosition(target->x, target->y);
        return 0;
    }
    if (!g_globalAI || object->position.y < 0)
        return 0;
    const unsigned int column = static_cast<unsigned short>(static_cast<unsigned int>(object->position.x) >> 7);
    const unsigned int row = static_cast<unsigned short>(static_cast<unsigned int>(object->position.y) >> 7);
    const unsigned int index = row * g_globalAI->slotResolutionX + column;
    return (index & 0xffff0000u) | g_globalAI->gaikaSlots[index];
}

unsigned short GetSettlementGaika(const CVXSettlement* settlement)
{
    return static_cast<unsigned short>(g_globalAI->objectRegionIndices[settlement->settlementNumber]);
}

LsaRegion::LsaRegion(const LsaRegion& source)
    : position(source.position), terrain(source.terrain), firstValue(source.firstValue),
      secondValue(source.secondValue), units(source.units)
{
    stl::copy(source.categoryValues, source.categoryValues + 16, categoryValues);
    stl::copy(source.unitCounters, source.unitCounters + 16, unitCounters);
}

LsaRegion* LsaRegion::AssignFrom(const LsaRegion* source)
{
    position = source->position;
    terrain = source->terrain;
    firstValue = source->firstValue;
    secondValue = source->secondValue;
    for (int player = 0; player < RegionRecordPlayerCount; ++player)
    {
        categoryValues[player] = source->categoryValues[player];
    }
    for (int player = 0; player < RegionRecordPlayerCount; ++player)
    {
        unitCounters[player] = source->unitCounters[player];
    }
    if (this != source)
    {
        units.objectIds = source->units.objectIds;
    }
    return this;
}
