#include "base/NoiseGenerator.h"

#include "game/ScriptMap.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"

namespace
{
const int kOctaveCount = 13;
const int kGeometricResetCount = 12;
const int kWorldUnitsPerNoiseCell = 32;

void RaiseNeighborhood(NoiseGenerator& grid, int x, int y, int columns, int rows,
                              float value, int radius)
{
    const int centerColumn = x / kWorldUnitsPerNoiseCell;
    const int centerRow = y / kWorldUnitsPerNoiseCell;
    for (int row = centerRow - radius; row <= centerRow + radius; ++row)
    {
        if (row < 0 || row >= rows)
            continue;
        for (int column = centerColumn - radius; column <= centerColumn + radius; ++column)
        {
            if (column < 0 || column >= columns)
                continue;
            float& sample = grid.samples[grid.sideLength * row + column];
            if (!(sample >= value))
                sample = value;
        }
    }
}

const unsigned int kNoiseRandomMultiplier = 0x3d73u;
const unsigned int kNoiseRandomIncrement = 0xc0ae5u;
const unsigned int kNoiseRandomMask = 0xfffu;
const int kCubicSupportSize = 4;

struct NoiseLattice
{
    explicit NoiseLattice(unsigned int count)
        : values(new float[count])
    {
    }

    ~NoiseLattice()
    {
        delete[] values;
    }

    float* values;
};

struct NoiseCubicCoefficients
{
    float linear;
    float quadratic;
    float cubic;
};
}

NoiseGenerator::NoiseGenerator(unsigned int sideLength)
    : samples(static_cast<float*>(operator new(sideLength * sideLength * sizeof(float)))),
      sideLength(sideLength), sizeExponent(0), randomState(0)
{
    stl::fill_n(octaveAmplitudes, kOctaveCount, 0.0f);
    stl::fill_n(octaveSources, kOctaveCount, static_cast<float*>(nullptr));
    while ((sideLength >>= 1) != 0)
        ++sizeExponent;
}

NoiseGenerator::~NoiseGenerator()
{
    for (int octave = 0; octave < kOctaveCount; ++octave)
    {
        if (octaveSources[octave])
            operator delete(octaveSources[octave]);
    }
    operator delete(samples);
}

void NoiseGenerator::SetOctaveAmplitudes(const float* amplitudes, unsigned int count)
{
    if (count != 0)
        stl::copy(amplitudes, amplitudes + count, octaveAmplitudes);
}

void NoiseGenerator::SetGeometricOctaveAmplitudes(int first, int count, float multiplier)
{
    stl::fill_n(octaveAmplitudes, kGeometricResetCount, 0.0f);
    const int end = static_cast<int>(static_cast<unsigned int>(first) + static_cast<unsigned int>(count));
    float amplitude = kUnitFloat;
    for (int octave = first; octave < end; ++octave)
    {
        octaveAmplitudes[octave] = amplitude;
        amplitude *= multiplier;
    }
}

void NoiseGenerator::SetOctave(int index, float amplitude, float* source)
{
    octaveAmplitudes[index] = amplitude;
    octaveSources[index] = source;
}

void NoiseGenerator::Normalize()
{
    const int sampleCount = sideLength * sideLength;
    float minimum = samples[0];
    for (int index = 1; index < sampleCount; ++index)
    {
        if (!(samples[index] >= minimum))
            minimum = samples[index];
    }
    float maximum = samples[0];
    for (int index = 1; index < sampleCount; ++index)
    {
        if (!(maximum >= samples[index]))
            maximum = samples[index];
    }
    const float scale = kUnitFloat / (maximum - minimum);
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            samples[index] = (samples[index] - minimum) * scale;
            ++index;
        }
    }
}

