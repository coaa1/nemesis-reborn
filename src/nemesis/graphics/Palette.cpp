#include "graphics/Palette.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "engine/ScriptRegistry.h"
#include "graphics/RleMask.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"

#include "stl/algorithm.h"

namespace
{
const int kBlendLevelCount = 8;
const int kBlendDivisor = kBlendLevelCount - 1;
const int kChannelValueCount = 256;
const int kFiveBitValueCount = 32;
const int kFiveBitMask = 31;
const int kBlendScale = 16;
const int kBlendRounding = kBlendScale / 2;
const int kRgb555GreenMask = 0x03e0;
const int kRgb555BlueMask = 0x7c00;
const int kRgb565GreenMask = 0x07e0;
const int kUpperFiveChannelBits = 0xf8;
const int kUpperSixChannelBits = 0xfc;
const int kLookupGreenMask = 0x1f00;
const int kLookupBlueMask = 0x3e000;
const unsigned int kHsvUnit = 4096;
const unsigned int kHueSector = 682;
const int kColorCubeWidth = 24;
const int kHsvPaletteMinimum = 256;
const int kHsvPaletteMaximum = 4000;
const int kHsvPaletteSpan = 0x7500;
const int kHsvPaletteStep = 0x0ea0;
const int kHsvQuantizationStep = 534;
const short kInitialPaletteDistance = 32000;

int ChannelDifference(unsigned char first, unsigned char second)
{
    const int difference = static_cast<int>(first) - second;
    return difference < 0 ? -difference : difference;
}

void UpdateNearestColor(const RGBQUAD& color, const RGBQUAD& target, int index,
                               int* bestIndex, short* bestDistance)
{
    const int redDistance = ChannelDifference(target.rgbRed, color.rgbRed);
    const short limit = *bestDistance;
    if (redDistance >= limit)
    {
        return;
    }
    const int greenDistance = ChannelDifference(target.rgbGreen, color.rgbGreen);
    if (greenDistance >= limit)
    {
        return;
    }
    const int blueDistance = ChannelDifference(target.rgbBlue, color.rgbBlue);
    if (blueDistance >= limit)
    {
        return;
    }
    *bestIndex = index;
    *bestDistance = static_cast<short>(stl::max(redDistance, stl::max(greenDistance, blueDistance)));
}

void GetColorCubeBounds(int difference, int& lower, int& upper)
{
    if (difference < 0)
    {
        lower = -difference;
        upper = lower + kColorCubeWidth;
    }
    else if (difference > kColorCubeWidth)
    {
        lower = difference - kColorCubeWidth;
        upper = difference;
    }
    else
    {
        lower = 0;
        upper = stl::max(difference, kColorCubeWidth - difference);
    }
}

int ClampHsvPaletteComponent(unsigned short component)
{
    return stl::max(kHsvPaletteMinimum, stl::min(static_cast<int>(component), kHsvPaletteMaximum));
}

enum BlendTableFormat
{
    IndexedBlend = 1,
    Rgb555Blend = 3,
    ChannelBlend = 4,
    AlternateChannelBlend = 5,
    Rgb565Blend = 6
};

const unsigned int kBlendCacheSize = 16;
const unsigned int kColorCubeStep = 32;
const unsigned int kLookupChannelSize = 32;
const unsigned int kLookupSize = 32768;
const unsigned int kBucketOffsetCount = 513;
const unsigned int kBucketGrowth = 131072;
const unsigned int kInitialBucketCapacity = 133124;
const int kMaximumBucketBytes = 1024;
const unsigned int kIndexedBlendTableSize = 2048;
const unsigned int kRgb555BlendTableSize = 16896;
const unsigned int kChannelBlendTableSize = 6144;
const unsigned int kRgb565BlendTableSize = 33280;

unsigned int* GetPackedColors(unsigned int* storage, unsigned int bytePosition)
{
    unsigned char* bytes = static_cast<unsigned char*>(static_cast<void*>(storage));
    return reinterpret_cast<unsigned int*>(bytes + bytePosition);
}

unsigned int* GetBucketColors(unsigned int* buckets, unsigned int bucket)
{
    return GetPackedColors(buckets, buckets[bucket]);
}

unsigned int PackColor(const unsigned char* color)
{
    return color[0] | (static_cast<unsigned int>(color[1]) << 8)
        | (static_cast<unsigned int>(color[2]) << 16)
        | (static_cast<unsigned int>(color[3]) << 24);
}

void FreePaletteTable(unsigned int& handle)
{
    if (handle)
    {
        FreeMemoryHandle(handle);
        handle = 0;
    }
}

unsigned int GetCachedColor(const BlendTableCacheEntry& entry)
{
    return entry.red | (static_cast<unsigned int>(entry.green) << 8)
        | (static_cast<unsigned int>(entry.blue) << 16)
        | (static_cast<unsigned int>(entry.colorHighByte) << 24);
}

void SetCachedColor(BlendTableCacheEntry& entry, unsigned int color)
{
    entry.red = static_cast<unsigned char>(color);
    entry.green = static_cast<unsigned char>(color >> 8);
    entry.blue = static_cast<unsigned char>(color >> 16);
    entry.colorHighByte = static_cast<unsigned char>(color >> 24);
}

constexpr unsigned int kRgb565RedShift = 11;
constexpr unsigned int kRgb565GreenShift = 5;
constexpr unsigned int kRgb565RedBlueDiscardBits = 3;
constexpr unsigned int kRgb565GreenDiscardBits = 2;

unsigned short PackRgb565(const RGBQUAD& color)
{
    return static_cast<unsigned short>(
        ((color.rgbRed >> kRgb565RedBlueDiscardBits) << kRgb565RedShift) |
        ((color.rgbGreen >> kRgb565GreenDiscardBits) << kRgb565GreenShift) |
        (color.rgbBlue >> kRgb565RedBlueDiscardBits));
}
}

