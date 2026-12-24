#include "graphics/ColorQuantization.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "engine/ScriptRegistry.h"
#include "graphics/Bitmap.h"
#include "graphics/Palette.h"
#include "graphics/TextImage.h"
#include "resource/HPFileSystem.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    Rgb555ColorCount = 1 << 15,
    Rgb555ColorMask = Rgb555ColorCount - 1,
    HistogramNodesPerBlock = 1024,
    TrueColor24Format = 4,
    TrueColor32Format = 5,
    RedAxis = 0,
    GreenAxis = 1,
    BlueAxis = 2
};

unsigned short ColorCoordinate(const WeightedColor& color, unsigned int axis)
{
    switch (axis)
    {
    case RedAxis: return color.red;
    case GreenAxis: return color.green;
    default: return color.blue;
    }
}

void ComponentBounds(const WeightedColor* points, unsigned int firstPoint, unsigned int count,
                            unsigned int axis, unsigned short& minimum, unsigned short& maximum)
{
    minimum = ColorCoordinate(points[firstPoint], axis);
    maximum = minimum;
    for (unsigned int index = 1; index < count; ++index)
    {
        const unsigned short coordinate = ColorCoordinate(points[firstPoint + index], axis);
        if (coordinate < minimum)
            minimum = coordinate;
        else if (coordinate > maximum)
            maximum = coordinate;
    }
}
}

ColorCluster* SelectEntryByMaximumNonzeroScore(ColorCluster* entries, unsigned int count, unsigned int selector)
{
    ColorCluster* best = 0;
    unsigned int bestScore = 0;
    const bool useDiagonal = selector < count * 2u;
    for (unsigned int index = 0; index < count; ++index)
    {
        ColorCluster& entry = entries[index];
        const unsigned int score = useDiagonal ? entry.diagonalSquared : entry.pointCount;
        if (score > bestScore && (useDiagonal || entry.diagonalSquared != 0))
        {
            best = &entry;
            bestScore = score;
        }
    }
    return best;
}

const char* BuildWeightedRgb555Histogram(WeightedColor** colors, unsigned int* colorCount,
                                       CBitmap* surface, const Rect16* rectangle)
{
    if (!surface->pixelsHandle)
        return g_variantSelectionError;

    CPtrPool* allocator = GetMemoryPool();
    unsigned int* histogram = static_cast<unsigned int*>(
        allocator->Allocate(Rgb555ColorCount * sizeof(unsigned int)));
    if (!histogram)
        return g_outOfMemoryError;

    FillMemory(histogram, 0, Rgb555ColorCount * sizeof(unsigned int));
    LockMemory(surface->pixelsHandle);

    unsigned short width;
    unsigned short height;
    short rowSkip;
    unsigned short* pixels;
    if (rectangle)
    {
        pixels = static_cast<unsigned short*>(surface->GetPixelAddress(
            static_cast<unsigned short>(rectangle->left), static_cast<unsigned short>(rectangle->top)));
        width = static_cast<unsigned short>(rectangle->right - rectangle->left + 1);
        rowSkip = static_cast<short>(2 * width - 2 * static_cast<unsigned short>(surface->width)
                                    + static_cast<unsigned short>(surface->pitch));
        height = static_cast<unsigned short>(rectangle->bottom - rectangle->top + 1);
    }
    else
    {
        rowSkip = static_cast<short>(static_cast<unsigned short>(surface->pitch)
                                    - 2 * static_cast<unsigned short>(surface->width));
        pixels = static_cast<unsigned short*>(surface->GetPixelAddress(0, 0));
        width = static_cast<unsigned short>(surface->width);
        height = static_cast<unsigned short>(surface->height);
    }

    const char* error = 0;
    if (!pixels)
    {
        error = g_errorHandleLockFailed;
    }
    else
    {
        for (int rows = static_cast<short>(height); rows != 0; --rows)
        {
            for (int columns = static_cast<short>(width); columns != 0; --columns)
                ++histogram[*pixels++ & Rgb555ColorMask];
            pixels = reinterpret_cast<unsigned short*>(reinterpret_cast<unsigned char*>(pixels) + rowSkip);
        }

        *colorCount = 0;
        for (int color = Rgb555ColorMask; color >= 0; --color)
        {
            if (histogram[color])
                ++*colorCount;
        }

        allocator = GetMemoryPool();
        *colors = static_cast<WeightedColor*>(allocator->Allocate(*colorCount * sizeof(WeightedColor)));
        if (!*colors)
        {
            error = g_outOfMemoryError;
        }
        else
        {
            stl::fill_n(*colors, *colorCount, WeightedColor());
            unsigned int destination = 0;
            for (unsigned int color = 0; color < Rgb555ColorCount; ++color)
            {
                if (!histogram[color])
                    continue;
                WeightedColor& entry = (*colors)[destination++];
                entry.blue = static_cast<unsigned short>((color & 31) << 3);
                entry.green = static_cast<unsigned short>(((color >> 2) & 0xf8) * 3);
                entry.red = static_cast<unsigned short>(((color >> 7) & 0xf8) << 1);
                entry.weight = histogram[color];
            }
        }
        UnlockMemory(surface->pixelsHandle);
    }

    allocator = GetMemoryPool();
    allocator->Free(histogram);
    return error;
}

