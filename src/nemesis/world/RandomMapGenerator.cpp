#include "world/RandomMapGenerator.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Profiler.h"
#include "base/StandardString.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "game/RandomMapPopulation.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Teleport.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/GridStorage.h"
#include "world/MapMetadata.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedTwoBitGrid.h"
#include "world/PackedWordGrid.h"
#include "world/RandomMapPlacement.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/RandomMapTemplate.h"
#include "world/TerrainEditing.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRegionMap.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int kPlayerSlotCount = 8;
const unsigned char kUnusedPlayerSlotTeam = 0xff;
const unsigned char kRandomRace = 4;
const int kPlayableRaceCount = 4;
const int kDefaultRandomMapExtent = 0x4000;
const unsigned int kTerrainUnitMask = 0x400000;
const int kSpatialCellSize = 256;
const int kSpatialGridWidth = 128;
const int kPartialRectangleOverlap = 1;
const int kContainedRectangle = 2;
const unsigned int kMicrosecondsPerMillisecond = 1000;
constexpr unsigned char kUnusedPlayerSlot = 0xff;
constexpr int kTerrainCellShift = 6;
constexpr int kTerrainCellSize = 1 << kTerrainCellShift;
constexpr unsigned int kInitialTerrain = 0x0f;

struct OptionalFeature
{
    const char* name;
    unsigned int RandomMapSettings::* isExcluded;
};

const OptionalFeature kOptionalFeatures[] = {
    {"decorations", &RandomMapSettings::noDecorations},
    {"itemholders", &RandomMapSettings::noItemHolders},
    {"outposts", &RandomMapSettings::noOutposts},
    {"ruins", &RandomMapSettings::noRuins},
    {"shipyards", &RandomMapSettings::noShipyards},
    {"stonehenge", &RandomMapSettings::noStonehenge},
    {"strongholds", &RandomMapSettings::noStrongholds},
    {"teleports", &RandomMapSettings::noTeleports},
    {"teutontents", &RandomMapSettings::noTeutonTents},
    {"trees", &RandomMapSettings::noTrees},
    {"villages", &RandomMapSettings::noVillages},
    {"wildlife", &RandomMapSettings::noWildlife},
};

void FillWithInitialTerrain(World& world)
{
    const Rect32& bounds = world.bounds;
    for (int y = 0; y < bounds.bottom - bounds.top + 1; y += kTerrainCellSize)
    {
        for (int x = 0; x < bounds.right - bounds.left + 1; x += kTerrainCellSize)
        {
            world.terrainView->terrainGrid.SetCell(x >> kTerrainCellShift, y >> kTerrainCellShift, kInitialTerrain);
        }
    }
}

enum
{
    kNoPlayer = -1
};

const float kMissingPlacementContribution = -1.0f;

#pragma intrinsic(sqrt)

#pragma float_control(precise, on)

__forceinline float InverseDistanceInfluence(int mapWidth, int distanceSquared)
{
    return static_cast<float>(static_cast<double>(mapWidth) / sqrt(static_cast<double>(distanceSquared)));
}

enum RandomMapRace
{
    kNoRace = -1,
    kRaceGaul = 0,
    kRaceRome = 1,
    kRaceCarthage = 2,
    kRaceIberia = 3
};

const unsigned int kMaxObjectDefinitions = 256;
const unsigned int kDecorNameTableSize = 256;
const int kDefaultCellBits = 5;
const int kMaxCellBits = 8;
const int kRandomSeedRange = 1000000;
const unsigned int kHistogramResolution = 1000;
const float kHistogramBinWidth = 0.001f;
const int kDefaultQuantizeLevels = 5;
const int kDefaultBlurMatrixSize = 3;
const int kDefaultTreeWeight = 100;
const int kDecorCellShift = 6;
const unsigned int kDecorBorderCells = 2;
const unsigned char kUnusedTeamSlot = 0xff;
const int kTeamSlotCount = 8;

// Object definition defaults applied before a GameObj tag's attributes are read.
const int kDefaultHeightLimit = 10;

const int kDefaultInfluenceStrength = 20;
const unsigned int kDefaultInfluenceDecay = 1;
const unsigned int kDefaultMinimumDistance = 1500;
const int kDefaultGroupSize = 1;
const unsigned int kDefaultGroupSpacing = 64;

// PlaceTrees defaults.
const float kDefaultTreeThreshold = 0.7f;

const float kDefaultTreeDensity = 0.1f;
const int kDefaultTreeInfluence = 25;
const int kDefaultTreeCopyRadius = 3;
const int kDefaultTreeSearchRadius = 6;

// PlaceDecors defaults.
const int kDefaultDecorCount = 500;

const int kDefaultDecorTries = 10000;
const int kDefaultDecorInfluence = 255;
const char kUnknownWaterSetting[] = "<unknown>";
typedef stl::map<stl::string, NoiseGenerator*> NoiseSourceMap;

// Walks an element's attributes in the generator's order: the recognised names are tried one
// after another, and every match consumes its attribute before the next name is tested.
class AttributeCursor
{
public:
    explicit AttributeCursor(const XmlElement& element) : element_(element), index_(0), value_(nullptr), consumed_(false), started_(false)
    {
    }

    // Starts the next round of name tests; false once every attribute has been seen.
    bool NextRound()
    {
        if (started_ && !consumed_)
        {
            ++index_;
        }
        started_ = true;
        consumed_ = false;
        return index_ < element_.attributeCount;
    }

    // Consumes the current attribute when it carries the given name.
    bool Match(const char* name)
    {
        if (index_ >= element_.attributeCount || _stricmp(element_.attributes[index_].name, name) != 0)
        {
            return false;
        }
        value_ = element_.attributes[index_].value;
        ++index_;
        consumed_ = true;
        return true;
    }

    // The value of the attribute consumed by the last successful Match.
    const char* Value() const
    {
        return value_;
    }

private:
    const XmlElement& element_;
    unsigned int index_;
    const char* value_;
    bool consumed_;
    bool started_;
};

int ParseInteger(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
}

int ToInteger(const stl::string& text)
{
    return ParseInteger(text.c_str());
}

int TranslatedToInteger(const stl::string& text)
{
    return ParseInteger(GetTranslatedStringData(text));
}

void ToFloat(const stl::string& text, float* result)
{
    sscanf(text.c_str(), "%f", result);
}

void TranslatedToFloat(const stl::string& text, float* result)
{
    sscanf(GetTranslatedStringData(text), "%f", result);
}

int SideLength(NoiseGenerator* noise)
{
    return static_cast<int>(noise->GetSize());
}

// Returns the noise grid registered under the name, or null.
NoiseGenerator* FindNoiseSource(NoiseSourceMap& sources, const stl::string& id)
{
    NoiseSourceMap::iterator found = sources.find(id);
    if (found == sources.end())
    {
        return nullptr;
    }
    return found->second;
}

// Deletes the noise grid registered under the name, if any, before it is replaced.
void DeleteNoiseSource(NoiseSourceMap& sources, const stl::string& id)
{
    NoiseSourceMap::iterator found = sources.find(id);
    if (found != sources.end() && found->second)
    {
        delete found->second;
    }
}

void LogElapsedTime(const char* command)
{
    const unsigned int elapsed = GetElapsedMicroseconds(g_mapCommandStartCounter);
    FormatSharedString("%s took %lums\n", command, elapsed / kMicrosecondsPerMillisecond);
}

bool IsWaterSetting(const stl::string& setting)
{
    return setting == kEnabledDigitText || setting == "yes" || setting == kScriptTrueKeyword || setting == "water";
}

// Reads the "id" attribute shared by the conditional-definition tags.
stl::string ReadDefinitionName(const XmlElement& element)
{
    stl::string name;
    for (AttributeCursor attributes(element); attributes.NextRound();)
    {
        if (attributes.Match("id"))
        {
            name = UnescapeXmlText(attributes.Value()).c_str();
        }
    }
    return name;
}

enum
{
    PlayerSlotCount = 8,
    RaceCount = 4,
    RandomRace = 4,
    RaceSelectionDrawCount = 0x1024,
    VillageAngleDrawCount = 0x274,
    InfluenceCellSize = 128,
    InitialMinimumInfluenceDistance = 256,
    MapBoundsInsetDivisor = 16,
    PlacementMaskCellSize = 32,
    StrongholdClearance = 256,
    VillageClearance = 128,
    InfluenceDecayMask = 0xf,
    InfluenceDecaySignBit = 0x8,
    InfluenceStrengthMask = 0x7ff,
    InfluenceStrengthSignBit = 0x400,
    InfluenceStrengthShift = 4
};

int DrawPlacementRandom(int count)
{
    int value = g_game->randomGenerators[0].NextInt(0, count - 1);
    if (g_logRandomDraws)
        FormatSharedString("Rnd(%d) = %d\n", count, value);
    return value;
}

bool PlacementRectanglesOverlap(const Rect32& first, const Rect32& second)
{
    return first.left <= second.right && second.left <= first.right &&
        first.top <= second.bottom && second.top <= first.bottom;
}

int InfluenceStrength(const PlacementInfluenceCell& cell)
{
    int strength = (cell.packedInfluence >> InfluenceStrengthShift) & InfluenceStrengthMask;
    if (strength & InfluenceStrengthSignBit)
        strength -= InfluenceStrengthMask + 1;
    return strength;
}

int InfluenceDecay(const PlacementInfluenceCell& cell)
{
    int decay = cell.packedInfluence & InfluenceDecayMask;
    if (decay & InfluenceDecaySignBit)
        decay -= InfluenceDecayMask + 1;
    return decay;
}

void SeedPlacementInfluence(PlacementInfluenceCell& cell, unsigned int strength, unsigned int decay)
{
    const unsigned int strengthBits = InfluenceStrengthMask << InfluenceStrengthShift;
    cell.packedInfluence = (cell.packedInfluence & ~InfluenceDecayMask) | (decay & InfluenceDecayMask);
    cell.packedInfluence = (cell.packedInfluence & ~strengthBits) |
        ((strength & InfluenceStrengthMask) << InfluenceStrengthShift);
}

bool SpreadPlacementInfluence(PlacementInfluenceCell& cell, int strength, int decay)
{
    if (InfluenceStrength(cell) >= strength)
        return false;
    SeedPlacementInfluence(cell, strength, decay);
    return true;
}

void SeedStartingBuildingInfluence(PlacementInfluenceCell* cells, int columns,
    const RandomMapGenerator& generator, int templateIndex, Point32 position,
    unsigned int strength, unsigned int decay)
{
    const RandomMapSettlementTemplate& building = generator.settlementLibraryHead.templates[templateIndex];
    for (int index = building.firstObjectPlacement;
        index < building.firstObjectPlacement + building.objectPlacementCount; ++index)
    {
        const Point32& point = generator.buildingPlacements[index].position;
        int x = (point.x + position.x) / InfluenceCellSize;
        int y = (point.y + position.y) / InfluenceCellSize;
        SeedPlacementInfluence(cells[y * columns + x], strength, decay);
    }
}

void SeedInfluenceBorders(PlacementInfluenceCell* cells, int columns, int rows,
    unsigned int borderSeed, unsigned int borderFade)
{
    for (int x = 0; x < columns; ++x)
    {
        SeedPlacementInfluence(cells[x], borderSeed + borderFade * 2, borderFade);
        SeedPlacementInfluence(cells[(rows - 1) * columns + x],
            borderSeed + borderFade * 2, borderFade);
    }
    for (short y = 1; y < rows - 1; ++y)
    {
        SeedPlacementInfluence(cells[y * columns], borderSeed, borderFade);
        SeedPlacementInfluence(cells[(y + 1) * columns - 1], borderSeed, borderFade);
    }
}

void SeedMountainInfluence(PlacementInfluenceCell* cells, int columns, const MountainSegment& segment,
    unsigned int mountainSeed, unsigned int mountainFade)
{
    int x = static_cast<short>(segment.start.x / InfluenceCellSize);
    int y = static_cast<short>(segment.start.y / InfluenceCellSize);
    SeedPlacementInfluence(cells[y * columns + x], mountainSeed, mountainFade);
    x = static_cast<short>(segment.end.x / InfluenceCellSize);
    y = static_cast<short>(segment.end.y / InfluenceCellSize);
    SeedPlacementInfluence(cells[y * columns + x], mountainSeed, mountainFade);
    int dx = segment.end.x - segment.start.x;
    int dy = segment.end.y - segment.start.y;
    if (IntegerSquareRoot(static_cast<unsigned int>(dx) * static_cast<unsigned int>(dx) +
        static_cast<unsigned int>(dy) * static_cast<unsigned int>(dy)) > InfluenceCellSize)
    {
        y = static_cast<short>((segment.end.y + segment.start.y) / (InfluenceCellSize * 2));
        x = static_cast<short>((segment.end.x + segment.start.x) / (InfluenceCellSize * 2));
        SeedPlacementInfluence(cells[y * columns + x], mountainSeed, mountainFade);
    }
}

const unsigned int kStartingBuildingsPlayerCount = 8;
const int kUnassignedPlayerIndex = -1;
const unsigned int kRaceMask = 3;
const int kRaceDrawRange = 0x1024;
const int kVillageAngleSteps = 628;
const int kMapBorderDivisor = 16;
const int kStrongholdClearance = 256;
const int kVillageClearance = 128;

// The strongholds and the villages take different bits of the draw.
unsigned int ResolveRace(unsigned int race, int drawShift)
{
    if (race != kRandomRace)
    {
        return race;
    }
    return (static_cast<unsigned int>(DrawPlacementRandom(kRaceDrawRange)) >> drawShift) & kRaceMask;
}

stl::vector<Point32>& GetRacePointGroup(RandomMapGenerator& generator, unsigned int race)
{
    switch (race)
    {
    case 0:
        return generator.firstPointGroup;
    case 1:
        return generator.secondPointGroup;
    case 2:
        return generator.thirdPointGroup;
    default:
        return generator.fourthPointGroup;
    }
}

bool Contains(const Rect32& area, const Point32& point)
{
    return point.x >= area.left && point.x <= area.right && point.y >= area.top && point.y <= area.bottom;
}

bool Contains(const Rect32& area, const Rect32& inner)
{
    return inner.left >= area.left && inner.right <= area.right && inner.top >= area.top && inner.bottom <= area.bottom;
}

Rect32 Inflate(const Rect32& area, int margin)
{
    return Rect32(area.left - margin, area.top - margin, area.right + margin, area.bottom + margin);
}

bool IsNearOtherStronghold(const RandomMapGenerator& generator, unsigned int playerIndex, const Rect32& area)
{
    const stl::vector<int>& groups = generator.mapTemplate.placementGroups;
    for (unsigned int other = 0; other < groups.size(); ++other)
    {
        if (groups[other] == kUnassignedPlayerIndex || other == playerIndex)
        {
            continue;
        }
        const RandomMapSettlementTemplate& settlement = generator.settlementLibraryHead.templates[other];
        const Point32& center = generator.playerStartingBuildings[other].strongholdPosition;
        Rect32 stronghold(0, 0, settlement.width, settlement.height);
        stronghold.Offset(center.x - stronghold.right / 2, center.y - stronghold.bottom / 2);
        if (PlacementRectanglesOverlap(Inflate(stronghold, kStrongholdClearance), area))
        {
            return true;
        }
    }
    return false;
}

bool IsNearEarlierVillage(const RandomMapGenerator& generator, unsigned int playerIndex, const Rect32& area)
{
    for (unsigned int other = 0; other < playerIndex; ++other)
    {
        const RandomMapSettlementTemplate& settlement = generator.settlementLibraryHead.templates[other];
        const Point32& center = generator.playerStartingBuildings[other].villagePosition;
        int left = center.x - settlement.width / 2;
        int top = center.y - settlement.height / 2;
        Rect32 village(left, top, left + settlement.width, top + settlement.height);
        if (PlacementRectanglesOverlap(Inflate(village, kVillageClearance), area))
        {
            return true;
        }
    }
    return false;
}

// Tries random spots around the stronghold, moving outwards with every attempt until one is free.
Point32 FindVillagePosition(const RandomMapGenerator& generator, unsigned int playerIndex, const Rect32& bounds,
    int baseDistance, int distanceVariation)
{
    const RandomMapSettlementTemplate& settlement = generator.settlementLibraryHead.templates[playerIndex];
    const Point32& stronghold = generator.playerStartingBuildings[playerIndex].strongholdPosition;
    const int maxExtraDistance = bounds.right - bounds.left + 1;
    Rect32 area(0, 0, settlement.width, settlement.height);

    for (int extraDistance = 0;; extraDistance = extraDistance + 1 < maxExtraDistance ? extraDistance + 1 : 0)
    {
        int distance = DrawPlacementRandom(distanceVariation) + extraDistance + baseDistance;
        double angle = DrawPlacementRandom(kVillageAngleSteps) * static_cast<double>(kPlacementAngleRadiansPerStep);
        Point32 village(stronghold.x + static_cast<int>(cos(angle) * distance),
            stronghold.y + static_cast<int>(sin(angle) * distance));
        if (!Contains(bounds, village))
        {
            continue;
        }

        area.Offset(village.x - (area.left + area.right) / 2, village.y - (area.top + area.bottom) / 2);
        if (Contains(bounds, area) && !IsNearOtherStronghold(generator, playerIndex, area)
            && !IsNearEarlierVillage(generator, playerIndex, area))
        {
            return village;
        }
    }
}

