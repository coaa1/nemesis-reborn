#include "platform/CriticalSection.h"

#include "media/DirectMusicManager.h"

#include <new>

CountedCriticalSection::CountedCriticalSection()
{
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(criticalSection));
    acquisitionCount = 0;
}

CountedCriticalSection::~CountedCriticalSection()
{
    DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(criticalSection));
}

void CountedCriticalSection::Enter()
{
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(criticalSection));
    ++acquisitionCount;
}

void CountedCriticalSection::Leave()
{
    --acquisitionCount;
    LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(criticalSection));
}

void InitializeGlobalCriticalSection()
{
    new (&g_criticalSection) CountedCriticalSection;
    atexit(DestroyGlobalCriticalSection);
}

void DestroyGlobalCriticalSection()
{
    g_criticalSection.~CountedCriticalSection();
}
