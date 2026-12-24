#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/PtrPool.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"

class CVXMapObj;
class NoiseGenerator;
class PackedGrid64x16;
class PackedGrid64x8;
class Point32;
class RandomMapSettlementLibrary;
class RandomMapSettlementObjectPlacement;
class RandomMapSettlementTemplate;
struct SettlementBuffer;
struct SettlementMaskStorage;
struct SettlementTemplateRecord;

#pragma pack(push, 2)
// Object class name paired with two placement offsets.
class RandomMapSettlementObjectPlacement
{
public:
    RandomMapSettlementObjectPlacement(const RandomMapSettlementObjectPlacement& source);
    RandomMapSettlementObjectPlacement() {}

    stl::string objectClassName;
    int offsetX;
    int offsetY;
};

// Three scalar values copied together in a settlement template's auxiliary record vector.
struct SettlementTemplateRecord
{

    unsigned int values[3];
};

// Named settlement template containing dimensions, object-entry range, strings, and owned vectors.
class RandomMapSettlementTemplate
{
public:
    RandomMapSettlementTemplate(const RandomMapSettlementTemplate& source);
    RandomMapSettlementTemplate* DestroyStorage(unsigned char destructionOptions);
    ~RandomMapSettlementTemplate()
    {
    }
    RandomMapSettlementTemplate() {}

    stl::string name;
    unsigned int initialPopulation;
    unsigned int maxUnits;
    unsigned int maxGold;
    unsigned int maxFood;
    unsigned int initialGold;
    unsigned int initialFood;
    unsigned int maxPopulation;
    unsigned int settlementType;
    stl::string iconName;
    stl::string settlementClassName;
    int sourceX;
    int sourceY;
    int firstObjectPlacement;
    int objectPlacementCount;
    int width;
    int height;
    stl::vector<RandomMapSettlementObjectPlacement> objectPlacements;
    stl::vector<SettlementTemplateRecord> auxiliaryRecords;
};

// Owns a settlement data buffer.
struct SettlementBuffer
{

    stl::string className;
    Point32 position;
};

// Owns the scratch buffer allocated from the memory pool.
struct SettlementMaskStorage
{
    SettlementMaskStorage(unsigned int byteCount)
        : data(static_cast<unsigned char*>(GetMemoryPool()->Allocate(byteCount)))
    {
    }
    ~SettlementMaskStorage()
    {
        if (data)
        {
            GetMemoryPool()->Free(data);
            data = nullptr;
        }
    }

    unsigned char* data;
};

// Polymorphic settlement template loader owning object placements, terrain grids, and placement scratch storage.
class RandomMapSettlementLibrary : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    RandomMapSettlementLibrary();
    const char* Load();
    const char* PlaceSettlementOrObject(NoiseGenerator* heightMap, float minimumHeight, unsigned int settlementIndex, int x, int y, int player, CVXMapObj** objectOutput, const char* objectClass, int* settlementOutput);
    void BeginTerrainHeightEditWithStoredBounds();
    const char* PlaceSettlementTemplate(int templateIndex, const char* templateName, int x, int y, int player, int createObjects, int refresh);
    int SelectRandomTemplateByPrefix(stl::string prefix);
    int SelectRandomTownTemplate(unsigned int race);
    int SelectRandomVillageTemplate(unsigned int race);
    ~RandomMapSettlementLibrary()
    {
    }

    int maxSettlementWidth;
    int maxSettlementHeight;
    stl::vector<RandomMapSettlementTemplate> templates;
    stl::vector<SettlementBuffer> objectPlacements;
    stl::vector<SettlementBuffer> terrainBuffers;
    SettlementMaskStorage placementMask;
    PackedGrid64x8 terrainGrid;
    PackedGrid64x16 placementGrid;
    unsigned char* auxiliaryValues[2];
};

// Spatial placement context containing an object mask, settlement library, and placement flag.
struct SettlementTemplatePlacementContext
{

    unsigned int objectMask;
    RandomMapSettlementLibrary* library;
    int placedAny;
};
#pragma pack(pop)

void ApplyFeatheredDiamondMask(unsigned char* buffer, short centerX, short centerY, short radius);

extern const char kObjectCreationFailureFormat[];
extern const char kIberiaTownPrefix[12];
extern const char kCarthageTownPrefix[14];
extern const char kRomeTownPrefix[10];
extern const char kGaulTownPrefix[10];
extern const char g_iberiaVillagePrefix[];
extern const char g_carthageVillagePrefix[];
extern const char g_romeVillagePrefix[];
extern const char g_gaulVillagePrefix[];
