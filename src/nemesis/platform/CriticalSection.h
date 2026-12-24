#pragma once



#pragma pack(push, 2)
// Windows critical-section wrapper tracking outstanding recursive acquisitions.
class CountedCriticalSection
{
public:
    CountedCriticalSection();
    ~CountedCriticalSection();
    void Enter();
    void Leave();

    unsigned char criticalSection[24];
    unsigned char reserved[40];   // allocated by the original, never read or written
    unsigned int acquisitionCount;
};
#pragma pack(pop)

void InitializeGlobalCriticalSection();
void DestroyGlobalCriticalSection();
