#include "graphics/PixelBlitter.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "graphics/Palette.h"
#include "resource/HPFileSystem.h"

#include "stl/algorithm.h"

namespace
{
const int kNoTransparentIndex = -1;
const unsigned int kNoColorKey = 0xffffffffu;
const unsigned int kBgr24Mask = 0x00ffffffu;
const unsigned int kFiveBitChannelMask = 0x1fu;
const unsigned int kExpandedFiveBitChannelMask = 0xf8u;
const unsigned int kRgb555UpperChannelsMask = 0xffe0u;
const unsigned int kRgb555GreenLowBit = 0x20u;
const unsigned int kRgb565ShiftedUpperChannelsMask = 0x7fe0u;
const unsigned int kPaletteSize = 256;

const unsigned char* const kBuildPaletteTranslation =
    reinterpret_cast<const unsigned char*>(-1);

template <typename Pixel>
static Pixel* AdvancePixelBytes(Pixel* pixels, int byteCount)
{
    return reinterpret_cast<Pixel*>(reinterpret_cast<unsigned char*>(pixels) + byteCount);
}

template <typename Pixel>
static const Pixel* AdvancePixelBytes(const Pixel* pixels, int byteCount)
{
    return reinterpret_cast<const Pixel*>(reinterpret_cast<const unsigned char*>(pixels) + byteCount);
}

void WriteBgr24(unsigned char* destination, unsigned int color)
{
    destination[0] = static_cast<unsigned char>(color);
    destination[1] = static_cast<unsigned char>(color >> 8);
    destination[2] = static_cast<unsigned char>(color >> 16);
}

unsigned int ReadBgr24(const unsigned char* source)
{
    return source[0] | (static_cast<unsigned int>(source[1]) << 8) |
        (static_cast<unsigned int>(source[2]) << 16);
}

void WritePixel16(unsigned char* destination, unsigned short pixel)
{
    destination[0] = static_cast<unsigned char>(pixel);
    destination[1] = static_cast<unsigned char>(pixel >> 8);
}

unsigned short PackRgb555(unsigned int blue, unsigned int green, unsigned int red)
{
    return static_cast<unsigned short>(
        ((red & kExpandedFiveBitChannelMask) << 7) |
        ((green & kExpandedFiveBitChannelMask) << 2) | (blue >> 3));
}

const unsigned int NoTransparentColor = 0xffffffffu;
const unsigned int Rgb24Mask = 0x00ffffffu;

template <class Pixel>
static Pixel* AdvanceBlitRow(Pixel* pixels, int byteCount)
{
    return reinterpret_cast<Pixel*>(reinterpret_cast<unsigned char*>(pixels) + byteCount);
}

template <class Pixel>
static const Pixel* AdvanceBlitRow(const Pixel* pixels, int byteCount)
{
    return reinterpret_cast<const Pixel*>(reinterpret_cast<const unsigned char*>(pixels) + byteCount);
}

unsigned short PackRgb565(const unsigned char* pixel)
{
    return static_cast<unsigned short>(((pixel[2] & 0xf8u) << 8)
        | ((pixel[1] & 0xfcu) << 3) | (pixel[0] >> 3));
}

unsigned short PackRgb444(const unsigned char* pixel)
{
    return static_cast<unsigned short>(((pixel[2] & 0xf0u) << 4)
        | (pixel[1] & 0xf0u) | (pixel[0] >> 4));
}

unsigned int Bgr24ToRgb555Index(const unsigned char* pixel)
{
    return ((pixel[2] >> 3) << 10) | ((pixel[1] >> 3) << 5) | (pixel[0] >> 3);
}
}