const int kInfluenceCellSize = 128;
const unsigned int kInfluenceStrengthMask = 0x7ff;
const unsigned int kInfluenceDecayMask = 0xf;
const unsigned int kTerrainCategoryMask = 3;
const unsigned short kDefaultPatchTerrain = 13;
const unsigned int kStartingBuildingClearance = 2304;
const int kSegmentGradientStrength = 255;
const unsigned int kEmptyTerrainCategory = 3;
const unsigned int kEmptyTerrainHeight = 128;
const int kPlayerCount = 8;

int InfluenceStrength(unsigned int packed)
{
    return static_cast<int>(packed << 17) >> 21;
}

unsigned int DrawTerrainRandom(int count)
{
    const unsigned int value = g_game->randomGenerators[0].NextInt(0, count - 1);
    if (g_logRandomDraws)
    {
        FormatSharedString("Rnd(%d) = %d\n", count, value);
    }
    return value;
}

bool IsNearStartingBuilding(const Point32& endpoint, const Point32& building)
{
    const unsigned int dx = static_cast<unsigned int>(endpoint.x) - building.x;
    const unsigned int dy = static_cast<unsigned int>(endpoint.y) - building.y;
    return IntegerSquareRoot(dx * dx + dy * dy) < kStartingBuildingClearance;
}

enum
{
    kXmlTextBufferSize = 0x800,
    kPatchCellSize = 64,
    kPendingPatch = 255,
    kProbabilityRollRange = 10000,
    kDecorVariationRange = 256
};

unsigned int DrawRandomBelow(int count)
{
    unsigned int roll = g_game->randomGenerators[0].NextInt(0, count - 1);
    if (g_logRandomDraws)
    {
        FormatSharedString("Rnd(%d) = %d\n", count, roll);
    }
    return roll;
}

unsigned int GetTerrainCategory(const PackedGrid128x2& grid, unsigned int worldX, unsigned int worldY)
{
    unsigned int word = grid.data[(worldY >> 7) * grid.layout.wordStride + (worldX >> 11)];
    return (word >> (((worldX >> 7) & 15) * 2)) & 3;
}

const int kGeneratedPatchCellSize = 64;
const int kCategoryCellSize = 128;
const int kProbabilityRollLimit = 10000;
const int kDecorVariationCount = 256;

// A patch cell keeps its terrain choice plus one in the high four bits and its variant group in the low four.
const unsigned char kEmptyPatchCell = 0;

const unsigned char kPendingPatchCell = 0xff;
const unsigned char kPatchChoiceMask = 0xf0;
const unsigned char kPatchVariantMask = 0x0f;

// Square scratch grid of patch cells, taken from the memory pool for one generation pass.
class PatchCellGrid
{
public:
    explicit PatchCellGrid(int sideLength)
        : side(sideLength),
          cells(static_cast<unsigned char*>(GetMemoryPool()->Allocate(sideLength * sideLength)))
    {
        if (cells)
        {
            FillMemory(cells, kEmptyPatchCell, side * side);
        }
    }

    ~PatchCellGrid()
    {
        if (cells)
        {
            GetMemoryPool()->Free(cells);
        }
    }

    PatchCellGrid(const PatchCellGrid&) = delete;
    PatchCellGrid& operator=(const PatchCellGrid&) = delete;

    unsigned char& At(int x, int y)
    {
        return cells[y * side + x];
    }

    const int side;

private:
    unsigned char* cells;
};

// The strength is the signed eleven-bit value above the four decay bits.
int UnpackInfluenceStrength(PlacementInfluenceCell cell)
{
    return static_cast<int>(cell.packedInfluence << 17) >> 21;
}

// Sixteen two-bit categories share one word.
unsigned int TerrainCategoryAt(const PackedGrid128x2& grid, unsigned int worldX, unsigned int worldY)
{
    const unsigned int column = worldX / kCategoryCellSize;
    const unsigned int row = worldY / kCategoryCellSize;
    const unsigned int word = grid.data[row * grid.layout.wordStride + column / 16];
    return (word >> (column % 16 * 2)) & 3;
}

// Two sixteen-bit decor cells share one word.
void SetDecorCell(PackedGrid64x16& grid, unsigned int column, unsigned int row, unsigned int decor)
{
    unsigned int& word = grid.cells[row * grid.rowStride + column / 2];
    const unsigned int shift = column % 2 * 16;
    word = (decor << shift) | (word & ~(0xffffu << shift));
}

// Draws one entry of the range with a chance proportional to its weight; an empty range yields its first index.
unsigned short ChooseWeightedEntry(const TerrainPatchChoice* entries, unsigned short first, unsigned short count)
{
    if (count == 0)
    {
        return first;
    }

    const unsigned int end = first + count;
    int totalWeight = 0;
    for (unsigned int index = first; index < end; ++index)
    {
        totalWeight += entries[index].weight;
    }

    unsigned int roll = DrawTerrainRandom(totalWeight);
    unsigned int chosen = first;
    while (chosen < end && roll >= entries[chosen].weight)
    {
        roll -= entries[chosen].weight;
        ++chosen;
    }
    return static_cast<unsigned short>(chosen);
}

// Looks for an assigned cell in growing diamonds, only where the row-by-row pass has already been.
unsigned char FindNearestAssignedCell(PatchCellGrid& grid, int x, int y, int searchRadius, int& distance)
{
    for (distance = 1; distance <= searchRadius; ++distance)
    {
        for (int rowsUp = 0; rowsUp <= distance && rowsUp <= y; ++rowsUp)
        {
            const int left = x - (distance - rowsUp);
            const int right = x + (distance - rowsUp);
            if (left >= 0 && grid.At(left, y - rowsUp) != kEmptyPatchCell)
            {
                return grid.At(left, y - rowsUp);
            }
            if (rowsUp != 0 && right < grid.side && grid.At(right, y - rowsUp) != kEmptyPatchCell)
            {
                return grid.At(right, y - rowsUp);
            }
        }
    }
    return kEmptyPatchCell;
}

const int kHeightCellShift = 5;
const float kInitialWaterLevel = 0.1f;
const float kHeightQuantizationStep = 0.2f;
const float kOctavePersistence = 0.75f;
const int kStartingAreaPathRadius = 4;
const int kMaximumStoredHeight = 255;
const int kMaximumSouthwardRise = 21;
const unsigned int kXmlBufferCapacity = 0x800;
const int kRandomSeedCount = 0xffff;

// The lowest ground is one variant, ringed by an inner and an outer rim.
const unsigned int kLowestGroundVariant = 13;

const unsigned int kLowGroundInnerRimVariant = 12;
const unsigned int kLowGroundOuterRimVariant = 5;
const float kLowestGroundUpperHeight = 0.05f;

// A terrain category that changes where it meets any of three neighbouring categories.
struct TerrainTransition
{
    unsigned int target;
    unsigned int replacement;
    unsigned int neighbors[3];
};

const TerrainTransition kTerrainTransitions[] = {
    {9, 16, {3, 4, 18}},
    {9, 17, {0, 1, 2}},
    {1, 0, {3, 4, 18}},
    {1, 2, {9, 16, 17}},
    {3, 0, {1, 2, 17}},
    {4, 0, {1, 2, 17}},
};

// A noise grid that lives as long as the scope that generates with it.
class ScopedNoiseGrid
{
public:
    explicit ScopedNoiseGrid(int sideLength) : grid(new NoiseGenerator(sideLength))
    {
    }
    ~ScopedNoiseGrid()
    {
        delete grid;
    }
    ScopedNoiseGrid(const ScopedNoiseGrid&) = delete;
    ScopedNoiseGrid& operator=(const ScopedNoiseGrid&) = delete;

    NoiseGenerator* Get() const
    {
        return grid;
    }
    NoiseGenerator& operator*() const
    {
        return *grid;
    }
    NoiseGenerator* operator->() const
    {
        return grid;
    }

private:
    NoiseGenerator* grid;
};

// The generator reports the address of an error text as its status; zero means success.
int ToStatus(const void* error)
{
    return reinterpret_cast<int>(error);
}

float& SampleAt(NoiseGenerator& grid, int x, int y)
{
    return grid.samples[grid.sideLength * y + x];
}

int DrawRandomSeed()
{
    const int seed = g_game->randomGenerators[0].NextInt(0, kRandomSeedCount - 1);
    if (g_logRandomDraws)
    {
        FormatSharedString("Rnd(%d) = %d\n", kRandomSeedCount, seed);
    }
    return seed;
}

void FillWithNoise(NoiseGenerator& grid, int octavesBelowFinest, int octaveCount)
{
    grid.SetGeometricOctaveAmplitudes(grid.sizeExponent - octavesBelowFinest, octaveCount, kOctavePersistence);
    grid.Generate(DrawRandomSeed());
    grid.Normalize();
}

template <class Visitor>
static void VisitSamples(NoiseGenerator& grid, Visitor& visitor, void (Visitor::*visit)(int, int, float*))
{
    for (int y = 0; y < grid.sideLength; ++y)
    {
        for (int x = 0; x < grid.sideLength; ++x)
        {
            (visitor.*visit)(x, y, &SampleAt(grid, x, y));
        }
    }
}

void SmoothGrid(NoiseGenerator& grid, int radius)
{
    FloatGridSmoother smoother;
    smoother.grid = &grid;
    smoother.radius = radius;
    VisitSamples(grid, smoother, &FloatGridSmoother::AverageSample);
}

void MultiplyByMask(NoiseGenerator& heights, NoiseGenerator& mask)
{
    for (int y = 0; y < mask.sideLength; ++y)
    {
        for (int x = 0; x < mask.sideLength; ++x)
        {
            SampleAt(heights, x, y) *= SampleAt(mask, x, y);
        }
    }
}

void BlendWithHeights(NoiseGenerator& noise, NoiseGenerator& heights)
{
    for (int y = 0; y < noise.sideLength; ++y)
    {
        for (int x = 0; x < noise.sideLength; ++x)
        {
            float& sample = SampleAt(noise, x, y);
            sample = SampleAt(heights, x, y) * kTerrainBlendHeightMapWeight + sample * kTerrainBlendNoiseWeight;
        }
    }
}

// Limits how fast the ground rises from one row to the next.
void StoreTerrainHeights(NoiseGenerator& heights, PackedGrid32x8& heightGrid)
{
    const int gridSize = heightGrid.width >> kHeightCellShift;
    for (int row = 0; row < gridSize; ++row)
    {
        for (int column = 0; column < gridSize; ++column)
        {
            int limit = kMaximumStoredHeight;
            if (row > 0)
            {
                const int previousHeight = heightGrid.GetCell(column, row - 1);
                limit = stl::min(previousHeight + kMaximumSouthwardRise, kMaximumStoredHeight);
            }
            const int height = static_cast<int>(SampleAt(heights, column, row) * kByteIntensityCeiling);
            heightGrid.SetCell(column, row, stl::max(0, stl::min(height, limit)));
        }
    }
}

constexpr unsigned int kHeightCellSize = 32;
constexpr unsigned int kByteMask = 255;
constexpr unsigned int kCategoryMask = 3;
constexpr unsigned int kUnassignedTerrainVariant = 15;

template<class Grid>
static unsigned int ReadByteCell(const Grid& grid, unsigned int column, unsigned int row)
{
    const unsigned int shift = (column & 3) * 8;
    return (grid.data[row * grid.rowStrideWords + (column >> 2)] >> shift) & kByteMask;
}

template<class Grid>
static void WriteByteCell(Grid& grid, unsigned int column, unsigned int row, unsigned int value)
{
    const unsigned int shift = (column & 3) * 8;
    unsigned int& word = grid.data[row * grid.rowStrideWords + (column >> 2)];
    word = (word & ~(kByteMask << shift)) | (value << shift);
}

unsigned int ReadCategoryCell(const PackedGrid128x2& grid, unsigned int x, unsigned int y)
{
    const unsigned int shift = ((x >> 7) & 15) * 2;
    return (grid.data[(y >> 7) * grid.layout.wordStride + (x >> 11)] >> shift) & kCategoryMask;
}

void WriteCategoryCell(PackedGrid128x2& grid, unsigned int x, unsigned int y, unsigned int value)
{
    const unsigned int shift = ((x >> 7) & 15) * 2;
    unsigned int& word = grid.data[(y >> 7) * grid.layout.wordStride + (x >> 11)];
    word = (word & ~(kCategoryMask << shift)) | (value << shift);
}

PackedGridCellReference CategoryCellLocation(PackedGrid128x2& grid, unsigned int x, unsigned int y)
{
    PackedGridCellReference cell;
    cell.word = &grid.data[(y >> 7) * grid.layout.wordStride + (x >> 11)];
    cell.bitOffset = ((x >> 7) & 15) * 2;
    return cell;
}

constexpr int kTerrainCellStep = 64;
constexpr unsigned int kTerrainVariantMask = 255;
constexpr unsigned int kTerrainVariantBits = 8;
constexpr unsigned int kTerrainVariantsPerWord = 4;
constexpr unsigned int kTerrainWordWidth = kTerrainCellStep * kTerrainVariantsPerWord;
constexpr unsigned int kTerrainCategoryBits = 2;
constexpr unsigned int kTerrainCategoriesPerWord = 16;
constexpr unsigned int kTerrainCategoryWordWidth = kInfluenceCellSize * kTerrainCategoriesPerWord;
constexpr unsigned int kInfluenceHeightShift = 4;
constexpr int kCardinalNeighborCount = 4;
constexpr unsigned int kPointGroupCount = 4;
constexpr unsigned int kNoPointDistance = ~0u;
constexpr int kMaximumSelectionValue = 998;
constexpr int kPlacementAngleCount = 628;
constexpr int kPlacementAttemptsPerObject = 100;
constexpr unsigned int kInfluenceHeightMask = 0x7ff;
constexpr int kInfluenceHeightSign = 0x400;
constexpr int kInfluenceHeightRange = 0x800;

unsigned int TerrainVariantAt(const PackedGrid64x8& grid, unsigned int x, unsigned int y)
{
    const unsigned int shift = ((x / kTerrainCellStep) % kTerrainVariantsPerWord) * kTerrainVariantBits;
    return (grid.data[(y / kTerrainCellStep) * grid.rowStrideWords + x / kTerrainWordWidth] >> shift)
        & kTerrainVariantMask;
}

void SetTerrainVariant(PackedGrid64x8& grid, unsigned int x, unsigned int y, unsigned int variant)
{
    const unsigned int shift = ((x / kTerrainCellStep) % kTerrainVariantsPerWord) * kTerrainVariantBits;
    unsigned int& word = grid.data[(y / kTerrainCellStep) * grid.rowStrideWords + x / kTerrainWordWidth];
    word = (word & ~(kTerrainVariantMask << shift)) | (variant << shift);
}

int InfluenceHeight(const PlacementInfluenceCell& cell)
{
    const int height = (cell.packedInfluence >> kInfluenceHeightShift) & kInfluenceHeightMask;
    return height >= kInfluenceHeightSign ? height - kInfluenceHeightRange : height;
}

int DrawPlacementRandomWithValueLog(int count)
{
    const int value = g_game->randomGenerators[0].NextInt(0, count - 1);
    if (g_logRandomValues)
    {
        FormatSharedString("Rnd(%d) = %d\n", count, value);
    }
    return value;
}

const unsigned int kTerrainMixCount = 4;
const unsigned int kTerrainMixWeightScale = 1000;
const int kTerrainMixUpperThreshold = 1001;
const unsigned int kTerrainMixXmlBufferCapacity = 2048;
const int kNoTerrainMixRace = -1;
const int kTerrainMixRaceCount = 4;
constexpr int kFirstIndependentPlayer = 15;
constexpr unsigned int kNoSettlementTemplate = static_cast<unsigned int>(-1);
constexpr int kPlacementAttemptLimit = 100;
constexpr int kProgressScale = 1024;

int NextLoggedRandom(int maximum)
{
    const int value = g_game->randomGenerators[0].NextInt(0, maximum);
    if (g_logRandomValues)
        FormatSharedString("Rnd(%d) = %d\n", maximum + 1, value);
    return value;
}

const int kMaximumProgressDistance = 1024 * 1024;

// Picks the definition whose next attempt lies closest to the overall progress, so all kinds are placed evenly.
int FindNextDefinitionToPlace(const RandomMapGenerator& generator, int RandomMapObjectDefinition::* quota,
    int overallProgress)
{
    int closestIndex = -1;
    int closestDistance = kMaximumProgressDistance;
    for (int index = 0; index < generator.objectDefinitionCount; ++index)
    {
        const RandomMapObjectDefinition& definition = generator.objectDefinitions[index];
        if (definition.placementAttemptCount >= definition.*quota)
        {
            continue;
        }

        const int progress = (definition.placementAttemptCount + 1) * kProgressScale / definition.*quota;
        const int distance = abs(progress - overallProgress);
        if (distance < closestDistance)
        {
            closestIndex = index;
            closestDistance = distance;
        }
    }
    return closestIndex;
}

int SumQuotas(const RandomMapGenerator& generator, int RandomMapObjectDefinition::* quota)
{
    int total = 0;
    for (int index = 0; index < generator.objectDefinitionCount; ++index)
    {
        total += generator.objectDefinitions[index].*quota;
    }
    return total;
}

// One attempt in (balanceRollMaximum + 1) prefers a position that is balanced between the players.
void AttemptPlacements(RandomMapGenerator& generator, NoiseGenerator* heightGrid,
    int RandomMapObjectDefinition::* quota, int completedAttempts, int totalAttempts, int balanceRollMaximum)
{
    for (int attempt = completedAttempts; attempt < totalAttempts; ++attempt)
    {
        const int index = FindNextDefinitionToPlace(generator, quota, attempt * kProgressScale / totalAttempts);
        const bool preferBalancedPlacement = NextLoggedRandom(balanceRollMaximum) == 0;

        RandomMapObjectDefinition& definition = generator.objectDefinitions[index];
        if (generator.PlaceObjectDefinition(heightGrid, &definition, preferBalancedPlacement))
        {
            ++definition.placedCount;
        }
        ++definition.placementAttemptCount;
    }
}

