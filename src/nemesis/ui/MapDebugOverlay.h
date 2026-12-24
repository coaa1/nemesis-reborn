#pragma once
#include "stl/list.h"
#include "base/Geometry.h"

class CVXMapObj;
class Rect32;
struct TerrainRegionCallback;

#pragma pack(push, 2)
// A terrain region drawing callback.
struct TerrainRegionCallback
{

    void (*invoke)(void*, Rect32*);
};
#pragma pack(pop)

void DrawMapBitmaskOverlay(void* renderer, Rect32* view);
void DrawTerrainCircle(void* renderer, int centerX, int centerY, int radius);
int PassesLivenessOrOverrideFlags(CVXMapObj* object, unsigned int filterContext);
void DrawQueriedObjectCircles(void* renderer, Rect32* query);
int MakeRegionDebugColor(unsigned int regionId);
void DrawRegionDebugOverlay(void* renderer, Rect32* view);
void AddFDEntry(void (*entry)(void*, Rect32*));
void RemoveFDEntries(void (*entry)(void*, Rect32*));
int ContainsFdEntry(void (*entry)(void*, Rect32*));
void InitializeEmptyUintDequeIteratorAndRegisterCleanup();

extern const double kTerrainCircleAngleStep;
extern stl::list<TerrainRegionCallback>* g_terrainRegionCallbacks;