int BlitIndexed8(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    int transparentColor, const unsigned char* translation, CPalette* sourcePalette, CPalette* destinationPalette)
{
    if (width == 0 || height == 0)
        return 0;

    unsigned char localTranslation[kPaletteSize];
    if (translation == kBuildPaletteTranslation)
    {
        translation = localTranslation;
        BuildPaletteTranslation(localTranslation, sourcePalette, destinationPalette, 0, kPaletteSize - 1);
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width);
    const int destinationSkip = destinationPitch - static_cast<short>(width);
    const bool transparent = transparentColor != kNoTransparentIndex;
    const unsigned char key = static_cast<unsigned char>(transparentColor);

    for (unsigned int row = 0; row < height; ++row)
    {
        unsigned int column = 0;
        if (!transparent || !translation)
        {
            for (; column + 4 <= width; column += 4)
            {
                unsigned char pixels[4];
                stl::copy(source, source + 4, pixels);
                if (translation)
                {
                    for (unsigned int channel = 0; channel < 4; ++channel)
                        pixels[channel] = translation[pixels[channel]];
                }
                else if (transparent)
                {
                    for (unsigned int channel = 0; channel < 4; ++channel)
                    {
                        if (pixels[channel] == key)
                            pixels[channel] = destination[channel];
                    }
                }
                stl::copy(pixels, pixels + 4, destination);
                source += 4;
                destination += 4;
            }
        }

        for (; column < width; ++column)
        {
            const unsigned char pixel = *source++;
            if (!transparent || pixel != key)
                *destination = translation ? translation[pixel] : pixel;
            ++destination;
        }

        source += sourceSkip;
        destination += destinationSkip;
    }
    return 0;
}

int Blit16(const unsigned short* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey)
{
    if (width == 0 || height == 0)
        return 0;

    if (colorKey == kNoColorKey)
    {
        const unsigned int rowBytes = static_cast<unsigned int>(static_cast<short>(width) * 2);
        for (unsigned int row = 0; row < height; ++row)
        {
            const unsigned char* sourceBytes = reinterpret_cast<const unsigned char*>(source);
            unsigned char* destinationBytes = reinterpret_cast<unsigned char*>(destination);
            stl::copy(sourceBytes, sourceBytes + rowBytes, destinationBytes);
            source = AdvancePixelBytes(source, sourcePitch);
            destination = AdvancePixelBytes(destination, destinationPitch);
        }
        return 0;
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 2;
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    const unsigned short transparent = static_cast<unsigned short>(colorKey);
    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned short pixel = *source++;
            if (pixel != transparent)
                *destination = pixel;
            ++destination;
        }
        source = AdvancePixelBytes(source, sourceSkip);
        destination = AdvancePixelBytes(destination, destinationSkip);
    }
    return 0;
}

int BlitRgb555ToRgb565(const unsigned short* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, short width, short height, int transparentColor)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - width * 2;
    const int destinationSkip = destinationPitch - width * 2;
    for (unsigned int row = 0; row < static_cast<unsigned short>(height); ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            const unsigned short pixel = *source++;
            if (transparentColor == kNoTransparentIndex || pixel != static_cast<unsigned short>(transparentColor))
            {
                *destination = static_cast<unsigned short>(
                    (pixel & kRgb555UpperChannelsMask) + pixel + (pixel & kRgb555GreenLowBit));
            }
            ++destination;
        }
        source = AdvancePixelBytes(source, sourceSkip);
        destination = AdvancePixelBytes(destination, destinationSkip);
    }
    return 0;
}

int BlitRgb565ToRgb555(const unsigned short* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, short width, short height, int transparentColor)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - width * 2;
    const int destinationSkip = destinationPitch - width * 2;
    for (unsigned int row = 0; row < static_cast<unsigned short>(height); ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            const unsigned short pixel = *source++;
            if (transparentColor == kNoTransparentIndex || pixel != static_cast<unsigned short>(transparentColor))
            {
                *destination = static_cast<unsigned short>(
                    ((pixel >> 1) & kRgb565ShiftedUpperChannelsMask) + (pixel & kFiveBitChannelMask));
            }
            ++destination;
        }
        source = AdvancePixelBytes(source, sourceSkip);
        destination = AdvancePixelBytes(destination, destinationSkip);
    }
    return 0;
}