void AddStartingPositions(RandomMapGenerator& generator, RandomMapObjectDefinition& definition,
    Point32 PlayerStartingBuildings::* position)
{
    for (unsigned int slot = 0; slot < generator.mapTemplate.placementGroups.size(); ++slot)
    {
        const PlayerStartingBuildings& buildings = generator.playerStartingBuildings[slot];
        if (buildings.player >= 0)
        {
            definition.placementPositions.push_back(buildings.*position);
        }
    }
}

void LogPlacedObjects(const RandomMapGenerator& generator)
{
    FormatSharedString("\nGame Objects placed:\n");
    for (int index = 0; index < generator.objectDefinitionCount; ++index)
    {
        const RandomMapObjectDefinition& definition = generator.objectDefinitions[index];
        if (definition.settlementType == "")
        {
            FormatSharedString("  %s", definition.objectClassName.c_str());
        }
        else
        {
            FormatSharedString("  Settlement %s", definition.settlementType.c_str());
        }
        FormatSharedString(": %d (%d-%d)\n", definition.placedCount, definition.minimumCount,
            definition.maximumCount);
    }
}

#pragma float_control(precise, off)

float InverseDistanceInfluence(int mapWidth, int deltaX, int deltaY)
{
    return static_cast<float>(mapWidth / sqrt(static_cast<double>(deltaX * deltaX + deltaY * deltaY)));
}

// Scores that are not a number must fail the comparison and stay as they are.
#pragma float_control(precise, on)

const int kRandomMapPlayerCount = 8;

struct PlayerPlacementScoreSet
{
    float values[kRandomMapPlayerCount];
};

const int kPlacementTileSize = 32;
const int kPlacementMarginTiles = 2;
const int kDefaultPlacementMarginTiles = 10;
const int kObjectVerticalMarginTiles = 4;
const int kPercentageScale = 100;

unsigned int PlacementDistanceSquared(const Point32& first, const Point32& second)
{
    const unsigned int dx = static_cast<unsigned int>(second.x) - static_cast<unsigned int>(first.x);
    const unsigned int dy = static_cast<unsigned int>(second.y) - static_cast<unsigned int>(first.y);
    return dx * dx + dy * dy;
}

constexpr int regionCellSize = 64;
constexpr unsigned int waterTerrainId = 13;
constexpr unsigned short unpaintedWater = 0;
constexpr unsigned short unpaintedLand = 1;
constexpr unsigned short firstWaterRegion = 0x4000;
constexpr unsigned short firstLandRegion = 0x8000;
constexpr unsigned short firstShorelineMark = 0xc000;
constexpr int independentPlayer = 16;

struct RegionPairLess
{
    bool operator()(const LandWaterRegionPair& left, const LandWaterRegionPair& right) const
    {
        return CompareLandWaterRegionPairs(&left, &right);
    }
};

typedef stl::map<LandWaterRegionPair, stl::vector<Point32>, RegionPairLess> ShorelineMap;

bool HasEarlierClassName(const ScriptClassDefinition* left, const ScriptClassDefinition* right)
{
    return left->className < right->className;
}

// The registry also lists classes under their aliases; each class is registered once, in name order.
void RegisterShipyardClasses(RandomMapGenerator* generator)
{
    stl::vector<ScriptClassDefinition*> definitions;
    for (const auto& entry : g_objectClassRegistry->classes)
    {
        if (entry.second->className == entry.first)
        {
            definitions.push_back(entry.second);
        }
    }
    stl::sort(definitions.begin(), definitions.end(), HasEarlierClassName);

    ShipyardRegistrationContext registration = { generator };
    for (ScriptClassDefinition* definition : definitions)
    {
        registration.RegisterShipyardClass(definition->className.c_str(), definition);
    }
}

bool IsUnmarkedLandRegion(unsigned short region)
{
    return region >= firstLandRegion && region < firstShorelineMark;
}

// Repaints the connected region around the seed and returns its cell count.
int FloodRegion(unsigned short* regions, int gridSize, const Point32& seed, unsigned short replacement)
{
    static const Point32 neighborOffsets[] = { Point32(0, -1), Point32(-1, 0), Point32(1, 0), Point32(0, 1) };

    unsigned short& seedRegion = regions[seed.y * gridSize + seed.x];
    const unsigned short target = seedRegion;
    seedRegion = replacement;

    int area = 1;
    stl::deque<Point32> pending;
    pending.push_back(seed);
    while (!pending.empty())
    {
        const Point32 cell = pending.front();
        pending.pop_front();
        for (const Point32& offset : neighborOffsets)
        {
            const Point32 neighbor(cell.x + offset.x, cell.y + offset.y);
            if (neighbor.x < 0 || neighbor.x >= gridSize || neighbor.y < 0 || neighbor.y >= gridSize)
            {
                continue;
            }
            unsigned short& region = regions[neighbor.y * gridSize + neighbor.x];
            if (region == target)
            {
                region = replacement;
                ++area;
                pending.push_back(neighbor);
            }
        }
    }
    return area;
}

// Gives every connected body of land or water its own id; bodies below the minimum area change sides.
void PaintRegions(unsigned short* regions, int gridSize, int minimumArea)
{
    unsigned short nextLandRegion = firstLandRegion;
    unsigned short nextWaterRegion = firstWaterRegion;
    for (int y = 0; y < gridSize; ++y)
    {
        for (int x = 0; x < gridSize; ++x)
        {
            const unsigned short region = regions[y * gridSize + x];
            if (region != unpaintedWater && region != unpaintedLand)
            {
                continue;
            }
            const Point32 seed(x, y);
            unsigned short& nextOwnRegion = region == unpaintedWater ? nextWaterRegion : nextLandRegion;
            unsigned short& nextOtherRegion = region == unpaintedWater ? nextLandRegion : nextWaterRegion;
            if (FloodRegion(regions, gridSize, seed, nextOwnRegion++) < minimumArea)
            {
                FloodRegion(regions, gridSize, seed, nextOtherRegion++);
            }
        }
    }
}

bool AddShorelinePoint(ShorelineMap& shorelines, unsigned short region, unsigned short neighbor, const Point32& point)
{
    const bool isLand = IsUnmarkedLandRegion(region);
    if (isLand == IsUnmarkedLandRegion(neighbor))
    {
        return false;
    }
    LandWaterRegionPair regionPair;
    regionPair.landRegionId = isLand ? region : neighbor;
    regionPair.waterRegionId = isLand ? neighbor : region;
    shorelines[regionPair].push_back(point);
    return true;
}

void CollectShorelines(const unsigned short* regions, int gridSize, ShorelineMap& shorelines)
{
    for (int y = 0; y < gridSize - 1; ++y)
    {
        for (int x = 0; x < gridSize - 1; ++x)
        {
            const unsigned short* cell = &regions[y * gridSize + x];
            const Point32 point(x, y);
            if (!AddShorelinePoint(shorelines, cell[0], cell[1], point))
            {
                AddShorelinePoint(shorelines, cell[0], cell[gridSize], point);
            }
        }
    }
}

void MarkShorelines(unsigned short* regions, int gridSize, const ShorelineMap& shorelines)
{
    unsigned short mark = firstShorelineMark;
    for (const auto& shoreline : shorelines)
    {
        for (const Point32& point : shoreline.second)
        {
            regions[point.y * gridSize + point.x] = mark;
        }
        ++mark;
    }
}

void ShufflePoints(stl::vector<Point32>& points)
{
    for (int index = 1; index < static_cast<int>(points.size()); ++index)
    {
        const int otherIndex = g_game->randomGenerators[0].NextInt(0, index + 1);
        stl::swap(points[index], points[otherIndex]);
    }
}

ShorelineMap::iterator FindLongestShoreline(ShorelineMap& shorelines)
{
    auto longest = shorelines.end();
    unsigned int longestLength = 0;
    for (auto shoreline = shorelines.begin(); shoreline != shorelines.end(); ++shoreline)
    {
        if (shoreline->second.size() > longestLength)
        {
            longestLength = shoreline->second.size();
            longest = shoreline;
        }
    }
    return longest;
}

void RemovePointsNear(stl::vector<Point32>& points, Point32 center, unsigned int minimumDistance)
{
    stl::vector<Point32> remaining;
    for (const Point32& point : points)
    {
        if (center.DistanceTo(point.x, point.y) >= minimumDistance)
        {
            remaining.push_back(point);
        }
    }
    points.swap(remaining);
}

constexpr int ShipyardTileSize = 64;
constexpr unsigned short FirstWaterRegion = 0x4000;
constexpr unsigned short FirstLandRegion = 0x8000;
constexpr unsigned short FirstBoundaryRegion = 0xc000;
constexpr int WaterFootprintPoint = 5;
constexpr int LandFootprintPoint = 6;

bool IsNonBoundaryLandRegion(unsigned short region)
{
    return region >= FirstLandRegion && region < FirstBoundaryRegion;
}

constexpr unsigned int kWorldUnitsPerTile = 64;
constexpr unsigned int kShipyardBoundaryMargin = 768;
}

int RandomMapGenerator::CountPlayers()
{
    int playerCount = 0;
    for (int player = 0; player < kPlayerSlotCount; ++player)
    {
        if (settings->teams[player] != kUnusedPlayerSlotTeam)
        {
            ++playerCount;
        }
    }
    return playerCount;
}

RandomMapGenerator::RandomMapGenerator(World* terrain, RandomMapSettings* settings)
    : reservedMapState(0), terrain(terrain), waterLevel(0), settings(settings), objectDefinitionCount(0),
      reservedObjectState(0), heightMap(nullptr), currentTreeGroupCategory(-1), placementInfluence(nullptr),
      skipConditionalBlock(false), terrainCategoryGrid(nullptr)
{
    const Rect32& bounds = terrain->bounds;
    mapExtent = stl::max(bounds.right - bounds.left + 1, bounds.bottom - bounds.top + 1);

    for (int category = 0; category < 4; ++category)
    {
        terrainPatchChoiceCounts[category] = 0;
        terrainVariantGroupCounts[category] = 0;
        terrainVariantValueCounts[category] = 0;
    }

    for (const OptionalFeature& feature : kOptionalFeatures)
    {
        if (!(settings->*feature.isExcluded))
        {
            InsertStoredString(feature.name);
        }
    }

    FillWithInitialTerrain(*terrain);
}

TerrainMix::TerrainMix()
{
}

RandomMapGenerator::~RandomMapGenerator()
{
    for (auto& namedSource : noiseSources)
    {
        delete namedSource.second;
    }
    delete heightMap;
    delete terrainCategoryGrid;
    if (placementInfluence)
    {
        GetMemoryPool()->Free(placementInfluence);
        placementInfluence = nullptr;
    }
}

void ReleaseRandomMapSharedResources()
{
    if (--g_randomMapSharedResourceRefCount != 0)
    {
        return;
    }
    if (g_terrainHeightUpdateQueue)
    {
        delete g_terrainHeightUpdateQueue;
        g_terrainHeightUpdateQueue = nullptr;
    }
    if (g_terrainHeightEditMask)
    {
        delete[] g_terrainHeightEditMask;
        g_terrainHeightEditMask = nullptr;
    }
    if (g_terrainHeightEditValues)
    {
        delete[] g_terrainHeightEditValues;
        g_terrainHeightEditValues = nullptr;
    }
    if (g_pathCellVisitCounts)
    {
        delete[] g_pathCellVisitCounts;
        g_pathCellVisitCounts = nullptr;
    }
}

bool RandomMapGenerator::ContainsStoredString(stl::string key)
{
    return storedStrings.find(key) != storedStrings.end();
}

void RandomMapGenerator::InsertStoredString(stl::string key)
{
    storedStrings.insert(key);
}

void RandomMapGenerator::EraseStoredString(stl::string key)
{
    storedStrings.erase(key);
}

// Compiler gap: not proven equal to the original (different: 40 of 269 trials agree. First difference: call #2: original calls 0070aa80, rebuilt calls 00491c60). The game runs the original machine code for this function.
#pragma optimize("", on)
int GenerateRandomMapFromString(char* source, World** map)
{
    RandomMapSettings settings;
    settings.randomMapXml = source;
    for (int player = 2; player < kPlayerSlotCount; ++player)
    {
        settings.teams[player] = kUnusedPlayerSlot;
        settings.races[player] = kUnusedPlayerSlot;
    }
    settings.mapSize = kDefaultRandomMapExtent;
    settings.teams[0] = 1;
    settings.teams[1] = 2;
    settings.races[0] = 0;
    settings.races[1] = 0;
    return GenerateRandomMap(&settings, map);
}

