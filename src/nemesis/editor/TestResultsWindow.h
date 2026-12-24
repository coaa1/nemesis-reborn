#pragma once
#include "stl/string.h"
#include "ui/Dialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

class CUISList;
class CWindow;
class InterfaceDialog;

#pragma pack(push, 2)
class TestResultsWindow : public InterfaceDialog
{
public:
    virtual ~TestResultsWindow()
    {
    }
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    TestResultsWindow(CWindow* parent) : InterfaceDialog(parent)
    {
    }
    TestResultsWindow() : InterfaceDialog(g_uiRootWindow)
    {
    }
};
#pragma pack(pop)

void ReportValidationMessageToConsole(const stl::string* message, const char* unused, int severity);
void PrintValidationMessage(const stl::string* message, const char* source, int line);
void AppendTestDiagnostic(const stl::string* message, const char* unused, int severity);
int RunTestsAndShowResults();

extern char g_errorPrefix[8];
extern char g_warningPrefix[10];
extern CUISList* g_testResultsControl;
extern int g_modalDialogActive;