const char* BuildWeightedTrueColorHistogram(WeightedColor** colors, unsigned int* colorCount,
                                          CBitmap* surface, const Rect16* rectangle)
{
    *colors = 0;
    *colorCount = 0;
    if (!surface->pixelsHandle)
        return g_variantSelectionError;

    int bytesPerPixel;
    if (surface->pixelFormat == TrueColor24Format)
        bytesPerPixel = 3;
    else if (surface->pixelFormat == TrueColor32Format)
        bytesPerPixel = 4;
    else
        return g_missingScriptValueSerializerError;

    FSPtrPool* volatile pool = new FSPtrPool;
    pool->SetBlockGeometry(sizeof(ColorHistogramNode), HistogramNodesPerBlock);
    CPtrPool* allocator = GetMemoryPool();
    ColorHistogramNode** buckets = static_cast<ColorHistogramNode**>(
        allocator->Allocate(Rgb555ColorCount * sizeof(ColorHistogramNode*)));
    if (!buckets)
        return g_outOfMemoryError;

    FillMemory(buckets, 0, Rgb555ColorCount * sizeof(ColorHistogramNode*));
    LockMemory(surface->pixelsHandle);

    unsigned char* pixel;
    int width;
    int height;
    int rowSkip;
    if (rectangle)
    {
        pixel = static_cast<unsigned char*>(surface->GetPixelAddress(
            static_cast<unsigned short>(rectangle->left), static_cast<unsigned short>(rectangle->top)));
        width = static_cast<short>(rectangle->right - rectangle->left + 1);
        rowSkip = surface->pitch - (surface->width - width) * bytesPerPixel;
        height = static_cast<short>(rectangle->bottom - rectangle->top + 1);
    }
    else
    {
        rowSkip = surface->pitch - surface->width * bytesPerPixel;
        pixel = static_cast<unsigned char*>(surface->GetPixelAddress(0, 0));
        width = surface->width;
        height = surface->height;
    }

    const char* error = pixel ? 0 : g_errorHandleLockFailed;
    ColorHistogramNode* list = 0;
    for (int rows = height; !error && static_cast<short>(rows) != 0; --rows)
    {
        for (int columns = width; !error && static_cast<short>(columns) != 0; --columns)
        {
            if (static_cast<int>(static_cast<short>(rows)) == height - 1)
                rows = height - 1;

            const unsigned int color = static_cast<unsigned int>(pixel[0])
                | (static_cast<unsigned int>(pixel[1]) << 8)
                | (static_cast<unsigned int>(pixel[2]) << 16);
            const unsigned int bucket = (pixel[0] >> 3)
                + (((pixel[2] & 0xf8) * 32 + (pixel[1] & 0xf8)) * 4);

            ColorHistogramNode** link = &buckets[bucket];
            while (*link)
            {
                if ((*link)->color == color)
                {
                    ++(*link)->count;
                    break;
                }
                link = (*link)->color < color ? &(*link)->greater : &(*link)->less;
            }

            if (!*link)
            {
                *link = static_cast<ColorHistogramNode*>(pool->Allocate(static_cast<unsigned int>(-1)));
                if (!*link)
                {
                    error = g_outOfMemoryError;
                }
                else
                {
                    **link = ColorHistogramNode();
                    (*link)->color = color;
                    (*link)->count = 1;
                    ++*colorCount;
                    (*link)->next = list;
                    list = *link;
                }
            }
            pixel += bytesPerPixel;
        }
        pixel += rowSkip;
    }

    if (pixel)
        UnlockMemory(surface->pixelsHandle);
    allocator = GetMemoryPool();
    allocator->Free(buckets);

    if (!error && !*colorCount)
        error = g_variantSelectionError;

    if (!error)
    {
        allocator = GetMemoryPool();
        *colors = static_cast<WeightedColor*>(allocator->Allocate(*colorCount * sizeof(WeightedColor)));
        if (!*colors)
        {
            error = g_outOfMemoryError;
        }
        else
        {
            stl::fill_n(*colors, *colorCount, WeightedColor());
            unsigned int destination = 0;
            for (ColorHistogramNode* node = list; node; node = node->next)
            {
                WeightedColor& entry = (*colors)[destination++];
                entry.red = static_cast<unsigned short>(static_cast<unsigned char>(node->color >> 16) * 2);
                entry.green = static_cast<unsigned short>(static_cast<unsigned char>(node->color >> 8) * 3);
                entry.blue = static_cast<unsigned char>(node->color);
                entry.weight = node->count;
            }
        }
    }

    if (error)
    {
        if (*colors)
        {
            allocator = GetMemoryPool();
            allocator->Free(*colors);
            *colors = 0;
        }
        *colorCount = 0;
    }

    delete pool;
    return error;
}