void BlendTableCache::ReleaseTables()
{
    for (BlendTableCacheEntry& entry : entries)
    {
        entry.lastAccess = 0;
        entry.blue = 0;
        entry.green = 0;
        entry.red = 0;
        entry.format = 0;
        if (entry.table)
        {
            GetMemoryPool()->Free(entry.table);
            entry.table = nullptr;
        }
    }
}

void* BlendTableCache::GetBlendTable(unsigned char* color, int format, CPalette* palette)
{
    color[3] = 0;
    const unsigned int colorKey = PackColor(color);
    const short tableFormat = static_cast<short>(format);
    if (lastColor == colorKey && lastFormat == tableFormat)
        return lastTable;

    unsigned int selected = 0;
    for (; selected < kBlendCacheSize; ++selected)
    {
        if (entries[selected].format == static_cast<unsigned short>(tableFormat)
            && GetCachedColor(entries[selected]) == colorKey)
            break;
    }

    if (selected == kBlendCacheSize)
    {
        selected = 0;
        for (unsigned int index = 1; index < kBlendCacheSize; ++index)
        {
            if (entries[index].lastAccess < entries[selected].lastAccess)
                selected = index;
        }

        unsigned int tableSize = static_cast<unsigned int>(format);
        switch (tableFormat)
        {
        case IndexedBlend: tableSize = kIndexedBlendTableSize; break;
        case Rgb555Blend: tableSize = kRgb555BlendTableSize; break;
        case ChannelBlend:
        case AlternateChannelBlend: tableSize = kChannelBlendTableSize; break;
        case Rgb565Blend: tableSize = kRgb565BlendTableSize; break;
        }

        BlendTableCacheEntry& entry = entries[selected];
        CPtrPool* pool = GetMemoryPool();
        entry.table = entry.table ? pool->Reallocate(entry.table, tableSize) : pool->Allocate(tableSize);
        switch (tableFormat)
        {
        case IndexedBlend:
            BuildIndexedColorBlendTable(static_cast<unsigned char*>(entry.table), color, palette);
            break;
        case Rgb555Blend:
            Build555ColorBlendTable(static_cast<unsigned short*>(entry.table), color);
            break;
        case ChannelBlend:
        case AlternateChannelBlend:
            BuildColorChannelBlendTables(static_cast<unsigned char*>(entry.table), color);
            break;
        case Rgb565Blend:
            Build565ColorBlendTable(static_cast<unsigned short*>(entry.table), color);
            break;
        }
        entry.lastAccess = ++accessCounter;
        lastColor = PackColor(color);
        SetCachedColor(entry, lastColor);
        lastFormat = static_cast<short>(format);
        entry.format = lastFormat;
        lastTable = entry.table;
        return entry.table;
    }

    entries[selected].lastAccess = ++accessCounter;
    lastFormat = tableFormat;
    lastColor = PackColor(color);
    lastTable = entries[selected].table;
    return lastTable;
}

