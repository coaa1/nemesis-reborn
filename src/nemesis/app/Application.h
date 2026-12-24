#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "platform/OSWindow.h"
#include "ui/DragDrop.h"
#include "ui/Window.h"

class CDesktop;
class CObject;
class CursorManager;
struct DragBitmapPlacement;
class OSWindow;
class PlatformWindow;
class Point16;
class Profiler;
class Rect16;
class ValueList;

#pragma pack(push, 2)
class GameDesktop : public CDesktop
{
public:
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual void UpdateMouseHover(int force);
    void SubmitTranslatedDragBitmapBounds(DragBitmapPlacement* placement);
    GameDesktop(OSWindow* owner) : CDesktop(owner)
    {
    }

    Point16 dragCursorPosition;
};
#pragma pack(pop)

bool ReturnFalseForInitializationCheck();
void UpdateEmptyPackCreationTimes();
int CheckCdRomFileExists();
int RestoreDisplayAndExitOnMatchingEvent(void* event);
void InitializeGlobalEmptyString();
void DestroyGlobalEmptyString();
void InitializeTestSvgFilename();
void DestroyTestSvgFilename();
void InitializeNonameString();
void RegisterEarlyEmptyExitCallback();
void ReturnFromEarlyExitCallback();
void RegisterMiddleEmptyExitCallback();
void ReturnFromMiddleExitCallback();
void RegisterLateEmptyExitCallback();
void ReturnFromLateExitCallback();
int HandleApplicationEvent(void* event, int* result);
void InitializeApplicationPlatform();
int DescribeFontPropertyWithFixedRequestLimit(int request, const CObject* resource, int* value, short* flags);
void CleanLogDirectory();
void LoadDirectoryPackArchives(const char* directory, ValueList* destination, const char* prefix);
void InitializeGameFileSystem();
void InitializeGameRuntime();
void ShutdownApplicationSubsystems(const char* configFilename);
unsigned int ConfigureDisplayViewport(int switchMode, int width, int height);
int LoadApplicationConfiguration(const char* configFilename);
int HandleApplicationException(void* exceptionContext, const char* message);
void RegisterGameInstallation();
void LocalizeNonameString();
unsigned int RunApplication();
void UpdateAutomaticProfiling();
void AppendDebugOutputPathComponent(stl::string component);
void CopyFileToDebugDirectory(const char* filename);

extern const char* g_instanceMutexName;
extern const char* const kSessionCancellationResult;
extern unsigned short g_originalDisplayMode;
extern int g_splashEnabled;
extern Profiler* g_profiler;
extern char* g_commandLine;
extern char* g_lastLoadedSavegameNameEnd;
extern char g_multiplayerMap[];
extern CursorManager* g_cursorManager;
extern unsigned char g_betaExpired;
extern unsigned char g_exitAtSaveStateTransfer;
extern bool g_showingBetaExpiryMessage;
extern stl::string g_emptyString;
extern char* g_assignableLaunchTextEnd;
extern char* g_initialEmptyStringAllocationEnd;
extern char g_scriptCompileStatsFilename[256];
extern unsigned char g_automaticProfilingInitializationBits;
extern char* g_testSvgFilenameAllocationEnd;
extern stl::string g_sessionOutputStem;
extern char* g_sessionOutputStemEnd;
extern char g_profileOutputFilename[256];
extern stl::string g_nonameString;
extern char g_profileScript[256];
extern unsigned int g_previousProfilingUpdateTime;
extern int g_runtimeProbeCrashEnabled;
extern PlatformWindow* g_applicationWindowInterface;
extern int g_mainMenuEnabled;
extern int g_automaticProfilingActive;
extern int g_automaticProfilingEnabled;
extern unsigned int g_profilingTriggerFrameTime;
extern unsigned int g_profilingFrameTimeLimit;
extern unsigned int g_profilingCompletionFrameCount;
extern int g_exceptionHandlerDisabled;
extern char g_cdRomRelativeFilePath[];
extern char g_publisher[128];
extern unsigned int g_profilingConsecutiveFrameCount;
