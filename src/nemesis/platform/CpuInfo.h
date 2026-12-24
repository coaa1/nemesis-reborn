#pragma once

struct CpuIdentification;

#pragma pack(push, 2)
// Processor identification storage with model buffer, vendor, signature, and feature flags.
class CpuInfo
{
public:
    const char* GetVendorName();
    const char* GetIntelModelName();
    const char* GetModelName();

    char modelNameBuffer[68];
    char vendorId[16];
    unsigned short processorSignature;
    unsigned char reserved[2];   // allocated by the original, never read or written
    unsigned int featureFlags;
};

// CPUID vendor, signature, feature bits, and cache descriptor registers.
struct CpuIdentification
{

    unsigned int maxBasicLeaf;
    char vendorId[16];
    unsigned int processorSignature;
    unsigned int featureFlags;
    unsigned int cacheEax;
    unsigned int cacheEbx;
    unsigned int cacheEcx;
    unsigned int cacheEdx;
};
#pragma pack(pop)

unsigned int MeasureCpuClockMHz();
void QueryCpuIdentification(CpuIdentification* info);