int GenerateRandomMap(RandomMapSettings* settings, World** map)
{
    FormatSharedString("\n** Generating Random Map ...\n");
    __int64 started;
    ReadTimingCounter(&started);
    for (int player = 0; player < kPlayerSlotCount; ++player)
    {
        if (settings->races[player] == kRandomRace)
        {
            int race = g_game->randomGenerators[0].NextInt(0, kPlayableRaceCount - 1);
            if (g_logRandomDraws)
            {
                FormatSharedString("Rnd(%d) = %d\n", kPlayableRaceCount, race);
            }
            settings->races[player] = static_cast<unsigned char>(race);
        }
    }

    if (*map)
    {
        (*map)->DestroyAllSpatialObjects();
        delete *map;
    }
    *map = new World(settings->mapSize, settings->mapSize);
    (*map)->LoadConversationsAndTransitionMasks();
    (*map)->LoadSequences();
    (*map)->ClearObjects();
    RandomMapGenerator generator(*map, settings);
    int status = generator.Generate();
    if (status)
    {
        return status;
    }

    const Rect32& bounds = g_world->bounds;
    RebuildTerrainBlockingInRect(bounds.left, bounds.top, bounds.right, bounds.bottom);
    {
        RandomMapUnitCollector collector;
        collector.objectMask = kTerrainUnitMask;
        {
            RectangleArea region(g_world->bounds);
            World* world = g_world;
            Rect32 scan;
            region.CopyViewBounds(&scan);
            scan.Intersect(&world->bounds);
            unsigned int mask = collector.objectMask;
            int firstColumn = scan.left / kSpatialCellSize;
            int lastColumn = scan.right / kSpatialCellSize;
            unsigned int lastRow = static_cast<unsigned int>(scan.bottom / kSpatialCellSize);
            bool keepGoing = true;
            for (unsigned int row = static_cast<unsigned int>(scan.top / kSpatialCellSize);
                 row <= lastRow && keepGoing; ++row)
            {
                Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                                  (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
                for (int column = firstColumn; column <= lastColumn; ++column)
                {
                    SpatialObjectCell& cell = world->cells[row * kSpatialGridWidth + column];
                    if (cell.objectFlags & mask)
                    {
                        int overlap = region.ClassifyRectangleOverlap(&cellBounds);
                        if (overlap == kPartialRectangleOverlap || overlap == kContainedRectangle)
                        {
                            for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                            {
                                if (overlap == kPartialRectangleOverlap && !object->position.IsInside(&region.bounds))
                                {
                                    continue;
                                }
                                if ((object->dwFlags & mask) &&
                                    !collector.CollectTerrainIncompatibleUnit(static_cast<CVXUnit*>(object)))
                                {
                                    keepGoing = false;
                                    break;
                                }
                            }
                        }
                    }
                    if (!keepGoing)
                    {
                        break;
                    }
                    cellBounds.Offset(kSpatialCellSize, 0);
                }
            }
        }
    }
    unsigned int elapsed = GetElapsedMicroseconds(started);
    FormatSharedString("** Random Map generated for %lums\n", elapsed / kMicrosecondsPerMillisecond);
    return 0;
}

short FindStringIndex(stl::string value, const stl::string* entries, unsigned int count)
{
    unsigned int index = 0;
    for (unsigned int counter = 0; index < count; ++counter)
    {
        if (value == entries[index])
        {
            return static_cast<short>(counter);
        }
        index = static_cast<unsigned int>(static_cast<short>(counter + 1));
    }
    return -1;
}

const char* RandomMapGenerator::ParseTag(unsigned int unused, void* node)
{
    if (skipConditionalBlock)
    {
        return nullptr;
    }

    const XmlElement& element = *static_cast<const XmlElement*>(node);

    if (_stricmp(element.name, "ifdef") == 0)
    {
        stl::string name = ReadDefinitionName(element);
        if (!name.empty() && !ContainsStoredString(name))
        {
            skipConditionalBlock = true;
        }
        return nullptr;
    }

    if (_stricmp(element.name, "ifndef") == 0)
    {
        stl::string name = ReadDefinitionName(element);
        if (!name.empty() && ContainsStoredString(name))
        {
            skipConditionalBlock = true;
        }
        return nullptr;
    }

    if (_stricmp(element.name, "define") == 0)
    {
        stl::string name = ReadDefinitionName(element);
        if (!name.empty())
        {
            InsertStoredString(name);
        }
        return nullptr;
    }

    if (_stricmp(element.name, "undef") == 0)
    {
        stl::string name = ReadDefinitionName(element);
        if (!name.empty())
        {
            EraseStoredString(name);
        }
        return nullptr;
    }

    if (_stricmp(element.name, "new-perlin") == 0)
    {
        ReadTimingCounter(&g_mapCommandStartCounter);
        stl::string id;
        int firstMinorOctave = -1;
        int firstMajorOctave = -1;
        int octaveCount = 0;
        float persistence = 0.0f;
        int seed = 0;
        int cellBits = kDefaultCellBits;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = UnescapeXmlText(attributes.Value()).c_str();
            }
            if (attributes.Match("first-minor-oct"))
            {
                firstMinorOctave = ToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("first-major-oct"))
            {
                firstMajorOctave = ToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("oct-count"))
            {
                octaveCount = ToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("persistence"))
            {
                ToFloat(UnescapeXmlText(attributes.Value()), &persistence);
            }
            if (attributes.Match("seed"))
            {
                seed = ToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("cell-bits"))
            {
                cellBits = ToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        if (cellBits < 0)
        {
            cellBits = 0;
        }
        else if (cellBits > kMaxCellBits)
        {
            cellBits = kMaxCellBits;
        }
        NoiseGenerator* noise = new NoiseGenerator(((static_cast<unsigned int>(mapExtent) - 1) >> cellBits) + 1);

        int count = octaveCount;
        if (firstMajorOctave >= 0)
        {
            const int available = noise->sizeExponent - firstMajorOctave;
            if (count >= available)
            {
                count = available;
            }
            noise->SetGeometricOctaveAmplitudes(firstMajorOctave, count, persistence);
        }
        if (firstMinorOctave >= 0)
        {
            int first = firstMinorOctave;
            if (first >= noise->sizeExponent)
            {
                first = noise->sizeExponent;
            }
            const int available = noise->sizeExponent - first + 1;
            if (count >= available)
            {
                count = available;
            }
            noise->SetGeometricOctaveAmplitudes(noise->sizeExponent - count - first + 1, count, persistence);
        }

        if (seed == 0)
        {
            seed = g_game->randomGenerators[0].NextInt(0, kRandomSeedRange - 1);
            if (g_logRandomDraws)
            {
                FormatSharedString("Rnd(%d) = %d\n", kRandomSeedRange, seed);
            }
        }
        noise->Generate(seed);
        noise->Normalize();

        DeleteNoiseSource(noiseSources, id);
        noiseSources[id] = noise;
        LogElapsedTime("new-perlin");
        return nullptr;
    }

    if (_stricmp(element.name, "del-perlin") == 0)
    {
        stl::string id;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = UnescapeXmlText(attributes.Value()).c_str();
            }
        }
        NoiseSourceMap::iterator found = noiseSources.find(id);
        if (found != noiseSources.end())
        {
            delete found->second;
            noiseSources[id] = nullptr;
        }
        return nullptr;
    }

    if (_stricmp(element.name, "apply-mountains") == 0)
    {
        ApplyDistantSegmentGradients();
        return nullptr;
    }

    if (_stricmp(element.name, "copy-perlin") == 0)
    {
        stl::string id;
        stl::string sourceId;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = UnescapeXmlText(attributes.Value()).c_str();
            }
            if (attributes.Match("from"))
            {
                sourceId = UnescapeXmlText(attributes.Value()).c_str();
            }
        }

        NoiseGenerator* source = FindNoiseSource(noiseSources, sourceId);
        if (!source)
        {
            return g_variantSelectionError;
        }
        DeleteNoiseSource(noiseSources, id);

        NoiseGenerator* copy = new NoiseGenerator(source->sideLength);
        for (int row = 0; row < source->sideLength; ++row)
        {
            for (int column = 0; column < source->sideLength; ++column)
            {
                copy->samples[row * copy->sideLength + column] = source->samples[row * source->sideLength + column];
            }
        }
        noiseSources[id] = copy;
        return nullptr;
    }

    if (_stricmp(element.name, "cut-perlin") == 0)
    {
        stl::string id;
        float lowSurface = 0.0f;
        float highSurface = 1.0f;
        float below = 0.0f;
        float above = 1.0f;
        int normalize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = UnescapeXmlText(attributes.Value()).c_str();
            }
            if (attributes.Match("low-surface"))
            {
                ToFloat(UnescapeXmlText(attributes.Value()), &lowSurface);
            }
            if (attributes.Match("high-surface"))
            {
                ToFloat(UnescapeXmlText(attributes.Value()), &highSurface);
            }
            if (attributes.Match("below"))
            {
                ToFloat(UnescapeXmlText(attributes.Value()), &below);
            }
            if (attributes.Match("above"))
            {
                ToFloat(UnescapeXmlText(attributes.Value()), &above);
            }
            if (attributes.Match("norm"))
            {
                normalize = ToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, id);
        if (!noise)
        {
            return g_variantSelectionError;
        }

        if (lowSurface > 0.0 || highSurface < 1.0)
        {
            // Turn the requested surface fractions into height cut-offs through the sample histogram.
            NoiseHistogram histogram(kHistogramResolution);
            noise->AccumulateHistogram(&histogram);
            if (lowSurface > 0.0)
            {
                const float side = static_cast<float>(SideLength(noise));
                const unsigned int rank = static_cast<unsigned int>(SideLength(noise) * side * lowSurface);
                const float cutoff = static_cast<unsigned int>(histogram.FindCumulativeWeightIndex(rank)) * kHistogramBinWidth;
                if (cutoff > below)
                {
                    below = cutoff;
                }
            }
            if (highSurface < 1.0)
            {
                const float side = static_cast<float>(SideLength(noise));
                const unsigned int rank = static_cast<unsigned int>(SideLength(noise) * side * (kUnitFloat - highSurface));
                const float cutoff = static_cast<unsigned int>(histogram.FindCumulativeWeightIndex(rank)) * kHistogramBinWidth;
                if (cutoff < above)
                {
                    above = cutoff;
                }
            }
        }

        if (normalize)
        {
            FloatNormalizationRange range(below, above);
            noise->NormalizeSamples(&range);
        }
        else
        {
            NoiseSampleBounds bounds = { below, above };
            noise->ClampSamples(&bounds);
        }
        return nullptr;
    }

    if (_stricmp(element.name, "add-perlin") == 0)
    {
        stl::string id;
        stl::string firstId;
        stl::string secondId;
        float coefficient = 0.0f;
        int normalize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src1"))
            {
                firstId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src2"))
            {
                secondId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("coef"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &coefficient);
            }
            if (attributes.Match("norm"))
            {
                normalize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* first = FindNoiseSource(noiseSources, firstId);
        if (!first)
        {
            return g_variantSelectionError;
        }
        NoiseGenerator* second = FindNoiseSource(noiseSources, secondId);
        if (!second || second->GetSize() != first->GetSize())
        {
            return g_variantSelectionError;
        }

        NoiseGenerator* result = new NoiseGenerator(first->GetSize());
        for (int row = 0; row < SideLength(result); ++row)
        {
            for (int column = 0; column < SideLength(result); ++column)
            {
                const float secondPart = (1.0f - coefficient) * *second->GetSample(column, row);
                const float blended = coefficient * *first->GetSample(column, row) + secondPart;
                *result->GetSample(column, row) = blended;
            }
        }
        if (normalize)
        {
            result->Normalize();
        }
        DeleteNoiseSource(noiseSources, id);
        noiseSources[id] = result;
        return nullptr;
    }

    if (_stricmp(element.name, "mul-perlin") == 0)
    {
        stl::string id;
        stl::string firstId;
        stl::string secondId;
        int normalize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src1"))
            {
                firstId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src2"))
            {
                secondId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("norm"))
            {
                normalize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* first = FindNoiseSource(noiseSources, firstId);
        if (!first)
        {
            return g_variantSelectionError;
        }
        NoiseGenerator* second = FindNoiseSource(noiseSources, secondId);
        if (!second || second->GetSize() != first->GetSize())
        {
            return g_variantSelectionError;
        }

        NoiseGenerator* result = new NoiseGenerator(first->GetSize());
        for (int row = 0; row < SideLength(result); ++row)
        {
            for (int column = 0; column < SideLength(result); ++column)
            {
                const float* secondSample = second->GetSample(column, row);
                const float product = *first->GetSample(column, row) * *secondSample;
                *result->GetSample(column, row) = product;
            }
        }
        if (normalize)
        {
            result->Normalize();
        }
        DeleteNoiseSource(noiseSources, id);
        noiseSources[id] = result;
        return nullptr;
    }

    if (_stricmp(element.name, "combine-perlin") == 0)
    {
        stl::string id;
        stl::string firstId;
        stl::string secondId;
        stl::string weightId;
        int normalize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src1"))
            {
                firstId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src2"))
            {
                secondId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("coef"))
            {
                weightId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("norm"))
            {
                normalize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* first = FindNoiseSource(noiseSources, firstId);
        if (!first)
        {
            return g_variantSelectionError;
        }
        NoiseGenerator* second = FindNoiseSource(noiseSources, secondId);
        if (!second)
        {
            return g_variantSelectionError;
        }
        NoiseGenerator* weights = FindNoiseSource(noiseSources, weightId);
        if (!weights || weights->GetSize() != first->GetSize() || weights->GetSize() != second->GetSize())
        {
            return g_variantSelectionError;
        }

        NoiseGenerator* result = new NoiseGenerator(weights->GetSize());
        for (int row = 0; row < SideLength(result); ++row)
        {
            for (int column = 0; column < SideLength(result); ++column)
            {
                const float weight = *weights->GetSample(column, row);
                const float secondPart = (1.0f - weight) * *second->GetSample(column, row);
                const float blended = weight * *first->GetSample(column, row) + secondPart;
                *result->GetSample(column, row) = blended;
            }
        }
        if (normalize)
        {
            result->Normalize();
        }
        DeleteNoiseSource(noiseSources, id);
        noiseSources[id] = result;
        return nullptr;
    }

    if (_stricmp(element.name, "scale-perlin") == 0)
    {
        stl::string id;
        float bottom = 0.0f;
        float top = 1.0f;
        int normalize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("bottom"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &bottom);
            }
            if (attributes.Match("top"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &top);
            }
            if (attributes.Match("norm"))
            {
                normalize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, id);
        if (!noise)
        {
            return g_variantSelectionError;
        }
        if (normalize)
        {
            noise->Normalize();
        }
        SampleTransformRange transform;
        transform.Initialize(bottom, top);
        noise->TransformSamples(&transform);
        return nullptr;
    }

    if (_stricmp(element.name, "invert-perlin") == 0)
    {
        stl::string id;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, id);
        if (!noise)
        {
            return g_variantSelectionError;
        }
        noise->InvertSamples(0);
        return nullptr;
    }

    if (_stricmp(element.name, "water-level") == 0)
    {
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("height"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &waterLevel);
            }
        }
        return nullptr;
    }

    if (_stricmp(element.name, "levelize-perlin") == 0)
    {
        stl::string id;
        int levels = kDefaultQuantizeLevels;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("levels"))
            {
                levels = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, id);
        if (!noise)
        {
            return g_variantSelectionError;
        }
        FloatGridQuantizer quantizer;
        noise->QuantizeSamples(&quantizer.SetReciprocalInterval(levels)->step);
        return nullptr;
    }

    if (_stricmp(element.name, "blur-perlin") == 0)
    {
        ReadTimingCounter(&g_mapCommandStartCounter);
        stl::string id;
        stl::string sourceId;
        int matrixSize = kDefaultBlurMatrixSize;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("id"))
            {
                id = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("src"))
            {
                sourceId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("MatSize"))
            {
                matrixSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* source = FindNoiseSource(noiseSources, sourceId);
        if (!source)
        {
            return g_variantSelectionError;
        }
        NoiseGenerator* result = new NoiseGenerator(source->GetSize());
        NoiseAverageParameters parameters = { source, matrixSize };
        result->AverageNeighborhoods(&parameters);
        DeleteNoiseSource(noiseSources, id);
        noiseSources[id] = result;
        LogElapsedTime("blur-perlin");
        return nullptr;
    }

    if (_stricmp(element.name, "Window") == 0)
    {
        int windowMapSize = -1;
        int playerCount = -1;
        int windowSize = -1;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("mapsize"))
            {
                windowMapSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("players"))
            {
                playerCount = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match(kMapSizeTag))
            {
                windowSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        if (windowMapSize <= 0 || playerCount <= 0 || windowSize <= 0)
        {
            return g_invalidCompressionArgumentError;
        }
        if (windowMapSize != settings->mapSize)
        {
            return nullptr;
        }
        for (int slot = 0; slot < kTeamSlotCount; ++slot)
        {
            if (settings->teams[slot] != kUnusedTeamSlot)
            {
                --playerCount;
            }
        }
        if (playerCount == 0)
        {
            SetWindowSize(windowSize);
        }
        return nullptr;
    }

    if (_stricmp(element.name, "PlaceGameObjects") == 0)
    {
        SetPlacementHeightMap(nullptr);
        objectDefinitionCount = 0;
        stl::string perlinId;
        int placementMapSize = 0;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("perlin-id"))
            {
                perlinId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("mapsize"))
            {
                placementMapSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }
        // Object placement is only enabled for the matching map size, or for every size when none is given.
        if (placementMapSize == 0 || placementMapSize == settings->mapSize)
        {
            SetPlacementHeightMap(heightMap);
        }
        return nullptr;
    }

    if (_stricmp(element.name, "GameObj") == 0)
    {
        if (!GetPlacementHeightMap())
        {
            return nullptr;
        }
        if (objectDefinitionCount >= kMaxObjectDefinitions)
        {
            return g_variantSelectionError;
        }

        RandomMapObjectDefinition& definition = objectDefinitions[objectDefinitionCount];
        definition.minimumCount = 0;
        definition.maximumCount = 0;
        definition.heightLimit = kDefaultHeightLimit;
        definition.placementInfluenceStrength = kDefaultInfluenceStrength;
        definition.placementInfluenceDecay = kDefaultInfluenceDecay;
        definition.placementInfluenceWeight = 0;
        definition.usesSecondIndependentPlayer = 0;
        definition.minimumDistance = kDefaultMinimumDistance;
        definition.minimumGroupSize = kDefaultGroupSize;
        definition.maximumGroupSize = kDefaultGroupSize;
        definition.groupObjectSpacing = kDefaultGroupSpacing;

        stl::string waterSetting(kUnknownWaterSetting);
        int minimumCount = -1;
        int maximumCount = -1;
        int minimumPerPlayer = -1;
        int maximumPerPlayer = -1;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("class"))
            {
                definition.objectClassName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("SetName"))
            {
                definition.settlementType = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("min"))
            {
                minimumCount = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("max"))
            {
                maximumCount = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("minperplayer"))
            {
                minimumPerPlayer = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("maxperplayer"))
            {
                maximumPerPlayer = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("inf-max"))
            {
                definition.heightLimit = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("inf"))
            {
                definition.placementInfluenceStrength = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("fade"))
            {
                definition.placementInfluenceDecay = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("benefit"))
            {
                definition.placementInfluenceWeight = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("rescue"))
            {
                definition.usesSecondIndependentPlayer = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("mindist"))
            {
                definition.minimumDistance = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("mingroup"))
            {
                definition.minimumGroupSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("maxgroup"))
            {
                definition.maximumGroupSize = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("groupdist"))
            {
                definition.groupObjectSpacing = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("water"))
            {
                waterSetting = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
        }

        if (waterSetting == kUnknownWaterSetting)
        {
            // Without an explicit setting, the object class decides whether the object needs water.
            ScriptClassDefinition* objectClass = g_objectClassRegistry->FindClass(GetTranslatedStringData(definition.objectClassName));
            definition.requiredRegion = objectClass && objectClass->usesWaterApproach ? 1 : 0;
        }
        else
        {
            definition.requiredRegion = IsWaterSetting(waterSetting) ? 1 : 0;
        }

        if (minimumCount < 0 && maximumCount < 0)
        {
            // Per-player quotas; the player count is queried again for each accepted product.
            definition.minimumCount = CountPlayers() * minimumPerPlayer > 0 ? CountPlayers() * minimumPerPlayer : 0;
            const int lowerBound = definition.minimumCount;
            definition.maximumCount = CountPlayers() * maximumPerPlayer > lowerBound ? CountPlayers() * maximumPerPlayer : lowerBound;
        }
        else
        {
            definition.minimumCount = minimumCount > 0 ? minimumCount : 0;
            definition.maximumCount = maximumCount > definition.minimumCount ? maximumCount : definition.minimumCount;
        }
        ++objectDefinitionCount;
        return nullptr;
    }

    if (_stricmp(element.name, "RaceAlternative") == 0)
    {
        if (!GetPlacementHeightMap() || _stricmp(element.previous->name, "GameObj") != 0)
        {
            return nullptr;
        }

        stl::string raceName;
        stl::string className;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("race"))
            {
                raceName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("class"))
            {
                className = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
        }

        RandomMapRaceClass alternative;
        if (raceName == "Rome")
        {
            alternative.race = kRaceRome;
        }
        else if (raceName == "Gaul")
        {
            alternative.race = kRaceGaul;
        }
        else if (raceName == "Iberia")
        {
            alternative.race = kRaceIberia;
        }
        else if (raceName == "Carthage")
        {
            alternative.race = kRaceCarthage;
        }
        alternative.className = className;
        // The alternative belongs to the GameObj definition that was just completed.
        objectDefinitions[objectDefinitionCount - 1].raceClasses.push_back(alternative);
        return nullptr;
    }

    if (_stricmp(element.name, "PlaceTrees") == 0)
    {
        ReadTimingCounter(&g_mapCommandStartCounter);
        stl::string perlinId;
        float threshold = kDefaultTreeThreshold;
        float density = kDefaultTreeDensity;
        int maxInfluence = kDefaultTreeInfluence;
        int copyRadius = kDefaultTreeCopyRadius;
        int searchRadius = kDefaultTreeSearchRadius;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("perlin-id"))
            {
                perlinId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("thres"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &threshold);
            }
            if (attributes.Match("dens"))
            {
                TranslatedToFloat(UnescapeXmlText(attributes.Value()), &density);
            }
            if (attributes.Match("inf-max"))
            {
                maxInfluence = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("r1"))
            {
                copyRadius = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("r2"))
            {
                searchRadius = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, perlinId);
        if (!noise)
        {
            return g_variantSelectionError;
        }
        GenerateTerrainPatches(noise, threshold, density, static_cast<short>(maxInfluence), static_cast<short>(copyRadius),
                               static_cast<short>(searchRadius));
        LogElapsedTime("PlaceTrees");
        return nullptr;
    }

    if (_stricmp(element.name, "TreeRace") == 0)
    {
        stl::string raceName;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("race"))
            {
                raceName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
        }

        if (raceName == "Gaul")
        {
            currentTreeGroupCategory = kRaceGaul;
        }
        else if (raceName == "Rome")
        {
            currentTreeGroupCategory = kRaceRome;
        }
        else if (raceName == "Carthage")
        {
            currentTreeGroupCategory = kRaceCarthage;
        }
        else if (raceName == "Iberia")
        {
            currentTreeGroupCategory = kRaceIberia;
        }
        else
        {
            return g_variantSelectionError;
        }
        return nullptr;
    }

    if (_stricmp(element.name, "TreeGroup") == 0)
    {
        stl::string groupName;
        int weight = kDefaultTreeWeight;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match(kInnNameProperty))
            {
                groupName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("weight"))
            {
                weight = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }
        if (weight == 0)
        {
            return nullptr;
        }

        const short groupId = FindStringIndex(groupName, g_decorGroups, kDecorNameTableSize);
        if (groupId < 0 || currentTreeGroupCategory == kNoRace)
        {
            return g_variantSelectionError;
        }
        const int race = currentTreeGroupCategory;
        const unsigned short choiceCount = terrainPatchChoiceCounts[race];
        for (unsigned short choice = 0; choice < choiceCount; ++choice)
        {
            if (terrainPatchChoices[race][choice].groupId == groupId)
            {
                return g_variantSelectionError;
            }
        }

        // The group stays open at the current count; its subgroups are appended after it.
        terrainPatchChoices[race][choiceCount].groupId = groupId;
        TerrainPatchChoice& group = terrainPatchChoices[currentTreeGroupCategory][terrainPatchChoiceCounts[currentTreeGroupCategory]];
        group.weight = static_cast<unsigned short>(weight);
        group.firstEntry = terrainVariantGroupCounts[currentTreeGroupCategory];
        group.entryCount = 0;
        group.selectionCount = 0;
        return nullptr;
    }

    if (_stricmp(element.name, "TreeSubGrp") == 0)
    {
        stl::string subgroupName;
        int weight = kDefaultTreeWeight;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match(kInnNameProperty))
            {
                subgroupName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("weight"))
            {
                weight = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }
        if (weight == 0)
        {
            return nullptr;
        }

        const short subgroupId = FindStringIndex(subgroupName, g_decorSubgroups, kDecorNameTableSize);
        if (subgroupId < 0 || currentTreeGroupCategory == kNoRace)
        {
            return g_variantSelectionError;
        }
        const int race = currentTreeGroupCategory;
        const unsigned short subgroupCount = terrainVariantGroupCounts[race];
        for (unsigned short subgroup = 0; subgroup < subgroupCount; ++subgroup)
        {
            if (terrainVariantGroups[race][subgroup].groupId == subgroupId)
            {
                return g_variantSelectionError;
            }
        }

        if (_stricmp(element.previous->name, "TreeGroup") == 0)
        {
            TerrainPatchChoice& entry = terrainVariantGroups[race][terrainVariantGroupCounts[race]];
            entry.groupId = subgroupId;
            entry.weight = static_cast<unsigned short>(weight);
            entry.firstEntry = terrainVariantValueCounts[race];
            entry.selectionCount = 0;

            // Collect every decor type whose subgroup name matches.
            for (unsigned short decorType = 0; decorType < g_maxDecorType; ++decorType)
            {
                if (g_decorSubgroups[decorType] == subgroupName)
                {
                    terrainVariantValues[race][terrainVariantValueCounts[race]] = decorType;
                    ++terrainVariantValueCounts[race];
                }
            }

            entry.entryCount = static_cast<unsigned short>(terrainVariantValueCounts[race] - entry.firstEntry);
            if (entry.entryCount != 0)
            {
                ++terrainPatchChoices[race][terrainPatchChoiceCounts[race]].entryCount;
                ++terrainVariantGroupCounts[race];
            }
        }
        return nullptr;
    }

    if (_stricmp(element.name, "PlaceDecors") == 0)
    {
        ReadTimingCounter(&g_mapCommandStartCounter);
        stl::string groupName;
        int maximumDecors = kDefaultDecorCount;
        int tries = kDefaultDecorTries;
        int maxInfluence = kDefaultDecorInfluence;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("group"))
            {
                groupName = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("max"))
            {
                maximumDecors = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("tries"))
            {
                tries = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("inf-max"))
            {
                maxInfluence = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        unsigned char candidates[kDecorNameTableSize];
        int candidateCount = 0;
        for (unsigned int decorType = 0; decorType < g_maxDecorType; ++decorType)
        {
            if (g_decorGroups[decorType] == groupName)
            {
                candidates[candidateCount++] = static_cast<unsigned char>(decorType);
            }
        }
        if (candidateCount == 0)
        {
            return nullptr;
        }

        const unsigned int columns = (g_world->terrainView->heightGrid.width >> kDecorCellShift) - kDecorBorderCells;
        const unsigned int rows = (g_world->terrainView->heightGrid.height >> kDecorCellShift) - kDecorBorderCells;
        int placed = 0;
        while (placed < maximumDecors && tries-- != 0)
        {
            int x = RandomMapRandom(columns) + 1;
            int y = (RandomMapRandom(rows) + 1) << kDecorCellShift;
            x <<= kDecorCellShift;
            if (FindDownhillPlacementPoint(&x, &y, static_cast<short>(maxInfluence)))
            {
                const unsigned char choice = static_cast<unsigned char>(RandomMapRandom(candidateCount));
                g_world->decorGrid.GetCellReference(x, y).Assign16BitValue(candidates[choice]);
                ++placed;
            }
        }
        FormatSharedString("Decors placed: %d\n", placed);
        LogElapsedTime("PlaceDecors");
        return nullptr;
    }

    if (_stricmp(element.name, "TestPlace") == 0)
    {
        stl::string perlinId;
        unsigned int settlementIndex = 0;
        int x = -1;
        int y = -1;
        int player = 1;
        for (AttributeCursor attributes(element); attributes.NextRound();)
        {
            if (attributes.Match("perlin-id"))
            {
                perlinId = GetTranslatedStringData(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("id"))
            {
                settlementIndex = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match(kCoordinateXText))
            {
                x = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match(kCoordinateYText))
            {
                y = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
            if (attributes.Match("player"))
            {
                player = TranslatedToInteger(UnescapeXmlText(attributes.Value()));
            }
        }

        NoiseGenerator* noise = FindNoiseSource(noiseSources, perlinId);
        if (!noise)
        {
            return g_variantSelectionError;
        }
        if (x > 0 && y > 0)
        {
            RandomMapSettlementLibrary library;
            library.Load();
            if (static_cast<int>(settlementIndex) >= static_cast<int>(library.templates.size()))
            {
                settlementIndex = 0;
            }
            CVXMapObj* placedObject;
            library.PlaceSettlementOrObject(noise, waterLevel, settlementIndex, x, y, player, &placedObject, nullptr, nullptr);
        }
    }
    return nullptr;
}

int RandomMapRandom(int count)
{
    int value = g_game->randomGenerators[0].NextInt(0, static_cast<int>(static_cast<unsigned int>(count) - 1u));
    if (g_logRandomDraws)
    {
        FormatSharedString("Rnd(%d) = %d\n", count, value);
    }
    return value;
}

const char* RandomMapGenerator::EndTag(unsigned int unused, void* element)
{
    const char* tag = *static_cast<const char* const*>(element);
    if (_stricmp(tag, "ifdef") == 0)
    {
        skipConditionalBlock = false;
        return nullptr;
    }
    if (_stricmp(tag, "ifndef") == 0)
    {
        skipConditionalBlock = false;
        return nullptr;
    }
    if (skipConditionalBlock)
        return nullptr;
    if (_stricmp(tag, "PlaceGameObjects") == 0)
    {
        ReadTimingCounter(&g_mapCommandStartCounter);
        if (objectDefinitionCount && heightMap)
        {
            PlaceGameObjects(heightMap);
            unsigned int elapsed = GetElapsedMicroseconds(g_mapCommandStartCounter);
            FormatSharedString("%s took %lums\n", "PlaceGameObjects", elapsed / 1000);
        }
    }
    else if (_stricmp(tag, "TreeGroup") == 0)
    {
        if (currentTreeGroupCategory == -1)
            return g_variantSelectionError;
        unsigned short& count = terrainPatchChoiceCounts[currentTreeGroupCategory];
        if (terrainPatchChoices[currentTreeGroupCategory][count].entryCount)
            ++count;
    }
    return nullptr;
}

unsigned int RandomMapGenerator::ChooseSettlementTemplateFromPrefix(stl::string prefix)
{
    return GetSettlementLibrary().SelectRandomTemplateByPrefix(prefix);
}

int RandomMapGenerator::PlanPlayerStartingBuildings()
{
    const stl::vector<int>& groups = mapTemplate.placementGroups;
    for (unsigned int i = 0; i < kStartingBuildingsPlayerCount; ++i)
    {
        if (groups[i] == kUnassignedPlayerIndex)
        {
            playerStartingBuildings[i].player = kUnassignedPlayerIndex;
        }
    }

    RandomMapSettlementLibrary& settlementLibrary = GetSettlementLibrary();
    settlementLibrary.Load();
    for (unsigned int i = 0; i < groups.size(); ++i)
    {
        PlayerStartingBuildings& buildings = playerStartingBuildings[i];
        if (groups[i] == kUnassignedPlayerIndex)
        {
            buildings.player = kUnassignedPlayerIndex;
            continue;
        }
        buildings.player = static_cast<short>(i);
        unsigned int race = ResolveRace(settings->races[i], 4);
        buildings.strongholdTemplateIndex = settlementLibrary.SelectRandomTownTemplate(race);
        buildings.strongholdPosition = (*mapTemplate.playerStrongholdPoints)[mapTemplate.strongholdLocations[i]];
        GetRacePointGroup(*this, race).push_back(buildings.strongholdPosition);
    }

    int baseDistance;
    g_gameplayConfiguration->ReadInteger("RandomMap", "pxBaseVillageDist", &baseDistance);
    int distanceVariation = 128;
    g_gameplayConfiguration->ReadInteger("RandomMap", "pxVillageDistAdd", &distanceVariation);

    const Rect32& mapBounds = terrain->bounds;
    const Rect32 villageBounds = Inflate(mapBounds, -((mapBounds.right - mapBounds.left + 1) / kMapBorderDivisor));
    for (unsigned int i = 0; i < groups.size(); ++i)
    {
        if (groups[i] == kUnassignedPlayerIndex)
        {
            continue;
        }
        PlayerStartingBuildings& buildings = playerStartingBuildings[i];
        unsigned int race = ResolveRace(settings->races[i], 3);
        buildings.villageTemplateIndex = settlementLibrary.SelectRandomVillageTemplate(race);
        FormatSharedString("\nTeam %d: Player %d: Stronghold at (%d, %d)", groups[i], i,
            buildings.strongholdPosition.x, buildings.strongholdPosition.y);
        buildings.villagePosition = FindVillagePosition(*this, i, villageBounds, baseDistance, distanceVariation);
    }
    return 0;
}

void RandomMapGenerator::BuildPlacementInfluenceMap(NoiseGenerator* heightGrid)
{
    if (placementInfluence)
    {
        GetMemoryPool()->Free(placementInfluence);
        placementInfluence = nullptr;
    }
    int columns = static_cast<short>((terrain->bounds.right - terrain->bounds.left + 1) / InfluenceCellSize);
    int rows = static_cast<short>((terrain->bounds.bottom - terrain->bounds.top + 1) / InfluenceCellSize);
    unsigned int allocationBytes = static_cast<unsigned int>(columns * rows) * sizeof(PlacementInfluenceCell);
    placementInfluence = static_cast<PlacementInfluenceCell*>(GetMemoryPool()->Allocate(allocationBytes));
    if (!placementInfluence)
        return;
    FillMemory(placementInfluence, 0, allocationBytes);

    int buildingSeed, buildingFade, waterSeed, waterFade;
    int borderSeed, borderFade, mountainSeed, mountainFade;
    g_gameplayConfiguration->ReadInteger("RandomMap", "BuildingInfSeed", &buildingSeed);
    g_gameplayConfiguration->ReadInteger("RandomMap", "BuildingInfFade", &buildingFade);
    g_gameplayConfiguration->ReadInteger("RandomMap", "WaterInfSeed", &waterSeed);
    g_gameplayConfiguration->ReadInteger("RandomMap", "WaterInfFade", &waterFade);
    g_gameplayConfiguration->ReadInteger("RandomMap", "BorderInfSeed", &borderSeed);
    g_gameplayConfiguration->ReadInteger("RandomMap", "BorderInfFade", &borderFade);
    g_gameplayConfiguration->ReadInteger("RandomMap", "MountainInfSeed", &mountainSeed);
    g_gameplayConfiguration->ReadInteger("RandomMap", "MountainInfFade", &mountainFade);
    SeedInfluenceBorders(placementInfluence, columns, rows, borderSeed, borderFade);
    for (int location = 0; location < PlayerSlotCount; ++location)
    {
        const PlayerStartingBuildings& start = playerStartingBuildings[location];
        if (start.player < 0)
            continue;
        SeedStartingBuildingInfluence(placementInfluence, columns, *this,
            start.villageTemplateIndex, start.villagePosition, buildingSeed, buildingFade);
        SeedStartingBuildingInfluence(placementInfluence, columns, *this,
            start.strongholdTemplateIndex, start.strongholdPosition, buildingSeed, buildingFade);
    }
    for (int y = 0; y < rows; ++y)
    {
        for (int x = 0; x < columns; ++x)
        {
            float sample = heightGrid->samples[
                (y * InfluenceCellSize / PlacementMaskCellSize) * heightGrid->sideLength +
                x * InfluenceCellSize / PlacementMaskCellSize];
            if (!(sample > waterLevel))
                SeedPlacementInfluence(placementInfluence[y * columns + x], waterSeed, waterFade);
        }
    }

    unsigned int maskSize = (static_cast<unsigned int>(terrain->bounds.bottom - terrain->bounds.top + 1) *
        static_cast<unsigned int>(terrain->bounds.right - terrain->bounds.left + 1)) /
        (PlacementMaskCellSize * PlacementMaskCellSize);
    placementHeightMask.resize(maskSize, 0);
    for (unsigned int index = 0; index < placementHeightMask.size(); ++index)
    {
        int gridWidth = (terrain->bounds.right - terrain->bounds.left + 1) / PlacementMaskCellSize;
        int stride = heightGrid->sideLength;
        int sampleY = static_cast<int>((index / static_cast<unsigned int>(gridWidth)) *
            static_cast<unsigned int>(stride)) / gridWidth;
        int sampleX = static_cast<int>((index % static_cast<unsigned int>(gridWidth)) *
            static_cast<unsigned int>(stride)) / gridWidth;
        float sample = heightGrid->samples[sampleY * stride + sampleX];
        placementHeightMask[index] = !(sample < kZeroFloat) && !(sample > kZeroFloat);
    }
    for (short index = 0; index < mountainSegmentsEnd - mountainSegmentsBegin; ++index)
    {
        SeedMountainInfluence(placementInfluence, columns, mountainSegmentsBegin[index],
            mountainSeed, mountainFade);
    }

    unsigned int passes = 0;
    int minimumDistance = InitialMinimumInfluenceDistance;
    bool unchanged;
    do
    {
        ++passes;
        unchanged = true;
        for (int y = 0; static_cast<short>(y) < rows; ++y)
        {
            for (int x = 0; static_cast<short>(x) < columns; ++x)
            {
                const PlacementInfluenceCell& cell = placementInfluence[y * columns + x];
                int decay = InfluenceDecay(cell);
                int remaining = InfluenceStrength(cell) - decay;
                if (remaining <= 0)
                    continue;
                if (remaining < minimumDistance)
                    minimumDistance = remaining;
                if (static_cast<short>(x) != 0 &&
                    SpreadPlacementInfluence(placementInfluence[y * columns + x - 1], remaining, decay))
                    unchanged = false;
                if (x + 1 < columns &&
                    SpreadPlacementInfluence(placementInfluence[y * columns + x + 1], remaining, decay))
                    unchanged = false;
                if (static_cast<short>(y) != 0 &&
                    SpreadPlacementInfluence(placementInfluence[(y - 1) * columns + x], remaining, decay))
                    unchanged = false;
                if (y + 1 < rows &&
                    SpreadPlacementInfluence(placementInfluence[(y + 1) * columns + x], remaining, decay))
                    unchanged = false;
            }
        }
    } while (!unchanged);
    FormatSharedString("\nInfluence map built for %d passes, max dist: %d\n", passes, minimumDistance);
}

unsigned int RandomMapGenerator::GetPlacementMaskAt(int x, int y)
{
    int width = static_cast<int>(static_cast<unsigned int>(terrain->bounds.right) -
        static_cast<unsigned int>(terrain->bounds.left) + 1u);
    int columns = width / PlacementMaskCellSize;
    unsigned int index = static_cast<unsigned int>(columns) * static_cast<unsigned int>(y / PlacementMaskCellSize) +
        static_cast<unsigned int>(x / PlacementMaskCellSize);
    return placementHeightMask[index];
}

void RandomMapGenerator::AddPlacementInfluence(int worldX, int worldY, int strength, unsigned int decay)
{
    if (!placementInfluence)
    {
        return;
    }
    const short width = static_cast<short>((terrain->bounds.right - terrain->bounds.left + 1) / kInfluenceCellSize);
    const short height = static_cast<short>((terrain->bounds.bottom - terrain->bounds.top + 1) / kInfluenceCellSize);
    const unsigned int centerX = worldX / kInfluenceCellSize;
    const unsigned int centerY = worldY / kInfluenceCellSize;
    unsigned int currentStrength = strength;
    for (unsigned int radius = 0; ; ++radius, currentStrength -= decay)
    {
        if (static_cast<short>(radius) > strength)
        {
            return;
        }
        bool unchanged = true;
        for (unsigned int step = 0; static_cast<short>(radius) >= 0 &&
             static_cast<short>(step) <= static_cast<short>(radius); ++step)
        {
            for (int corner = 0; corner < 4; ++corner)
            {
                const short x = static_cast<short>((corner & 1) ? centerX + step : centerX - step);
                const short y = static_cast<short>(corner < 2 ? centerY - radius + step : centerY + radius - step);
                if (x < 0 || y < 0 || x >= width || y >= height)
                {
                    continue;
                }
                unsigned int& packed = placementInfluence[y * width + x].packedInfluence;
                const short influence = static_cast<short>(currentStrength);
                if (InfluenceStrength(packed) < influence)
                {
                    packed = (packed & ~(kInfluenceStrengthMask << 4)) |
                             ((static_cast<unsigned int>(influence) & kInfluenceStrengthMask) << 4);
                    packed = (packed & ~kInfluenceDecayMask) | (decay & kInfluenceDecayMask);
                    unchanged = false;
                }
            }
        }
        if (unchanged)
        {
            return;
        }
    }
}

unsigned short RandomMapGenerator::SelectPatchTerrain(unsigned int choiceIndex, unsigned short variantGroup,
                                                      unsigned int x, unsigned int y)
{
    const unsigned int category = GetTerrainCategory(*terrainCategoryGrid, x, y);
    const unsigned int choiceCount = terrainPatchChoiceCounts[category];
    if (choiceCount == 0)
    {
        return kDefaultPatchTerrain;
    }

    const unsigned int choice = static_cast<unsigned short>(choiceIndex) % choiceCount;
    const unsigned int groupIndex = variantGroup % terrainVariantGroupCounts[category];
    ++terrainPatchChoices[category][choice].selectionCount;

    TerrainPatchChoice& group = terrainVariantGroups[category][groupIndex];
    ++group.selectionCount;
    return terrainVariantValues[category][group.firstEntry + DrawRandomBelow(group.entryCount)];
}

void RandomMapGenerator::GenerateTerrainPatches(NoiseGenerator* samples, float threshold, float probability,
    short maxInfluence, short copyRadius, short searchRadius)
{
    const int side = static_cast<short>(samples->sideLength);
    const int influenceStride = (terrain->bounds.right - terrain->bounds.left + 1) / kInfluenceCellSize;
    PatchCellGrid patches(side);

    for (int y = 0; y < side; ++y)
    {
        for (int x = 0; x < side; ++x)
        {
            int influence = 0;
            if (placementInfluence)
            {
                const int influenceColumn = x * kGeneratedPatchCellSize / kInfluenceCellSize;
                const int influenceRow = y * kGeneratedPatchCellSize / kInfluenceCellSize;
                influence = UnpackInfluenceStrength(placementInfluence[influenceRow * influenceStride + influenceColumn]);
                if (influence > maxInfluence)
                {
                    continue;
                }
            }

            if (samples->samples[y * samples->sideLength + x] < threshold)
            {
                continue;
            }

            // The chance falls from the full probability to half of it as the influence reaches its limit.
            const float chance = probability * kHalfUnit
                + (maxInfluence - influence) * probability / (maxInfluence * 2);
            if (static_cast<double>(DrawTerrainRandom(kProbabilityRollLimit)) * kTerrainProbabilityRollScale <= chance)
            {
                patches.At(x, y) = kPendingPatchCell;
            }
        }
    }

    const int stepX = (terrain->bounds.right - terrain->bounds.left + 1) / side;
    const int stepY = (terrain->bounds.bottom - terrain->bounds.top + 1) / side;

    for (int y = 0; y < side; ++y)
    {
        for (int x = 0; x < side; ++x)
        {
            unsigned char& cell = patches.At(x, y);
            if (cell != kPendingPatchCell)
            {
                continue;
            }

            int distance;
            const unsigned char neighbor = FindNearestAssignedCell(patches, x, y, searchRadius, distance);
            if (neighbor != kEmptyPatchCell && distance <= copyRadius)
            {
                cell = neighbor;
                continue;
            }

            const unsigned int category = TerrainCategoryAt(*terrainCategoryGrid, x * stepX, y * stepY);
            const unsigned char choiceIndex = static_cast<unsigned char>(neighbor != kEmptyPatchCell
                ? (neighbor >> 4) - 1
                : ChooseWeightedEntry(terrainPatchChoices[category], 0, terrainPatchChoiceCounts[category]));
            const TerrainPatchChoice& choice = terrainPatchChoices[category][choiceIndex];
            const unsigned short variantGroup =
                ChooseWeightedEntry(terrainVariantGroups[category], choice.firstEntry, choice.entryCount);
            const int choiceBits = neighbor != kEmptyPatchCell ? neighbor & kPatchChoiceMask : (choiceIndex + 1) << 4;
            cell = static_cast<unsigned char>(choiceBits | variantGroup);
        }
    }

    for (int y = 0; y < side; ++y)
    {
        for (int x = 0; x < side; ++x)
        {
            const unsigned char cell = patches.At(x, y);
            if (cell == kEmptyPatchCell)
            {
                continue;
            }

            const unsigned char patchTerrain = static_cast<unsigned char>(
                SelectPatchTerrain((cell >> 4) - 1, cell & kPatchVariantMask, x * stepX, y * stepY));
            const unsigned int variation = DrawTerrainRandom(kDecorVariationCount);
            SetDecorCell(g_world->decorGrid, x, y, variation << 8 | patchTerrain);
        }
    }
}

// Compiler gap: not proven equal to the original (different: 46 of 49 trials agree. First difference: memory at 0xbc: original leaves 0x000000f5, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
const char* RandomMapGenerator::LoadHeightMask(stl::string filename, NoiseGenerator* mask)
{
    TemplateGenerationOptions options;
    options.templateFilename = filename;
    options.resultFilename = "result.bmp";
    options.placementGroups.resize(kPlayerSlotCount, 0);
    for (int player = 0; player < kPlayerSlotCount; ++player)
    {
        options.placementGroups[player] = static_cast<signed char>(settings->teams[player]);
    }

    XmlParseContext parser(&mapTemplate, g_memoryPointerPool, 0);
    const char* error =
        static_cast<const char*>(parser.ParseFile(options.templateFilename.c_str(), kXmlTextBufferSize));
    if (error)
    {
        return error;
    }

    options.mapSize = mapExtent;
    error = mapTemplate.GenerateFromTemplates(&options, mask);
    if (error)
    {
        return error;
    }

    for (int row = 0; row < mask->sideLength; ++row)
    {
        for (int column = 0; column < mask->sideLength; ++column)
        {
            mask->samples[mask->sideLength * row + column] *= kLoadedGridSampleAttenuation;
        }
    }
    return nullptr;
}

void RandomMapGenerator::ApplyDistantSegmentGradients()
{
    SnapshotTerrainGrid(terrain);
    const unsigned int segmentCount = mapTemplate.mountainSegments.size();
    for (unsigned int index = 0; index < segmentCount; ++index)
    {
        const MountainSegment& segment = mapTemplate.mountainSegments[index];
        bool nearStartingBuilding = false;
        for (int player = 0; player < kPlayerCount; ++player)
        {
            const PlayerStartingBuildings& buildings = playerStartingBuildings[player];
            if (buildings.player < 0)
            {
                continue;
            }
            if (IsNearStartingBuilding(segment.start, buildings.strongholdPosition) ||
                IsNearStartingBuilding(segment.end, buildings.strongholdPosition) ||
                IsNearStartingBuilding(segment.start, buildings.villagePosition) ||
                IsNearStartingBuilding(segment.end, buildings.villagePosition))
            {
                nearStartingBuilding = true;
                break;
            }
        }
        if (!nearStartingBuilding)
        {
            ApplyScatteredTerrainGradient(segment.start.x, segment.start.y, kSegmentGradientStrength,
                                          segment.end.x, segment.end.y, kSegmentGradientStrength);
        }
    }
    FinishTerrainGridUpdate(terrain);
}

void RandomMapGenerator::InitializeEmptyTerrain()
{
    for (int y = 0; y < terrain->bounds.bottom - terrain->bounds.top + 1; y += 64)
    {
        for (int x = 0; x < terrain->bounds.right - terrain->bounds.left + 1; x += 64)
        {
            PackedGrid64x8& grid = terrain->terrainView->terrainGrid;
            unsigned int& word = grid.data[(y >> 6) * grid.rowStrideWords + (x >> 8)];
            const unsigned int shift = ((x >> 6) & 3) * 8;
            word = (word & ~(0xffu << shift)) | (kEmptyTerrainCategory << shift);
        }
    }
    for (int y = 0; y < terrain->bounds.bottom - terrain->bounds.top + 1; y += 32)
    {
        for (int x = 0; x < terrain->bounds.right - terrain->bounds.left + 1; x += 32)
        {
            PackedGrid32x8& grid = terrain->terrainView->heightGrid;
            unsigned int& word = grid.data[(y >> 5) * grid.rowStrideWords + (x >> 7)];
            const unsigned int shift = ((x >> 5) & 3) * 8;
            word = (word & ~(0xffu << shift)) | (kEmptyTerrainHeight << shift);
        }
    }
    UpdateTerrainShadingInRect(&terrain->terrainView->heightGrid, &terrain->terrainView->lightingGrid,
                               terrain->bounds.left, terrain->bounds.top, terrain->bounds.right, terrain->bounds.bottom);
}

int RandomMapGenerator::Generate()
{
    const stl::string mapPath = TranslationTable::CanonicalizeTranslationKey(settings->randomMapXml);
    if (strstr(mapPath.c_str(), "empty.rm.xml"))
    {
        InitializeEmptyTerrain();
        return 0;
    }

    waterLevel = kInitialWaterLevel;
    const int gridSide = mapExtent >> kHeightCellShift;
    ScopedNoiseGrid landMask(gridSide);
    if (const char* error = LoadHeightMask(settings->randomMapXml, landMask.Get()))
    {
        return ToStatus(error);
    }
    SmoothGrid(*landMask, 3);
    SmoothGrid(*landMask, 3);

    delete heightMap;
    heightMap = new NoiseGenerator(gridSide);
    FillWithNoise(*heightMap, 6, 3);
    {
        FloatGridQuantizer quantizer;
        quantizer.step = kHeightQuantizationStep;
        VisitSamples(*heightMap, quantizer, &FloatGridQuantizer::QuantizeSample);
    }
    MultiplyByMask(*heightMap, *landMask);
    heightMap->Normalize();

    if (const int status = PlanPlayerStartingBuildings())
    {
        return status;
    }
    GenerateWarpedTerrainCategories();
    for (const PlayerStartingBuildings& buildings : playerStartingBuildings)
    {
        if (buildings.player < 0)
        {
            continue;
        }

        const Point32& stronghold = buildings.strongholdPosition;
        const Point32& village = buildings.villagePosition;
        const int owner = buildings.player + 1;
        RaiseFloatGridAlongLine(heightMap, stronghold.x, stronghold.y, village.x, village.y, waterLevel,
                                kStartingAreaPathRadius);

        CVXMapObj* placedObject;
        if (const char* error = GetSettlementLibrary().PlaceSettlementOrObject(heightMap, waterLevel,
                buildings.villageTemplateIndex, village.x, village.y, owner, &placedObject, nullptr, nullptr))
        {
            return ToStatus(error);
        }
        if (const char* error = GetSettlementLibrary().PlaceSettlementOrObject(heightMap, waterLevel,
                buildings.strongholdTemplateIndex, stronghold.x, stronghold.y, owner, &placedObject, nullptr, nullptr))
        {
            return ToStatus(error);
        }
    }
    BuildPlacementInfluenceMap(heightMap);

    XmlParseContext objectParser(this, g_memoryPointerPool, false);
    if (const void* error = objectParser.ParseFile("data/randommap/placeobjects.xml", kXmlBufferCapacity))
    {
        return ToStatus(error);
    }

    SmoothGrid(*heightMap, 2);
    TerrainView& view = *terrain->terrainView;
    StoreTerrainHeights(*heightMap, view.heightGrid);
    const Rect32& bounds = terrain->bounds;
    UpdateTerrainShadingInRect(&view.heightGrid, &view.lightingGrid, bounds.left, bounds.top, bounds.right,
                               bounds.bottom);
    ApplyDistantSegmentGradients();

    ScopedNoiseGrid variantNoise(gridSide);
    FillWithNoise(*variantNoise, 4, 4);
    BlendWithHeights(*variantNoise, *heightMap);
    variantNoise->Normalize();
    SmoothGrid(*heightMap, 3);

    if (const char* error = TerrainMixParser(this).Load())
    {
        return ToStatus(error);
    }
    AssignTerrainVariantsByHeight(heightMap, kLowestGroundVariant, 1, 0.0f, kLowestGroundUpperHeight, true);
    AssignTerrainVariantsFromNoise(variantNoise.Get(), 0, 1.0f);
    ReplaceTerrainBoundaryVariants(kLowGroundOuterRimVariant, kLowestGroundVariant, 1);
    ReplaceTerrainBoundaryVariants(kLowGroundInnerRimVariant, kLowestGroundVariant, 2);
    for (const TerrainTransition& transition : kTerrainTransitions)
    {
        ReplaceTerrainCategoriesNearNeighbors(transition.target, transition.replacement, transition.neighbors[0],
                                              transition.neighbors[1], transition.neighbors[2]);
    }
    if (!settings->noShipyards)
    {
        PrepareShipyardPlacement();
    }
    return 0;
}

void RandomMapGenerator::AssignTerrainVariantsByHeight(
    NoiseGenerator* heights, int firstVariant, int variantCount, float lower, float upper,
    char requireMatchingNeighbors)
{
    TerrainView* view = terrain->terrainView;
    const float scale = (kUnitFloat / (upper - lower)) * variantCount;
    for (int row = 0; row < heights->sideLength; ++row)
    {
        const unsigned int y = static_cast<unsigned int>(row) * kHeightCellSize;
        for (int column = 0; column < heights->sideLength; ++column)
        {
            const unsigned int x = static_cast<unsigned int>(column) * kHeightCellSize;
            if (ReadByteCell(view->terrainGrid, x >> 6, y >> 6) != kUnassignedTerrainVariant)
            {
                continue;
            }

            const float height = heights->samples[row * heights->sideLength + column];
            if (!(height >= lower) || height > upper)
            {
                continue;
            }

            if (requireMatchingNeighbors)
            {
                const unsigned int region = ReadByteCell(view->heightGrid, x >> 5, y >> 5);
                if (column > 0 && region != ReadByteCell(view->heightGrid, (x - 1) >> 5, y >> 5))
                {
                    continue;
                }
                if (column + 1 < heights->sideLength
                    && region != ReadByteCell(view->heightGrid, (x + 1) >> 5, y >> 5))
                {
                    continue;
                }
                if (row > 0 && region != ReadByteCell(view->heightGrid, x >> 5, (y - 1) >> 5))
                {
                    continue;
                }
                if (row + 1 < heights->sideLength
                    && region != ReadByteCell(view->heightGrid, x >> 5, (y + 1) >> 5))
                {
                    continue;
                }
            }

            int level = static_cast<int>((height - lower) * scale);
            if (level < 0)
            {
                level = 0;
            }
            else if (level > variantCount - 1)
            {
                level = variantCount - 1;
            }
            WriteByteCell(view->terrainGrid, x >> 6, y >> 6, firstVariant + level);
        }
    }
}

void RandomMapGenerator::GenerateWarpedTerrainCategories()
{
    PackedGrid128x2* original = new PackedGrid128x2(
        terrain->bounds.right - terrain->bounds.left + 1, terrain->bounds.bottom - terrain->bounds.top + 1);
    for (int y = 0; y < terrain->bounds.bottom - terrain->bounds.top + 1; y += kCategoryCellSize)
    {
        for (int x = 0; x < terrain->bounds.right - terrain->bounds.left + 1; x += kCategoryCellSize)
        {
            const unsigned int category = FindNearestPointGroup(x, y);
            WriteCategoryCell(*original, x, y, category);
        }
    }

    const int size = (terrain->bounds.right - terrain->bounds.left + 1) / kCategoryCellSize;
    NoiseGenerator horizontal(size);
    NoiseGenerator vertical(size);
    horizontal.SetGeometricOctaveAmplitudes(4, 2, 0.5f);
    horizontal.Generate(DrawPlacementRandom(4096));
    horizontal.Normalize();
    int index = 0;
    for (int y = 0; y < horizontal.sideLength; ++y)
    {
        for (int x = 0; x < horizontal.sideLength; ++x)
        {
            horizontal.samples[index++] -= kHalfUnit;
        }
    }

    const float scale = kUnitFloat / (static_cast<float>(size) * kHalfUnit);
    NoiseEdgeFade fade;
    fade.length = size;
    fade.edgeFraction = 0.5f;
    fade.distanceScale = scale;
    index = 0;
    for (int y = 0; y < horizontal.sideLength; ++y)
    {
        for (int x = 0; x < horizontal.sideLength; ++x)
        {
            fade.FadeHorizontalSample(x, y, &horizontal.samples[index++]);
        }
    }

    vertical.SetGeometricOctaveAmplitudes(4, 2, 0.5f);
    vertical.Generate(DrawPlacementRandom(4096));
    vertical.Normalize();
    index = 0;
    for (int y = 0; y < vertical.sideLength; ++y)
    {
        for (int x = 0; x < vertical.sideLength; ++x)
        {
            vertical.samples[index++] -= kHalfUnit;
        }
    }

    fade.length = size;
    fade.edgeFraction = 0.5f;
    fade.distanceScale = scale;
    index = 0;
    for (int y = 0; y < vertical.sideLength; ++y)
    {
        for (int x = 0; x < vertical.sideLength; ++x)
        {
            fade.FadeVerticalSample(x, y, &vertical.samples[index++]);
        }
    }

    terrainCategoryGrid = new PackedGrid128x2(
        terrain->bounds.right - terrain->bounds.left + 1, terrain->bounds.bottom - terrain->bounds.top + 1);
    for (int y = 0; y < terrain->bounds.bottom - terrain->bounds.top + 1; y += kCategoryCellSize)
    {
        const int row = y / kCategoryCellSize;
        for (int x = 0; x < terrain->bounds.right - terrain->bounds.left + 1; x += kCategoryCellSize)
        {
            const float extent = static_cast<float>(static_cast<unsigned int>(size));
            const float maximum = static_cast<float>(static_cast<unsigned int>(size - 1));
            const int column = x / kCategoryCellSize;
            float sourceX = extent * horizontal.samples[row * horizontal.sideLength + column] * kHalfUnit + column;
            long double sourceY = static_cast<long double>(extent)
                * vertical.samples[row * vertical.sideLength + column] * kHalfUnit + static_cast<float>(row);
            if (sourceX < kZeroFloat)
            {
                sourceX = 0.0f;
            }
            if (sourceY < kZeroFloat)
            {
                sourceY = kZeroFloat;
            }
            if (sourceX > maximum)
            {
                sourceX = extent - kUnitFloat;
            }
            if (sourceY > maximum)
            {
                sourceY = static_cast<long double>(extent) - kUnitFloat;
            }
            const unsigned int sampleX = static_cast<unsigned int>(
                static_cast<__int64>(sourceX * static_cast<long double>(kIntensityMidpointAndCoordinateScale)));
            const unsigned int sampleY = static_cast<unsigned int>(
                static_cast<__int64>(sourceY * kIntensityMidpointAndCoordinateScale));
            const unsigned int category = ReadCategoryCell(*original, sampleX, sampleY);
            PackedGridCellReference target = CategoryCellLocation(*terrainCategoryGrid, x, y);
            target.Assign2BitValue(category);
        }
    }
    delete original;
}

void RandomMapGenerator::AssignTerrainVariantsFromNoise(NoiseGenerator* samples, int unused, float unusedScale)
{
    PackedGrid64x8& grid = terrain->terrainView->terrainGrid;
    for (int y = 0; y < terrain->bounds.bottom - terrain->bounds.top + 1; y += kTerrainCellStep)
    {
        const int sampleY = y * samples->sideLength / (terrain->bounds.bottom - terrain->bounds.top + 1);
        for (int x = 0; x < terrain->bounds.right - terrain->bounds.left + 1; x += kTerrainCellStep)
        {
            if (TerrainVariantAt(grid, x, y) != kUnassignedTerrainVariant)
            {
                continue;
            }

            const unsigned int categoryWord =
                terrainCategoryGrid->data[(static_cast<unsigned int>(y) / kInfluenceCellSize)
                    * terrainCategoryGrid->layout.wordStride + static_cast<unsigned int>(x) / kTerrainCategoryWordWidth];
            const unsigned int category =
                (categoryWord >> ((static_cast<unsigned int>(x) / kInfluenceCellSize % kTerrainCategoriesPerWord)
                    * kTerrainCategoryBits))
                & kTerrainCategoryMask;
            const int sampleIndex =
                x * samples->sideLength / (terrain->bounds.right - terrain->bounds.left + 1)
                + samples->sideLength * sampleY;
            const int sampleValue = static_cast<int>(
                samples->samples[sampleIndex] * kNoiseSelectionAndRateMultiplier);
            const int value = stl::max(0, stl::min(sampleValue, kMaximumSelectionValue));

            const TerrainMix& mix = terrainMixes[category];
            unsigned int index = 0;
            for (; index < mix.selectionThresholds.size(); ++index)
            {
                if (mix.selectionThresholds[index] <= value && value < mix.selectionThresholds[index + 1])
                {
                    break;
                }
            }
            const int replacement = mix.terrainIds[index < mix.selectionThresholds.size() ? index : 0];
            SetTerrainVariant(grid, x, y, static_cast<unsigned int>(replacement));
        }
    }
}

void RandomMapGenerator::ReplaceTerrainCategoriesNearNeighbors(
    unsigned int target, unsigned int replacement, unsigned int firstNeighborVariant,
    unsigned int secondNeighborVariant, unsigned int thirdNeighborVariant)
{
    PackedGrid64x8& grid = terrain->terrainView->terrainGrid;
    for (unsigned int y = kTerrainCellStep;
        static_cast<int>(y) < terrain->bounds.bottom - terrain->bounds.top - (kTerrainCellStep - 1);
        y += kTerrainCellStep)
    {
        for (unsigned int x = kTerrainCellStep;
            static_cast<int>(x) < terrain->bounds.right - terrain->bounds.left - (kTerrainCellStep - 1);
            x += kTerrainCellStep)
        {
            if (TerrainVariantAt(grid, x, y) != target)
            {
                continue;
            }
            for (int dy = -kTerrainCellStep; dy <= kTerrainCellStep; dy += kTerrainCellStep)
            {
                for (int dx = -kTerrainCellStep; dx <= kTerrainCellStep; dx += kTerrainCellStep)
                {
                    const unsigned int variant = TerrainVariantAt(grid, x + dx, y + dy);
                    if (variant == firstNeighborVariant || variant == secondNeighborVariant || variant == thirdNeighborVariant)
                    {
                        SetTerrainVariant(grid, x, y, replacement);
                    }
                }
            }
        }
    }
}

int RandomMapGenerator::FindNearestPointGroup(int x, int y)
{
    const stl::vector<Point32>* const groups[kPointGroupCount] =
    {
        &firstPointGroup, &secondPointGroup, &thirdPointGroup, &fourthPointGroup
    };
    unsigned int nearest[kPointGroupCount] =
    {
        kNoPointDistance, kNoPointDistance, kNoPointDistance, kNoPointDistance
    };
    for (unsigned int group = 0; group < kPointGroupCount; ++group)
    {
        const stl::vector<Point32>& points = *groups[group];
        for (unsigned int index = 0; index < points.size(); ++index)
        {
            const unsigned int dx = static_cast<unsigned int>(points[index].x) - static_cast<unsigned int>(x);
            const unsigned int dy = static_cast<unsigned int>(points[index].y) - static_cast<unsigned int>(y);
            const unsigned int distance = IntegerSquareRoot(dx * dx + dy * dy);
            if (distance < nearest[group])
            {
                nearest[group] = distance;
            }
        }
    }

    unsigned int bestGroup = 0;
    for (unsigned int group = 1; group < kPointGroupCount; ++group)
    {
        if (nearest[group] < nearest[bestGroup])
        {
            bestGroup = group;
        }
    }
    return bestGroup;
}

int RandomMapGenerator::FindDownhillPlacementPoint(int* worldX, int* worldY, short heightLimit)
{
    const int width = static_cast<short>(
        (terrain->bounds.right - terrain->bounds.left + 1) / kInfluenceCellSize);
    int x = *worldX / kInfluenceCellSize;
    int y = *worldY / kInfluenceCellSize;
    int height = InfluenceHeight(placementInfluence[width * y + x]);
    if (height <= heightLimit)
    {
        return true;
    }

    const int rows = static_cast<short>(
        (terrain->bounds.bottom - terrain->bounds.top + 1) / kInfluenceCellSize);
    for (;;)
    {
        int bestHeight = height;
        int bestX = x;
        int bestY = y;
        const Point32 neighbors[] = {{x - 1, y}, {x, y - 1}, {x + 1, y}, {x, y + 1}};
        const bool available[] = {x > 0, y > 0, x + 1 < width, y + 1 < rows};
        for (int direction = 0; direction < kCardinalNeighborCount; ++direction)
        {
            if (!available[direction])
            {
                continue;
            }
            const Point32& neighbor = neighbors[direction];
            const int candidateHeight = InfluenceHeight(placementInfluence[width * neighbor.y + neighbor.x]);
            if (candidateHeight < bestHeight)
            {
                bestHeight = candidateHeight;
                bestX = neighbor.x;
                bestY = neighbor.y;
            }
        }
        if (bestHeight >= height)
        {
            return false;
        }
        x = bestX;
        y = bestY;
        height = bestHeight;
        if (height <= heightLimit)
        {
            *worldX = static_cast<int>(static_cast<unsigned int>(x) * kInfluenceCellSize);
            *worldY = static_cast<int>(static_cast<unsigned int>(y) * kInfluenceCellSize);
            return true;
        }
    }
}

const char* TerrainMixParser::Load()
{
    XmlParseContext context(this, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(
        context.ParseFile("data/RandomMap/terrainmix.xml", kTerrainMixXmlBufferCapacity));
    if (error)
    {
        return error;
    }

    for (unsigned int mixIndex = 0; mixIndex < kTerrainMixCount; ++mixIndex)
    {
        TerrainMix& mix = generator->terrainMixes[mixIndex];
        unsigned int totalWeight = 0;
        for (unsigned int index = 0; index < mix.terrainIds.size(); ++index)
        {
            totalWeight += static_cast<unsigned int>(mix.selectionThresholds[index]);
        }

        stl::vector<int> cumulativeThresholds;
        cumulativeThresholds.push_back(0);
        for (unsigned int index = 0; index < mix.terrainIds.size(); ++index)
        {
            int scaledWeight = static_cast<int>(
                static_cast<unsigned int>(mix.selectionThresholds[index]) * kTerrainMixWeightScale);
            int threshold = static_cast<int>(
                static_cast<unsigned int>(scaledWeight / static_cast<int>(totalWeight)) +
                static_cast<unsigned int>(cumulativeThresholds.back()));
            cumulativeThresholds.push_back(threshold);
        }

        cumulativeThresholds.back() = kTerrainMixUpperThreshold;
        mix.selectionThresholds.swap(cumulativeThresholds);
    }

    return nullptr;
}

const char* TerrainMixParser::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (_stricmp(element.name, "terrain-mix") == 0)
    {
        stl::string race;
        for (unsigned int index = 0; index < element.attributeCount; ++index)
        {
            const XmlAttribute& attribute = element.attributes[index];
            if (_stricmp(attribute.name, "race") == 0)
            {
                race = UnescapeXmlText(attribute.value).c_str();
            }
        }

        const char* const raceNames[kTerrainMixRaceCount] = { "Gaul", "Rome", "Carthage", "Iberia" };
        for (int raceIndex = 0; raceIndex < kTerrainMixRaceCount; ++raceIndex)
        {
            if (race == raceNames[raceIndex])
            {
                currentRace = raceIndex;
                return nullptr;
            }
        }
        return g_variantSelectionError;
    }

    if (_stricmp(element.name, "terrain") != 0)
    {
        return nullptr;
    }

    int terrainId = -1;
    int weight = -1;
    for (unsigned int index = 0; index < element.attributeCount;)
    {
        bool recognized = false;
        if (_stricmp(element.attributes[index].name, "id") == 0)
        {
            terrainId = ParseInteger(UnescapeXmlText(element.attributes[index].value).c_str());
            recognized = true;
            ++index;
        }
        if (index < element.attributeCount && _stricmp(element.attributes[index].name, "height") == 0)
        {
            weight = ParseInteger(UnescapeXmlText(element.attributes[index].value).c_str());
            recognized = true;
            ++index;
        }
        if (!recognized)
        {
            ++index;
        }
    }

    if (currentRace == kNoTerrainMixRace || terrainId < 0 || weight <= 0)
    {
        return g_variantSelectionError;
    }

    TerrainMix& mix = generator->terrainMixes[currentRace];
    mix.terrainIds.push_back(terrainId);
    mix.selectionThresholds.push_back(weight);
    return nullptr;
}

int RandomMapGenerator::PlaceObjectGroup(RandomMapObjectDefinition* definition, int x, int y)
{
    const unsigned int region = GetPlacementMaskAt(x, y);
    if (definition->requiredRegion != region)
    {
        return 0;
    }

    const int countRange = definition->maximumGroupSize - definition->minimumGroupSize;
    const int countRoll = DrawPlacementRandomWithValueLog(countRange);
    const int targetCount = definition->minimumGroupSize + countRoll;
    stl::vector<Point32> points;
    const Point32 seed = {x, y};
    int race = FindNearestPointGroup(x, y);
    CreateRandomMapObject(definition, x, y, race);
    points.push_back(seed);
    if (targetCount == 1)
    {
        return 1;
    }

    const int attemptLimit = targetCount * kPlacementAttemptsPerObject;
    for (int attempt = 0; attempt < attemptLimit; ++attempt)
    {
        const int angleRoll = DrawPlacementRandomWithValueLog(kPlacementAngleCount);
        const double angle = angleRoll * kHundredthScale;
        Point32 candidate;
        candidate.x = static_cast<int>(
            cos(angle) * static_cast<int>(definition->groupObjectSpacing) * kPlacementSpacingMultiplier);
        candidate.y = static_cast<int>(
            sin(angle) * static_cast<int>(definition->groupObjectSpacing) * kPlacementSpacingMultiplier);
        const int index = DrawPlacementRandomWithValueLog(static_cast<int>(points.size()));
        candidate.x += points[index].x;
        candidate.y += points[index].y;

        const Rect32& bounds = terrain->bounds;
        if (candidate.x < bounds.left || candidate.x > bounds.right
            || candidate.y < bounds.top || candidate.y > bounds.bottom)
        {
            continue;
        }
        if (GetPlacementMaskAt(candidate.x, candidate.y) != region)
        {
            continue;
        }

        bool separated = true;
        for (const Point32& point : points)
        {
            const unsigned int dx = static_cast<unsigned int>(point.x) - static_cast<unsigned int>(candidate.x);
            const unsigned int dy = static_cast<unsigned int>(point.y) - static_cast<unsigned int>(candidate.y);
            if (IntegerSquareRoot(dx * dx + dy * dy) < definition->groupObjectSpacing)
            {
                separated = false;
                break;
            }
        }
        if (!separated)
        {
            continue;
        }

        race = FindNearestPointGroup(candidate.x, candidate.y);
        CreateRandomMapObject(definition, candidate.x, candidate.y, race);
        points.push_back(candidate);
        if (points.size() == targetCount)
        {
            break;
        }
    }

    definition->placementPositions.push_back(seed);
    return 1;
}

int RandomMapGenerator::PlaceObjectAt(NoiseGenerator* heightGrid, RandomMapObjectDefinition* definition, int x, int y,
    CVXMapObj** placedObject)
{
    // Indexed by the race that FindNearestPointGroup returns.
    stl::string racePrefixes[] = { "Gaul ", "Rome ", "Carthage ", "Iberia " };

    const char* objectClass = nullptr;
    unsigned int templateIndex;
    if (definition->settlementType == kEmptyTextLiteral)
    {
        objectClass = definition->objectClassName.c_str();
        if (!definition->raceClasses.empty())
        {
            const int race = FindNearestPointGroup(x, y);
            for (const RandomMapRaceClass& raceClass : definition->raceClasses)
            {
                if (raceClass.race == race)
                    objectClass = raceClass.className.c_str();
            }
        }
        templateIndex = kNoSettlementTemplate;
    }
    else
    {
        const int race = FindNearestPointGroup(x, y);
        const stl::string templatePrefix = racePrefixes[race] + definition->settlementType;
        templateIndex = ChooseSettlementTemplateFromPrefix(templatePrefix);
    }

    if (definition->maximumGroupSize > 1)
    {
        if (definition->objectClassName != kEmptyTextLiteral)
            PlaceObjectGroup(definition, x, y);
        return 0;
    }

    RandomMapSettlementLibrary& library = GetSettlementLibrary();
    const int player = kFirstIndependentPlayer + (definition->usesSecondIndependentPlayer != 0);
    int settlementIndex;
    if (library.PlaceSettlementOrObject(heightGrid, waterLevel, templateIndex, x, y, player, placedObject,
        objectClass, &settlementIndex))
    {
        return 0;
    }

    if (objectClass)
    {
        AddPlacementInfluence(x, y, definition->placementInfluenceStrength, definition->placementInfluenceDecay);
    }
    else
    {
        const RandomMapSettlementTemplate& settlement = library.templates[templateIndex];
        for (int index = settlement.firstObjectPlacement;
            index < settlement.firstObjectPlacement + settlement.objectPlacementCount; ++index)
        {
            const Point32& offset = library.objectPlacements[index].position;
            AddPlacementInfluence(x + offset.x, y + offset.y, definition->placementInfluenceStrength,
                definition->placementInfluenceDecay);
        }
    }

    InitializeIndependentSettlementPopulation(g_world->settlements[settlementIndex]);
    definition->placementPositions.push_back(Point32(x, y));
    return 1;
}

int RandomMapGenerator::PlaceGameObjects(NoiseGenerator* heightGrid)
{
    CountPlayers();

    stl::fill(playerPlacementScores, playerPlacementScores + kPlayerSlotCount, -1.0f);
    for (int slot = 0; slot < kPlayerSlotCount; ++slot)
    {
        const int player = playerStartingBuildings[slot].player;
        if (player != kNoPlayer)
        {
            playerPlacementScores[player] = 0.0f;
        }
    }

    for (int index = 0; index < objectDefinitionCount; ++index)
    {
        RandomMapObjectDefinition& definition = objectDefinitions[index];
        definition.placementAttemptCount = 0;
        definition.placedCount = 0;
        if (definition.settlementType == "Town")
        {
            AddStartingPositions(*this, definition, &PlayerStartingBuildings::strongholdPosition);
        }
        else if (definition.settlementType == "Village")
        {
            AddStartingPositions(*this, definition, &PlayerStartingBuildings::villagePosition);
        }
    }

    const int minimumTotal = SumQuotas(*this, &RandomMapObjectDefinition::minimumCount);
    AttemptPlacements(*this, heightGrid, &RandomMapObjectDefinition::minimumCount, 0, minimumTotal, 3);

    const int completedAttempts = stl::max(minimumTotal, 0);
    const int maximumTotal = SumQuotas(*this, &RandomMapObjectDefinition::maximumCount);
    AttemptPlacements(*this, heightGrid, &RandomMapObjectDefinition::maximumCount, completedAttempts, maximumTotal, 1);

    LogPlacedObjects(*this);
    return 0;
}

void RandomMapGenerator::AddPlayerPlacementInfluence(float* scores, int x, int y, float weight)
{
    float contributions[kPlayerSlotCount];
    stl::fill(contributions, contributions + kPlayerSlotCount, kMissingPlacementContribution);

    const PlayerStartingBuildings* buildings = playerStartingBuildings;
    for (int remaining = kPlayerSlotCount; remaining != 0; --remaining, ++buildings)
    {
        if (buildings->player != kNoPlayer)
        {
            const int mapWidth = terrain->bounds.right - terrain->bounds.left + 1;
            contributions[buildings->player] = InverseDistanceInfluence(
                mapWidth, x - buildings->strongholdPosition.x, y - buildings->strongholdPosition.y);
        }
    }

    for (int player = 0; player < kPlayerSlotCount; ++player)
    {
        if (scores[player] >= kZeroFloat)
        {
            scores[player] = weight * contributions[player] + scores[player];
        }
    }
}

int RandomMapGenerator::SelectMostBalancedPlacementPoint(
    stl::vector<Point32>* candidates, float* scores, float weight)
{
    PlayerPlacementScoreSet initialScores;
    for (int player = 0; player < kRandomMapPlayerCount; ++player)
    {
        initialScores.values[player] = scores[player];
    }
    stl::vector<PlayerPlacementScoreSet> candidateScores(candidates->size(), initialScores);
    stl::vector<float> variations;

    for (unsigned int index = 0; index < candidateScores.size(); ++index)
    {
        const Point32& point = (*candidates)[index];
        AddPlayerPlacementInfluence(candidateScores[index].values, point.x, point.y, weight);
    }
    for (unsigned int index = 0; index < candidateScores.size(); ++index)
    {
        variations.push_back(CalculatePlayerScoreCoefficientOfVariation(candidateScores[index].values));
    }

    unsigned int bestIndex = 0;
    for (unsigned int index = 1; index < variations.size(); ++index)
    {
        if (!(variations[index] >= variations[bestIndex]))
        {
            bestIndex = index;
        }
    }
    for (int player = 0; player < kRandomMapPlayerCount; ++player)
    {
        scores[player] = candidateScores[bestIndex].values[player];
    }
    return static_cast<int>(bestIndex);
}

int RandomMapGenerator::PlaceObjectDefinition(NoiseGenerator* heightGrid, RandomMapObjectDefinition* definition,
    bool preferBalancedPlacement)
{
    CVXMapObj* firstObject = nullptr;
    CVXMapObj* secondObject = nullptr;
    // The point search takes the height grid as a plain integer and ignores it.
    const int unusedSearchArgument = reinterpret_cast<int>(heightGrid);
    CVXSCRegistry* registry = g_objectClassRegistry;
    const auto classEntry = registry->classes.find(stl::string(definition->objectClassName.c_str()));
    if (classEntry != registry->classes.end() && classEntry->second &&
        classEntry->second->IsDerivedFromName("Teleport"))
    {
        constexpr int kPercentageScale = 100;
        int minimumDistance = preferBalancedPlacement;
        g_gameplayConfiguration->ReadInteger("RandomMap", "TeleportMinDist", &minimumDistance);
        minimumDistance = (terrain->bounds.right - terrain->bounds.left + 1) * minimumDistance / kPercentageScale;

        Point32 firstPosition;
        Point32 secondPosition;
        for (int attempt = 0; ; ++attempt)
        {
            if (!FindRandomPlacementPoint(unusedSearchArgument, definition, &firstPosition) ||
                !FindRandomPlacementPoint(unusedSearchArgument, definition, &secondPosition))
            {
                return 0;
            }
            const unsigned int deltaX = secondPosition.x - firstPosition.x;
            const unsigned int deltaY = secondPosition.y - firstPosition.y;
            if (static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY)) >= minimumDistance)
                break;
            if (attempt + 1 >= kPlacementAttemptLimit)
                return 0;
        }

        if (!PlaceObjectAt(heightGrid, definition, firstPosition.x, firstPosition.y, &firstObject))
        {
            delete firstObject;
            return 0;
        }
        if (!PlaceObjectAt(heightGrid, definition, secondPosition.x, secondPosition.y, &secondObject))
        {
            delete firstObject;
            delete secondObject;
            return 0;
        }
        if (firstObject && secondObject && firstObject->CastTo(g_teleportClassName))
            static_cast<CVXTeleport*>(firstObject)->LinkDestination(static_cast<CVXTeleport*>(secondObject));
        return 1;
    }

    if (preferBalancedPlacement && definition->placementInfluenceWeight > 0)
    {
        stl::vector<Point32> candidates;
        for (int attempt = 0; attempt < kPlacementAttemptLimit; ++attempt)
        {
            Point32 position;
            if (FindRandomPlacementPoint(unusedSearchArgument, definition, &position))
                candidates.push_back(position);
        }
        if (candidates.empty())
            return 0;

        const float weight = static_cast<float>(definition->placementInfluenceWeight);
        const Point32 position =
            candidates[SelectMostBalancedPlacementPoint(&candidates, playerPlacementScores, weight)];
        return PlaceObjectAt(heightGrid, definition, position.x, position.y, &firstObject);
    }

    Point32 position;
    if (!FindRandomPlacementPoint(unusedSearchArgument, definition, &position))
        return 0;
    if (!PlaceObjectAt(heightGrid, definition, position.x, position.y, &firstObject))
        return 0;

    AddPlayerPlacementInfluence(playerPlacementScores, position.x, position.y,
        static_cast<float>(definition->placementInfluenceWeight));
    return 1;
}

