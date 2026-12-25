#pragma once
#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/set.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/NoiseGenerator.h"
#include "game/ScriptClass.h"
#include "resource/HPFileSystem.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedTwoBitGrid.h"
#include "world/RandomMapPlacement.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/RandomMapTemplate.h"
#include "world/TerrainEditing.h"
#include "world/World.h"

class CVXMapObj;
class IniConfiguration;
struct LandWaterRegionPair;
struct MountainSegment;
class NoiseGenerator;
class PackedGrid128x2;
class PackedGrid64x8;
struct PlacementInfluenceCell;
struct PlayerStartingBuildings;
class Point32;
class RandomMapGenerator;
class RandomMapObjectDefinition;
class RandomMapSettings;
class RandomMapSettlementLibrary;
struct RandomMapSharedResources;
class RandomMapTemplate;
class ScriptClassDefinition;
struct SettlementBuffer;
class TerrainMix;
struct TerrainPatchChoice;
class World;

extern unsigned char* g_pathCellVisitCounts;
extern unsigned int g_randomMapSharedResourceRefCount;
void ReleaseRandomMapSharedResources();

#pragma pack(push, 2)
#pragma pack(push, 1)
// Keeps the work buffers shared by all random map generators alive while its owner exists.
struct RandomMapSharedResources
{
    RandomMapSharedResources()
    {
        if (g_randomMapSharedResourceRefCount == 0)
        {
            const unsigned int cellCount = 1024 * 1024;
            g_terrainHeightUpdateQueue = new stl::deque<int>;
            g_terrainHeightEditMask = new unsigned char[cellCount];
            g_terrainHeightEditValues = new unsigned char[cellCount];
            g_pathCellVisitCounts = new unsigned char[cellCount]();
            InitializeLocalDistanceTable();
        }
        ++g_randomMapSharedResourceRefCount;
    }
    ~RandomMapSharedResources()
    {
        ReleaseRandomMapSharedResources();
    }
};
#pragma pack(pop)

// Weighted terrain choice containing a child-entry range and usage counter.
struct TerrainPatchChoice
{

    short groupId;
    unsigned short weight;
    unsigned short firstEntry;
    unsigned short entryCount;
    unsigned int selectionCount;
};

// Terrain identifier vector paired with weights converted into cumulative selection thresholds.
class TerrainMix
{
public:
    TerrainMix();

    stl::vector<int> terrainIds;
    stl::vector<int> selectionThresholds;
};

// Packed influence strength and decay with remaining bits unidentified.
struct PlacementInfluenceCell
{

    unsigned int packedInfluence;
};

