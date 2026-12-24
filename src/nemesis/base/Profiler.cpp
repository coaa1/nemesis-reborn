#include "base/Profiler.h"

#include "app/Application.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"

#include "stl/string.h"

namespace
{
const unsigned int kMicrosecondsPerMillisecond = 1000;
const int kProfileOutputOpenFlags = 14;

void StartProfileTiming(Profiler& profiler)
{
    if (profiler.running)
        return;

    profiler.startedMilliseconds = timeGetTime();
    profiler.running = 1;
    profiler.startedCycles = __rdtsc();

    for (unsigned int index = 0; index < profiler.entries.size(); ++index)
    {
        if (profiler.entries[index].active)
            profiler.entries[index].startedCycles = __rdtsc();
    }
}

void StopProfileTiming(Profiler& profiler)
{
    if (!profiler.running)
        return;

    for (unsigned int index = 0; index < profiler.entries.size(); ++index)
    {
        if (profiler.entries[index].active)
            profiler.AccumulateSectionTime(index);
    }

    const unsigned __int64 now = __rdtsc();
    profiler.elapsedCycles += now - profiler.startedCycles;
    profiler.elapsedMilliseconds += timeGetTime() - profiler.startedMilliseconds;
    profiler.running = 0;
}
}

void Profiler::Start()
{
    StartProfileTiming(*this);
}

void Profiler::Stop()
{
    StopProfileTiming(*this);
}

int Profiler::WriteXmlReport(CFile* output)
{
    if (!output)
        return 0;

    const unsigned char wasRunning = running;
    if (wasRunning)
    {
        if (running)
    {
        for (unsigned int index = 0; index < entries.size(); ++index)
        {
            if (entries[index].active)
                AccumulateSectionTime(index);
        }
        const unsigned __int64 now = __rdtsc();
        elapsedCycles += now - startedCycles;
        elapsedMilliseconds += timeGetTime() - startedMilliseconds;
        running = 0;
    }
    }

    stl::string text;
    timeGetTime();
    text.append(g_profileXmlDeclaration);
    text.append(g_profileXmlStart);
    text.append(g_profileGlobalXmlStart);

    char scratch[8192];
    sprintf(scratch, g_profileTotalXmlFormat,
            static_cast<double>(static_cast<unsigned __int64>(elapsedMilliseconds)) * kThousandthScale);
    text.append(scratch);

    if (elapsedMilliseconds)
    {
        const unsigned __int64 mhz =
            elapsedCycles / (static_cast<unsigned __int64>(elapsedMilliseconds) * kMicrosecondsPerMillisecond);
        sprintf(scratch, g_profileMhzXmlFormat, mhz);
    }
    else
    {
        sprintf(scratch, g_profileDefaultMhzXml);
    }
    text.append(scratch);
    text.append(g_profileGlobalXmlEnd);

    if (elapsedMilliseconds)
    {
        const unsigned __int64 cyclesPerMillisecond = elapsedCycles / elapsedMilliseconds;
        for (unsigned int index = 0; index < entries.size(); ++index)
            entries[index].AppendXmlStatistics(scratch, &text, cyclesPerMillisecond, elapsedCycles);
    }

    text.append(g_profileXmlEnd);
    output->Write(text.c_str(), text.size(), 0);

    if (wasRunning && !running)
        StartProfileTiming(*this);

    return 0;
}