void __stdcall BuildIndexedColorBlendTable(unsigned char* destination, const unsigned char* color, CPalette* palette)
{
    if (palette->colorIndexLookupHandle == 0)
    {
        palette->BuildColorIndexLookup();
    }

    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(palette->colorsHandle));
    const unsigned char* lookup =
        static_cast<const unsigned char*>(LockMemory(palette->colorIndexLookupHandle));
    const int targetRed = color[0];
    const int targetGreen = color[1];
    const int targetBlue = color[2];

    for (unsigned int row = 0; row < palette->colorCount; ++row)
    {
        const int red = colors[row] & 0xff;
        const int green = (colors[row] >> 8) & 0xff;
        const int blue = (colors[row] >> 16) & 0xff;
        const int redStep = (targetRed - red) * 32;
        const int greenStep = (targetGreen - green) * 32;
        const int blueStep = (targetBlue - blue) * 1024;
        int redOffset = 0;
        int greenOffset = 0;
        int blueOffset = 0;

        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            const int lookupIndex = ((redOffset / kBlendDivisor + red * 32 + 16) >> 5)
                                  | ((blueOffset / kBlendDivisor + blue * 1024 + 512) & kLookupBlueMask)
                                  | ((greenOffset / kBlendDivisor + green * 32 + 16) & kLookupGreenMask);
            destination[row * kBlendLevelCount + level] = lookup[lookupIndex >> 3];
            redOffset += redStep;
            greenOffset += greenStep;
            blueOffset += blueStep;
        }
    }

    UnlockMemory(palette->colorsHandle);
    UnlockMemory(palette->colorIndexLookupHandle);
}

void __stdcall BuildColorChannelBlendTables(unsigned char* tables, const unsigned char* color)
{
    for (int channel = 2; channel >= 0; --channel)
    {
        const int targetStep = color[channel] * kBlendScale;
        int rowStart = 0;
        int valueStep = 0;
        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            int blend = rowStart;
            for (int value = 0; value < kChannelValueCount; ++value)
            {
                *tables++ = static_cast<unsigned char>(
                    (blend / kBlendDivisor + value * kBlendScale + kBlendRounding) / kBlendScale);
                blend += valueStep;
            }
            valueStep -= kBlendScale;
            rowStart += targetStep;
        }
    }
}

void __stdcall Build555ColorBlendTable(unsigned short* table, const unsigned char* color)
{
    int blueStep = (color[2] >> 3) * kBlendScale;
    for (int blue = 0; blue < kFiveBitValueCount; ++blue)
    {
        int blueOffset = 0;
        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            *table++ = static_cast<unsigned short>(
                ((blueOffset / kBlendDivisor + blue * kBlendScale + kBlendRounding) / kBlendScale) << 10);
            blueOffset += blueStep;
        }
        blueStep -= kBlendScale;
    }

    const int targetGreen = (color[1] & kUpperFiveChannelBits) * 4;
    const int targetRed = color[0] >> 3;
    for (int index = 0; index < kFiveBitValueCount * kFiveBitValueCount; ++index)
    {
        const int redBase = (index & kFiveBitMask) * kBlendScale;
        const int greenBase = index & kRgb555GreenMask;
        const int redStep = (targetRed - (index & kFiveBitMask)) * kBlendScale;
        const int greenStep = targetGreen - greenBase;
        int redOffset = 0;
        int greenOffset = 0;
        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            *table++ = static_cast<unsigned short>(
                ((greenOffset / kBlendDivisor + greenBase + 16) & kRgb555GreenMask)
                | ((redOffset / kBlendDivisor + redBase + kBlendRounding) / kBlendScale));
            redOffset += redStep;
            greenOffset += greenStep;
        }
    }
}

void __stdcall Build565ColorBlendTable(unsigned short* table, const unsigned char* color)
{
    const int targetBlue = color[2] >> 3;
    for (int blue = 0; blue < kFiveBitValueCount; ++blue)
    {
        int blueOffset = 0;
        const int blueStep = (targetBlue - blue) * kBlendScale;
        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            *table++ = static_cast<unsigned short>(
                ((blueOffset / kBlendDivisor + blue * kBlendScale + kBlendRounding) / kBlendScale) << 11);
            blueOffset += blueStep;
        }
    }

    const int targetGreen = (color[1] & kUpperSixChannelBits) * 8;
    const int targetRed = color[0] >> 3;
    for (int index = 0; index < kFiveBitValueCount * 64; ++index)
    {
        const int red = index & kFiveBitMask;
        const int green = index & kRgb565GreenMask;
        const int redStep = (targetRed - red) * kBlendScale;
        const int greenStep = targetGreen - green;
        int redOffset = 0;
        int greenOffset = 0;
        for (int level = 0; level < kBlendLevelCount; ++level)
        {
            *table++ = static_cast<unsigned short>(
                ((redOffset / kBlendDivisor + red * kBlendScale + kBlendRounding) / kBlendScale)
                | ((greenOffset / kBlendDivisor + green + 16) & kRgb565GreenMask));
            redOffset += redStep;
            greenOffset += greenStep;
        }
    }
}