// Provisional polymorphic random map generator owning noise sources and generation workspaces.
class RandomMapGenerator : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    int CountPlayers();
    RandomMapGenerator(World* terrain, RandomMapSettings* settings);
    ~RandomMapGenerator();
    bool ContainsStoredString(stl::string key);
    void InsertStoredString(stl::string key);
    void EraseStoredString(stl::string key);
    unsigned int ChooseSettlementTemplateFromPrefix(stl::string prefix);
    int PlanPlayerStartingBuildings();
    void BuildPlacementInfluenceMap(NoiseGenerator* heightGrid);
    unsigned int GetPlacementMaskAt(int x, int y);
    void AddPlacementInfluence(int worldX, int worldY, int strength, unsigned int decay);
    unsigned short SelectPatchTerrain(unsigned int choiceIndex, unsigned short variantGroup, unsigned int x, unsigned int y);
    void GenerateTerrainPatches(NoiseGenerator* samples, float threshold, float probability, short maxInfluence, short copyRadius, short searchRadius);
    const char* LoadHeightMask(stl::string filename, NoiseGenerator* mask);
    void ApplyDistantSegmentGradients();
    void InitializeEmptyTerrain();
    int Generate();
    void AssignTerrainVariantsByHeight(NoiseGenerator* heights, int firstVariant, int variantCount, float lower, float upper, char requireMatchingNeighbors);
    void GenerateWarpedTerrainCategories();
    void AssignTerrainVariantsFromNoise(NoiseGenerator* samples, int unused, float unusedScale);
    void ReplaceTerrainCategoriesNearNeighbors(unsigned int target, unsigned int replacement, unsigned int neighbor1, unsigned int neighbor2, unsigned int neighbor3);
    int FindNearestPointGroup(int x, int y);
    int FindDownhillPlacementPoint(int* worldX, int* worldY, short heightLimit);
    int PlaceObjectGroup(RandomMapObjectDefinition* definition, int x, int y);
    int PlaceObjectAt(NoiseGenerator* heightGrid, RandomMapObjectDefinition* definition, int x, int y, CVXMapObj** placedObject);
    int PlaceGameObjects(NoiseGenerator* heightGrid);
    void AddPlayerPlacementInfluence(float* scores, int x, int y, float weight);
    int SelectMostBalancedPlacementPoint(stl::vector<Point32>* candidates, float* scores, float weight);
    int PlaceObjectDefinition(NoiseGenerator* heightGrid, RandomMapObjectDefinition* definition, bool preferBalancedPlacement);
    int FindRandomPlacementPoint(int unused, RandomMapObjectDefinition* request, Point32* output);
    void PrepareShipyardPlacement();
    bool CanPlaceShipyard(ScriptClassDefinition* shipyardClass, int x, int y);
    ScriptClassDefinition* FindShipyardClassForPosition(int tileX, int tileY);
    MountainSegment* GetMountainSegmentsBegin()
    {
        return mapTemplate.mountainSegments.data();
    }
    MountainSegment* GetMountainSegmentsEnd()
    {
        return mapTemplate.mountainSegments.data() + mapTemplate.mountainSegments.size();
    }
    __declspec(property(get=GetMountainSegmentsBegin)) MountainSegment* mountainSegmentsBegin;
    __declspec(property(get=GetMountainSegmentsEnd)) MountainSegment* mountainSegmentsEnd;
    // The library starts at its head; its templates and object placements are the two vectors that follow.
    RandomMapSettlementLibrary& GetSettlementLibrary()
    {
        return reinterpret_cast<RandomMapSettlementLibrary&>(settlementLibraryHead);
    }
    stl::vector<SettlementBuffer>& GetBuildingPlacements()
    {
        return settlementLibraryHead.objectPlacements;
    }
    const stl::vector<SettlementBuffer>& GetBuildingPlacements() const
    {
        return settlementLibraryHead.objectPlacements;
    }
    __declspec(property(get=GetBuildingPlacements)) stl::vector<SettlementBuffer> buildingPlacements;
    void SetWindowSize(int size)
    {
        reservedMapState = size;
    }
    NoiseGenerator* GetPlacementHeightMap() const
    {
        return reservedObjectState;
    }
    void SetPlacementHeightMap(NoiseGenerator* map)
    {
        reservedObjectState = map;
    }
    const char* ReplaceTerrainBoundaryVariants(
        unsigned int replacement, unsigned int target, int radius)
    {
        enum
        {
            kBoundaryTerrainCellSize = 64,
            kMaximumBoundaryTerrainVariant = 15,
            kMaximumBoundaryRadius = 16
        };

        if (target > kMaximumBoundaryTerrainVariant || replacement > kMaximumBoundaryTerrainVariant
            || radius > kMaximumBoundaryRadius)
        {
            return g_variantSelectionError;
        }

        PackedGrid64x8& grid = terrain->terrainView->terrainGrid;
        const unsigned int side = grid.width / kBoundaryTerrainCellSize;
        stl::vector<unsigned char> marked(side * side, 0);
        const int limit = static_cast<int>(side * kBoundaryTerrainCellSize);
        const unsigned int distance = static_cast<unsigned int>(radius) * kBoundaryTerrainCellSize;
        unsigned int index = 0;
        for (unsigned int y = 0; static_cast<int>(y) < limit; y += kBoundaryTerrainCellSize)
        {
            for (unsigned int x = 0; static_cast<int>(x) < limit; x += kBoundaryTerrainCellSize, ++index)
            {
                if (grid.GetCell(x / kBoundaryTerrainCellSize, y / kBoundaryTerrainCellSize) != target)
                {
                    continue;
                }

                unsigned int left = x - distance;
                if (static_cast<int>(left) <= 0)
                {
                    left = 0;
                }
                unsigned int top = y - distance;
                if (static_cast<int>(top) <= 0)
                {
                    top = 0;
                }
                int right = static_cast<int>(x + distance);
                if (right >= limit - kBoundaryTerrainCellSize)
                {
                    right = limit - kBoundaryTerrainCellSize;
                }
                int bottom = static_cast<int>(y + distance);
                if (bottom >= limit - kBoundaryTerrainCellSize)
                {
                    bottom = limit - kBoundaryTerrainCellSize;
                }

                bool different = false;
                for (unsigned int neighborY = top; static_cast<int>(neighborY) <= bottom;
                    neighborY += kBoundaryTerrainCellSize)
                {
                    for (unsigned int neighborX = left; static_cast<int>(neighborX) <= right;
                        neighborX += kBoundaryTerrainCellSize)
                    {
                        if (grid.GetCell(neighborX / kBoundaryTerrainCellSize, neighborY / kBoundaryTerrainCellSize)
                            != target)
                        {
                            different = true;
                        }
                    }
                    if (different)
                    {
                        break;
                    }
                }
                marked[index] = different;
            }
        }

        index = 0;
        for (unsigned int y = 0; static_cast<int>(y) < limit; y += kBoundaryTerrainCellSize)
        {
            for (unsigned int x = 0; static_cast<int>(x) < limit; x += kBoundaryTerrainCellSize, ++index)
            {
                if (marked[index])
                {
                    grid.SetCell(x / kBoundaryTerrainCellSize, y / kBoundaryTerrainCellSize, replacement);
                }
            }
        }
        return nullptr;
    }

    RandomMapSharedResources sharedResources;
    stl::map<stl::string, NoiseGenerator*> noiseSources;
    int mapExtent;
    int reservedMapState;
    World* terrain;
    RandomMapTemplate mapTemplate;
    float waterLevel;
    RandomMapSettings* settings;
    PlayerStartingBuildings playerStartingBuildings[9];
    RandomMapObjectDefinition objectDefinitions[256];
    unsigned short objectDefinitionCount;
    NoiseGenerator* reservedObjectState;
    NoiseGenerator* heightMap;
    RandomMapSettlementLibrary settlementLibraryHead;
    TerrainPatchChoice terrainPatchChoices[4][15];
    unsigned short terrainPatchChoiceCounts[4];
    TerrainPatchChoice terrainVariantGroups[4][15];
    unsigned short terrainVariantGroupCounts[4];
    unsigned short terrainVariantValues[4][256];
    unsigned short terrainVariantValueCounts[4];
    int currentTreeGroupCategory;
    PlacementInfluenceCell* placementInfluence;
    stl::set<stl::string> storedStrings;
    bool skipConditionalBlock;
    stl::vector<Point32> firstPointGroup;
    stl::vector<Point32> secondPointGroup;
    stl::vector<Point32> thirdPointGroup;
    stl::vector<Point32> fourthPointGroup;
    PackedGrid128x2* terrainCategoryGrid;
    unsigned char reserved3[4];   // allocated by the original, never read or written
    float playerPlacementScores[8];
    unsigned short* regionIds;
    int regionGridSize;
    stl::list<ScriptClassDefinition*> romanShipyardClasses;
    stl::list<ScriptClassDefinition*> gaulShipyardClasses;
    stl::vector<unsigned char> placementHeightMask;
    TerrainMix terrainMixes[4];
};

