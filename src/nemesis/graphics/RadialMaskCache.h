#pragma once



#pragma pack(push, 2)
// Owns radius-indexed circular intensity masks with configurable falloff.
class RadialMaskCache
{
public:
    RadialMaskCache(int falloff);
    ~RadialMaskCache();
    unsigned int* GetMask(int size);

    unsigned int maskCapacity;
    unsigned int falloff;
    unsigned int** masks;
};
#pragma pack(pop)