void ComputePointClusterBounds(ColorCluster* cluster, const WeightedColor* points)
{
    cluster->diagonalSquared = 0;
    ComponentBounds(points, cluster->firstPoint, cluster->pointCount, RedAxis,
                    cluster->minRed, cluster->maxRed);
    unsigned int extent = static_cast<unsigned int>(cluster->maxRed) - cluster->minRed;
    cluster->diagonalSquared = extent * extent;
    ComponentBounds(points, cluster->firstPoint, cluster->pointCount, GreenAxis,
                    cluster->minGreen, cluster->maxGreen);
    extent = static_cast<unsigned int>(cluster->maxGreen) - cluster->minGreen;
    cluster->diagonalSquared += extent * extent;
    ComponentBounds(points, cluster->firstPoint, cluster->pointCount, BlueAxis,
                    cluster->minBlue, cluster->maxBlue);
    extent = static_cast<unsigned int>(cluster->maxBlue) - cluster->minBlue;
    cluster->diagonalSquared += extent * extent;
}

void ComputeWeightedCentroid(WeightedColor* result, const WeightedColor* points, const ColorCluster* cluster)
{
    unsigned int totalWeight = 0;
    unsigned int weightedRed = 0;
    unsigned int weightedGreen = 0;
    unsigned int weightedBlue = 0;
    for (unsigned int index = 0; index < cluster->pointCount; ++index)
    {
        const WeightedColor& point = points[cluster->firstPoint + index];
        totalWeight += point.weight;
        weightedRed += point.red * point.weight;
        weightedGreen += point.green * point.weight;
        weightedBlue += point.blue * point.weight;
    }

    const unsigned int rounding = totalWeight >> 1;
    const unsigned short red = static_cast<unsigned short>((rounding + weightedRed) / totalWeight);
    result->weight = totalWeight;
    result->red = red;
    result->green = static_cast<unsigned short>((rounding + weightedGreen) / totalWeight);
    result->blue = static_cast<unsigned short>((rounding + weightedBlue) / totalWeight);
}