int RandomMapGenerator::FindRandomPlacementPoint(
    int unused, RandomMapObjectDefinition* request, Point32* output)
{
    int marginX = 0;
    int marginY = 0;
    if (request->settlementType == kEmptyTextLiteral)
    {
        if (request->objectClassName == kEmptyTextLiteral)
        {
            marginX = kDefaultPlacementMarginTiles;
            marginY = kDefaultPlacementMarginTiles;
        }
        else
        {
            CVXSCRegistry* registry = g_objectClassRegistry;
            const auto classEntry = registry->classes.find(stl::string(request->objectClassName.c_str()));
            ScriptClassDefinition* objectClass =
                classEntry == registry->classes.end() ? nullptr : classEntry->second;
            marginX = (objectClass->stepLength + kPlacementTileSize) / kPlacementTileSize + kPlacementMarginTiles;
            marginY = marginX + kObjectVerticalMarginTiles;
        }
    }
    else
    {
        for (unsigned int index = 0; index < settlementLibraryHead.templates.size(); ++index)
        {
            const RandomMapSettlementTemplate& buildingTemplate = settlementLibraryHead.templates[index];
            if (strstr(buildingTemplate.name.c_str(), request->settlementType.c_str()))
            {
                const int templateMarginX = buildingTemplate.width / kPlacementTileSize + kPlacementMarginTiles;
                const int templateMarginY = buildingTemplate.height / kPlacementTileSize + kPlacementMarginTiles;
                marginX = stl::max(marginX, templateMarginX);
                marginY = stl::max(marginY, templateMarginY);
            }
        }
    }

    const int rangeX = g_world->terrainView->heightGrid.width / kPlacementTileSize - 2 * marginX;
    const int rangeY = g_world->terrainView->heightGrid.height / kPlacementTileSize - 2 * marginY;
    for (int attempt = 0; attempt < kPlacementAttemptLimit; ++attempt)
    {
        const int randomX = g_game->randomGenerators[0].NextInt(0, rangeX - 1);
        if (g_logRandomValues)
        {
            FormatSharedString("Rnd(%d) = %d\n", rangeX, randomX);
        }
        const int randomY = g_game->randomGenerators[0].NextInt(0, rangeY - 1);
        if (g_logRandomValues)
        {
            FormatSharedString("Rnd(%d) = %d\n", rangeY, randomY);
        }

        Point32 position;
        position.x = static_cast<unsigned int>(randomX + marginX) * kPlacementTileSize;
        position.y = static_cast<unsigned int>(randomY + marginY) * kPlacementTileSize;
        const bool valid = request->requiredRegion
            ? GetPlacementMaskAt(position.x, position.y) != 0
            : FindDownhillPlacementPoint(&position.x, &position.y, request->heightLimit);
        if (!valid)
        {
            continue;
        }

        bool separated = true;
        if (request->minimumDistance)
        {
            for (unsigned int index = 0; index < request->placementPositions.size(); ++index)
            {
                const Point32& separationPoint = request->placementPositions[index];
                if (IntegerSquareRoot(PlacementDistanceSquared(separationPoint, position)) < request->minimumDistance)
                {
                    separated = false;
                    break;
                }
            }
        }
        if (separated)
        {
            *output = position;
            return 1;
        }
    }
    return 0;
}

