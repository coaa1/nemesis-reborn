#include "platform/CpuInfo.h"

#include "game/ScriptEnvironment.h"
#include "platform/CRuntime.h"
#include "platform/Win32.h"

namespace
{
extern "C" unsigned __int64 __readeflags();

extern "C" void __writeeflags(unsigned __int64 flags);

extern "C" void __cpuid(int* cpuInfo, int leaf);

#pragma intrinsic(__readeflags, __writeeflags, __cpuid)

constexpr unsigned int kIdentificationFlag = 0x00200000U;
constexpr unsigned int kSseFeature = 0x02000000U;
constexpr unsigned int kExtendedFeature = 0x80000000U;
constexpr unsigned int kExtendedFeaturesLeaf = 0x80000001U;
constexpr unsigned int kFamilyMask = 0x0f00U;
constexpr unsigned int kModelMask = 0x00f0U;
constexpr unsigned int kFamilyModelMask = 0x0ff0U;
constexpr unsigned int kPentiumFamily = 0x0500U;
constexpr unsigned int kPentiumIIFamily = 0x0600U;
constexpr unsigned int kPentiumProSignature = 0x0610U;
constexpr unsigned long kMeasurementMilliseconds = 1000UL;
constexpr unsigned int kCyclesPerMegacycle = 1000000U;
constexpr unsigned int kMegacycleRounding = kCyclesPerMegacycle / 2;

enum ProcessorFamilyModel
{
    Amd486 = 0x400,
    AmdK5Model0 = 0x500,
    AmdK5Model1 = 0x510,
    AmdK5Model2 = 0x520,
    AmdK5Model3 = 0x530,
    AmdK6Model6 = 0x560,
    AmdK6Model7 = 0x570,
    AmdK6Model8 = 0x580,
    AmdK6Model9 = 0x590,
    AmdK7Model0 = 0x600,
    AmdK7Model1 = 0x610,
    CyrixMediaGxModel4 = 0x440,
    Cyrix6x86Model5 = 0x520,
    CyrixMediaGxMmxModel4 = 0x540,
    CyrixMIIModel0 = 0x600
};
}

const char* CpuInfo::GetVendorName()
{
    if (_stricmp(vendorId, "AuthenticAMD") == 0)
    {
        return "AMD";
    }
    if (_stricmp(vendorId, "CyrixInstead") == 0)
    {
        return "Cyrix";
    }
    if (_stricmp(vendorId, "GenuineIntel") == 0)
    {
        return "Intel";
    }
    return "Unknown processor";
}

const char* CpuInfo::GetIntelModelName()
{
    const unsigned int family = processorSignature & kFamilyMask;
    const unsigned int model = (processorSignature & kModelMask) >> 4;
    if ((processorSignature & kFamilyModelMask) == kPentiumProSignature)
    {
        return "Pentium Pro";
    }
    if (featureFlags & kSseFeature)
    {
        sprintf(modelNameBuffer, "Pentium III (Model %d)", model);
        return modelNameBuffer;
    }
    if (family == kPentiumFamily)
    {
        sprintf(modelNameBuffer, "Pentium (Model %d)", model);
        return modelNameBuffer;
    }
    if (family == kPentiumIIFamily)
    {
        sprintf(modelNameBuffer, "Pentium II (Model %d)", model);
        return modelNameBuffer;
    }
    return "unknown family and model";
}

const char* CpuInfo::GetModelName()
{
    if (_stricmp(vendorId, "AuthenticAMD") == 0)
    {
        switch (processorSignature & kFamilyModelMask)
        {
        case Amd486: return "486 or 5X86";
        case AmdK5Model0: return "K5 (Model 0)";
        case AmdK5Model1: return "K5 (Model 1)";
        case AmdK5Model2: return "K5 (Model 2)";
        case AmdK5Model3: return "K5 (Model 3)";
        case AmdK6Model6: return "K6 (Model 6)";
        case AmdK6Model7: return "K6 (Model 7)";
        case AmdK6Model8: return "K6-2 (Model 8)";
        case AmdK6Model9: return "K6-3 (Model 9)";
        case AmdK7Model0: return "K7 (Model 0) Engineering sample";
        case AmdK7Model1: return "K7 (Model 1)";
        }
        return "unknown family and model";
    }
    if (_stricmp(vendorId, "CyrixInstead") == 0)
    {
        switch (processorSignature & kFamilyModelMask)
        {
        case CyrixMediaGxModel4: return "MediaGX (Model 4)";
        case Cyrix6x86Model5: return "6x86 (L) (Model 5)";
        case CyrixMediaGxMmxModel4: return "MediaGX MMX Enhaced (Model 4)";
        case CyrixMIIModel0: return "M II (Model 0)";
        }
        return "unknown family and model";
    }
    if (_stricmp(vendorId, "GenuineIntel") == 0)
    {
        return GetIntelModelName();
    }
    return kEmptyTextLiteral;
}

unsigned int MeasureCpuClockMHz()
{
    const unsigned long initialTick = GetTickCount();
    while (GetTickCount() == initialTick)
    {
    }

    const unsigned __int64 startCycles = __rdtsc();
    const unsigned long deadline = initialTick + kMeasurementMilliseconds;
    while (GetTickCount() <= deadline)
    {
    }
    const unsigned __int64 endCycles = __rdtsc();
    const unsigned int elapsedCycles = static_cast<unsigned int>(endCycles) - static_cast<unsigned int>(startCycles);
    return (elapsedCycles + kMegacycleRounding) / kCyclesPerMegacycle;
}

void QueryCpuIdentification(CpuIdentification* info)
{
    const unsigned int flags = static_cast<unsigned int>(__readeflags());
    __writeeflags(flags ^ kIdentificationFlag);
    if (((static_cast<unsigned int>(__readeflags()) ^ flags) & kIdentificationFlag) == 0)
    {
        *info = CpuIdentification{};
        return;
    }

    int registers[4];
    __cpuid(registers, 0);
    info->maxBasicLeaf = static_cast<unsigned int>(registers[0]);
    memcpy(info->vendorId, &registers[1], sizeof(registers[1]));
    memcpy(&info->vendorId[8], &registers[2], sizeof(registers[2]));
    memcpy(&info->vendorId[4], &registers[3], sizeof(registers[3]));
    info->vendorId[12] = '\0';

    __cpuid(registers, 1);
    info->processorSignature = static_cast<unsigned int>(registers[0]);
    info->featureFlags = static_cast<unsigned int>(registers[3]);

    if (info->maxBasicLeaf > 1)
    {
        __cpuid(registers, 2);
        info->cacheEax = static_cast<unsigned int>(registers[0]);
        info->cacheEbx = static_cast<unsigned int>(registers[1]);
        info->cacheEcx = static_cast<unsigned int>(registers[2]);
        info->cacheEdx = static_cast<unsigned int>(registers[3]);
    }

    __cpuid(registers, static_cast<int>(kExtendedFeature));
    if (static_cast<unsigned int>(registers[0]) > kExtendedFeature)
    {
        __cpuid(registers, static_cast<int>(kExtendedFeaturesLeaf));
        if (static_cast<unsigned int>(registers[3]) & kExtendedFeature)
        {
            info->featureFlags |= kExtendedFeature;
        }
    }
}
