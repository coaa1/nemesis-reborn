#include "base/RandomGenerator.h"

#include "platform/CRuntime.h"

namespace
{
const int RuntimeRandomMaximum = 32767;
const int ParkMillerMultiplier = 16807;
const int ParkMillerModulus = 2147483647;
const unsigned int SystemTimeSeedMask = 0xfff;
}

void RandomNumberGenerator::Reset()
{
    SetSeed(seed);
}

RandomGenerator::RandomGenerator()
    : randomMaximum(RuntimeRandomMaximum)
{
}

void RandomGenerator::SetSeed(unsigned int value)
{
    seed = value;
    srand(value);
}

int RandomGenerator::NextInt(int first, int second)
{
    if (first == second)
    {
        return first;
    }

    const int lower = first < second ? first : second;
    const unsigned int width = first < second
        ? static_cast<unsigned int>(second) - static_cast<unsigned int>(first)
        : static_cast<unsigned int>(first) - static_cast<unsigned int>(second);
    const int randomValue = rand();
    const int divisor = randomMaximum;
    const int product = static_cast<int>(static_cast<unsigned int>(randomValue) * width);
    int offset = product / divisor;
    if (product % divisor > (divisor >> 1))
    {
        offset = static_cast<int>(static_cast<unsigned int>(offset) + 1U);
    }
    return static_cast<int>(static_cast<unsigned int>(offset) + static_cast<unsigned int>(lower));
}

void RandomGenerator::SetSeedFromPointer(const unsigned int* value, unsigned int unused)
{
    SetSeed(*value);
}

ParkMillerRandomGenerator::ParkMillerRandomGenerator()
    : randomMaximum(ParkMillerModulus), multiplier(ParkMillerMultiplier), modulus(ParkMillerModulus)
{
}

void ParkMillerRandomGenerator::SetSeed(unsigned int value)
{
    seed = value;
}

void RandomGenerator::SeedFromSystemTime()
{
    SetSeed(time(nullptr) & SystemTimeSeedMask);
}

int ParkMillerRandomGenerator::NextInt(int first, int second)
{
    if (first == second)
    {
        return first;
    }

    const int lower = first < second ? first : second;
    const unsigned int distance = first < second
        ? static_cast<unsigned int>(second) - static_cast<unsigned int>(first)
        : static_cast<unsigned int>(first) - static_cast<unsigned int>(second);
    const unsigned int next = static_cast<unsigned int>(multiplier) * seed
        + static_cast<unsigned int>(modulus);
    const unsigned int offset = next % (distance + 1U);
    seed = next;
    seed = next % g_randomStateModulus;
    return static_cast<int>(offset + static_cast<unsigned int>(lower));
}
