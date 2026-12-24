#pragma once
#include "stl/deque.h"
#include "stl/map.h"
#include "base/Geometry.h"
#include "resource/Persistent.h"

class ExplorationMaskGrid;
class PackedGrid32x8;
class Point16;
class Rect32;
class World;

#pragma pack(push, 2)
// Masks of the partially explored tiles of one layer, keyed by tile position.
struct PartialTileMap
{

    stl::map<Point16, ExplorationMaskGrid*> masks;
};
#pragma pack(pop)

void ApplyTerrainGradientBrush(int centerX, int centerY, int strength, World* terrain);
void MarkChangedTerrainGridCells(const PackedGrid32x8* first, const PackedGrid32x8* second, World* terrain);
void SnapshotTerrainGrid(World* terrain);
void ApplyScatteredTerrainGradient(int startX, int startY, int startStrength, int endX, int endY, int endStrength);
void FinishTerrainGridUpdate(World* terrain);
void SmoothTerrainSamples(const Rect32* area, short radius);
void BlurTerrain(int value);
void InitializeLocalDistanceTable();
void BeginTerrainHeightEdit(unsigned char** outValues, unsigned char** outMask);
void PropagateTerrainHeightChangesInRect(Rect32* area);
void ApplyTerrainHeightEdits(Rect32* area, int updateNeighbors);
void EnforceTerrainHeightSlopeLimit(Rect32* dirty);
void ClearTerrainDecorInRect(int left, int top, int right, int bottom);
void SetTerrainHeightInRect(int left, int top, int right, int bottom, unsigned char height, Rect32* affected);

extern PackedGrid32x8* g_terrainGridSnapshot;
extern unsigned char* g_terrainHeightEditMask;
extern unsigned char* g_terrainHeightEditValues;
extern stl::deque<int>* g_terrainHeightUpdateQueue;
