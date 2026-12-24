#pragma once
#include "stl/string.h"
#include "stl/vector.h"

class FloatNormalizationRange;
struct NoiseAverageParameters;
class NoiseGenerator;
class NoiseHistogram;
struct NoiseSampleBounds;
class SampleTransformRange;

#pragma pack(push, 2)
// Float range endpoints and a normalization scale derived from their difference.
class FloatNormalizationRange
{
public:
    FloatNormalizationRange(float minimum, float maximum);

    float minimum;
    float maximum;
    float normalizationScale;
};

// Source noise grid and neighborhood radius.
struct NoiseAverageParameters
{

    NoiseGenerator* source;
    int radius;
};

// Unsigned counter vector and resolution used for noise histogram accumulation.
class NoiseHistogram
{
public:
    NoiseHistogram(unsigned int resolution);
    int FindCumulativeWeightIndex(unsigned int threshold);

    stl::vector<unsigned int> counts;
    unsigned int resolution;
};

// Lower and upper sample clamp bounds.
struct NoiseSampleBounds
{

    float minimum;
    float maximum;
};

// Float pair storing a sample transformation range start and reciprocal span.
class SampleTransformRange
{
public:
    SampleTransformRange* Initialize(float start, float end);

    float rangeStart;
    float reciprocalSpan;
};

// Square float noise grid with thirteen octave amplitudes, owned sources, and random state.
class NoiseGenerator
{
public:
    NoiseGenerator(unsigned int sideLength);
    ~NoiseGenerator();
    void SetOctaveAmplitudes(const float* amplitudes, unsigned int count);
    void SetGeometricOctaveAmplitudes(int first, int count, float multiplier);
    void SetOctave(int index, float amplitude, float* source);
    void Normalize();
    void Generate(unsigned int seed);
    unsigned int GetSize();
    float* GetSample(int column, int row);
    void AccumulateHistogram(NoiseHistogram* histogram);
    void NormalizeSamples(const FloatNormalizationRange* range);
    void ClampSamples(const NoiseSampleBounds* bounds);
    void TransformSamples(const SampleTransformRange* transform);
    void InvertSamples(int unused);
    void QuantizeSamples(const float* step);
    void AverageNeighborhoods(const NoiseAverageParameters* parameters);

    float* samples;
    float octaveAmplitudes[13];
    float* octaveSources[13];
    int sideLength;
    int sizeExponent;
    unsigned int randomState;
};

// A race-specific object class override.
struct RandomMapRaceClass
{

    int race;
    stl::string className;
};

// Sample callback context containing a floating-point quantization interval.
class FloatGridQuantizer
{
public:
    FloatGridQuantizer* SetReciprocalInterval(int divisor);
    void QuantizeSample(int x, int y, float* value);

    float step;
};

// Sample callback context referencing a noise grid and averaging radius.
class FloatGridSmoother
{
public:
    void AverageSample(int x, int y, float* result);

    NoiseGenerator* grid;
    int radius;
};

// Sample attenuation context containing coordinate extent, edge fraction, and distance scale.
class NoiseEdgeFade
{
public:
    void FadeHorizontalSample(int x, int y, float* value);
    void FadeVerticalSample(int x, int y, float* value);

    int length;
    float edgeFraction;
    float distanceScale;
};

// Sample bounds and scale for normalization.
struct NoiseNormalizationRange
{

    float minimum;
    float maximum;
    float scale;
};
#pragma pack(pop)

void __stdcall RaiseFloatGridAlongLine(NoiseGenerator* grid, int x0, int y0, int x1, int y1, float value, int radius);

extern const float kUnitFloat;
extern const float kNoiseRandomSampleScale;
extern const float kHalfUnit;
extern const double kFloatingUnity;
