#pragma once
#include "stl/map.h"
#include "base/Geometry.h"
#include "engine/ThreadManager.h"
#include "graphics/RadialMaskCache.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/Fog.h"
#include "world/PackedNibbleGrid.h"
#include "world/PackedWordGrid.h"

class CVXFog;
class CVXPersistStream;
class CVXThreadable;
class ExplorationMaskGrid;
class PackedGrid1024x16;
class PackedGrid32x4;
class Point16;
class Point32;
class RadialMaskCache;
class Rect32;
struct ThreadRecord;

#pragma pack(push, 2)
class ExplorationMap : public CVXThreadable
{
public:
    virtual ~ExplorationMap();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void InitializeThreads();
    virtual ThreadRecord* ProcessPendingTile(ThreadRecord* thread);
    ExplorationMap(unsigned int extent);
    void AccumulateCachedRadialMask(ExplorationMaskGrid* destination, int left, int top, int right, int bottom, int centerX, int centerY, unsigned int radius);
    unsigned int AddExploration(int x, int y, int radius, unsigned int playerMask);
    void ExploreCircle(int centerX, int centerY, int radius, unsigned int layerMask);
    void AccumulateInterpolatedTileMask(PackedGrid32x4* current, int originX, int originY, int endX, int endY, int clipX, int clipY, int clipEndX, int clipEndY, CVXFog* destination, int layerIndex);
    void AccumulateRegionMask(CVXFog* destination, Rect32 region, int layer);
    void ExploreAll();
    bool IsPointExplored(const Point32* point, unsigned int layer);
    void PersistTileMask(CVXPersistStream* stream, int x, int y, unsigned int layer);
    ExplorationMap() : CVXThreadable(), tileStates(0, 0), radialMasks(32)
    {
    }
    stl::map<Point16, ExplorationMaskGrid*>& GetPartialTiles(unsigned int layer)
    {
        // The maps of the eight layers lie one after another, so the first one serves as the start of an array.
        return (&partialTiles0)[layer];
    }

    unsigned int mapSize;
    PackedGrid1024x16 tileStates;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles0;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles1;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles2;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles3;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles4;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles5;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles6;
    stl::map<Point16, ExplorationMaskGrid*> partialTiles7;
    PackedGrid1024x16 pendingTileFlags;
    int scanX;
    int scanY;
    int scanLayer;
    RadialMaskCache radialMasks;
    unsigned int updatePhase;
};
#pragma pack(pop)

void* CreateExplorationMap();
void __stdcall ClearClippedExplorationMask(Rect32 rectangle, Rect32 clip, CVXFog* destination);