int BlitRgb555ToBgr24(const unsigned short* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, int colorKey)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 2;
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 3;
    const unsigned int rowSkipHighBits = static_cast<unsigned int>(sourceSkip) & 0xffff0000u;
    const unsigned int comparisonKey = rowSkipHighBits | static_cast<unsigned short>(colorKey);

    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned int pixel = *source++;
            if (colorKey == kNoTransparentIndex || pixel != comparisonKey)
            {
                destination[0] = static_cast<unsigned char>(pixel << 3);
                destination[1] = static_cast<unsigned char>((pixel >> 2) & kExpandedFiveBitChannelMask);
                destination[2] = static_cast<unsigned char>((pixel >> 10) << 3);
            }
            destination += 3;
        }
        source = AdvancePixelBytes(source, sourceSkip);
        destination += destinationSkip;
    }
    return 0;
}

int BlitBgr24(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey)
{
    if (width == 0 || height == 0)
        return 0;

    const int rowBytes = static_cast<short>(width) * 3;
    if (colorKey == kNoColorKey)
    {
        const unsigned int copyBytes = static_cast<unsigned int>(rowBytes);
        for (unsigned int row = 0; row < height; ++row)
        {
            stl::copy(source, source + copyBytes, destination);
            source += sourcePitch;
            destination += destinationPitch;
        }
        return 0;
    }

    const int sourceSkip = sourcePitch - rowBytes;
    const int destinationSkip = destinationPitch - rowBytes;
    const unsigned int transparent = colorKey & kBgr24Mask;
    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned int pixel = ReadBgr24(source);
            source += 3;
            if (pixel != transparent)
                WriteBgr24(destination, pixel);
            destination += 3;
        }
        source += sourceSkip;
        destination += destinationSkip;
    }
    return 0;
}

const char* BlitIndexed8To16Packed(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, short height,
    int transparentIndex, const unsigned char* remap, CPalette* palette)
{
    if (width == 0 || height == 0 || !palette)
        return g_variantSelectionError;

    if (!palette->rgb555ColorsHandle)
        palette->BuildRgb555Colors();
    if (!palette->rgb555ColorsHandle)
        return g_variantSelectionError;

    const unsigned short* colors = static_cast<const unsigned short*>(LockMemory(palette->rgb555ColorsHandle));
    if (!colors)
        return g_variantSelectionError;

    if (remap)
    {
        for (unsigned int index = 0; index < palette->colorCount; ++index)
            g_remappedPalette16Packed[index] = colors[remap[index]];
        colors = g_remappedPalette16Packed;
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width);
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    if (transparentIndex == kNoTransparentIndex)
    {
        int rowsRemaining = height;
        do
        {
            unsigned int column = 0;
            if (width & 1)
            {
                WritePixel16(destination, colors[*source++]);
                destination += 2;
                ++column;
            }
            for (; column < width; column += 2)
            {
                const unsigned char firstIndex = source[0];
                const unsigned char secondIndex = source[1];
                const unsigned short firstColor = colors[firstIndex];
                const unsigned short secondColor = colors[secondIndex];
                source += 2;
                WritePixel16(destination, firstColor);
                WritePixel16(destination + 2, secondColor);
                destination += 4;
            }
            source += sourceSkip;
            destination += destinationSkip;
        } while (--rowsRemaining > 0);
    }
    else
    {
        const unsigned char key = static_cast<unsigned char>(transparentIndex);
        for (unsigned int row = 0; row < static_cast<unsigned short>(height); ++row)
        {
            for (unsigned int column = 0; column < width; ++column)
            {
                const unsigned char index = *source++;
                if (index != key)
                    WritePixel16(destination, colors[index]);
                destination += 2;
            }
            source += sourceSkip;
            destination += destinationSkip;
        }
    }

    UnlockMemory(palette->rgb555ColorsHandle);
    return 0;
}

