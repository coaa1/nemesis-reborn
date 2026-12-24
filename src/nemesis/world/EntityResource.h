#pragma once
#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "resource/File.h"
#include "world/MapResourceData.h"

class AnimationConfig;
class CFile;
class CVXImage;
struct EntityImageInfo;
struct EntityLayer;
struct EntityPoint;
class EntityResource;
struct EntityState;
class MapResourceData;
class Point32;
class Rect32;
class SpatialBitGrid;
struct XmlElement;
struct XmlResultState;

#pragma pack(push, 2)
// Configuration containing layer image replacements, offsets, and frame durations.
class AnimationConfig
{
public:
    const char* ParseLayerReplacement(XmlElement* element);
    const char* ParseFrameDuration(void* arguments);
    AnimationConfig()
        : name{}, firstFrame(0), lastFrame(0), maxFrameIndex(0), totalDuration(0),
          defaultFrameDuration(0), durationOverride(0), layerOffsets{},
          frameDurations{}, pathMovementTiming(0)
    {
        stl::fill_n(layerImageReplacements, 32, -1);
        stl::fill_n(layerOffsets, 32, Point32(0, 0));
    }

    char name[64];
    int firstFrame;
    int lastFrame;
    int maxFrameIndex;
    int totalDuration;
    int defaultFrameDuration;
    int durationOverride;
    int layerImageReplacements[32];
    Point32 layerOffsets[32];
    int frameDurations[64];
    int pathMovementTiming;
};

// Image filename, grid dimensions, drawing mode, and remapping mode.
struct EntityImageInfo
{

    char filename[512];
    int rows;
    int columns;
    int drawMode;
    int remapMode;
};

// Packed named image layer with drawing offsets, sorting offsets, percent, and xray.
struct EntityLayer
{

    char name[64];
    int imageIndex;
    int hitPriority;
    int offsetX;
    int offsetY;
    int sortOffsetX;
    int sortOffsetY;
    unsigned char percent;
    unsigned char xray;
};

// Thirty-two-bit coordinate pair with an integer point kind.
struct EntityPoint
{

    Point32 position;
    int kind;
};

// Named entity state selecting an image, row, offsets, and animation frame.
struct EntityState
{

    char name[64];
    int imageIndex;
    int imageRow;
    int offsetX;
    int offsetY;
    unsigned short animationIndex;
    unsigned short animationFrame;
};

// Entity XML resource containing images, points, layers, animations, and loading metadata.
class EntityResource
{
public:
    int GetPointsByKind(int kind, Point32* output, int capacity);
    const char* ParseImageElement(XmlElement* element, const char* pathPrefix);
    const char* ParsePointXml(XmlElement* element);
    const char* ParseLayerXml(XmlElement* element);
    const char* ParseStateXml(void* parameters);
    const char* SaveToFile(const char* filename);
    const char* WriteXml(CFile* output);
    int WriteImageXml(CFile* output, int imageIndex);
    int WriteLayerXml(CFile* output, int layerIndex);
    int WriteStateXml(CFile* output, int stateIndex);
    int WriteAnimationXml(CFile* output, int animationIndex);
    ~EntityResource() { }
    MapResourceData* GetMapResource()
    {
        return reinterpret_cast<MapResourceData*>(this);
    }

    char name[64];
    char type[64];
    char filename[512];
    int variationCount;
    Rect32 imageBounds;
    SpatialBitGrid* passFile;
    int coverageMaskInitialized;
    SpatialBitGrid* coverageMask;
    Rect32 occupiedBounds;
    int highestImageIndex;
    CVXImage* images[32];
    int pointCount;
    EntityPoint points[64];
    unsigned int pointTypeMask;
    int stateCount;
    EntityState states[8];
    int layerCount;
    EntityLayer layers[32];
    int animationCount;
    AnimationConfig* animations[28];
    EntityImageInfo imageInfo[32];
    char passFilename[512];
};
#pragma pack(pop)

const char* DispatchAnimationConfigCommand(void* context, XmlElement* command, int enabled);
const char* LoadEntityResource(const char* path, EntityResource** output);
const char* GetEntityResourcePath(EntityResource* resource);
const char* LoadEntityResourceFile(const char* path, EntityResource** output);
int ClearEntityResourceCache();
const char* ParseEntityResourceElement(XmlResultState* parser, XmlElement* element, int opening);
void EraseStringTableEntry(const char* text);
unsigned char DeleteTreeValuesInRange(stl::map<stl::string, EntityResource*>::iterator first, stl::map<stl::string, EntityResource*>::iterator last, unsigned char result);
int FindAnimationEntryMatchingIntegerPair(EntityResource* resource, int firstFrame, int lastFrame);
int ChooseAnimationIndexFromPopulatedRun(void* state, int startIndex);

extern const char kLayerZAttributeName[2];
extern stl::map<stl::string, EntityResource*> g_entityResourcesByPath;
extern AnimationConfig* g_animationConfig;
extern EntityResource* g_parsingEntityResource;
extern char g_entityResourceDirectory[512];
