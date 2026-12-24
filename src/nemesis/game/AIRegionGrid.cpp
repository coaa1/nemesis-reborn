#include "game/AIRegionGrid.h"

#include "game/GaikaManager.h"

namespace
{
constexpr unsigned int kPackedCoordinateBits = 16;
}

unsigned short* RegionLabelGrid::GetCell(unsigned int x, unsigned int y)
{
    const unsigned int index =
        static_cast<unsigned int>(width) * static_cast<unsigned short>(y) + static_cast<unsigned short>(x);
    return &cells[index];
}

void RegionLabelGrid::Fill(unsigned short value)
{
    for (unsigned int index = 0;
         index < static_cast<unsigned int>(static_cast<short>(height) * static_cast<short>(width));
         ++index)
    {
        cells[index] = value;
    }
}

RegionWorkspaceGrid::RegionWorkspaceGrid(
    RegionBuildContext* owner, RegionSeed* region, unsigned short value)
    : owner(owner), region(region), visited(), regionIndex(value)
{
    const short height = static_cast<short>(region->maximum.y - region->minimum.y + 1);
    const short width = static_cast<short>(region->maximum.x - region->minimum.x + 1);
    visited.width = width;
    visited.height = height;

    const unsigned int cellCount = static_cast<unsigned int>(width * height);
    const unsigned int allocationBytes = cellCount * sizeof(unsigned short);
    visited.cells = new unsigned short[allocationBytes / sizeof(unsigned short)];

    for (unsigned int index = 0;
         index < static_cast<unsigned int>(
             static_cast<short>(visited.height) * static_cast<short>(visited.width));
         ++index)
    {
        visited.cells[index] = 0;
    }
    origin = region->minimum;
}

int EnumerateGridColumnsAndReturnHeight(const RegionBuildContext* context)
{
    return static_cast<short>(context->outputLabels.height);
}

unsigned short* RegionLabelGrid::GetCellAddress(unsigned int packedPosition)
{
    const unsigned int x = static_cast<unsigned short>(packedPosition);
    const unsigned int y = packedPosition >> kPackedCoordinateBits;
    return &cells[width * y + x];
}
