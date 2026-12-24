#pragma once

class CBitmap;
class CPalette;
struct ColorCluster;
class Rect16;
struct WeightedColor;

#pragma pack(push, 2)
// Weighted RGB components and their occurrence count.
struct WeightedColor
{

    unsigned short red;
    unsigned short green;
    unsigned short blue;
    unsigned int weight;
};

// Component bounds, squared diagonal, and a contiguous range of weighted colors.
struct ColorCluster
{

    unsigned short minRed;
    unsigned short maxRed;
    unsigned short minGreen;
    unsigned short maxGreen;
    unsigned short minBlue;
    unsigned short maxBlue;
    unsigned int diagonalSquared;
    unsigned int pointCount;
    unsigned int firstPoint;
};

// An exact pixel color and count with bucket tree and traversal links.
struct ColorHistogramNode
{

    unsigned int color;
    unsigned int count;
    ColorHistogramNode* greater;
    ColorHistogramNode* less;
    ColorHistogramNode* next;
};

// A palette color in blue, green, red, reserved byte order.
struct PaletteColor
{

    unsigned char blue;
    unsigned char green;
    unsigned char red;
    unsigned char reserved;
};
#pragma pack(pop)

ColorCluster* SelectEntryByMaximumNonzeroScore(ColorCluster* entries, unsigned int count, unsigned int selector);
const char* BuildWeightedRgb555Histogram(WeightedColor** colors, unsigned int* colorCount, CBitmap* surface, const Rect16* rectangle);
const char* BuildWeightedTrueColorHistogram(WeightedColor** colors, unsigned int* colorCount, CBitmap* surface, const Rect16* rectangle);
void ComputePointClusterBounds(ColorCluster* cluster, const WeightedColor* points);
void ComputeWeightedCentroid(WeightedColor* result, const WeightedColor* points, const ColorCluster* cluster);
const char* ClusterWeightedPoints(WeightedColor** output, unsigned int* outputCount, WeightedColor* points, unsigned int pointCount, unsigned int clusterLimit, ColorCluster* (__cdecl *selectCluster)(ColorCluster*, unsigned int, unsigned int), unsigned int selector);
const char* CreatePaletteFromQuantizedEntries(CPalette** output, const WeightedColor* sourceEntries, unsigned int count);
