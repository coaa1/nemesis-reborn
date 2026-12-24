#pragma once
#include "base/Geometry.h"
#include "engine/ThreadManager.h"
#include "graphics/Bitmap.h"
#include "resource/PersistStream.h"
#include "world/PackedByteGrid.h"
#include "world/PackedNibbleGrid.h"

class CBitmap;
class CVXPersistStream;
class PackedGrid32x8;
class PackedGrid64x4;
class PackedGrid64x8;
class Point32;
class Rect32;
struct ThreadRecord;

#pragma pack(push, 2)
class TerrainView : public CVXThreadable
{
public:
    virtual ~TerrainView();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void InitializeThreadsAndScheduleInitialCommand();
    TerrainView(int left, int top, int right, int bottom);
    void SetBounds(Rect32 bounds);
    unsigned int SampleHeight(unsigned int x, unsigned int y);
    void Draw(void* renderer);
    void DrawProjectedTerrainStrip(CBitmap* source, int left, int top, int right, int bottom, int clipTop, int clipBottom);
    void RedrawArea(Rect32 area);
    const char* LoadTransitionMasks();
    const char* GenerateTransitionMasks(int firstBank, int secondBank, int destinationBank, int count, int mode);
    void RenderRegion(CBitmap* destination, int left, int top, int right, int bottom);
    int IsTerrainAnimated(unsigned int x, unsigned int y);
    ThreadRecord* UpdateTerrainAnimation(ThreadRecord* thread);
    void RenderTerrainStrip(unsigned short* destination, unsigned int destinationPitchPixels, int x, int y, int width, int height);

    CBitmap* bitmap;
    Rect32 viewportBounds;
    CBitmap* transitionMasks[1024];
    int animationFrame;
    PackedGrid32x8 heightGrid;
    PackedGrid32x8 lightingGrid;
    PackedGrid64x8 terrainGrid;
    PackedGrid64x4 auxiliaryGrid;
    Rect32 worldBounds;
};
#pragma pack(pop)

void RebuildVisibleDecor();
bool __stdcall CreateVisibleTerrainDecor(unsigned int decorCode, const Point32* position);

extern const float kTransitionBlendScale;
