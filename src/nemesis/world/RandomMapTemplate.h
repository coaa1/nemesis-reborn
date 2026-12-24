#pragma once
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/NoiseGenerator.h"
#include "resource/XmlParser.h"

struct MountainSegment;
class NoiseGenerator;
class Point32;
class RandomMapTemplateMetadata;
struct TemplateGenerationOptions;

#pragma pack(push, 2)
// Two world-coordinate endpoints used to seed mountain influence.
struct MountainSegment
{

    Point32 start;
    Point32 end;
};

// Template generation map size and placement group assignments.
struct TemplateGenerationOptions
{

    stl::string templateFilename;
    stl::string resultFilename;
    int mapSize;
    stl::vector<int> placementGroups;
};

// Polymorphic bitmap-template processor owning distortion noise, classification grids, feature centers, and generation workspaces.
class RandomMapTemplate : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    RandomMapTemplate();
    ~RandomMapTemplate();
    const char* GenerateFromTemplates(TemplateGenerationOptions* options, NoiseGenerator* output);
    const char* GenerateDisplacementNoise();
    void ApplyRandomTransform();
    const char* LoadBitmapTemplate(stl::string filename);
    void FloodFillRegion(unsigned int x, unsigned int y, unsigned char oldValue, unsigned char newValue, Point32* center);
    void ExtractFeatureCentersAndLabelLandRegions();
    double CalculatePlacementDistance(int firstLocation, int secondLocation);
    void EvaluateStrongholdPlacement(stl::vector<int>* locations, float* outDanger, unsigned int* outWorstIndex);
    const char* OptimizeStrongholdPlacement();
    void RandomizeStrongholdPlacement(stl::vector<int>* result);
    void BuildRegionPointChains();
    const char* ScaleCoordinatesAndResampleNoise(NoiseGenerator* destination);

    stl::string bitmapPath;
    float distortionAmplitude;
    float distortionPersistence;
    int firstDistortionOctave;
    int distortionOctaveCount;
    int allowRotation;
    int allowMirror;
    float* landMask;
    unsigned char* regionGrid;
    NoiseGenerator horizontalDisplacement;
    NoiseGenerator verticalDisplacement;
    unsigned int classificationColors[6];
    stl::vector<Point32>* playerStrongholdPoints;
    stl::vector<Point32>* independentStrongholdPoints;
    stl::vector<Point32>* villagePoints;
    stl::vector<Point32>* mountainPoints;
    stl::vector<Point32> waterCenters;
    stl::vector<Point32> landCenters;
    stl::vector<Point32> playerStrongholdCenters;
    stl::vector<Point32> independentStrongholdCenters;
    stl::vector<Point32> villageCenters;
    stl::vector<Point32> mountainCenters;
    stl::vector<unsigned int> playerStrongholdRegionIds;
    stl::vector<MountainSegment> mountainSegments;
    int mapSize;
    stl::vector<int> placementGroups;
    stl::vector<int> strongholdLocations;
};

// Template XML state containing display text and supported map sizes.
class RandomMapTemplateMetadata : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    char* LoadXml(const char* filename);
    static stl::string GetDisplayName(stl::string templatePath);
    RandomMapTemplateMetadata() : sizes(stl::less<stl::string>())
    {
    }
    static stl::string* GetDisplayName(stl::string* result, const stl::string& templatePath)
    {
        new (result) stl::string(GetDisplayName(templatePath));
        return result;
    }
    template<class Result>
    static Result* GetDisplayName(Result* result, const stl::string& templatePath)
    {
        new (result) Result(GetDisplayName(templatePath));
        return result;
    }

    stl::string displayName;
    stl::string templatePath;
    stl::map<stl::string, stl::map<stl::string, unsigned int>> sizes;
};
#pragma pack(pop)

void InitializeRandomMapTemplateMetadata();
void DestroyRandomMapTemplateMetadata();
unsigned int GetRandomMapTemplateSize(stl::string templatePath, int sizeIndex);

extern const float kDisplacementSampleUpperBound;
extern RandomMapTemplateMetadata g_randomMapTemplateMetadata;
extern stl::string g_randomMapTemplateDisplayName;
extern char* g_randomMapTemplateFirstTextEnd;
extern char* g_randomMapTemplateFirstTextAllocationEnd;
extern char* g_randomMapTemplateSecondTextBegin;
extern char* g_randomMapTemplateSecondTextEnd;
extern char* g_randomMapTemplateSecondTextAllocationEnd;
extern int g_randomMapTemplateSizes;
extern unsigned int g_randomMapTemplateMetadataEntryCount;
