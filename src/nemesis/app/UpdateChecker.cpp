#include "app/UpdateChecker.h"

#include "base/Memory.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "resource/File.h"
#include "resource/IniConfiguration.h"
#include "ui/BasicGame.h"
#include "ui/HelpViewer.h"
#include "ui/MultiplayerLobby.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"

#include "stl/string.h"

namespace
{
#include <wininet.h>

const char* const kUpdateFileName = "./update.xml";
const char* const kUpdateBaseUrl = "http://haemimontgames.com/punicwars/update/update";
const char* const kUpdateExtension = ".xml";
const char* const kUpdateAgent = "Celtic Kings TPW (demo) Updater";

// How old update.xml must be, in FILETIME units (100 ns), before the server is asked again: three days.
const __int64 kUpdateCheckInterval = 3 * 24 * 60 * 60 * 10000000LL;

const unsigned int kSettingsSectionIndexSize = 0x20;
const unsigned int kSettingsEntryIndexSize = 0x80;
const DWORD kHttpStatusOk = 200;
const DWORD kUpdateDownloadCapacity = 0xfff0;

const DWORD kUpdateRequestFlags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES |
    INTERNET_FLAG_PRAGMA_NOCACHE;

const int kReadExistingMode = 0x41;
const int kWriteCreateMode = 0x8e;

__int64 FileTimeValue(const FILETIME& time)
{
    return static_cast<__int64>(static_cast<unsigned __int64>(time.dwHighDateTime) << 32 | time.dwLowDateTime);
}

HINTERNET OpenUpdateUrl(HINTERNET internet, const stl::string& url, DWORD* status, DWORD* statusSize)
{
    HINTERNET request = InternetOpenUrlA(internet, url.c_str(), nullptr, 0, kUpdateRequestFlags, 0);
    HttpQueryInfoA(request, HTTP_QUERY_FLAG_NUMBER | HTTP_QUERY_STATUS_CODE, status, statusSize, nullptr);
    return request;
}

const char kUpdateFileNameText[] = "./update.xml";

class ScopedLock
{
public:
    explicit ScopedLock(CRITICAL_SECTION* section) : section(section)
    {
        EnterCriticalSection(section);
    }
    ~ScopedLock()
    {
        LeaveCriticalSection(section);
    }

private:
    CRITICAL_SECTION* section;
};

HANDLE OpenSavedUpdate()
{
    return CreateFileA(kUpdateFileNameText, GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}
}

unsigned long __stdcall CheckForUpdatesThread(void* context)
{
    UpdateCheckState* state = static_cast<UpdateCheckState*>(context);
    char existing[65536];
    char downloaded[65536];
    char language[256];

    IniFile* settings = new IniFile(kSettingsSectionIndexSize, kSettingsEntryIndexSize, g_memoryPointerPool, 0);
    settings->LoadFromFile("Settings.ini");
    int updatePending = 0;
    settings->GetConfiguration()->ReadInteger("Update", "NewUpdate", &updatePending);
    delete settings;
    if (updatePending)
        return 0;

    SYSTEMTIME systemTime;
    FILETIME now;
    GetSystemTime(&systemTime);
    SystemTimeToFileTime(&systemTime, &now);
    HANDLE file = CreateFileA(kUpdateFileName, GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        FILETIME modified;
        GetFileTime(file, nullptr, nullptr, &modified);
        CloseHandle(file);
        const __int64 current = FileTimeValue(now);
        const __int64 previous = FileTimeValue(modified);
        if (current < previous || current - previous < kUpdateCheckInterval)
            return 0;    // update.xml is recent enough (or dated in the future)
    }

    DWORD connection;
    if (!InternetGetConnectedState(&connection, 0))
        return 0;
    int demoVersion;
    g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &demoVersion);
    GetVersion();
    HINTERNET internet = InternetOpenA(kUpdateAgent, INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!internet)
    {
        GetLastError();
        return 0;
    }

