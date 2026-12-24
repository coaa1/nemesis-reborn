#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/File.h"

class CFile;
class ProfileEntry;

#pragma pack(push, 2)
// Named profiling section with XML suffix, activity state, and timing statistics.
class ProfileEntry
{
public:
    int AppendXmlStatistics(char* scratch, stl::string* output, __int64 cyclesPerMillisecond, __int64 elapsedCycles);
    ProfileEntry(const ProfileEntry& source);

    stl::string name;
    stl::string xmlTagSuffix;
    unsigned int active;
    unsigned __int64 minimumCycles;
    unsigned __int64 maximumCycles;
    unsigned __int64 totalCycles;
    unsigned __int64 startedCycles;
    unsigned int timingState;
    unsigned int sampleCount;
};

// Packed profiling state with global timing and owned section vector.
class Profiler
{
public:
    void Start();
    void Stop();
    int WriteXmlReport(CFile* output);
    void AccumulateSectionTime(int index);
    Profiler() : elapsedMilliseconds(0), elapsedCycles(0), running(0)
    {
        entries.reserve(16);
    }

    unsigned int startedMilliseconds;
    unsigned int elapsedMilliseconds;
    unsigned __int64 startedCycles;
    unsigned __int64 elapsedCycles;
    unsigned char running;
    stl::vector<ProfileEntry> entries;
};
#pragma pack(pop)

void InitializeProfiler();
void ShutdownProfiler(const char* outputTarget);
void ReadTimingCounter(__int64* result);
int GetElapsedMicroseconds(__int64 startCounter);

extern const float kThousandthScale;
extern const char g_profileXmlEnd[12];
extern const char g_profileGlobalXmlEnd[12];
extern const char g_profileDefaultMhzXml[16];
extern const char g_profileMhzXmlFormat[20];
extern const char g_profileTotalXmlFormat[24];
extern const char g_profileGlobalXmlStart[12];
extern const char g_profileXmlStart[12];
extern const char g_profileXmlDeclaration[80];
extern int g_useTickCountForTiming;
extern double g_performanceCounterTicksPerMicrosecond;