const char* BlitIndexed8To16(const unsigned char* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    int transparentIndex, const unsigned char* remap, CPalette* palette)
{
    if (width == 0 || height == 0 || !palette)
        return g_variantSelectionError;

    if (!palette->rgb565ColorsHandle)
        palette->BuildRgb565Colors();
    if (!palette->rgb565ColorsHandle)
        return g_variantSelectionError;

    const unsigned short* colors = static_cast<const unsigned short*>(LockMemory(palette->rgb565ColorsHandle));
    if (!colors)
        return g_variantSelectionError;

    if (remap)
    {
        for (unsigned int index = 0; index < palette->colorCount; ++index)
            g_remappedPalette16[index] = colors[remap[index]];
        colors = g_remappedPalette16;
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width);
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    const bool transparent = transparentIndex != kNoTransparentIndex;
    const unsigned char key = static_cast<unsigned char>(transparentIndex);
    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned char index = *source++;
            if (!transparent || index != key)
                *destination = colors[index];
            ++destination;
        }
        source += sourceSkip;
        destination = AdvancePixelBytes(destination, destinationSkip);
    }

    UnlockMemory(palette->rgb565ColorsHandle);
    return 0;
}

int BlitIndexed8ToBgr24(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    int transparentIndex, const unsigned char* remap, CPalette* palette)
{
    if (width == 0 || height == 0)
        return 0;
    if (!palette->colorsHandle)
        return 0;

    const int sourceSkip = sourcePitch - static_cast<short>(width);
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 3;
    const unsigned int* colors = static_cast<const unsigned int*>(LockMemory(palette->colorsHandle));
    if (remap)
    {
        for (unsigned int index = 0; index < palette->colorCount; ++index)
            g_remappedPalette24[index] = colors[remap[index]];
        colors = g_remappedPalette24;
    }

    const bool transparent = transparentIndex != kNoTransparentIndex;
    const unsigned char key = static_cast<unsigned char>(transparentIndex);
    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned char index = *source++;
            if (!transparent || index != key)
                WriteBgr24(destination, colors[index]);
            destination += 3;
        }
        source += sourceSkip;
        destination += destinationSkip;
    }

    UnlockMemory(palette->colorsHandle);
    return 0;
}

int BlitBgr24ToRgb555(const unsigned char* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 3;
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    const unsigned int key = colorKey & kBgr24Mask;
    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned int red = source[2];
            const unsigned int green = source[1];
            const unsigned int blue = source[0];
            source += 3;
            const unsigned int color = (red << 16) | (green << 8) | blue;
            if (colorKey == kNoColorKey || color != key)
                *destination = PackRgb555(blue, green, red);
            ++destination;
        }
        source += sourceSkip;
        destination = AdvancePixelBytes(destination, destinationSkip);
    }
    return 0;
}

int BlitBgr24ToRgb565(const unsigned char* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    unsigned int transparentColor)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 3;
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    const bool copyAll = transparentColor == NoTransparentColor;
    const unsigned int key = transparentColor & Rgb24Mask;

    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            if (copyAll || ReadBgr24(source) != key)
                *destination = PackRgb565(source);
            source += 3;
            ++destination;
        }
        source += sourceSkip;
        destination = AdvanceBlitRow(destination, destinationSkip);
    }
    return 0;
}

int BlitBgr24ToRgb444(const unsigned char* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    unsigned int colorKey)
{
    if (width == 0 || height == 0)
        return 0;

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 3;
    const int destinationSkip = destinationPitch - static_cast<short>(width) * 2;
    const bool copyAll = colorKey == NoTransparentColor;
    const unsigned int key = colorKey & Rgb24Mask;

    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            if (copyAll || ReadBgr24(source) != key)
                *destination = PackRgb444(source);
            source += 3;
            ++destination;
        }
        source += sourceSkip;
        destination = AdvanceBlitRow(destination, destinationSkip);
    }
    return 0;
}

