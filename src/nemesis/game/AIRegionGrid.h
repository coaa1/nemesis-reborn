#pragma once
#include "base/Geometry.h"

class Point16;
struct RegionBuildContext;
class RegionLabelGrid;
struct RegionSeed;

#pragma pack(push, 2)
// Sixteen-bit cell array with sixteen-bit width and height.
class RegionLabelGrid
{
public:
    unsigned short* GetCell(unsigned int x, unsigned int y);
    void Fill(unsigned short value);
    unsigned short* GetCellAddress(unsigned int packedPosition);

    unsigned short* cells;
    unsigned short width;
    unsigned short height;
};

// Provisional packed region workspace owning a word grid, dimensions, and origin.
class RegionWorkspaceGrid
{
public:
    RegionWorkspaceGrid(RegionBuildContext* owner, RegionSeed* region, unsigned short value);
    ~RegionWorkspaceGrid()
    {
        delete[] visited.cells;
    }

    RegionBuildContext* owner;
    RegionSeed* region;
    RegionLabelGrid visited;
    Point16 origin;
    unsigned short regionIndex;
};
#pragma pack(pop)

int EnumerateGridColumnsAndReturnHeight(const RegionBuildContext* context);
