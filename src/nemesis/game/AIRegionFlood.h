#pragma once
#include "base/Geometry.h"
#include "game/GaikaManager.h"
#include "game/Settlement.h"

class CVXSettlement;
class Point16;
class Rect16;
struct RegionBuildContext;

#pragma pack(push, 2)
// Flood context containing grid workspace, limits, accumulated bounds, and source/destination labels.
class RegionComponentFlood
{
public:
    int TryRelabelCell(Point16 position);

    RegionBuildContext* context;
    Rect16 limits;
    Rect16 changedBounds;
    unsigned short sourceRegion;
    unsigned short destinationRegion;
};

// Bounded region flood-fill state containing map, bounds, source value, and region index.
class RegionFloodFillContext
{
public:
    int TryAssignCell(Point16 position);

    RegionBuildContext* map;
    const Rect16* bounds;
    unsigned short sourceValue;
    unsigned short regionIndex;
};

// Packed filtered flood context with region and record matching, bounds, and cell count.
class RegionSelectionFlood
{
public:
    int TryRelabelCell(Point16 point);

    RegionBuildContext* context;
    unsigned short sourceRegion;
    CVXSettlement* settlement;
    unsigned short destinationRegion;
    Rect16 limits;
    Rect16 changedBounds;
    unsigned short acceptedCellCount;
};
#pragma pack(pop)
