#include "editor/TestResultsWindow.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/MapEditorGame.h"
#include "editor/MapValidation.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjectLists.h"
#include "graphics/CursorManager.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

#include "stl/string.h"

namespace
{
enum ValidationSeverity
{
    kValidationError = 0,
    kValidationWarning = 1
};

enum
{
    diagnosticError = 0,
    diagnosticWarning = 1,
    diagnosticControlId = 0x6000,
    commandNotification = 0x12345604,
    acceptResultsCommand = 0x5001,
    closeResultsCommand = 0x5002,
    windowVisible = 0x2,
    modalWindowFlags = 0x402
};

enum TestSeverity
{
    TEST_SEVERITY_ERROR = 0,
    TEST_SEVERITY_WARNING = 1
};

enum ResultsWindowFlags
{
    resultsWindowVisible = 0x2,
    resultsModalWindowFlags = 0x402
};

int RunTestsInWindow(InterfaceDialog* window)
{
    Rect16 bounds = {40, 50, 640, 650};
    window->LoadFromFile("EditorIni/TestWnd.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    window->Initialize();
    window->SetBounds(&bounds, 1, 1);
    window->ModifyFlags(0, resultsWindowVisible, 1);
    g_uiRootWindow->BringChildToFront(window, 1);

    g_testResultsControl->drawRowCallback = DrawLeftAlignedWideListItem;
    g_testResultsControl->measureItemCallback = MeasureWideListItem;
    g_testResultsControl->destroyItemCallback = ReleaseAllocatedValue;
    int errors = 0;
    ValidateAdventureIntegrity(&errors, AppendTestDiagnostic);
    g_testResultsControl = nullptr;
    return errors;
}

void ShowModal(CWindow* window)
{
    g_modalDialogActive = 1;
    window->ModifyFlags(resultsModalWindowFlags, 0, 1);
    CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);
    root->SetFocus(window);
    root->SetModalWindow(window);
    window->Invalidate(nullptr, 1);
}
}

void ReportValidationMessageToConsole(const stl::string* message, const char* unused, int severity)
{
    stl::string text;
    if (severity == kValidationError)
    {
        text += g_errorPrefix;
    }
    else if (severity == kValidationWarning)
    {
        text += g_warningPrefix;
    }
    text.append(message->data(), message->size());
    PrintConsoleFormatted(g_game->console, text.c_str());
}

void PrintValidationMessage(const stl::string* message, const char* source, int line)
{
    FormatSharedString("%s\n", message->c_str());
}

void AppendTestDiagnostic(const stl::string* message, const char* unused, int severity)
{
    stl::string text;
    if (severity == TEST_SEVERITY_ERROR)
    {
        text = g_errorPrefix;
    }
    else if (severity == TEST_SEVERITY_WARNING)
    {
        text = g_warningPrefix;
    }

    text += *message;
    g_testResultsControl->InsertItem(AllocateStringCopy(text.c_str()), nullptr, 0, 0, -1, 1);
}

int RunTestsAndShowResults()
{
    TestResultsWindow* window = new TestResultsWindow();
    if (!g_editorMode)
    {
        return 0;
    }

    SelectCursor("wait");
    static_cast<MapEditorGame*>(g_game)->SaveCurrentGameFiles();
    const bool hasErrors = RunTestsInWindow(window) != 0;
    if (hasErrors)
    {
        ShowModal(window);
    }
    SelectCursor("default");
    if (!hasErrors)
    {
        delete window;
    }
    return hasErrors;
}

int TestResultsWindow::Initialize()
{
    int status = InterfaceDialog::Initialize();
    if (status == 0)
    {
        g_testResultsControl = static_cast<CUISList*>(FindChildOfClass(diagnosticControlId, g_cUISListClassName));
    }
    return status;
}

int TestResultsWindow::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode != commandNotification)
    {
        return InterfaceDialog::HandleEvent(event);
    }

    unsigned int command = notification->source->GetId();
    if (command != acceptResultsCommand && command != closeResultsCommand)
    {
        return InterfaceDialog::HandleEvent(event);
    }

    g_modalDialogActive = 0;
    ModifyFlags(0, windowVisible, 1);
    Invalidate(nullptr, 1);
    delete this;
    if (command == acceptResultsCommand)
    {
        RequestGameSwitch();
    }
    return 0;
}
