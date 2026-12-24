#pragma once
#include "stl/algorithm.h"
#include "stl/hash_set.h"
#include "stl/hashtable.h"
#include "graphics/Palette.h"

class CPalette;
struct PaletteEffects;
struct PaletteShaderEntry;
struct PaletteShaderEntryEqual;
struct PaletteShaderEntryHash;

#pragma pack(push, 2)
// Packed operation codes, four operation arguments, and operation count.
struct PaletteEffects
{

    unsigned int operations;
    unsigned int arguments[4];
    unsigned int count;
};

// Source and effects key, 256-color palette, and recency links.
struct PaletteShaderEntry
{
    PaletteShaderEntry() : source(nullptr), effects{}, newer(nullptr), older(nullptr) {}

    CPalette* source;
    PaletteEffects effects;
    unsigned short palette[256];
    PaletteShaderEntry* newer;
    PaletteShaderEntry* older;
};

#pragma pack(push, 1)
// Compares the source and all effect fields of two palette cache entries.
struct PaletteShaderEntryEqual
{
    template<class Entry>
    bool operator()(const Entry* left, const Entry* right) const
    {
        return left->source == right->source
            && left->effects.operations == right->effects.operations
            && left->effects.count == right->effects.count
            && stl::equal(left->effects.arguments, left->effects.arguments + 4, right->effects.arguments);
    }
    PaletteShaderEntryEqual() {}
};
#pragma pack(pop)

#pragma pack(push, 1)
// Hashes a palette cache key by its source, packed operations, and arguments.
struct PaletteShaderEntryHash
{
    template<class Entry>
    unsigned int operator()(const Entry* entry) const
    {
        return stl::hash<CPalette*>()(entry->source) ^ entry->effects.operations
            ^ entry->effects.arguments[0] ^ entry->effects.arguments[1]
            ^ entry->effects.arguments[2] ^ entry->effects.arguments[3];
    }
    PaletteShaderEntryHash() {}
};
#pragma pack(pop)

// LRU cache of transformed palettes with hash lookup and statistics.
class PaletteShaderCache
{
public:
    PaletteShaderCache();
    ~PaletteShaderCache();
    unsigned short* GetShadedPalette(const PaletteEffects* effects, CPalette* source, int usePreset);
    void Clear();

    unsigned int capacity;
    unsigned int used;
    stl::hash_set<PaletteShaderEntry*, PaletteShaderEntryHash, PaletteShaderEntryEqual> lookupTable;
    PaletteShaderEntry* entries;
    PaletteShaderEntry* newest;
    PaletteShaderEntry* oldest;
    double lookups;
    double misses;
};

// A packed cached blending table with a usage stamp, color key, format, and allocation.
struct BlendTableEntry
{

    unsigned int lastUsed;
    unsigned int color;
    short format;
    void* table;
};
#pragma pack(pop)

void LightenPalette555(unsigned short* palette, unsigned int amount);
void __stdcall BuildShadedPalette(const PaletteEffects* effects, CPalette* source, int usePreset, unsigned short* palette);
void TintRgb555Warm(unsigned short* color);
void BrightenRgb555Cool(unsigned short* color);
void TintRgb555Yellow(unsigned short* color);
void TintBrightNeutralPaletteColors(unsigned short* palette, unsigned int variant);

extern const float kPaletteBlueBrightnessWeight;
extern const float kPaletteGreenBrightnessWeight;
extern const float kPaletteRedBrightnessWeight;
extern const float kPaletteBrightnessResidualLimit;
extern const float kPaletteTransformBrightnessThreshold;
