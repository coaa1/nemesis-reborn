#pragma once
#include "stl/deque.h"

class CVXMapObj;
class EntityResource;
class Point32;
class Rect32;

void ApplyEntityOccupancyToTerrain(EntityResource* entity, int worldX, int worldY, int left, int top, int right, int bottom);
Point32* __stdcall ScalePointYForProjection(Point32* result, int x, int y);
Rect32* __stdcall ScaleRectYForProjection(Rect32* result, int left, int top, int right, int bottom);
void RebuildTerrainBlockingInRect(int left, int top, int right, int bottom);
void RebuildTerrainBlockingForObject(void* object, int offsetX, int offsetY);
unsigned int BlockMapBorders();
void ApplyTerrainDecorBlocking(unsigned int decorCode, int x, int y);
int IsTerrainTypeBoundary(int x, int y, unsigned int terrainType);
void UpdateTerrainBlocking(int left, int top, int right, int bottom);
int IsSurroundedByTerrainTypes12Or13(int x, int y);
int IsNearTerrainType13Boundary(unsigned int x, unsigned int y);
int CanPlaceResourceFootprint(EntityResource* resource, int offsetX, int offsetY);
bool IsPlacementSampleClear(const Point32* position, bool edgeSample, const stl::deque<CVXMapObj*>* objects);