void InitializeBlendTableCache()
{
    if (!g_blendTableCache)
    {
        g_blendTableCache = new BlendTableCache;
    }
}

void DestroyBlendTableCache()
{
    BlendTableCache* cache = g_blendTableCache;
    if (!cache)
    {
        return;
    }

    cache->ReleaseTables();
    delete cache;
    g_blendTableCache = nullptr;
}

int ConvertBgrToHsv(void* hsvOutput, const void* bgrInput)
{
    HsvComponents* hsv = static_cast<HsvComponents*>(hsvOutput);
    const RGBQUAD* bgr = static_cast<const RGBQUAD*>(bgrInput);
    const unsigned short maximum = stl::max(bgr->rgbRed, stl::max(bgr->rgbGreen, bgr->rgbBlue));
    const unsigned short minimum = stl::min(bgr->rgbRed, stl::min(bgr->rgbGreen, bgr->rgbBlue));
    const unsigned short delta = maximum - minimum;
    hsv->value = static_cast<unsigned short>(maximum << 4);
    hsv->saturation = maximum ? static_cast<unsigned short>((delta * kHsvUnit) / maximum) : 0;
    if (hsv->saturation == 0)
    {
        hsv->hue = static_cast<unsigned short>(-1);
        return 0;
    }

    int hue;
    if (bgr->rgbRed == maximum)
    {
        hue = (static_cast<int>(bgr->rgbGreen) - bgr->rgbBlue) * static_cast<int>(kHueSector) / delta;
        if (bgr->rgbGreen < bgr->rgbBlue)
        {
            hue += kHsvUnit;
        }
    }
    else if (bgr->rgbGreen == maximum)
    {
        hue = (static_cast<int>(bgr->rgbBlue) - bgr->rgbRed) * static_cast<int>(kHueSector) / delta
            + 2 * kHueSector;
    }
    else
    {
        hue = (static_cast<int>(bgr->rgbRed) - bgr->rgbGreen) * static_cast<int>(kHueSector) / delta
            + 4 * kHueSector;
    }
    hsv->hue = static_cast<unsigned short>(hue);
    return hue;
}

void ConvertHsvToBgr(void* bgrOutput, const void* hsvInput)
{
    RGBQUAD* bgr = static_cast<RGBQUAD*>(bgrOutput);
    const HsvComponents* hsv = static_cast<const HsvComponents*>(hsvInput);
    bgr->rgbReserved = 0;
    const unsigned int saturation = hsv->saturation;
    if (saturation == 0)
    {
        const unsigned char gray = static_cast<unsigned char>(hsv->value >> 4);
        bgr->rgbBlue = gray;
        bgr->rgbGreen = gray;
        bgr->rgbRed = gray;
        return;
    }

    const unsigned int hue = hsv->hue;
    const unsigned int sector = hue / kHueSector;
    const unsigned int fraction = ((hue % kHueSector) * saturation) / kHueSector;
    const unsigned int value = hsv->value;
    const unsigned char maximum = static_cast<unsigned char>(value >> 4);
    const unsigned char minimum = static_cast<unsigned char>(((kHsvUnit - saturation) * value) >> 16);
    const unsigned char rising = static_cast<unsigned char>(((fraction - saturation + kHsvUnit) * value) >> 16);
    const unsigned char falling = static_cast<unsigned char>(((kHsvUnit - fraction) * value) >> 16);

    switch (sector)
    {
    case 0:
        bgr->rgbRed = maximum;
        bgr->rgbGreen = rising;
        bgr->rgbBlue = minimum;
        break;
    case 1:
        bgr->rgbRed = falling;
        bgr->rgbGreen = maximum;
        bgr->rgbBlue = minimum;
        break;
    case 2:
        bgr->rgbRed = minimum;
        bgr->rgbGreen = maximum;
        bgr->rgbBlue = rising;
        break;
    case 3:
        bgr->rgbGreen = falling;
        bgr->rgbRed = minimum;
        bgr->rgbBlue = maximum;
        break;
    case 4:
        bgr->rgbRed = rising;
        bgr->rgbGreen = minimum;
        bgr->rgbBlue = maximum;
        break;
    case 5:
        bgr->rgbRed = maximum;
        bgr->rgbGreen = minimum;
        bgr->rgbBlue = falling;
        break;
    }
}

const char* CPalette::GetClassName()
{
    return g_paletteClassName;
}