// Provisional polymorphic XML handler retaining a random map generator and selected race.
class TerrainMixParser : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* Load();
    TerrainMixParser(RandomMapGenerator* mapGenerator)
        : generator(mapGenerator), currentRace(-1)
    {
    }

    RandomMapGenerator* generator;
    int currentRace;
};

// Placement score of one candidate start position for each of the eight random-map players.
struct PlayerPlacementScoreSet
{

    float values[8];
};
#pragma pack(pop)

int GenerateRandomMapFromString(char* source, World** map);
int GenerateRandomMap(RandomMapSettings* settings, World** map);
short FindStringIndex(stl::string value, const stl::string* entries, unsigned int count);
int RandomMapRandom(int count);
bool CompareLandWaterRegionPairs(const LandWaterRegionPair* left, const LandWaterRegionPair* right);
void SwapUnsignedWordPairs(stl::pair<unsigned int, unsigned int>* left, stl::pair<unsigned int, unsigned int>* right);

extern const float kZeroFloat;
extern const float kIntensityOffsetAndSeparationScale;
extern const float kByteIntensityCeiling;
extern const float kIntensityMidpointAndCoordinateScale;
extern const float kPlacementAngleRadiansPerStep;
extern const float kTerrainProbabilityRollScale;
extern const float kLoadedGridSampleAttenuation;
extern const float kTerrainBlendNoiseWeight;
extern const float kTerrainBlendHeightMapWeight;
extern const float kNoiseSelectionAndRateMultiplier;
extern const double kPlacementSpacingMultiplier;
extern const float kPlacementCoordinateScale;
extern float g_crossRegionPlacementDistancePenalty;
extern const float kPlacementInfiniteDangerSentinel;
extern const float kUncomputedPlacementDistance;
extern const float kNearestPointInitialDistance;
extern const char kInnNameProperty[5];
extern const char kScriptTrueKeyword[5];
extern __int64 g_mapCommandStartCounter;
extern unsigned int g_mapCommandStartCounterHigh;
extern int g_logRandomDraws;
extern int g_logRandomValues;
extern IniConfiguration* g_gameplayConfiguration;