int ProfileEntry::AppendXmlStatistics(char* scratch, stl::string* output,
                                    __int64 cyclesPerMillisecond, __int64 elapsedCycles)
{
    if (sampleCount == 0)
        return 0;

    EscapeMarkupText(&name);
    const double total = static_cast<double>(static_cast<__int64>(totalCycles));
    const double elapsed = static_cast<double>(elapsedCycles);
    const unsigned __int64 divisor = cyclesPerMillisecond / kMicrosecondsPerMillisecond;
    const double percentage = total * kPercentageFullScale / elapsed;
    const double proportion = total / elapsed;
    const unsigned __int64 totalMilliseconds = totalCycles / divisor;
    const unsigned __int64 average = totalCycles / (static_cast<unsigned __int64>(sampleCount) * divisor);
    const unsigned __int64 maximum = maximumCycles / divisor;
    const unsigned __int64 minimum = minimumCycles / divisor;

    sprintf(scratch,
            "<section%s name=\"%s\"  times=\"%d\" min=\"%I64d\" max=\"%I64d\" avg=\"%I64d\" "
            "total=\"%I64d\" part=\"%1.5f\" part_percent=\"%2.2f\"/>\n",
            xmlTagSuffix.c_str(), name.c_str(), sampleCount, minimum, maximum, average,
            totalMilliseconds, proportion, percentage);
    output->append(scratch);
    return 0;
}

void Profiler::AccumulateSectionTime(int index)
{
    const unsigned __int64 now = __rdtsc();
    const unsigned __int64 elapsed = now - entries[index].startedCycles;
    if (elapsed < entries[index].minimumCycles)
        entries[index].minimumCycles = elapsed;
    if (elapsed > entries[index].maximumCycles)
        entries[index].maximumCycles = elapsed;
    entries[index].totalCycles += elapsed;
    ++entries[index].sampleCount;
}

void InitializeProfiler()
{
    if (g_profiler)
        return;

    g_profiler = new Profiler;
}

void ShutdownProfiler(const char* outputTarget)
{
    if (!outputTarget)
    {
        Profiler* profiler = g_profiler;
        if (profiler->running)
    {
        for (unsigned int index = 0; index < profiler->entries.size(); ++index)
        {
            if (profiler->entries[index].active)
                profiler->AccumulateSectionTime(index);
        }
        const unsigned __int64 now = __rdtsc();
        profiler->elapsedCycles += now - profiler->startedCycles;
        profiler->elapsedMilliseconds += timeGetTime() - profiler->startedMilliseconds;
        profiler->running = 0;
    }
        profiler->WriteXmlReport(0);
        profiler = g_profiler;
        delete profiler;
        return;
    }

    CFile* output = g_openFile(outputTarget, kProfileOutputOpenFlags, &outputTarget);
    Profiler* profiler = g_profiler;
    if (profiler->running)
    {
        for (unsigned int index = 0; index < profiler->entries.size(); ++index)
        {
            if (profiler->entries[index].active)
                profiler->AccumulateSectionTime(index);
        }
        const unsigned __int64 now = __rdtsc();
        profiler->elapsedCycles += now - profiler->startedCycles;
        profiler->elapsedMilliseconds += timeGetTime() - profiler->startedMilliseconds;
        profiler->running = 0;
    }
    profiler->WriteXmlReport(output);
    profiler = g_profiler;
    delete profiler;
    delete output;
}

ProfileEntry::ProfileEntry(const ProfileEntry& source)
    : name(source.name),
      xmlTagSuffix(source.xmlTagSuffix),
      active(source.active),
      minimumCycles(source.minimumCycles),
      maximumCycles(source.maximumCycles),
      totalCycles(source.totalCycles),
      startedCycles(source.startedCycles),
      timingState(source.timingState),
      sampleCount(source.sampleCount)
{
}

void ReadTimingCounter(__int64* result)
{
    if (g_useTickCountForTiming == 0)
    {
        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        *result = counter.QuadPart;
    }
    else
    {
        *result = static_cast<unsigned __int64>(GetTickCount());
    }
}

int GetElapsedMicroseconds(__int64 startCounter)
{
    if (g_useTickCountForTiming == 0)
    {
        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        const __int64 elapsed = counter.QuadPart - startCounter;
        return static_cast<int>(static_cast<__int64>(elapsed / g_performanceCounterTicksPerMicrosecond));
    }

    return static_cast<int>((GetTickCount() - static_cast<unsigned long>(startCounter))
                            * kMicrosecondsPerMillisecond);
}
