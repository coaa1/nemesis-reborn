#pragma once
#include "platform/Win32.h"



#pragma pack(push, 2)
// C runtime file stream.
struct FILE
{

    char* _ptr;
    int _cnt;
    char* _base;
    int _flag;
    int _file;
    int _charbuf;
    int _bufsiz;
    char* _tmpfname;
};
#pragma pack(pop)

void ResetDiagnosticText();
int AppendDiagnosticText(const char* format, ...);
void AppendModuleDiagnostics(HMODULE module);
void LogSystemInformation();
void LogExceptionInformation(void* exception, const char* description);
void SaveReportText(const char* filename);

extern char* g_diagnosticTextEnd;
extern char* g_mapFilePath;
extern char g_diagnosticTextBuffer[];