void RandomMapGenerator::PrepareShipyardPlacement()
{
    RegisterShipyardClasses(this);

    regionGridSize = (terrain->bounds.right - terrain->bounds.left + 1) / regionCellSize;
    const unsigned int regionBytes = regionGridSize * regionGridSize * sizeof(unsigned short);
    regionIds = static_cast<unsigned short*>(operator new(regionBytes));
    for (int y = 0; y < regionGridSize; ++y)
    {
        for (int x = 0; x < regionGridSize; ++x)
        {
            const bool isWater = terrain->terrainView->terrainGrid.GetCell(x, y) == waterTerrainId;
            regionIds[y * regionGridSize + x] = isWater ? unpaintedWater : unpaintedLand;
        }
    }
    RenderRegionDebugBitmap("sa-start.bmp", regionIds, regionGridSize, stl::vector<Point32>());

    int minimumRegionArea;
    g_gameplayConfiguration->ReadInteger("RandomMap", "MinLakeIslandArea", &minimumRegionArea);
    PaintRegions(regionIds, regionGridSize, minimumRegionArea);
    RenderRegionDebugBitmap("sa-initial paint.bmp", regionIds, regionGridSize, stl::vector<Point32>());

    ShorelineMap shorelines;
    CollectShorelines(regionIds, regionGridSize, shorelines);
    MarkShorelines(regionIds, regionGridSize, shorelines);
    RenderRegionDebugBitmap("sa-boundaries.bmp", regionIds, regionGridSize, stl::vector<Point32>());
    for (auto& shoreline : shorelines)
    {
        ShufflePoints(shoreline.second);
    }

    int sameShorelineDistance;
    int otherShorelineDistance;
    g_gameplayConfiguration->ReadInteger("RandomMap", "SYMinDistSameBound", &sameShorelineDistance);
    g_gameplayConfiguration->ReadInteger("RandomMap", "SYMinDistDiffBound", &otherShorelineDistance);
    RandomMapSettlementLibrary& settlementLibrary = GetSettlementLibrary();
    settlementLibrary.BeginTerrainHeightEditWithStoredBounds();

    stl::vector<Point32> shipyardPositions;
    for (auto longest = FindLongestShoreline(shorelines); longest != shorelines.end();
        longest = FindLongestShoreline(shorelines))
    {
        stl::vector<Point32>& candidates = longest->second;
        ScriptClassDefinition* shipyardClass = nullptr;
        Point32 position;
        while (!shipyardClass && !candidates.empty())
        {
            position = candidates.back();
            candidates.pop_back();
            shipyardClass = FindShipyardClassForPosition(position.x, position.y);
        }
        // A shipyard that would use up the last candidate is not placed.
        if (candidates.empty())
        {
            continue;
        }

        FormatSharedString("placing shipyard %s at %d, %d\n", shipyardClass->className.c_str(), position.x,
            position.y);
        settlementLibrary.PlaceSettlementTemplate(-1, shipyardClass->settlementTemplateName.c_str(),
            position.x * regionCellSize, position.y * regionCellSize, independentPlayer, true, false);
        shipyardPositions.push_back(position);

        const int distanceVariation = g_game->randomGenerators[0].NextInt(0, sameShorelineDistance * 2 / 4);
        const int variedSameDistance = sameShorelineDistance * 3 / 4 + distanceVariation;
        for (auto shoreline = shorelines.begin(); shoreline != shorelines.end(); ++shoreline)
        {
            RemovePointsNear(shoreline->second, position,
                shoreline == longest ? variedSameDistance : otherShorelineDistance);
        }
    }

    ReportScriptError();
    RenderRegionDebugBitmap("sa-shipyards.bmp", regionIds, regionGridSize, shipyardPositions);
    operator delete(regionIds);
}

