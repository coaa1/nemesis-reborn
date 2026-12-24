#pragma once
#include "stl/string.h"
#include "graphics/Bitmap.h"
#include "graphics/BlockIndexedTexture.h"
#include "resource/XmlParser.h"

class BlockIndexedTexture;
class CBitmap;
class CFile;
class TerrainBlockResource;
struct XmlElement;

#pragma pack(push, 2)
// Packed terrain definition owning image resources, animation settings, passability, and strings.
class TerrainDefinition
{
public:
    TerrainDefinition();
    ~TerrainDefinition();
    const char* LoadFromXml(unsigned int context, XmlElement* node, unsigned int layerIndex);
    TerrainDefinition(const TerrainDefinition& source);
    TerrainDefinition* Assign(TerrainDefinition* source);

    int imageFormat;
    CBitmap* bitmap;
    BlockIndexedTexture* vqImage;
    unsigned int animationFrame;
    unsigned int frameCount;
    unsigned int frameHeight;
    int terrainType;
    int transition;
    int transitionTerrain;
    int animateTransition;
    unsigned short minimapColor;
    int passable;
    int passableWater;
    int dark;
    stl::string name;
    stl::string display;
    stl::string minimap;
};

// Allocated terrain resource with owned index and payload buffers and header-derived dimensions.
class TerrainBlockResource
{
public:
    TerrainBlockResource() : payloadBytes(nullptr), blockIndices(nullptr) {}
    ~TerrainBlockResource() {}

    unsigned char* payloadBytes;
    unsigned short* blockIndices;
    unsigned int encodingKind;
    unsigned int indexSizeFactor;
    unsigned int imageWidth;
    unsigned int imageHeight;
    unsigned int payloadColumnCount;
    unsigned int payloadRowCount;
    unsigned int indexColumnCount;
    unsigned int indexRowCount;
    unsigned int payloadSizeFactor;
};
#pragma pack(pop)

const char* LoadTerrainBlockResourceFile(const char* filename, BlockIndexedTexture** output);
const char* ReadTerrainBlockResource(CFile* stream, TerrainBlockResource** output);
const char* ParseTerrainLayer(unsigned int context, XmlElement* node, int enabled);
void* __stdcall LoadTerrainLayers(const char* filename);
char* TranslateSeason(const char* text, int season);
const char* GetSeasonName(int season);
int ParseSeason(const char* text);

extern const char* g_seasonNames[4];
extern const char* const kSeasonNamesFirstEntry;
extern const char* const kSeasonNamesSecondEntry;
extern const char* const kSeasonNamesThirdEntry;
