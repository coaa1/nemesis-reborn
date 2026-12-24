#include "graphics/RleMask.h"

#include "base/Geometry.h"
#include "graphics/Bitmap.h"

#include "stl/algorithm.h"

namespace
{
enum RleMaskConstants
{
    RleRunLengthMask = 31,
    RleCoverageShift = 5,
    RleTransparent = 0,
    RleOpaque = 7,
    RleCoverageLevels = 8,
    RleChannelValues = 256,
    RleGreenTable = 2048,
    RleBlueTable = 4096,
    RlePackedLowChannels = 256,
    RleRgb555LowMask = 0x3ff,
    RleRgb555HighMask = 0xf8,
    RleRgb565LowMask = 0x7ff,
    RleRgb565HighMask = 0xf1,
    RleIndexed8 = 1,
    RleRgb555 = 3,
    RleRgb24 = 4,
    RleRgb32 = 5,
    RleRgb565 = 6
};

template<class Pixel, class RowAdvance, class PaintRun>
static void RenderCoverageRuns(Pixel* destination, RowAdvance rowAdvance, const Rect32& clip,
    const Rect32& bounds, const unsigned char* runs, PaintRun paintRun)
{
    const int rowSkip = bounds.right - bounds.left - clip.right + clip.left;
    int skip = (clip.top - bounds.top) * (bounds.right - bounds.left + 1) - bounds.left + clip.left;
    int runRemaining = 0;
    unsigned char coverage = RleTransparent;

    for (int rows = clip.bottom - clip.top + 1; rows != 0; --rows)
    {
        if (skip != 0)
        {
            if (runRemaining <= skip)
            {
                unsigned char token;
                do
                {
                    token = *runs++;
                    skip -= runRemaining;
                    runRemaining = (token & RleRunLengthMask) + 1;
                } while (runRemaining <= skip);
                coverage = token >> RleCoverageShift;
            }
            runRemaining -= skip;
        }

        for (int width = clip.right - clip.left + 1; width != 0;)
        {
            if (runRemaining == 0)
            {
                const unsigned char token = *runs++;
                runRemaining = (token & RleRunLengthMask) + 1;
                coverage = token >> RleCoverageShift;
            }

            const int count = stl::min(width, runRemaining);
            width -= count;
            runRemaining -= count;
            paintRun(destination, count, coverage);
        }

        destination += rowAdvance;
        skip = rowSkip;
    }
}
}

void __stdcall DrawRleMaskIndexed8(CBitmap* surface, int unusedAfterSurface, int unusedBeforeClip, const Rect32* clip,
    unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unusedAfterRuns)
{
    unsigned char* destination = static_cast<unsigned char*>(
        surface->GetPixelAddress(static_cast<unsigned short>(clip->left), static_cast<unsigned short>(clip->top)));
    const int rowAdvance = surface->pitch - clip->right + clip->left - 1;
    const unsigned char* table = static_cast<unsigned char*>(
        g_blendTableCache->GetBlendTable(color, RleIndexed8, surface->palette));
    const unsigned char solidColor = table[RleOpaque];

    RenderCoverageRuns(destination, rowAdvance, *clip, *bounds, runs,
        [table, solidColor](unsigned char*& pixel, int count, unsigned char coverage)
        {
            if (coverage == RleTransparent)
            {
                pixel += count;
                return;
            }
            if (coverage == RleOpaque)
            {
                stl::fill_n(pixel, count, solidColor);
                pixel += count;
                return;
            }
            for (; count != 0; --count)
            {
                *pixel = table[*pixel * RleCoverageLevels + coverage];
                ++pixel;
            }
        });
}

void __stdcall DrawRleMask555(CBitmap* surface, int unusedAfterSurface, int unusedBeforeClip, const Rect32* clip,
    unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unusedAfterRuns)
{
    unsigned short* destination = static_cast<unsigned short*>(
        surface->GetPixelAddress(static_cast<unsigned short>(clip->left), static_cast<unsigned short>(clip->top)));
    const unsigned int rowAdvance =
        static_cast<unsigned int>(surface->pitch - 2 * (clip->right + 1 - clip->left)) >> 1;
    const unsigned short* table = static_cast<unsigned short*>(
        g_blendTableCache->GetBlendTable(color, RleRgb555, nullptr));
    const unsigned short solidColor = table[RlePackedLowChannels + RleOpaque] | table[RleOpaque];

    RenderCoverageRuns(destination, rowAdvance, *clip, *bounds, runs,
        [table, solidColor](unsigned short*& pixel, int count, unsigned char coverage)
        {
            if (coverage == RleTransparent)
            {
                pixel += count;
                return;
            }
            if (coverage == RleOpaque)
            {
                stl::fill_n(pixel, count, solidColor);
                pixel += count;
                return;
            }
            for (; count != 0; --count)
            {
                const unsigned int previous = *pixel;
                *pixel++ = table[RlePackedLowChannels + (previous & RleRgb555LowMask) * RleCoverageLevels + coverage]
                    | table[((previous >> 7) & RleRgb555HighMask) + coverage];
            }
        });
}

