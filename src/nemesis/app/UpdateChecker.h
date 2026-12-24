#pragma once
#include "platform/Win32.h"

struct UpdateCheckState;

unsigned long __stdcall CheckForUpdatesThread(void* context);

#pragma pack(push, 2)
// Shared update-check worker state.
struct UpdateCheckState
{
    UpdateCheckState() : hasNewUpdate(FALSE)
    {
        const DWORD stackSize = 4096;
        InitializeCriticalSection(GetLock());
        thread = CreateThread(nullptr, stackSize, CheckForUpdatesThread, this, 0, &threadId);
    }
    ~UpdateCheckState()
    {
        EnterCriticalSection(GetLock());
        TerminateThread(thread, 0);
        CloseHandle(thread);
        LeaveCriticalSection(GetLock());
        DeleteCriticalSection(GetLock());
    }
    CRITICAL_SECTION* GetLock()
    {
        return reinterpret_cast<CRITICAL_SECTION*>(lockStorage);
    }

    void* thread;
    unsigned long threadId;
    char lockStorage[24];
    int hasNewUpdate;
};
#pragma pack(pop)

void StartUpdateCheckThread();
void StopUpdateCheckThread();
bool HasPendingUpdate();
void ShowUpdateInformation();
bool IsUpdateFileAvailable();

extern const char kClearedNewUpdateText[2];
extern UpdateCheckState* g_updateCheckState;
extern bool g_newUpdateSettingChecked;