void* CPalette::CastTo(const char* className)
{
    if (className == g_paletteClassName)
        return this;
    return CObject::CastTo(className);
}

CPalette::CPalette()
    : colorsHandle(0), colorCount(0), colorIndexLookupHandle(0), colorCandidateBucketsHandle(0),
      rgb555ColorsHandle(0), rgb565ColorsHandle(0)
{
}

CPalette::CPalette(const CPalette* source)
    : colorsHandle(0), colorCount(0), colorIndexLookupHandle(0), colorCandidateBucketsHandle(0),
      rgb555ColorsHandle(0), rgb565ColorsHandle(0)
{
    if (Resize(source->colorCount))
        return;

    void* sourceColors = LockMemory(source->colorsHandle);
    void* destinationColors = LockMemory(colorsHandle);
    if (sourceColors)
    {
        if (destinationColors)
            MoveMemory(destinationColors, sourceColors, colorCount * sizeof(unsigned int));
        UnlockMemory(source->colorsHandle);
    }
    if (destinationColors)
        UnlockMemory(colorsHandle);
}

CPalette::~CPalette()
{
    if (colorsHandle)
        FreeMemoryHandle(colorsHandle);
    FreePaletteTable(colorIndexLookupHandle);
    FreePaletteTable(colorCandidateBucketsHandle);
    FreePaletteTable(rgb555ColorsHandle);
    FreePaletteTable(rgb565ColorsHandle);
}

unsigned int CPalette::Resize(int newColorCount)
{
    if (colorCount == static_cast<unsigned int>(newColorCount))
        return 0;

    if (colorsHandle)
        FreeMemoryHandle(colorsHandle);
    FreePaletteTable(colorIndexLookupHandle);
    FreePaletteTable(colorCandidateBucketsHandle);
    FreePaletteTable(rgb555ColorsHandle);
    colorsHandle = AllocateMemoryHandle(static_cast<unsigned int>(newColorCount) * sizeof(unsigned int));
    colorCount = newColorCount;
    return colorsHandle ? 0 : reinterpret_cast<unsigned int>(g_paletteResizeError);
}

const char* CPalette::GetColor(unsigned int index, unsigned int* color)
{
    if (index >= colorCount)
        return g_paletteIndexOutOfRangeError;
    if (!colorsHandle)
        return g_variantSelectionError;

    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
    *color = colors[index];
    UnlockMemory(colorsHandle);
    return nullptr;
}

const char* CPalette::SetColor(unsigned int index, const unsigned int* color)
{
    if (index >= colorCount)
        return g_paletteIndexOutOfRangeError;
    if (!colorsHandle)
        return g_variantSelectionError;

    unsigned int* colors = static_cast<unsigned int*>(LockMemory(colorsHandle));
    colors[index] = *color;
    UnlockMemory(colorsHandle);
    return nullptr;
}

void FindNearestColor(const unsigned int* colors, int count, const unsigned int* target,
                      int* bestIndex, short* bestDistance)
{
    const RGBQUAD* targetColor = reinterpret_cast<const RGBQUAD*>(target);
    unsigned int remaining = static_cast<unsigned int>(count);
    do
    {
        const RGBQUAD* color = reinterpret_cast<const RGBQUAD*>(colors);
        const int index = static_cast<int>(static_cast<unsigned int>(count) - remaining);
        UpdateNearestColor(*color, *targetColor, index, bestIndex, bestDistance);
        ++colors;
        --remaining;
    }
    while (remaining != 0);
}

int CPalette::FindNearestColor(const unsigned char* color, unsigned int* resultIndex)
{
    short bestDistance = 32000;
    const unsigned int* targetColor = reinterpret_cast<const unsigned int*>(color);
    int* selected = reinterpret_cast<int*>(resultIndex);
    if (colorCandidateBucketsHandle)
    {
        unsigned int* buckets = static_cast<unsigned int*>(LockMemory(colorCandidateBucketsHandle));
        const unsigned int bucket = (color[0] >> 5) + ((color[1] & 0xe0) >> 2) + (color[2] & 0xe0) * 2;
        const unsigned int start = buckets[bucket];
        const unsigned int* candidates = GetBucketColors(buckets, bucket);
        const unsigned int count = (buckets[bucket + 1] - start) / sizeof(unsigned int);
        ::FindNearestColor(candidates, count, targetColor, selected, &bestDistance);
        *resultIndex = candidates[*resultIndex] >> 24;
        UnlockMemory(colorCandidateBucketsHandle);
    }
    else if (colorsHandle)
    {
        const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
        ::FindNearestColor(colors, colorCount, targetColor, selected, &bestDistance);
        UnlockMemory(colorsHandle);
    }
    return 0;
}