const char* BlitBgr24ToIndexed8(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    unsigned int colorKey, unsigned int unusedBlitOption, unsigned int unusedExtraBlitOption, CPalette* palette)
{
    if (static_cast<short>(width) <= 0 || static_cast<short>(height) <= 0 || !palette)
        return g_variantSelectionError;

    if (!palette->colorIndexLookupHandle)
    {
        const char* error = palette->BuildColorIndexLookup();
        if (error)
            return error;
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 3;
    const int destinationSkip = destinationPitch - static_cast<short>(width);
    const unsigned char* lookup = static_cast<const unsigned char*>(LockMemory(palette->colorIndexLookupHandle));
    const bool copyAll = colorKey == NoTransparentColor;
    const unsigned int key = colorKey & Rgb24Mask;

    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            if (copyAll || ReadBgr24(source) != key)
                *destination = lookup[Bgr24ToRgb555Index(source)];
            source += 3;
            ++destination;
        }
        source += sourceSkip;
        destination += destinationSkip;
    }

    UnlockMemory(palette->colorIndexLookupHandle);
    return 0;
}

const char* Blit16ToIndexed8(const unsigned short* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, unsigned short width, unsigned short height,
    unsigned int transparentColor, unsigned int unusedBlitOption, unsigned int unusedExtraBlitOption, CPalette* palette)
{
    if (static_cast<short>(width) <= 0 || static_cast<short>(height) <= 0 || !palette)
        return g_variantSelectionError;

    if (!palette->colorIndexLookupHandle)
    {
        const char* error = palette->BuildColorIndexLookup();
        if (error)
            return error;
    }

    const int sourceSkip = sourcePitch - static_cast<short>(width) * 2;
    const int destinationSkip = destinationPitch - static_cast<short>(width);
    const unsigned char* lookup = static_cast<const unsigned char*>(LockMemory(palette->colorIndexLookupHandle));
    const bool copyAll = transparentColor == NoTransparentColor;
    const unsigned short key = static_cast<unsigned short>(transparentColor);

    for (unsigned int row = 0; row < height; ++row)
    {
        for (unsigned int column = 0; column < width; ++column)
        {
            const unsigned short pixel = *source++;
            if (copyAll || pixel != key)
                *destination = lookup[pixel];
            ++destination;
        }
        source = AdvanceBlitRow(source, sourceSkip);
        destination += destinationSkip;
    }

    UnlockMemory(palette->colorIndexLookupHandle);
    return 0;
}

int BlitIndexed8ToXrgb32(const unsigned char* source, unsigned int* destination,
    short sourcePitch, short destinationPitch, short width, short height,
    int transparentIndex, const unsigned char* remap, CPalette* paletteInfo)
{
    if (height == 0 || width == 0)
        return 0;

    const int sourceSkip = sourcePitch - width;
    const int destinationSkip = destinationPitch - width * 4;
    if (!paletteInfo->colorsHandle)
        return 0;

    unsigned int* colors = static_cast<unsigned int*>(LockMemory(paletteInfo->colorsHandle));
    if (remap)
    {
        for (unsigned int index = 0; index < paletteInfo->colorCount; ++index)
            g_remappedPalette32[index] = colors[remap[index]];
        colors = g_remappedPalette32;
    }

    const bool copyAll = transparentIndex == -1;
    const unsigned char key = static_cast<unsigned char>(transparentIndex);
    for (unsigned int row = 0; row < static_cast<unsigned short>(height); ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            if (copyAll || *source != key)
                *destination = colors[*source] & Rgb24Mask;
            ++source;
            ++destination;
        }
        destination = AdvanceBlitRow(destination, destinationSkip);
        source += sourceSkip;
    }

    UnlockMemory(paletteInfo->colorsHandle);
    return 0;
}

int Blit16To32(const unsigned short* source, unsigned int* destination,
    short sourcePitch, short destinationPitch, short width, unsigned short height, unsigned int colorKey)
{
    if (height == 0 || width == 0)
        return 0;

    const int sourceSkip = sourcePitch - width * 2;
    const int destinationSkip = destinationPitch - width * 4;

    for (unsigned int row = 0; row < height; ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            const unsigned int pixel = *source++;
            if (colorKey == NoTransparentColor || pixel != colorKey)
                *destination = ((pixel & 0x1fu) << 3) | ((pixel & 0x3e0u) << 6)
                    | ((pixel & 0x7c00u) << 9);
            ++destination;
        }
        source = AdvanceBlitRow(source, sourceSkip);
        destination = AdvanceBlitRow(destination, destinationSkip);
    }
    return 0;
}

