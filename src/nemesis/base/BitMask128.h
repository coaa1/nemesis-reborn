#pragma once

struct BitMask128;

#pragma pack(push, 2)
// Four-word bit mask supporting bitwise union.
struct BitMask128
{
    unsigned int& operator[](unsigned int index)
    {
        return words[index];
    }
    const unsigned int& operator[](unsigned int index) const
    {
        return words[index];
    }

    unsigned int words[4];
};
#pragma pack(pop)

BitMask128* UnionBitMasks(BitMask128* result, const BitMask128* left, const BitMask128* right);
