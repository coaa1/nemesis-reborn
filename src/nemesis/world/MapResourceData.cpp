#include "world/MapResourceData.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "game/ScriptMap.h"
#include "graphics/Bitmap.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/algorithm.h"

namespace
{
constexpr int MapExtent = 2048;
constexpr int OccupancyCellSize = 16;
constexpr int BitsPerOccupancyWord = 32;
constexpr int TerrainOriginX = 1016;
constexpr int TerrainOriginY = 1032;
}

MapResourceData::MapResourceData()
{
    constexpr int invalidResourceIndex = -1;
    constexpr unsigned short invalidShortIndex = 65535;
    constexpr unsigned char fullPercentage = 100;
    resourceState = 0;
    graphicBounds = Rect32(0, 0, 0, 0);
    occupiedCellMask = nullptr;
    occupancyState = 0;
    auxiliaryResource = nullptr;
    bitmapCount = 0;
    resourceValueCount = 0;
    for (auto& resource : resourceValues)
    {
        stl::fill(resource.values, resource.values + 3, 0u);
    }
    resourceValueState = 0;
    namedResourceCount = 0;
    for (auto& resource : namedResources)
    {
        FillMemory(resource.name, 0, sizeof(resource.name));
        resource.index = invalidResourceIndex;
        resource.value = 0;
        resource.firstIndex = invalidShortIndex;
        resource.secondIndex = invalidShortIndex;
    }
    resourceSettingsCount = 0;
    for (auto& settings : resourceSettings)
    {
        stl::fill(settings.values, settings.values + 6, 0u);
        settings.flags = 0;
        settings.percentage = fullPercentage;
        FillMemory(settings.name, 0, sizeof(settings.name));
    }
    resourceBufferCount = 0;
    for (auto& payload : resourcePayloads)
    {
        stl::fill(payload.values, payload.values + 4, 0u);
        FillMemory(payload.data, 0, sizeof(payload.data));
    }
    occupiedBounds = Rect32(1, 1, -1, -1);
    FillMemory(primaryResourceName, 0, sizeof(primaryResourceName));
    FillMemory(secondaryResourceName, 0, sizeof(secondaryResourceName));
    FillMemory(bitmaps, 0, sizeof(bitmaps));
    FillMemory(resourceBuffers, 0, sizeof(resourceBuffers));
    FillMemory(resourceScratch, 0, sizeof(resourceScratch));
}

void MapResourceData::ReleaseResources()
{
    delete occupiedCellMask;
    occupiedCellMask = nullptr;
    for (CBitmap* bitmap : bitmaps)
    {
        delete bitmap;
    }
    for (unsigned char* buffer : resourceBuffers)
    {
        if (buffer)
        {
            delete buffer;
        }
    }
    delete auxiliaryResource;
    auxiliaryResource = nullptr;
}

void MapResourceData::UpdateOccupiedBounds()
{
    Rect32 bounds(MapExtent - 1, MapExtent - 1, 0, 0);
    if (occupiedCellMask)
    {
        for (int x = 0; x < MapExtent; x += OccupancyCellSize)
        {
            for (int y = 0; y < MapExtent; y += OccupancyCellSize)
            {
                const int cellX = x / OccupancyCellSize;
                const int cellY = y / OccupancyCellSize;
                const unsigned int word = occupiedCellMask->words[
                    cellY * occupiedCellMask->wordsPerRow + cellX / BitsPerOccupancyWord];
                if ((word >> (cellX % BitsPerOccupancyWord)) & 1u)
                {
                    bounds.left = stl::min(bounds.left, x);
                    bounds.top = stl::min(bounds.top, y);
                    bounds.right = stl::max(bounds.right, x);
                    bounds.bottom = stl::max(bounds.bottom, y);
                }
            }
        }
        bounds.left -= OccupancyCellSize;
        bounds.top -= OccupancyCellSize;
        bounds.right += OccupancyCellSize;
        bounds.bottom += OccupancyCellSize;
    }
    occupiedBounds = bounds;
}

Rect32 MapResourceData::GetTerrainOccupancyBounds()
{
    if (occupiedBounds.left == 1 && occupiedBounds.top == 1 &&
        occupiedBounds.right == -1 && occupiedBounds.bottom == -1)
    {
        UpdateOccupiedBounds();
    }

    return Rect32(
        static_cast<int>(static_cast<unsigned int>(occupiedBounds.left) - TerrainOriginX),
        static_cast<int>(TerrainOriginY - static_cast<unsigned int>(occupiedBounds.bottom)),
        static_cast<int>(static_cast<unsigned int>(occupiedBounds.right) - TerrainOriginX),
        static_cast<int>(TerrainOriginY - static_cast<unsigned int>(occupiedBounds.top)));
}

int FindFirstEmptyTerrainObjectSlot()
{
    const int slotCount = static_cast<int>(g_world->settlements.size());
    for (int index = 0; index < slotCount; ++index)
    {
        if (!g_world->settlements[index])
        {
            return index;
        }
    }
    return slotCount;
}
