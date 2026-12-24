#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "resource/Persistent.h"

class CBitmap;
class CVXPersistent;
struct MapNamedResource;
struct MapResourcePayload;
struct MapResourceSettings;
struct MapResourceValues;
class Point32;
class Rect32;
class SpatialBitGrid;

#pragma pack(push, 2)
// Three values stored for a map resource.
struct MapResourceValues
{

    unsigned int values[3];
};

// A named map resource with an index, a value, and two short indices.
struct MapNamedResource
{

    unsigned char name[64];
    int index;
    unsigned int value;
    Point32 drawingOffset;
    unsigned short firstIndex;
    unsigned short secondIndex;
};

// A named map resource with six values, a percentage, and flags.
struct MapResourceSettings
{

    unsigned char name[64];
    unsigned int values[6];
    unsigned char percentage;
    unsigned char flags;
};

// A fixed resource payload and four associated values.
struct MapResourcePayload
{

    unsigned char data[512];
    unsigned int values[4];
};

// Map-related resource records, owned allocations, occupancy mask, and bounds.
class MapResourceData
{
public:
    MapResourceData();
    void ReleaseResources();
    void UpdateOccupiedBounds();
    Rect32 GetTerrainOccupancyBounds();
    Rect32* GetTerrainOccupancyBounds(Rect32* bounds)
    {
        *bounds = GetTerrainOccupancyBounds();
        return bounds;
    }

    unsigned char primaryResourceName[64];
    unsigned char secondaryResourceName[64];
    char filename[512];
    unsigned int resourceState;
    Rect32 graphicBounds;
    SpatialBitGrid* occupiedCellMask;
    unsigned int occupancyState;
    CVXPersistent* auxiliaryResource;
    Rect32 occupiedBounds;
    unsigned int bitmapCount;
    CBitmap* bitmaps[32];
    unsigned int resourceValueCount;
    MapResourceValues resourceValues[64];
    unsigned int resourceValueState;
    unsigned int namedResourceCount;
    MapNamedResource namedResources[8];
    unsigned int resourceSettingsCount;
    MapResourceSettings resourceSettings[32];
    unsigned int resourceBufferCount;
    unsigned char* resourceBuffers[28];
    MapResourcePayload resourcePayloads[32];
    unsigned char resourceScratch[512];
};
#pragma pack(pop)

int FindFirstEmptyTerrainObjectSlot();

extern const char* g_uiControlClassName;