    strcpy(language, g_localizationMountState.GetSelectedLanguage()->c_str());
    _strlwr(language);
    stl::string url = stl::string(kUpdateBaseUrl) + "." + stl::string(language) + kUpdateExtension;

    DWORD status;
    DWORD statusSize = sizeof(status);
    HINTERNET request = OpenUpdateUrl(internet, url, &status, &statusSize);
    if (!request || status != kHttpStatusOk)
    {
        stl::string fallback = stl::string(kUpdateBaseUrl) + kUpdateExtension;
        request = OpenUpdateUrl(internet, fallback, &status, &statusSize);
        if (!request || status != kHttpStatusOk)
        {
            GetLastError();
            InternetCloseHandle(internet);
            return 0;
        }
    }

    DWORD bytesRead = 0;
    const BOOL received = InternetReadFile(request, downloaded, kUpdateDownloadCapacity, &bytesRead);
    InternetCloseHandle(internet);
    InternetCloseHandle(request);
    if (!received)
    {
        GetLastError();
        return 0;
    }

    const char* error;
    bool changed = false;
    CFile* stream = g_openFile(kUpdateFileName, kReadExistingMode, &error);
    if (!stream || stream->GetSize() != bytesRead)
    {
        changed = true;
    }
    else
    {
        error = stream->Read(existing, bytesRead, nullptr);
        if (!error && CompareMemory(reinterpret_cast<const unsigned char*>(downloaded),
                reinterpret_cast<const unsigned char*>(existing), bytesRead))
            changed = true;
    }
    delete stream;

    if (changed)
    {
        const DWORD attributes = GetFileAttributesA(kUpdateFileName);
        if (attributes != INVALID_FILE_ATTRIBUTES)
            SetFileAttributesA(kUpdateFileName, attributes & ~FILE_ATTRIBUTE_READONLY);
        stream = g_openFile(kUpdateFileName, kWriteCreateMode, &error);
        if (stream)
        {
            error = stream->Write(downloaded, bytesRead, nullptr);
            if (error)
                changed = false;
            delete stream;
            if (changed)
            {
                EnterCriticalSection(state->GetLock());
                state->hasNewUpdate = TRUE;
                if (g_menuFrame && g_menuFrame->settings)
                    g_menuFrame->settings->GetConfiguration()->SetInteger("Update", "NewUpdate", 1);
                LeaveCriticalSection(state->GetLock());
            }
        }
    }
    return 0;
}

void StartUpdateCheckThread()
{
    if (!g_updateCheckState)
        g_updateCheckState = new UpdateCheckState;
}

void StopUpdateCheckThread()
{
    if (!g_updateCheckState)
        return;
    delete g_updateCheckState;
    g_updateCheckState = nullptr;
}

bool HasPendingUpdate()
{
    if (g_updateCheckState)
    {
        ScopedLock lock(g_updateCheckState->GetLock());
        if (g_updateCheckState->hasNewUpdate)
            return true;
    }

    int newUpdate = 0;
    g_menuFrame->settings->GetConfiguration()->ReadInteger("Update", "NewUpdate", &newUpdate);
    g_newUpdateSettingChecked = true;
    return newUpdate != 0;
}

void ShowUpdateInformation()
{
    g_menuFrame->settings->GetConfiguration()->SetString("Update", "NewUpdate", kClearedNewUpdateText);

    if (g_updateCheckState)
    {
        ScopedLock lock(g_updateCheckState->GetLock());
        g_updateCheckState->hasNewUpdate = FALSE;
    }

    HANDLE file = OpenSavedUpdate();
    if (file == INVALID_HANDLE_VALUE)
        return;
    CloseHandle(file);
    ShowHelpWithConfiguration(kEmptyTextLiteral, "gameini/Help/Update.ini", kUpdateFileNameText);
}

bool IsUpdateFileAvailable()
{
    HANDLE file = CreateFileA("./update.xml", GENERIC_READ, 0, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    CloseHandle(file);
    return true;
}
