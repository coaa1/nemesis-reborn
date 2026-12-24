#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "world/MapObject.h"

class CVXMapObj;
class Rect32;

#pragma pack(push, 2)
// Packed spatial visibility query containing object mask, result flag, and queried coordinates.
struct PointVisibilitySearch
{

    unsigned int objectMask;
    bool found;
    int pointX;
    int pointY;
};

// Spatial collector retaining an object mask, accumulated redraw bounds, and output vector.
class TerrainMismatchCollector
{
public:
    bool CollectObject(CVXMapObj* object);

    unsigned int objectMask;
    Rect32* redrawBounds;
    stl::vector<CVXMapObj*>* objects;
};
#pragma pack(pop)

void RemoveTerrainIncompatibleObjectsInRect(int left, int top, int right, int bottom, Rect32* redrawBounds);