const char* CPalette::FindNearestColorInRange(
    const unsigned char* color, unsigned int first, unsigned int last, int* resultIndex, short* bestDistance)
{
    if (first >= colorCount)
        return kFontRangeOutOfBoundsError;
    if (last >= colorCount)
        last = colorCount - 1;
    if (last < first)
        return g_invalidCompressionArgumentError;
    if (!colorsHandle)
        return nullptr;

    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
    int relativeIndex = -1;
    ::FindNearestColor(colors + first, static_cast<int>(last - first + 1),
        reinterpret_cast<const unsigned int*>(color), &relativeIndex, bestDistance);
    if (relativeIndex != -1)
        *resultIndex = static_cast<int>(first + relativeIndex);
    UnlockMemory(colorsHandle);
    return nullptr;
}

int CollectColorCubeCandidates(unsigned int* output, short red, short green, short blue,
                               const unsigned int* colors, unsigned int count, int* distances)
{
    int minimumUpperDistance = 0x7fffffff;
    for (unsigned int index = 0; index < count; ++index)
    {
        const int differences[] =
        {
            static_cast<int>((colors[index] >> 16) & 0xff) - red,
            static_cast<int>((colors[index] >> 8) & 0xff) - green,
            static_cast<int>(colors[index] & 0xff) - blue
        };
        int lowerDistance = 0;
        int upperDistance = 0;
        for (int channel = 0; channel < 3; ++channel)
        {
            int channelLower;
            int channelUpper;
            GetColorCubeBounds(differences[channel], channelLower, channelUpper);
            lowerDistance = stl::max(lowerDistance, channelLower);
            upperDistance = stl::max(upperDistance, channelUpper);
        }
        distances[index] = lowerDistance;
        minimumUpperDistance = stl::min(minimumUpperDistance, upperDistance);
    }

    int outputCount = 0;
    for (unsigned int index = 0; index < count; ++index)
    {
        if (distances[index] < minimumUpperDistance)
        {
            output[outputCount++] = (colors[index] & 0x00ffffffu)
                                 | (static_cast<unsigned int>(static_cast<unsigned char>(index)) << 24);
        }
    }
    return outputCount;
}

const char* CPalette::BuildColorIndexLookup()
{
    if (!colorsHandle)
        return g_variantSelectionError;
    if (colorIndexLookupHandle)
        FreeMemoryHandle(colorIndexLookupHandle);
    colorIndexLookupHandle = AllocateMemoryHandle(kLookupSize);
    if (!colorIndexLookupHandle)
        return g_outOfMemoryError;

    unsigned char* lookup = static_cast<unsigned char*>(LockMemory(colorIndexLookupHandle));
    unsigned int* candidates = nullptr;
    int* distances = nullptr;
    const unsigned int* colors = nullptr;
    unsigned int* buckets = nullptr;
    if (colorCandidateBucketsHandle)
    {
        buckets = static_cast<unsigned int*>(LockMemory(colorCandidateBucketsHandle));
    }
    else
    {
        candidates = static_cast<unsigned int*>(GetMemoryPool()->Allocate(colorCount * sizeof(unsigned int)));
        distances = static_cast<int*>(GetMemoryPool()->Allocate(colorCount * sizeof(int)));
        if (!candidates || !distances)
        {
            if (candidates || distances)
                GetMemoryPool()->Free(candidates ? static_cast<void*>(candidates) : static_cast<void*>(distances));
            FreePaletteTable(colorIndexLookupHandle);
            return g_outOfMemoryError;
        }
        colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
    }

    unsigned int bucket = 0;
    int selected;
    for (int blue = 0; blue < 256; blue += kColorCubeStep)
    {
        for (int green = 0; green < 256; green += kColorCubeStep)
        {
            for (int red = 0; red < 256; red += kColorCubeStep)
            {
                unsigned int candidateCount;
                if (colorCandidateBucketsHandle)
                {
                    candidates = GetBucketColors(buckets, bucket);
                    candidateCount = (buckets[bucket + 1] - buckets[bucket]) / sizeof(unsigned int);
                    ++bucket;
                }
                else
                {
                    candidateCount = CollectColorCubeCandidates(
                        candidates, blue, green, red, colors, colorCount, distances);
                }

                for (int blueStep = 0; blueStep < 4; ++blueStep)
                {
                    for (int greenStep = 0; greenStep < 4; ++greenStep)
                    {
                        for (int redStep = 0; redStep < 4; ++redStep)
                        {
                            const unsigned int color = (red + redStep * 8) | ((green + greenStep * 8) << 8)
                                | ((blue + blueStep * 8) << 16);
                            short bestDistance = 32767;
                            ::FindNearestColor(candidates, candidateCount, &color, &selected, &bestDistance);
                            const unsigned int lookupIndex = (blue / 8 + blueStep) * kLookupChannelSize
                                * kLookupChannelSize + (green / 8 + greenStep) * kLookupChannelSize + red / 8 + redStep;
                            lookup[lookupIndex] = static_cast<unsigned char>(candidates[selected] >> 24);
                        }
                    }
                }
            }
        }
    }

    if (!colorCandidateBucketsHandle)
    {
        UnlockMemory(colorsHandle);
        GetMemoryPool()->Free(candidates);
        GetMemoryPool()->Free(distances);
    }
    else
    {
        UnlockMemory(colorCandidateBucketsHandle);
    }
    UnlockMemory(colorIndexLookupHandle);
    return nullptr;
}