int Blit24To32(const unsigned char* source, unsigned char* destination,
    short sourcePitch, short destinationPitch, short width, short height, int colorKey)
{
    if (height == 0 || width == 0)
        return 0;

    const int sourceSkip = sourcePitch - width * 3;
    const int destinationSkip = destinationPitch - width * 4;
    const bool copyAll = colorKey == -1;
    const unsigned int key = static_cast<unsigned int>(colorKey) & Rgb24Mask;

    for (unsigned int row = 0; row < static_cast<unsigned short>(height); ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            if (copyAll || ReadBgr24(source) != key)
            {
                destination[0] = source[0];
                destination[1] = source[1];
                destination[2] = source[2];
            }
            source += 3;
            destination += 4;
        }
        source += sourceSkip;
        destination += destinationSkip;
    }
    return 0;
}

int Blit32To32(const unsigned int* source, unsigned int* destination,
    short sourcePitch, short destinationPitch, short width, short height, unsigned int colorKey)
{
    if (height <= 0 || width <= 0)
        return 0;

    for (int row = 0; row < height; ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            const unsigned int pixel = source[column];
            if (colorKey == NoTransparentColor || pixel != colorKey)
                destination[column] = pixel;
        }
        source = AdvanceBlitRow(source, sourcePitch);
        destination = AdvanceBlitRow(destination, destinationPitch);
    }
    return 0;
}

int Blit32To16(const unsigned char* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, short width, short height, int colorKey)
{
    if (width <= 0 || height <= 0)
        return 0;

    const int sourceSkip = sourcePitch - width * 4;
    const int destinationSkip = destinationPitch - width * 2;

    for (int row = 0; row < height; ++row)
    {
        for (int column = 0; column < width; ++column)
        {
            const unsigned int pixel = ReadBgr24(source) | (static_cast<unsigned int>(source[3]) << 24);
            if (colorKey == -1 || pixel != static_cast<unsigned int>(colorKey))
            {
                *destination = static_cast<unsigned short>(((source[3] & 0xf0u) << 8)
                    | ((source[2] & 0xf0u) << 4) | (source[1] & 0xf0u) | (source[0] >> 4));
            }
            source += 4;
            ++destination;
        }
        source += sourceSkip;
        destination = AdvanceBlitRow(destination, destinationSkip);
    }
    return 0;
}

void InitializePixelBlitTable(void* storage)
{
    PixelBlitTable* table = static_cast<PixelBlitTable*>(storage);
    FillMemory(table, 0, sizeof(*table));
    table->indexed8ToIndexed8 = BlitIndexed8;
    table->rgb555ToIndexed8 = Blit16ToIndexed8;
    table->bgr24ToIndexed8 = BlitBgr24ToIndexed8;
    table->indexed8To16Packed = BlitIndexed8To16Packed;
    table->indexed8To16 = BlitIndexed8To16;
    table->rgb555ToRgb555 = Blit16;
    table->rgb555ToRgb565 = BlitRgb555ToRgb565;
    table->rgb565ToRgb555 = BlitRgb565ToRgb555;
    table->rgb565ToRgb565 = Blit16;
    table->bgr24ToRgb555 = BlitBgr24ToRgb555;
    table->bgr24ToRgb565 = BlitBgr24ToRgb565;
    table->bgr24ToRgb444 = BlitBgr24ToRgb444;
    table->indexed8ToBgr24 = BlitIndexed8ToBgr24;
    table->rgb555ToBgr24 = BlitRgb555ToBgr24;
    table->bgr24ToBgr24 = BlitBgr24;
    table->indexed8ToXrgb32 = BlitIndexed8ToXrgb32;
    table->rgb555To32 = Blit16To32;
    table->bgr24To32 = Blit24To32;
    table->copy32 = Blit32To32;
    table->pack32To16 = Blit32To16;
}
