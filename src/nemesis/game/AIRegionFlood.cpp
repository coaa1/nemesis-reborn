#include "game/AIRegionFlood.h"

#include "base/Geometry.h"
#include "game/GaikaManager.h"

namespace
{
constexpr unsigned short kConsumedCell = 0xffff;
constexpr unsigned short kNoSeed = 0;
constexpr short kUninitializedBoundsCoordinate = -1;

bool ContainsCell(const Rect16& bounds, Point16 position)
{
    return position.x >= bounds.left && position.x <= bounds.right &&
           position.y >= bounds.top && position.y <= bounds.bottom;
}
}

int RegionSelectionFlood::TryRelabelCell(Point16 point)
{
    if (!ContainsCell(limits, point))
    {
        return 0;
    }

    const unsigned int column = static_cast<unsigned short>(point.x);
    const unsigned int row = static_cast<unsigned short>(point.y);
    RegionBuildContext* buildContext = context;
    const unsigned short seedIndex =
        buildContext->sourceLabels.cells[buildContext->sourceLabels.width * row + column];
    if (seedIndex == kNoSeed || seedIndex == kConsumedCell)
    {
        return 0;
    }
    if (buildContext->seeds[seedIndex].secondState != settlement)
    {
        return 0;
    }
    if (buildContext->sourceImage.regionIds[buildContext->sourceImage.columns * row + column] != sourceRegion)
    {
        return 0;
    }

    const Rect16 cellBounds = {point.x, point.y, point.x, point.y};
    changedBounds.ExpandToInclude(&cellBounds);
    context->outputLabels.cells[context->outputLabels.width * row + column] = destinationRegion;
    context->sourceLabels.cells[context->sourceLabels.width * row + column] = kConsumedCell;
    ++acceptedCellCount;
    return 1;
}

int RegionComponentFlood::TryRelabelCell(Point16 position)
{
    if (!ContainsCell(limits, position))
    {
        return 0;
    }

    const unsigned int column = static_cast<unsigned short>(position.x);
    const unsigned int row = static_cast<unsigned short>(position.y);
    RegionBuildContext* buildContext = context;
    if (buildContext->sourceLabels.cells[buildContext->sourceLabels.width * row + column] != sourceRegion)
    {
        return 0;
    }

    buildContext->sourceLabels.cells[buildContext->sourceLabels.width * row + column] = kConsumedCell;
    context->outputLabels.cells[context->outputLabels.width * row + column] = destinationRegion;

    const Rect16 cellBounds = {position.x, position.y, position.x, position.y};
    if (changedBounds.left == kUninitializedBoundsCoordinate)
    {
        changedBounds = cellBounds;
    }
    else
    {
        changedBounds.ExpandToInclude(&cellBounds);
    }
    return 1;
}

int RegionFloodFillContext::TryAssignCell(Point16 position)
{
    if (!ContainsCell(*bounds, position))
    {
        return 0;
    }

    const unsigned int column = static_cast<unsigned short>(position.x);
    const unsigned int row = static_cast<unsigned short>(position.y);
    if (map->sourceImage.regionIds[map->sourceImage.columns * row + column] != sourceValue)
    {
        return 0;
    }

    const unsigned short replacement = regionIndex;
    const unsigned int destinationIndex = static_cast<unsigned short>(map->sourceLabels.width) * row + column;
    if (map->sourceLabels.cells[destinationIndex] == replacement)
    {
        return 0;
    }

    map->sourceLabels.cells[destinationIndex] = replacement;
    return 1;
}