const char* CPalette::BuildColorCandidateBuckets()
{
    if (!colorsHandle)
        return g_variantSelectionError;
    if (colorCandidateBucketsHandle)
        FreeMemoryHandle(colorCandidateBucketsHandle);
    colorCandidateBucketsHandle = AllocateMemoryHandle(kInitialBucketCapacity);
    if (!colorCandidateBucketsHandle)
        return g_outOfMemoryError;

    int* distances = static_cast<int*>(GetMemoryPool()->Allocate(colorCount * sizeof(int)));
    if (!distances)
    {
        FreePaletteTable(colorCandidateBucketsHandle);
        return g_outOfMemoryError;
    }

    unsigned int* buckets = static_cast<unsigned int*>(LockMemory(colorCandidateBucketsHandle));
    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
    unsigned int capacity = kInitialBucketCapacity;
    unsigned int usedBytes = kBucketOffsetCount * sizeof(unsigned int);
    unsigned int bucket = 0;
    for (int blue = 0; blue < 256; blue += kColorCubeStep)
    {
        for (int green = 0; green < 256; green += kColorCubeStep)
        {
            for (int red = 0; red < 256; red += kColorCubeStep)
            {
                buckets[bucket] = usedBytes;
                if (static_cast<int>((capacity - usedBytes) & ~3u) < kMaximumBucketBytes)
                {
                    const unsigned int expandedCapacity = capacity + kBucketGrowth;
                    const unsigned int expandedHandle = AllocateMemoryHandle(expandedCapacity);
                    if (!expandedHandle)
                        goto allocationFailure;
                    unsigned int* expandedBuckets = static_cast<unsigned int*>(LockMemory(expandedHandle));
                    if (!expandedBuckets)
                    {
                        FreeMemoryHandle(expandedHandle);
                        goto allocationFailure;
                    }
                    CopyMemory(expandedBuckets, buckets, capacity);
                    UnlockMemory(colorCandidateBucketsHandle);
                    FreeMemoryHandle(colorCandidateBucketsHandle);
                    colorCandidateBucketsHandle = expandedHandle;
                    usedBytes = expandedBuckets[bucket];
                    capacity = expandedCapacity;
                    buckets = expandedBuckets;
                }
                const int candidateCount = CollectColorCubeCandidates(
                    GetPackedColors(buckets, usedBytes), blue, green, red, colors, colorCount, distances);
                ++bucket;
                usedBytes += static_cast<unsigned int>(candidateCount) * sizeof(unsigned int);
            }
        }
    }

    {
        buckets[bucket] = usedBytes;
        UnlockMemory(colorsHandle);
        UnlockMemory(colorCandidateBucketsHandle);
        ReallocateMemoryHandle(colorCandidateBucketsHandle, usedBytes);
        GetMemoryPool()->Free(distances);
        return nullptr;
    }

allocationFailure:
    UnlockMemory(colorCandidateBucketsHandle);
    FreePaletteTable(colorCandidateBucketsHandle);
    GetMemoryPool()->Free(distances);
    return g_outOfMemoryError;
}

const char* CPalette::BuildRgb555Colors()
{
    if (!rgb555ColorsHandle)
        rgb555ColorsHandle = AllocateMemoryHandle(colorCount * sizeof(unsigned short));
    if (!rgb555ColorsHandle || !colorsHandle)
        return g_variantSelectionError;

    unsigned short* converted = static_cast<unsigned short*>(LockMemory(rgb555ColorsHandle));
    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(colorsHandle));
    for (unsigned int index = 0; index < colorCount; ++index)
    {
        const unsigned int color = colors[index];
        converted[index] = static_cast<unsigned short>(
            ((color >> 19) & 31) << 10 | ((color >> 11) & 31) << 5 | ((color >> 3) & 31));
    }
    UnlockMemory(rgb555ColorsHandle);
    UnlockMemory(colorsHandle);
    return nullptr;
}