const char* ClusterWeightedPoints(WeightedColor** output, unsigned int* outputCount,
                                 WeightedColor* points, unsigned int pointCount, unsigned int clusterLimit,
                                 ColorCluster* (__cdecl *selectCluster)(ColorCluster*, unsigned int, unsigned int))
{
    if (pointCount < clusterLimit)
        clusterLimit = pointCount;

    CPtrPool* allocator = GetMemoryPool();
    ColorCluster* clusters = static_cast<ColorCluster*>(allocator->Allocate(clusterLimit * sizeof(ColorCluster)));
    if (!clusters)
        return g_outOfMemoryError;
    stl::fill_n(clusters, clusterLimit, ColorCluster());

    clusters[0].pointCount = pointCount;
    clusters[0].firstPoint = 0;
    ComputePointClusterBounds(clusters, points);

    unsigned int clusterCount = 1;
    ColorCluster* selected = 0;
    for (; clusterCount < clusterLimit; ++clusterCount)
    {
        selected = selectCluster(clusters, clusterCount, clusterLimit);
        WeightedColor* begin = &points[selected->firstPoint];
        WeightedColor* left = begin;
        WeightedColor* right = &begin[selected->pointCount - 1];

        short span = static_cast<short>(selected->maxGreen - selected->minGreen);
        const short redSpan = static_cast<short>(selected->maxRed - selected->minRed);
        unsigned int axis = GreenAxis;
        int midpoint = (static_cast<int>(static_cast<short>(selected->minGreen))
                        + static_cast<short>(selected->maxGreen)) >> 1;
        if (redSpan > span)
        {
            span = redSpan;
            axis = RedAxis;
            midpoint = (static_cast<int>(static_cast<short>(selected->minRed))
                        + static_cast<short>(selected->maxRed)) >> 1;
        }
        if (static_cast<short>(selected->maxBlue - selected->minBlue) > span)
        {
            axis = BlueAxis;
            midpoint = (static_cast<int>(static_cast<short>(selected->minBlue))
                        + static_cast<short>(selected->maxBlue)) >> 1;
        }

        while (left <= right)
        {
            while (left <= right && ColorCoordinate(*left, axis) <= static_cast<unsigned short>(midpoint))
                ++left;
            while (left <= right && ColorCoordinate(*right, axis) > static_cast<unsigned short>(midpoint))
                --right;
            if (left <= right)
            {
                stl::swap(*left, *right);
                ++left;
                --right;
            }
        }

        ColorCluster& next = clusters[clusterCount];
        WeightedColor* split = right + 1;
        next.firstPoint = split - points;
        next.pointCount = selected->pointCount - (split - begin);
        selected->pointCount = left - begin;
        ComputePointClusterBounds(selected, points);
        ComputePointClusterBounds(&next, points);
    }

    allocator = GetMemoryPool();
    *output = static_cast<WeightedColor*>(allocator->Allocate(clusterCount * sizeof(WeightedColor)));
    if (!*output)
    {
        allocator = GetMemoryPool();
        allocator->Free(selected);
        return g_outOfMemoryError;
    }

    *outputCount = clusterCount;
    for (unsigned int index = 0; index < clusterCount; ++index)
        ComputeWeightedCentroid(&(*output)[index], points, &clusters[index]);

    allocator = GetMemoryPool();
    allocator->Free(clusters);
    return 0;
}

const char* CreatePaletteFromQuantizedEntries(CPalette** output, const WeightedColor* sourceEntries,
                                            unsigned int count)
{
    *output = new CPalette;
    if (!*output)
        return g_outOfMemoryError;

    const char* error = reinterpret_cast<const char*>((*output)->Resize(count));
    if (error)
    {
        delete *output;
        return error;
    }

    PaletteColor* destination = static_cast<PaletteColor*>(LockMemory((*output)->colorsHandle));
    for (unsigned int index = 0; index < count; ++index)
    {
        destination[index].red = static_cast<unsigned char>(sourceEntries[index].red >> 1);
        destination[index].green = static_cast<unsigned char>(sourceEntries[index].green / 3);
        destination[index].blue = static_cast<unsigned char>(sourceEntries[index].blue);
        destination[index].reserved = 0;
    }
    UnlockMemory((*output)->colorsHandle);
    return 0;
}