bool CompareLandWaterRegionPairs(const LandWaterRegionPair* left, const LandWaterRegionPair* right)
{
    if (left->landRegionId == right->landRegionId)
    {
        return left->waterRegionId < right->waterRegionId;
    }
    return left->landRegionId < right->landRegionId;
}

bool RandomMapGenerator::CanPlaceShipyard(ScriptClassDefinition* shipyardClass, int x, int y)
{
    FormatSharedString("[[%s]] @ %d, %d\n", shipyardClass->className.c_str(), x, y);
    EntityResource* resource = shipyardClass->GetEntityResource();
    for (const EntityPoint& sample : resource->points)
    {
        if (sample.kind == WaterFootprintPoint)
        {
            const int column = (sample.position.x + x) / ShipyardTileSize;
            const int row = (sample.position.y + y) / ShipyardTileSize;
            const unsigned short region = regionIds[row * regionGridSize + column];
            if (region < FirstWaterRegion || region >= FirstLandRegion)
            {
                return false;
            }
        }
        if (sample.kind == LandFootprintPoint)
        {
            const int column = (sample.position.x + x) / ShipyardTileSize;
            const int row = (sample.position.y + y) / ShipyardTileSize;
            if (!IsNonBoundaryLandRegion(regionIds[row * regionGridSize + column]))
            {
                return false;
            }
        }
    }
    return true;
}