const char* CPalette::BuildRgb565Colors()
{
    if (rgb565ColorsHandle == 0)
    {
        rgb565ColorsHandle = AllocateMemoryHandle(colorCount * sizeof(unsigned short));
    }

    if (rgb565ColorsHandle == 0 || colorsHandle == 0)
    {
        return g_variantSelectionError;
    }

    unsigned short* destination = static_cast<unsigned short*>(LockMemory(rgb565ColorsHandle));
    const RGBQUAD* source = static_cast<const RGBQUAD*>(LockMemory(colorsHandle));

    for (unsigned int colorIndex = 0; colorIndex < colorCount; ++colorIndex)
    {
        destination[colorIndex] = PackRgb565(source[colorIndex]);
    }

    UnlockMemory(rgb565ColorsHandle);
    UnlockMemory(colorsHandle);
    return nullptr;
}

void BuildPaletteTranslation(unsigned char* translation, CPalette* sourcePalette, CPalette* destinationPalette,
                             int first, int last)
{
    const unsigned char* colors = static_cast<const unsigned char*>(LockMemory(sourcePalette->colorsHandle));
    LockMemory(destinationPalette->colorsHandle);
    const unsigned int count = stl::min(sourcePalette->colorCount, 256u);
    unsigned int nearestIndex;
    if (first == 0 && static_cast<unsigned int>(last) == sourcePalette->colorCount - 1)
    {
        for (unsigned int index = 0; index < count; ++index)
        {
            destinationPalette->FindNearestColor(&colors[index * sizeof(unsigned int)], &nearestIndex);
            translation[index] = static_cast<unsigned char>(nearestIndex);
        }
    }
    else
    {
        for (unsigned int index = 0; index < count; ++index)
        {
            short bestDistance = kInitialPaletteDistance;
            int rangeIndex;
            destinationPalette->FindNearestColorInRange(
                &colors[index * sizeof(unsigned int)], first, last, &rangeIndex, &bestDistance);
            nearestIndex = static_cast<unsigned int>(rangeIndex);
            translation[index] = static_cast<unsigned char>(nearestIndex);
        }
    }
    UnlockMemory(destinationPalette->colorsHandle);
    UnlockMemory(sourcePalette->colorsHandle);
}

void BuildRgb555SaturationValuePalette(unsigned int color, unsigned short* destination)
{
    RGBQUAD expanded;
    expanded.rgbBlue = static_cast<unsigned char>((color & kFiveBitMask) << 3);
    expanded.rgbGreen = static_cast<unsigned char>((color & kRgb555GreenMask) >> 2);
    expanded.rgbRed = static_cast<unsigned char>((color & kRgb555BlueMask) >> 7);
    expanded.rgbReserved = static_cast<unsigned char>(color >> 24);
    HsvComponents base;
    ConvertBgrToHsv(&base, &expanded);

    HsvComponents adjusted;
    RGBQUAD converted;
    for (int valueStep = 0; valueStep < kHsvPaletteSpan; valueStep += kHsvPaletteStep)
    {
        const int valueScale = valueStep / kBlendDivisor + kHsvPaletteMinimum;
        for (int saturationStep = 0; saturationStep < kHsvPaletteSpan; saturationStep += kHsvPaletteStep)
        {
            adjusted.value = static_cast<unsigned short>((base.value * valueScale) / kHsvUnit);
            adjusted.hue = base.hue;
            adjusted.saturation = static_cast<unsigned short>(
                (base.saturation * (saturationStep / kBlendDivisor + kHsvPaletteMinimum)) / kHsvUnit);
            ConvertHsvToBgr(&converted, &adjusted);
            *destination++ = static_cast<unsigned short>(
                ((converted.rgbRed & kUpperFiveChannelBits) << 7)
                | ((converted.rgbGreen & kUpperFiveChannelBits) << 2)
                | (converted.rgbBlue >> 3));
        }
    }
}

unsigned char QuantizeHsvSaturationValue(const HsvComponents* components)
{
    const int saturation = ClampHsvPaletteComponent(components->saturation);
    const int value = ClampHsvPaletteComponent(components->value);
    return static_cast<unsigned char>(((value - kHsvPaletteMinimum) / kHsvQuantizationStep << 3)
                                   | ((saturation - kHsvPaletteMinimum) / kHsvQuantizationStep));
}