void __stdcall DrawRleMask565(CBitmap* surface, int unusedAfterSurface, int unusedBeforeClip, const Rect32* clip,
    unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unusedAfterRuns)
{
    unsigned short* destination = static_cast<unsigned short*>(
        surface->GetPixelAddress(static_cast<unsigned short>(clip->left), static_cast<unsigned short>(clip->top)));
    const unsigned int rowAdvance =
        static_cast<unsigned int>(surface->pitch - 2 * (clip->right + 1 - clip->left)) >> 1;
    const unsigned short* table = static_cast<unsigned short*>(
        g_blendTableCache->GetBlendTable(color, RleRgb565, nullptr));
    const unsigned short solidColor = table[RlePackedLowChannels + RleOpaque] | table[RleOpaque];

    RenderCoverageRuns(destination, rowAdvance, *clip, *bounds, runs,
        [table, solidColor](unsigned short*& pixel, int count, unsigned char coverage)
        {
            if (coverage == RleTransparent)
            {
                pixel += count;
                return;
            }
            if (coverage == RleOpaque)
            {
                stl::fill_n(pixel, count, solidColor);
                pixel += count;
                return;
            }
            for (; count != 0; --count)
            {
                const unsigned int previous = *pixel;
                *pixel++ = table[RlePackedLowChannels + (previous & RleRgb565LowMask) * RleCoverageLevels + coverage]
                    | table[((previous >> 8) & RleRgb565HighMask) + coverage];
            }
        });
}

void __stdcall DrawRleMask24Bit(CBitmap* surface, int unusedAfterSurface, int unusedBeforeClip, const Rect32* clip,
    unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unusedAfterRuns)
{
    unsigned char* destination = static_cast<unsigned char*>(
        surface->GetPixelAddress(static_cast<unsigned short>(clip->left), static_cast<unsigned short>(clip->top)));
    const int rowAdvance = surface->pitch + (clip->left - clip->right - 1) * 3;
    const unsigned char* tables = static_cast<unsigned char*>(
        g_blendTableCache->GetBlendTable(color, RleRgb24, nullptr));

    RenderCoverageRuns(destination, rowAdvance, *clip, *bounds, runs,
        [color, tables](unsigned char*& pixel, int count, unsigned char coverage)
        {
            if (coverage == RleTransparent)
            {
                pixel += count * 3;
                return;
            }
            if (coverage == RleOpaque)
            {
                for (; count != 0; --count)
                {
                    pixel[0] = color[0];
                    pixel[1] = color[1];
                    pixel[2] = color[2];
                    pixel += 3;
                }
                return;
            }

            const unsigned char* table = tables + coverage * RleChannelValues;
            for (; count != 0; --count)
            {
                pixel[0] = table[RleBlueTable + pixel[0]];
                pixel[1] = table[RleGreenTable + pixel[1]];
                pixel[2] = table[pixel[2]];
                pixel += 3;
            }
        });
}

void __stdcall DrawRleMask32Bit(CBitmap* surface, int unusedAfterSurface, int unusedBeforeClip, const Rect32* clip,
    unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unusedAfterRuns)
{
    unsigned char* destination = static_cast<unsigned char*>(
        surface->GetPixelAddress(static_cast<unsigned short>(clip->left), static_cast<unsigned short>(clip->top)));
    const int rowAdvance = surface->pitch + (clip->left - clip->right - 1) * 4;
    const unsigned char* tables = static_cast<unsigned char*>(
        g_blendTableCache->GetBlendTable(color, RleRgb24, nullptr));

    RenderCoverageRuns(destination, rowAdvance, *clip, *bounds, runs,
        [color, tables](unsigned char*& pixel, int count, unsigned char coverage)
        {
            if (coverage == RleTransparent)
            {
                pixel += count * 4;
                return;
            }
            if (coverage == RleOpaque)
            {
                for (; count != 0; --count)
                {
                    pixel[0] = color[0];
                    pixel[1] = color[1];
                    pixel[2] = color[2];
                    pixel += 4;
                }
                return;
            }

            const unsigned char* table = tables + coverage * RleChannelValues;
            for (; count != 0; --count)
            {
                pixel[0] = table[RleBlueTable + pixel[0]];
                pixel[1] = table[RleGreenTable + pixel[1]];
                pixel[2] = table[pixel[2]];
                pixel += 4;
            }
        });
}
