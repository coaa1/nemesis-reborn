#include "base/DirectionLookupCache.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "platform/CRuntime.h"
#include "world/MapObject.h"

namespace
{
constexpr unsigned char kOffsetsInitialized = 1;
constexpr unsigned int kDirectionQuadrantCount = 4;
constexpr unsigned int kPackedVectorComponentBits = 16;

enum class VectorQuadrant : unsigned int
{
    PositiveXPositiveY,
    PositiveXNegativeY,
    NegativeXNegativeY,
    NegativeXPositiveY
};

unsigned int GetFixedPointDirectionSlope(int numerator, int denominator)
{
    const int scaledNumerator =
        static_cast<int>(static_cast<unsigned int>(numerator) << kPackedVectorComponentBits);
    return scaledNumerator / denominator;
}
}

int InitializeDirectionLookupCache()
{
    for (unsigned int*& table : g_directionLookupCache.slopeTables)
    {
        table = nullptr;
    }
    return atexit(DestroyDirectionLookupCache);
}

void DestroyDirectionLookupCache()
{
    for (unsigned int* table : g_directionLookupCache.slopeTables)
    {
        if (table)
        {
            GetMemoryPool()->Free(table);
        }
    }
}

unsigned int DirectionLookupCache::GetVectorDirection(unsigned int directionCount, unsigned int packedVector)
{
    const unsigned int sectorsPerQuadrant = directionCount / kDirectionQuadrantCount;
    const unsigned int sectorCount = sectorsPerQuadrant * kDirectionQuadrantCount;

    if (!slopeTables[sectorsPerQuadrant])
    {
        slopeTables[sectorsPerQuadrant] = static_cast<unsigned int*>(
            GetMemoryPool()->Allocate(sectorsPerQuadrant * sizeof(unsigned int)));

        if (sectorsPerQuadrant != 0)
        {
            const double firstThresholdAngle = kDirectionQuarterTurnRadians
                - kDirectionQuarterTurnRadians / static_cast<double>(sectorsPerQuadrant * 2);
            for (unsigned int sector = 0; sector < sectorsPerQuadrant; ++sector)
            {
                const double angle = firstThresholdAngle
                    - static_cast<double>(sector) * kDirectionQuarterTurnRadians
                        / static_cast<double>(sectorsPerQuadrant);
                slopeTables[sectorsPerQuadrant][sector] =
                    static_cast<int>(kDirectionSlopeScale / tan(angle));
            }
        }
    }

    const int x = static_cast<short>(packedVector);
    const int y = static_cast<short>(packedVector >> kPackedVectorComponentBits);
    VectorQuadrant quadrant = VectorQuadrant::PositiveXPositiveY;
    unsigned int slope = 0;

    if (x >= 0 && y > 0)
    {
        slope = GetFixedPointDirectionSlope(x, y);
    }
    else if (x > 0)
    {
        quadrant = VectorQuadrant::PositiveXNegativeY;
        slope = GetFixedPointDirectionSlope(-y, x);
    }
    else if (y < 0)
    {
        quadrant = VectorQuadrant::NegativeXNegativeY;
        slope = GetFixedPointDirectionSlope(x, y);
    }
    else if (x < 0)
    {
        quadrant = VectorQuadrant::NegativeXPositiveY;
        slope = GetFixedPointDirectionSlope(-y, x);
    }

    unsigned int sector = 0;
    while (sector < sectorsPerQuadrant && slope >= slopeTables[sectorsPerQuadrant][sector])
    {
        ++sector;
    }

    return (static_cast<unsigned int>(quadrant) * sectorsPerQuadrant + sector) % sectorCount;
}

void __stdcall GetEightWayDirectionOffset(unsigned int unused, int index, Point16* result)
{
    if ((g_eightWayDirectionOffsetsInitialized & kOffsetsInitialized) == 0)
    {
        g_eightWayDirectionOffsetsInitialized |= kOffsetsInitialized;
        g_eightWayDirectionOffsets[0] = {0, -1};
        g_eightWayDirectionOffsets[1] = {-1, -1};
        g_eightWayDirectionOffsets[2] = {-1, 0};
        g_eightWayDirectionOffsets[3] = {-1, 1};
        g_eightWayDirectionOffsets[4] = {0, 1};
        g_eightWayDirectionOffsets[5] = {1, 1};
        g_eightWayDirectionOffsets[6] = {1, 0};
        g_eightWayDirectionOffsets[7] = {1, -1};
        atexit(ReturnWithoutAction);
    }
    *result = g_eightWayDirectionOffsets[index];
}

unsigned int __stdcall StepCircularIndexTowardTarget(
    unsigned int current, unsigned int target, unsigned int period, int* direction)
{
    if (current == target)
    {
        return current;
    }

    const unsigned int halfPeriod = period >> 1;
    if (current < target)
    {
        if (target - current < halfPeriod)
        {
            *direction = 1;
            return current + 1;
        }
        *direction = -1;
        return (current + period - 1) % period;
    }

    if (current - target < halfPeriod)
    {
        *direction = -1;
        return current - 1;
    }

    *direction = 1;
    return (current + 1) % period;
}
