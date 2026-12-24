#pragma once
#include "base/Geometry.h"

class Point16;

#pragma pack(push, 2)
// Eight cached slope-threshold tables for quantizing vectors into directions.
class DirectionLookupCache
{
public:
    unsigned int GetVectorDirection(unsigned int directionCount, unsigned int packedVector);

    unsigned int* slopeTables[8];
};
#pragma pack(pop)

int InitializeDirectionLookupCache();
void DestroyDirectionLookupCache();
void __stdcall GetEightWayDirectionOffset(unsigned int unused, int index, Point16* result);
unsigned int __stdcall StepCircularIndexTowardTarget(unsigned int current, unsigned int target, unsigned int period, int* direction);

extern const double kDirectionSlopeScale;
extern const double kDirectionQuarterTurnRadians;
extern unsigned char g_eightWayDirectionOffsetsInitialized;
extern Point16 g_eightWayDirectionOffsets[8];