void NoiseGenerator::Generate(unsigned int seed)
{
    const int sampleCount = sideLength * sideLength;
    stl::fill_n(samples, sampleCount, 0.0f);
    const unsigned int latticeBytes = static_cast<unsigned int>(sampleCount / 4) * sizeof(float);
    NoiseLattice lattice(latticeBytes / sizeof(float));
    NoiseCubicCoefficients columns[kCubicSupportSize] = {};
    randomState = seed;

    for (int level = 1; level < sizeExponent; ++level)
    {
        const int spacing = sideLength >> level;
        const int latticeSide = 1 << level;
        const float amplitude = octaveAmplitudes[level];
        const float step = kUnitFloat / static_cast<float>(spacing);
        const float* source = octaveSources[level];
        for (int row = 0; row < latticeSide; ++row)
        {
            for (int column = 0; column < latticeSide; ++column)
            {
                if (source)
                {
                    lattice.values[(row << level) + column] = amplitude * *source++;
                }
                else
                {
                    randomState = randomState * kNoiseRandomMultiplier + kNoiseRandomIncrement;
                    lattice.values[(row << level) + column] =
                        static_cast<float>(randomState & kNoiseRandomMask) * amplitude * kNoiseRandomSampleScale;
                }
            }
        }

        int cellRow = -1;
        for (int originRow = 0; originRow < sideLength; originRow += spacing, ++cellRow)
        {
            int cellColumn = -1;
            for (int originColumn = 0; originColumn < sideLength; originColumn += spacing, ++cellColumn)
            {
                float patch[kCubicSupportSize][kCubicSupportSize];
                for (int row = 0; row < kCubicSupportSize; ++row)
                {
                    for (int column = 0; column < kCubicSupportSize; ++column)
                    {
                        const int sourceColumn = stl::min(stl::max(cellColumn + column, 0), latticeSide - 1);
                        const int sourceRow = stl::min(stl::max(cellRow + row, 0), latticeSide - 1);
                        patch[row][column] = lattice.values[(sourceRow << level) + sourceColumn];
                    }
                }
                for (int column = 0; column < kCubicSupportSize; ++column)
                {
                    NoiseCubicCoefficients& coefficients = columns[column];
                    coefficients.cubic =
                        ((patch[3][column] - patch[2][column]) - patch[0][column]) + patch[1][column];
                    coefficients.quadratic = (patch[0][column] - patch[1][column]) - coefficients.cubic;
                    coefficients.linear = patch[2][column] - patch[0][column];
                }
                double verticalFraction = kZeroFloat;
                for (int row = 0; row < spacing; ++row, verticalFraction += step)
                {
                    double right =
                        ((columns[2].cubic * verticalFraction + columns[2].quadratic) * verticalFraction +
                         columns[2].linear) * verticalFraction + patch[1][2];
                    float center =
                        ((columns[1].cubic * verticalFraction + columns[1].quadratic) * verticalFraction +
                         columns[1].linear) * verticalFraction + patch[1][1];
                    double left =
                        ((columns[0].cubic * verticalFraction + columns[0].quadratic) * verticalFraction +
                         columns[0].linear) * verticalFraction + patch[1][0];
                    double farRight =
                        ((columns[3].cubic * verticalFraction + columns[3].quadratic) * verticalFraction +
                         columns[3].linear) * verticalFraction + patch[1][3];
                    const float cubic = ((farRight - right) - left) + center;
                    const float quadratic = (left - center) - cubic;
                    const double linear = right - left;
                    double horizontalFraction = kZeroFloat;
                    const int index = ((originRow + row) << sizeExponent) + originColumn;
                    for (int column = 0; column < spacing; ++column, horizontalFraction += step)
                    {
                        samples[index + column] =
                            (((cubic * horizontalFraction + quadratic) * horizontalFraction + linear) *
                             horizontalFraction + samples[index + column]) + center;
                    }
                }
            }
        }
    }

    const float amplitude = octaveAmplitudes[sizeExponent];
    if (amplitude == kZeroFloat)
    {
        return;
    }
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            randomState = randomState * kNoiseRandomMultiplier + kNoiseRandomIncrement;
            const int index = (row << sizeExponent) + column;
            samples[index] = static_cast<float>(randomState & kNoiseRandomMask) * amplitude *
                             kNoiseRandomSampleScale + samples[index];
        }
    }
}

