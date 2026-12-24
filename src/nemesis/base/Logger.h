#pragma once
#include "base/RandomGenerator.h"
#include "platform/CRuntime.h"
#include "resource/File.h"

class CFile;
struct DebugLogOutput;
class Logger;
class RandomGenerator;

#pragma pack(push, 2)
#pragma pack(push, 1)
// Packed polymorphic debug output state with enable flag and section nesting.
struct DebugLogOutput
{

    void** virtualTable;
    bool enabled;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
    int sectionDepth;
    bool sectionOpen;
};
#pragma pack(pop)

// Section handle referencing shared debug output and managing nesting.
class DebugLogSection
{
public:
    DebugLogSection* BeginSection(DebugLogOutput* sectionOutput);
    void EndSection();

    DebugLogOutput* output;
};

// Formatted logger with six trailing byte flags.
class Logger
{
public:
    ~Logger();
    const char* OpenFile(const char* filename);
    void Write(const char* message);
    Logger()
        : messageLength(0), messageCursor(0), file(nullptr), flushCountdown(10), lineStarted(false),
          continuationPending(false), outputEnabled(false), reportInvalidThread(true),
          fileEnabled(true), consoleEnabled(true)
    {
        memset(continuationPrefix, ' ', sizeof(continuationPrefix));
        continuationPrefix[1] = 0;
    }

    unsigned int messageLength;
    unsigned int messageCursor;
    char messageBuffer[16384];
    char continuationPrefix[132];
    RandomGenerator random;
    CFile* file;
    unsigned int flushCountdown;
    bool lineStarted;
    bool continuationPending;
    bool outputEnabled;
    bool reportInvalidThread;
    bool fileEnabled;
    bool consoleEnabled;
};
#pragma pack(pop)

void LogFormatted(Logger* logger, const char* format, ...);
void LogFormattedWithContinuationPrefix(Logger* logger, const char* format, ...);
Logger* GetLogger();
void DebugPrintf(const char* format, ...);
unsigned char PrintIndentedDebugLog(DebugLogOutput* output, const char* format, ...);

extern const char kLogBackupNumberSeparator[4];
extern int (__cdecl *g_renameFile)(const char*, const char*);
extern const char* g_fileOpenError;
extern void (*g_logCallback)(const char*);
extern char g_debugTextBuffer[];
