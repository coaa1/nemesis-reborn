#include "graphics/PaletteShaderCache.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Strings.h"
#include "engine/ScriptInterpreter.h"
#include "game/ScriptAI.h"
#include "graphics/Palette.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "ui/BasicGame.h"
#include "world/TerrainRenderer.h"

#include "stl/algorithm.h"
#include "stl/memory.h"

namespace
{
constexpr unsigned int kPaletteColorCount = 256;
constexpr unsigned int kPresetColorCount = 64;
constexpr int kRgb555ChannelMaximum = 31;
constexpr int kRgb555ChannelBits = 5;
constexpr int kRgb555ChannelBase = 1 << kRgb555ChannelBits;
constexpr unsigned int kOperationMask = 0xff;
constexpr unsigned int kOperationBits = 8;
constexpr int kWarmRedScale = 320;
constexpr int kWarmGreenScale = 240;
constexpr int kWarmBlueScale = 170;
constexpr int kCoolRedScale = 360;
constexpr int kCoolGreenScale = 380;
constexpr int kCoolBlueScale = 400;
constexpr int kYellowRedScale = 340;
constexpr int kYellowGreenScale = 300;
constexpr int kYellowBlueScale = 140;
constexpr int kColorScale = 256;
constexpr int kEffectStrengthScale = 8;
constexpr int kLightenPercentage = 40;
constexpr int kRedLightenPercentage = 75;
constexpr int kPercent = 100;
constexpr unsigned int kInitialBucketCount = 100;
constexpr unsigned int kTintVariantGroupSize = 6;

enum PaletteOperation
{
    CopyPlayerColors,
    Lighten,
    LightenRed,
    SaturationValue,
    TintBrightNeutral
};

unsigned short PackRgb555(int red, int green, int blue)
{
    return static_cast<unsigned short>((red * kRgb555ChannelBase + green) * kRgb555ChannelBase + blue);
}

int ScaleRgb555Channel(int channel, int scale)
{
    return stl::min(channel * scale / kColorScale, kRgb555ChannelMaximum);
}

void LightenRedPalette555(unsigned short* palette, unsigned int amount)
{
    const int strength = static_cast<unsigned short>(amount);
    for (unsigned int index = 0; index < kPaletteColorCount; ++index)
    {
        const unsigned short color = palette[index];
        int red = (color >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum;
        red += ((kRgb555ChannelMaximum - red) * kRedLightenPercentage / kPercent)
            * strength / kEffectStrengthScale;
        palette[index] = PackRgb555(red, (color >> kRgb555ChannelBits) & kRgb555ChannelMaximum,
                                   color & kRgb555ChannelMaximum);
    }
}

PaletteShaderEntry* AllocatePaletteShaderEntries(unsigned int count)
{
    if (count == 0)
        return new PaletteShaderEntry[0];

    PaletteShaderEntry* storage = stl::allocator<PaletteShaderEntry>().allocate(count);
    if (storage && static_cast<int>(count - 1) >= 0)
    {
        for (unsigned int index = 0; index < count; ++index)
            new (&storage[index]) PaletteShaderEntry;
    }
    return storage;
}

void ReleasePaletteShaderEntries(PaletteShaderEntry* storage, unsigned int count)
{
    if (count == 0 || !storage)
        delete[] storage;
    else
        stl::allocator<PaletteShaderEntry>().deallocate(storage, count);
}

const unsigned int kPaletteCacheCapacity = 256;
}

void LightenPalette555(unsigned short* palette, unsigned int amount)
{
    const int strength = static_cast<unsigned short>(amount);
    for (unsigned int index = 0; index < kPaletteColorCount; ++index)
    {
        const unsigned short color = palette[index];
        int red = (color >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum;
        int green = (color >> kRgb555ChannelBits) & kRgb555ChannelMaximum;
        int blue = color & kRgb555ChannelMaximum;
        red += ((kRgb555ChannelMaximum - red) * kLightenPercentage / kPercent)
            * strength / kEffectStrengthScale;
        green += ((kRgb555ChannelMaximum - green) * kLightenPercentage / kPercent)
            * strength / kEffectStrengthScale;
        blue += ((kRgb555ChannelMaximum - blue) * kLightenPercentage / kPercent)
            * strength / kEffectStrengthScale;
        palette[index] = PackRgb555(red, green, blue);
    }
}

// Compiler gap: not proven equal to the original (different: 2 of 26 trials agree. First difference: memory at this+0x8 or 0x10040008: original leaves 0x00101010, rebuilt leaves 0x00100400). The game runs the original machine code for this function.
PaletteShaderCache::PaletteShaderCache()
    : lookupTable(kInitialBucketCount, PaletteShaderEntryHash(), PaletteShaderEntryEqual(),
                  stl::allocator<PaletteShaderEntry*>()),
      entries(nullptr)
{
    capacity = kPaletteCacheCapacity;
    used = 0;
    entries = new PaletteShaderEntry[kPaletteCacheCapacity];
    newest = oldest = nullptr;
    lookups = misses = 0;
}

PaletteShaderCache::~PaletteShaderCache()
{
    ReleasePaletteShaderEntries(entries, capacity);
    FormatSharedString("\n[STAT] Palette Shader Cache:\n");
    if (used == capacity)
        FormatSharedString("  Cache used at maximum capacity (%lu entries)\n", capacity);
    else
        FormatSharedString("  %lu (of %lu) entries was used\n", used, capacity);
    if (lookups > kFloatingZero)
        FormatSharedString("  %0.2lf%% cache misses/calls\n", misses * kPercentageFullScale / lookups);
}

unsigned short* PaletteShaderCache::GetShadedPalette(const PaletteEffects* effects, CPalette* source, int usePreset)
{
    lookups += kFloatingUnity;
    PaletteShaderEntry searchKey;
    searchKey.source = source;
    searchKey.effects = *effects;
    const auto found = lookupTable.find(&searchKey);
    if (found != lookupTable.end())
    {
        PaletteShaderEntry* entry = *found;
        if (entry->newer)
        {
            entry->newer->older = entry->older;
            if (entry->older)
                entry->older->newer = entry->newer;
            else
                oldest = oldest->newer;
            entry->newer = nullptr;
            entry->older = newest;
            newest->newer = entry;
            newest = entry;
        }
        return entry->palette;
    }

    misses += kFloatingUnity;
    PaletteShaderEntry* entry;
    if (used == capacity)
    {
        lookupTable.erase(oldest);
        entry = oldest;
        oldest = entry->newer;
        oldest->older = nullptr;
    }
    else
    {
        entry = &entries[used];
    }

    entry->source = source;
    BuildShadedPalette(effects, source, usePreset, entry->palette);
    entry->effects = *effects;
    entry->newer = nullptr;
    entry->older = newest;
    if (newest)
        newest->newer = entry;
    newest = entry;
    if (used != capacity)
    {
        if (!oldest)
            oldest = entry;
        ++used;
    }
    lookupTable.insert(entry);
    return entry->palette;
}

void __stdcall BuildShadedPalette(const PaletteEffects* effects, CPalette* source, int usePreset, unsigned short* palette)
{
    unsigned int operations = effects->operations;
    const unsigned int operationCount = effects->count;
    if (source->rgb555ColorsHandle == 0)
        source->BuildRgb555Colors();

    void* data = LockMemory(source->rgb555ColorsHandle);
    CopyMemory(palette, data, source->colorCount * sizeof(unsigned short));
    UnlockMemory(source->rgb555ColorsHandle);

    for (unsigned int index = 0; index < operationCount; ++index, operations >>= kOperationBits)
    {
        const unsigned int argument = effects->arguments[index];
        switch (operations & kOperationMask)
        {
        case CopyPlayerColors:
            if (usePreset != 0)
                CopyMemory(palette, g_game->players[argument - 1].colorPalette,
                           kPresetColorCount * sizeof(unsigned short));
            break;
        case Lighten:
            LightenPalette555(palette, argument);
            break;
        case LightenRed:
            LightenRedPalette555(palette, argument);
            break;
        case SaturationValue:
            BuildRgb555SaturationValuePalette(argument, palette);
            break;
        case TintBrightNeutral:
            TintBrightNeutralPaletteColors(palette, argument);
            break;
        }
    }
}

void PaletteShaderCache::Clear()
{
    lookupTable.clear();
    ReleasePaletteShaderEntries(entries, capacity);
    const unsigned int entryCount = capacity;
    entries = nullptr;
    used = 0;
    PaletteShaderEntry* replacement = AllocatePaletteShaderEntries(entryCount);
    oldest = nullptr;
    newest = nullptr;
    entries = replacement;
}

void TintRgb555Warm(unsigned short* color)
{
    const unsigned short packed = *color;
    *color = PackRgb555(ScaleRgb555Channel((packed >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum, kWarmRedScale),
                        ScaleRgb555Channel((packed >> kRgb555ChannelBits) & kRgb555ChannelMaximum, kWarmGreenScale),
                        ScaleRgb555Channel(packed & kRgb555ChannelMaximum, kWarmBlueScale));
}

void BrightenRgb555Cool(unsigned short* color)
{
    const unsigned short packed = *color;
    *color = PackRgb555(ScaleRgb555Channel((packed >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum, kCoolRedScale),
                        ScaleRgb555Channel((packed >> kRgb555ChannelBits) & kRgb555ChannelMaximum, kCoolGreenScale),
                        ScaleRgb555Channel(packed & kRgb555ChannelMaximum, kCoolBlueScale));
}

void TintRgb555Yellow(unsigned short* color)
{
    const unsigned short packed = *color;
    *color = PackRgb555(
        ScaleRgb555Channel((packed >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum, kYellowRedScale),
                        ScaleRgb555Channel((packed >> kRgb555ChannelBits) & kRgb555ChannelMaximum, kYellowGreenScale),
                        ScaleRgb555Channel(packed & kRgb555ChannelMaximum, kYellowBlueScale));
}

void TintBrightNeutralPaletteColors(unsigned short* palette, unsigned int variant)
{
    for (unsigned int index = 0; index < kPaletteColorCount; ++index)
    {
        unsigned short* color = &palette[index];
        float blue = static_cast<float>(*color & kRgb555ChannelMaximum);
        float green = static_cast<float>((*color >> kRgb555ChannelBits) & kRgb555ChannelMaximum);
        float red = static_cast<float>((*color >> (kRgb555ChannelBits * 2)) & kRgb555ChannelMaximum);
        const float brightness = red * kPaletteRedBrightnessWeight
            + green * kPaletteGreenBrightnessWeight + blue * kPaletteBlueBrightnessWeight;
        if (brightness <= kPaletteTransformBrightnessThreshold)
            continue;
        blue -= brightness;
        green -= brightness;
        red -= brightness;
        if (sqrt(red * red + green * green + blue * blue) >= kPaletteBrightnessResidualLimit)
            continue;
        if (variant < kTintVariantGroupSize)
            ReportScriptError(color);
        else if (variant < kTintVariantGroupSize * 2)
            BrightenRgb555Cool(color);
        else if (variant < kTintVariantGroupSize * 3)
            TintRgb555Warm(color);
        else
            TintRgb555Yellow(color);
    }
}
