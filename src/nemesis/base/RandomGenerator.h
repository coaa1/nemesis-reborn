#pragma once



#pragma pack(push, 2)
// Abstract random number generator: a seed and the operations RandomGenerator and ParkMillerRandomGenerator implement.
class RandomNumberGenerator
{
public:
    virtual ~RandomNumberGenerator()
    {
    }
    virtual void Reset();
    virtual void SetSeedFromPointer(const unsigned int* seed, unsigned int unused) = 0;
    virtual void SetSeed(unsigned int seed) = 0;
    virtual unsigned int GetSeed();
    virtual int NextInt(int first, int second) = 0;
    virtual void SeedFromSystemTime() = 0;

    unsigned int seed;
};

// Likely RandomGenerator derivative adding Park-Miller multiplier and modulus.
class ParkMillerRandomGenerator : public RandomNumberGenerator
{
public:
    virtual void SetSeedFromPointer(const unsigned int* seed, unsigned int unused);
    virtual void SetSeed(unsigned int seed);
    virtual int NextInt(int first, int second);
    virtual void SeedFromSystemTime();
    ParkMillerRandomGenerator();

    int randomMaximum;
    int multiplier;
    int modulus;
};

// Polymorphic random generator storing a seed and range-scaling maximum.
class RandomGenerator : public RandomNumberGenerator
{
public:
    virtual void SetSeedFromPointer(const unsigned int* seed, unsigned int unused);
    virtual void SetSeed(unsigned int seed);
    virtual int NextInt(int first, int second);
    virtual void SeedFromSystemTime();
    RandomGenerator();

    int randomMaximum;
};
#pragma pack(pop)

extern unsigned int g_randomStateModulus;
