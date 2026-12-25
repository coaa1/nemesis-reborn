#include "base/Logger.h"

#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "game/ScriptAI.h"
#include "resource/File.h"
#include "resource/NativeFile.h"
#include "world/MapFileCodec.h"

namespace
{
const unsigned int kLogFlushInterval = 10;
const int kLogOpenMode = 14;
const int kBackupFilenameExtraCapacity = 20;
const int kSmallestBackupNumber = 1000;
const int kLargestBackupNumber = 9999;
const unsigned int kDebugIndentWidth = 2;
const unsigned int kDebugMessageCapacity = 1024;

void EmitLogMessage(Logger* logger, const char* message)
{
    if (g_logCallback)
    {
        g_logCallback(message);
    }
    OutputDebugStringA(message);

    if (logger->file)
    {
        CFile* destinationFile = logger->file;
        unsigned int bytesWritten;
        const int length = StringLength(message);
        if (destinationFile->Write(message, length, &bytesWritten))
        {
            if (g_logCallback)
            {
                g_logCallback("Cannot write to log file!");
            }
            OutputDebugStringA("Cannot write to log file!");
            delete logger->file;
            logger->file = 0;
        }
    }

    if (--logger->flushCountdown == 0)
    {
        logger->flushCountdown = kLogFlushInterval;
        if (logger->file)
        {
            logger->file->Flush();
        }
    }
}

struct LogBackupBuffer
{
    char* text;

    ~LogBackupBuffer()
    {
        if (text)
        {
            GetMemoryPool()->Free(text);
        }
    }
};

const char LINE_BREAK[] = "\r\n";
const unsigned int WRITES_PER_FLUSH = 10;

__forceinline void ShowMessage(const char* message)
{
    if (g_logCallback)
    {
        g_logCallback(message);
    }
    OutputDebugStringA(message);
}

const char* WriteToFile(CFile* file, const char* message, unsigned int* bytesWritten)
{
    if (!file)
    {
        return nullptr;
    }
    return file->Write(message, StringLength(message), bytesWritten);
}

__forceinline void EmitMessage(Logger* logger, const char* message, unsigned int* bytesWritten)
{
    ShowMessage(message);

    if (WriteToFile(logger->file, message, bytesWritten))
    {
        ShowMessage("Cannot write to log file!");
        delete logger->file;
        logger->file = nullptr;
    }

    if (--logger->flushCountdown == 0)
    {
        logger->flushCountdown = WRITES_PER_FLUSH;
        if (logger->file)
        {
            logger->file->Flush();
        }
    }
}
}

void LogFormatted(Logger* logger, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsprintf(logger->messageBuffer, format, arguments);
    va_end(arguments);
    EmitLogMessage(logger, logger->messageBuffer);
}

// Compiler gap: not proven equal to the original (different: 229 of 271 trials agree. First difference: return value: original 0x0, rebuilt 0xc000). The game runs the original machine code for this function.
void LogFormattedWithContinuationPrefix(Logger* logger, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsprintf(logger->messageBuffer, format, arguments);
    va_end(arguments);

    unsigned int bytesWritten;
    char* lineEnd = FindStringCharacter(logger->messageBuffer, '\n');
    if (!lineEnd || !lineEnd[1])
    {
        EmitMessage(logger, logger->messageBuffer, &bytesWritten);
        return;
    }

    char* line = lineEnd + 1;
    *lineEnd = 0;
    EmitMessage(logger, logger->messageBuffer, reinterpret_cast<unsigned int*>(&line));
    EmitMessage(logger, LINE_BREAK, &bytesWritten);

    for (;;)
    {
        lineEnd = FindStringCharacter(line, '\n');
        if (lineEnd)
        {
            *lineEnd = 0;
        }
        EmitMessage(logger, logger->continuationPrefix, &bytesWritten);
        EmitMessage(logger, line, &bytesWritten);
        if (!lineEnd || !lineEnd[1])
        {
            return;
        }
        line = lineEnd + 1;
        logger->Write(LINE_BREAK);
    }
}

Logger::~Logger()
{
    delete file;
}

const char* Logger::OpenFile(const char* filename)
{
    delete file;
    file = 0;

    if (g_fileExists(filename))
    {
        const int capacity = StringLength(filename) + kBackupFilenameExtraCapacity;
        LogBackupBuffer backup = {static_cast<char*>(GetMemoryPool()->Allocate(capacity))};
        if (!backup.text)
        {
            if (g_logCallback)
            {
                g_logCallback("Problem with allocating memory");
            }
            OutputDebugStringA("Problem with allocating memory");
            return g_fileOpenError;
        }

        CopyString(backup.text, filename);
        random.SeedFromSystemTime();
        while (g_fileExists(backup.text))
        {
            CopyString(backup.text, filename);
            AppendString(backup.text, kLogBackupNumberSeparator);
            const int number = random.NextInt(kSmallestBackupNumber, kLargestBackupNumber);
            char suffix[8];
            FormatLong(number, suffix);
            AppendString(backup.text, suffix);
        }

        if (g_renameFile(filename, backup.text))
        {
            if (g_logCallback)
            {
                g_logCallback("Problem with FileRename");
            }
            OutputDebugStringA("Problem with FileRename");
            return g_fileOpenError;
        }
    }

    const char* error;
    file = g_openFile(filename, kLogOpenMode, &error);
    if (!error && file)
    {
        return 0;
    }
    if (g_logCallback)
    {
        g_logCallback("Cannot open log file");
    }
    OutputDebugStringA("Cannot open log file");
    return g_fileOpenError;
}

__declspec(noinline) void Logger::Write(const char* message)
{
    EmitLogMessage(this, message);
}

Logger* GetLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void DebugPrintf(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsprintf(g_debugTextBuffer, format, arguments);
    va_end(arguments);
    OutputDebugStringA(g_debugTextBuffer);
}

unsigned char PrintIndentedDebugLog(DebugLogOutput* output, const char* format, ...)
{
    if (!output->enabled)
    {
        return output->enabled;
    }

    char message[kDebugMessageCapacity];
    unsigned int padding = static_cast<unsigned int>(output->sectionDepth) * kDebugIndentWidth;
    if (static_cast<int>(padding) > 0)
    {
        memset(message, ' ', padding);
    }
    char* destination = output->sectionDepth > 0 ? message + padding : message;
    va_list arguments;
    va_start(arguments, format);
    vsprintf(destination, format, arguments);
    va_end(arguments);
    // The debug output is the section view of the log file the hero writes to (see CVXHero::GetDebugLog).
    return static_cast<unsigned char>(reinterpret_cast<InlinePathFile*>(output)->OpenAppendTextAndSubmitArgument(message));
}

DebugLogSection* DebugLogSection::BeginSection(DebugLogOutput* sectionOutput)
{
    output = sectionOutput;
    ++sectionOutput->sectionDepth;
    sectionOutput->sectionOpen = false;
    return this;
}

void DebugLogSection::EndSection()
{
    DebugLogOutput* sectionOutput = output;
    if (sectionOutput->sectionOpen)
    {
        PrintIndentedDebugLog(sectionOutput, "}\n");
    }
    --sectionOutput->sectionDepth;
    if (sectionOutput->sectionDepth < 0)
    {
        PrintIndentedDebugLog(sectionOutput, "** error-debug_log : section sequence mismatch! **\n");
    }
    sectionOutput->sectionOpen = sectionOutput->sectionDepth > 0;
}
