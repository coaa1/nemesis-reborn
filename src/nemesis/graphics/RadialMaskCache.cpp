#include "graphics/RadialMaskCache.h"

#include "base/Memory.h"
#include "platform/CRuntime.h"
#include "world/TerrainRenderer.h"

namespace
{
constexpr unsigned int kMaskSlotCount = 66;
constexpr int kSizeUnitsPerRadius = 16;
constexpr int kRadiusPadding = 2;
constexpr int kMaximumRadius = 63;
constexpr int kMaskRowStride = 128;
constexpr int kFalloffScaleShift = 4;
constexpr int kFullIntensity = 15;
constexpr int kIntensityShift = 9;
}

RadialMaskCache::RadialMaskCache(int falloff)
    : maskCapacity(kMaskSlotCount), falloff(falloff)
{
    masks = static_cast<unsigned int**>(GetMemoryPool()->Allocate(maskCapacity * sizeof(*masks)));
    FillMemory(masks, 0, maskCapacity * sizeof(*masks));
}

RadialMaskCache::~RadialMaskCache()
{
    for (unsigned int index = 0; index < maskCapacity; ++index)
    {
        if (masks[index])
        {
            GetMemoryPool()->Free(masks[index]);
        }
    }
    GetMemoryPool()->Free(masks);
}

unsigned int* RadialMaskCache::GetMask(int size)
{
    int radius = size / kSizeUnitsPerRadius + kRadiusPadding;
    if (radius > kMaximumRadius)
    {
        radius = kMaximumRadius;
    }
    if (masks[radius])
    {
        return masks[radius];
    }

    const int bytes = (2 * radius + 1) * kMaskRowStride * sizeof(unsigned int);
    masks[radius] = static_cast<unsigned int*>(GetMemoryPool()->Allocate(bytes));
    FillMemory(masks[radius], 0, bytes);

    int falloffWidth = (falloff >> kFalloffScaleShift) + 1;
    if (falloffWidth > radius)
    {
        falloffWidth = radius;
    }

    for (int x = 0; x <= radius; ++x)
    {
        for (int y = 0; y <= radius; ++y)
        {
            const double distance = sqrt(static_cast<double>(x * x + y * y));
            int intensity;
            if (distance > radius)
            {
                intensity = 0;
            }
            else if (distance < radius - falloffWidth)
            {
                intensity = kFullIntensity;
            }
            else
            {
                intensity = static_cast<int>((radius - distance) * kMaximumMaskIntensity / falloffWidth);
            }

            const unsigned int value = static_cast<unsigned int>(intensity) << kIntensityShift;
            masks[radius][(radius + y) * kMaskRowStride + radius + x] = value;
            masks[radius][(radius + y) * kMaskRowStride + radius - x] = value;
            masks[radius][(radius - y) * kMaskRowStride + radius + x] = value;
            masks[radius][(radius - y) * kMaskRowStride + radius - x] = value;
        }
    }
    return masks[radius];
}