void __stdcall RaiseFloatGridAlongLine(NoiseGenerator* grid, int x0, int y0, int x1, int y1,
                                       float value, int radius)
{
    const int columns = g_world->terrainView->heightGrid.width >> 5;
    const int rows = g_world->terrainView->heightGrid.height >> 5;
    if (x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0)
        return;

    const int dx = x1 - x0;
    const int dy = y1 - y0;
    const int horizontalDistance = dx < 0 ? -dx : dx;
    const int verticalDistance = dy < 0 ? -dy : dy;
    if (dx != 0 && horizontalDistance >= verticalDistance)
    {
        const float slope = static_cast<float>(dy) / dx;
        const int step = x0 <= x1 ? 1 : -1;
        for (int x = x0; x != x1; x += step)
        {
            const int y = static_cast<int>(static_cast<long double>(x - x0) * slope + y0);
            RaiseNeighborhood(*grid, x, y, columns, rows, value, radius);
        }
        return;
    }
    if (dy == 0)
        return;

    const float slope = static_cast<float>(dx) / dy;
    const int step = y0 <= y1 ? 1 : -1;
    for (int y = y0; y != y1; y += step)
    {
        const int x = static_cast<int>(static_cast<long double>(y - y0) * slope + x0);
        RaiseNeighborhood(*grid, x, y, columns, rows, value, radius);
    }
}

unsigned int NoiseGenerator::GetSize()
{
    return sideLength;
}

float* NoiseGenerator::GetSample(int column, int row)
{
    return samples + (static_cast<unsigned int>(sideLength) * static_cast<unsigned int>(row) +
                      static_cast<unsigned int>(column));
}

FloatNormalizationRange::FloatNormalizationRange(float minimum, float maximum)
    : minimum(minimum), maximum(maximum), normalizationScale(kUnitFloat / (maximum - minimum))
{
}

NoiseHistogram::NoiseHistogram(unsigned int resolution)
    : resolution(resolution)
{
    counts.resize(resolution + 1, 0u);
}

int NoiseHistogram::FindCumulativeWeightIndex(unsigned int threshold)
{
    const int binCount = static_cast<int>(resolution + 1);
    unsigned int total = 0;
    for (int bin = 0; bin < binCount; ++bin)
    {
        total += counts[bin];
        if (total >= threshold)
        {
            return bin;
        }
    }
    return stl::max(binCount, 0);
}

SampleTransformRange* SampleTransformRange::Initialize(float start, float end)
{
    rangeStart = start;
    reciprocalSpan = kUnitFloat / (end - start);
    return this;
}

FloatGridQuantizer* FloatGridQuantizer::SetReciprocalInterval(int divisor)
{
    step = static_cast<float>(kUnitFloat / static_cast<double>(divisor));
    return this;
}

void FloatGridQuantizer::QuantizeSample(int, int, float* value)
{
    const int intervals = static_cast<int>((step * kHalfUnit + *value) / step);
    *value = static_cast<float>(intervals) * step;
    if (*value > kFloatingUnity)
        *value = 1.0f;
}

void FloatGridSmoother::AverageSample(int x, int y, float* result)
{
    float sum = kZeroFloat;
    int count = 0;
    const int neighborhoodRadius = radius;
    for (short dx = static_cast<short>(-neighborhoodRadius); dx <= neighborhoodRadius; ++dx)
    {
        const int column = x + dx;
        if (column < 0 || column >= grid->sideLength)
            continue;
        for (short dy = static_cast<short>(-neighborhoodRadius); dy <= neighborhoodRadius; ++dy)
        {
            const int row = y + dy;
            if (row < 0 || row >= grid->sideLength)
                continue;
            sum += grid->samples[grid->sideLength * row + column];
            ++count;
        }
    }
    *result = sum / static_cast<float>(count);
}

