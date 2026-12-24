#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "graphics/MemoryDC.h"
#include "graphics/RadialMaskCache.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/PackedNibbleGrid.h"
#include "world/Visible.h"

class CDC;
class CVXFog;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class CVXThreadable;
class CVXVisible;
class CVXVisibleObj;
class ExplorationMaskGrid;
class PackedGrid32x4;
class Point32;
class RadialMaskCache;
class Rect32;
struct ThreadRecord;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXFog : public CVXVisible, public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXFog();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual void StartVisibilityThread();
    virtual void OnThreadTick(ThreadRecord* message);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void DispatchThread(void* context);
    void Initialize();
    void EnableVisibilityFog();
    void DisableVisibilityFog();
    void EnableExplorationFog();
    void DisableExplorationFog();
    virtual void Persist(CVXPersistStream* stream);
    void SynchronizeViewBounds();
    void MoveBufferRegion(void* buffer, int sourceX, int sourceY, int destinationX, int destinationY, int width, int height);
    int AreNeighborCellsCovered(int x, int y, int left, int top, int right, int bottom);
    void CullInteriorVisibilitySources(stl::vector<CVXScriptObj*>* sources, int left, int top, int right, int bottom);
    void UpdateVisibilityRegion(int left, int top, int right, int bottom, int save);
    Rect32 WorldRectToBufferCells(int left, int top, int right, int bottom);
    void BuildFogRectangles(int left, int top, int right, int bottom);
    Point32 WorldToFogCell(int x, int y);
    unsigned int SampleVisibility(unsigned int x, unsigned int y);
    void ShadeConstantRectangle(CDC* target, int left, int right, int top, int bottom, unsigned int shade);
    void ShadeInterpolatedRectangle(void* target, int left, int right, int top, int bottom, unsigned int* leftValue, unsigned int* rightValue, unsigned int nextLeft, unsigned int nextRight);
    void InvalidateFogRectangles();
    int IsObjectHiddenByFog(CVXVisibleObj* visibleObject);
    void UpdateObjectVisibility();
    CVXFog()
        : CVXVisible(), CVXThreadable(g_game->threadManagers[2], 0, 1), radialMasks(MaskFalloff),
          fogMap(WorldExtent, WorldExtent, GridRowStride, LastCell, LastCell)
    {
        Initialize();
    }

    // @helpers
    enum FogConfiguration
    {
        MaskFalloff = 32,
        WorldExtent = 32768,
        GridRowStride = 8,
        LastCell = 127
    };
    explicit CVXFog(int forLoading) : CVXVisible(), CVXThreadable(forLoading), radialMasks(MaskFalloff)
    {
    }

    VisibleSortNode sortNode;
    RadialMaskCache radialMasks;
    Rect32 bufferBounds;
    Point32 bufferOrigin;
    int bufferStride;
    unsigned int bufferBytes;
    unsigned short* previousVisibility;
    unsigned short* visibilityWorkBuffer;
    unsigned int visibilityUpdatePhase;
    unsigned int visibilityFogEnabled;
    unsigned int explorationFogEnabled;
    stl::vector<Rect32> fogRectangles;
    int signedDitherOffsets[16][16];
    int nonnegativeDitherOffsets[16][16];
    PackedGrid32x4 fogMap;
};

// Fog grid reference and clipping rectangle for radial visibility updates.
class FogRevealContext
{
public:
    void ApplyRevealSources();

    unsigned int visibilityMask;
    CVXFog* fog;
    Rect32 clipBounds;
};
#pragma pack(pop)

int __stdcall ComputeFogCellSpan(int extent);
Rect32* __stdcall ComputeFogBufferBounds(Rect32* result, int left, int top, int right, int bottom);
bool __stdcall CollectFogRevealSource(CVXMapObj* object);
Rect32* __stdcall ProjectTerrainRectangle(Rect32* result, int left, int top, int right, int bottom);
void InitializeFogShadeTables();
void* AllocateVisibleRadialMaskContainer();
void __stdcall AccumulateRadialGridMask(ExplorationMaskGrid* grid, int left, int top, int right, int bottom, int centerX, int centerY, int radius);

extern const float kFogSampleHorizontalStep;
extern const float kFogSquaredDistanceStepBias;
extern const float kSharedDistanceAndIntensityStep;
extern const float kFogRadialFalloffNumerator;
extern const char* g_fogClassName;
extern const char* g_cvxArrowShotClassName;
extern stl::vector<CVXScriptObj*> g_fogRevealSources;
extern CVXScriptObj** g_fogRevealSourcesEnd;
extern unsigned short g_fogShadeHighBits[17][32];
extern unsigned short g_fogShadeLowBits[17][1024];
extern int g_visibleDestinationLocks;