ScriptClassDefinition* RandomMapGenerator::FindShipyardClassForPosition(int tileX, int tileY)
{
    const int worldX = static_cast<int>(static_cast<unsigned int>(tileX) * kWorldUnitsPerTile);
    const int worldY = static_cast<int>(static_cast<unsigned int>(tileY) * kWorldUnitsPerTile);
    const Rect32& bounds = terrain->bounds;
    if (worldX < static_cast<int>(static_cast<unsigned int>(bounds.left) + kShipyardBoundaryMargin) ||
        worldX > static_cast<int>(static_cast<unsigned int>(bounds.right) - kShipyardBoundaryMargin) ||
        worldY < static_cast<int>(static_cast<unsigned int>(bounds.top) + kShipyardBoundaryMargin) ||
        worldY > static_cast<int>(static_cast<unsigned int>(bounds.bottom) - kShipyardBoundaryMargin))
    {
        return nullptr;
    }

    const int direction = FindNearestPointGroup(worldX, worldY);
    stl::list<ScriptClassDefinition*> candidates;
    if (direction >= 0 && direction <= 3)
    {
        const bool gaulsFirst = direction == 0 || direction == 3;
        const auto& first = gaulsFirst ? gaulShipyardClasses : romanShipyardClasses;
        const auto& second = gaulsFirst ? romanShipyardClasses : gaulShipyardClasses;
        candidates.insert(candidates.end(), first.begin(), first.end());
        candidates.insert(candidates.end(), second.begin(), second.end());
    }

    for (ScriptClassDefinition* candidate : candidates)
    {
        if (CanPlaceShipyard(candidate, worldX, worldY))
        {
            return candidate;
        }
    }
    return nullptr;
}

void SwapUnsignedWordPairs(stl::pair<unsigned int, unsigned int>* left, stl::pair<unsigned int, unsigned int>* right)
{
    stl::swap(*left, *right);
}