void NoiseEdgeFade::FadeHorizontalSample(int x, int, float* value)
{
    if (!(static_cast<double>(x) >= static_cast<double>(length) * edgeFraction))
        *value = static_cast<double>(x) * distanceScale * *value;
    if (static_cast<double>(length) - static_cast<double>(length) * edgeFraction < static_cast<double>(x))
        *value = static_cast<double>(length - x) * distanceScale * *value;
}

void NoiseEdgeFade::FadeVerticalSample(int, int y, float* value)
{
    if (!(static_cast<double>(y) >= static_cast<double>(length) * edgeFraction))
        *value = static_cast<double>(y) * distanceScale * *value;
    if (static_cast<double>(length) - static_cast<double>(length) * edgeFraction < static_cast<double>(y))
        *value = static_cast<double>(length - y) * distanceScale * *value;
}

void NoiseGenerator::AccumulateHistogram(NoiseHistogram* histogram)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            const int bin = static_cast<int>(static_cast<double>(histogram->resolution) * samples[index++]);
            ++histogram->counts[bin];
        }
    }
}

void NoiseGenerator::NormalizeSamples(const FloatNormalizationRange* range)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            float& value = samples[index++];
            if (!(value >= range->minimum))
            {
                value = 0.0f;
            }
            else if (value > range->maximum)
            {
                value = 1.0f;
            }
            else
            {
                value = (value - range->minimum) * range->normalizationScale;
            }
        }
    }
}

void NoiseGenerator::ClampSamples(const NoiseSampleBounds* bounds)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            float& value = samples[index++];
            if (!(value >= bounds->minimum))
            {
                value = bounds->minimum;
            }
            else if (value > bounds->maximum)
            {
                value = bounds->maximum;
            }
        }
    }
}

void NoiseGenerator::TransformSamples(const SampleTransformRange* transform)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            samples[index] = transform->reciprocalSpan * samples[index] + transform->rangeStart;
            ++index;
        }
    }
}

void NoiseGenerator::InvertSamples(int)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            samples[index] = kUnitFloat - samples[index];
            ++index;
        }
    }
}

void NoiseGenerator::QuantizeSamples(const float* step)
{
    int index = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            float& value = samples[index++];
            const int multiple = static_cast<int>((*step * kHalfUnit + value) / *step);
            value = static_cast<float>(multiple) * *step;
            if (static_cast<float>(multiple) * *step > kFloatingUnity)
            {
                value = 1.0f;
            }
        }
    }
}

void NoiseGenerator::AverageNeighborhoods(const NoiseAverageParameters* parameters)
{
    int outputIndex = 0;
    for (int row = 0; row < sideLength; ++row)
    {
        for (int column = 0; column < sideLength; ++column)
        {
            float sum = kZeroFloat;
            float& output = samples[outputIndex++];
            const int radius = parameters->radius;
            const short firstOffset = static_cast<short>(-static_cast<short>(radius));
            int count = 0;
            for (short columnOffset = firstOffset; static_cast<int>(columnOffset) <= radius; ++columnOffset)
            {
                const int sourceColumn = column + columnOffset;
                if (sourceColumn < 0)
                {
                    continue;
                }
                NoiseGenerator* source = parameters->source;
                if (sourceColumn >= source->sideLength)
                {
                    continue;
                }
                for (short rowOffset = firstOffset; static_cast<int>(rowOffset) <= radius; ++rowOffset)
                {
                    const int sourceRow = row + rowOffset;
                    if (sourceRow >= 0 && sourceRow < source->sideLength)
                    {
                        sum += source->samples[source->sideLength * sourceRow + sourceColumn];
                        ++count;
                    }
                }
            }
            output = sum / static_cast<float>(count);
        }
    }
}
