#include "base/BitMask128.h"

BitMask128* UnionBitMasks(BitMask128* result, const BitMask128* left, const BitMask128* right)
{
    const BitMask128 combined = {{
        left->words[0] | right->words[0],
        left->words[1] | right->words[1],
        left->words[2] | right->words[2],
        left->words[3] | right->words[3]
    }};
    *result = combined;
    return result;
}
