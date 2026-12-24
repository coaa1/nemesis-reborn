#pragma once
#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/vector.h"
#include "game/PlayerState.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "world/MapObject.h"
#include "world/TerrainRenderer.h"

class CBitmap;
class CMemoryDC;
class CVXMapObj;
class CVXScriptObj;
struct MiniMapImageRecord;
class PlayerState;
class World;

#pragma pack(push, 2)
// Collects projected image records with axis scaling and a world pointer.
class MiniMapImageCollector
{
public:
    int CollectObjectImage(CVXMapObj* object);
    int CollectPackedImage(unsigned int packed, int x, int y);

    unsigned int objectMask;
    stl::vector<MiniMapImageRecord> images;
    int xBias;
    int xScaleNumerator;
    int xScaleDenominator;
    int yBias;
    int yScaleNumerator;
    int yScaleDenominator;
    int outputOriginX;
    int outputOriginY;
    World* world;
};

// Object flag mask followed by a pointer to player rendering context.
class MinimapMarkerVisitor
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    PlayerState* player;
};

// Minimap drawing context containing bitmap, coordinate scaling, size selector, and renderer.
class MinimapObjectRenderer
{
public:
    bool DrawObject(CVXMapObj* object);
    MinimapObjectRenderer(CBitmap* target, int shift, int sizeSelector)
        : objectMask(~0u), bitmap(target), coordinateShift(shift), largeMap(sizeSelector), drawingContext(nullptr)
    {
        drawingContext = new CMemoryDC(bitmap);
    }
    ~MinimapObjectRenderer()
    {
        delete drawingContext;
        drawingContext = nullptr;
    }

    unsigned int objectMask;
    CBitmap* bitmap;
    int coordinateShift;
    int largeMap;
    CMemoryDC* drawingContext;
};

// Owns cached entity bitmaps, projection scale, and lighting lookup.
struct MinimapEntityRenderer
{
    ~MinimapEntityRenderer();
    CBitmap* GetMinimapEntityBitmap(unsigned int resource);
    void DrawMinimapEntity(CBitmap* destination, int centerX, int centerY, unsigned int resource);

    stl::map<unsigned int, CBitmap*> bitmapCache;
    int scale;
    unsigned int shades[32];
};
#pragma pack(pop)

bool __stdcall DrawVisibleMapObject(CVXMapObj* object);
void DrawMinimapObjectMarker(CVXMapObj* object);
int GetMinimapObjectColor(CVXScriptObj* object);
void DrawMinimapObjectDiamond(CVXMapObj* object);
void RefreshMinimapObjectsInSourceRanges();
bool __stdcall RefreshMinimapObjectCallback(CVXMapObj* object);
void RefreshMinimapObject(CVXMapObj* object);
void ReleaseCachedMinimapEntityBitmap(stl::pair<const unsigned int, CBitmap*>* entry);

extern const char* g_cvxCatapultClassName;
extern unsigned short* g_minimapSourceIdsEnd;
extern char g_minimapEntityBitmapPathBuffer[];
