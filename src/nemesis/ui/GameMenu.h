#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CUIDialog;
class CWindow;
class InterfaceDialog;
class MultiplayerEndWindow;
class PausedGameDialog;
class Point16;
class Rect16;

#pragma pack(push, 2)
class CVXUIEndGameMenu : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIEndGameMenu();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIEndGameMenu();
};

class CVXUIGameMenu : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIGameMenu();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void LoadLayout();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIGameMenu();
};

class PausedGameDialog : public InterfaceDialog
{
public:
    virtual ~PausedGameDialog();
    virtual int HitTest(const void* point);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    PausedGameDialog(CWindow* parent) : InterfaceDialog(parent)
    {
    }
    PausedGameDialog(CWindow* parent, unsigned int dialogFlags) : InterfaceDialog(parent)
    {
        InterfaceDialog::LoadFromFile("menuini/Paused.ini", nullptr, nullptr,
            dialogFlags);
        InterfaceDialog::Initialize();

        Rect16 menuBounds;
        Rect16 rootBounds;
        Point16 rootCenter;
        Point16 menuCenter;
        CWindow::GetBounds(&menuBounds);
        parent->GetBounds(&rootBounds);
        rootBounds.GetCenter(&rootCenter);
        menuBounds.GetCenter(&menuCenter);
        menuBounds.Translate(static_cast<short>(rootCenter.x - menuCenter.x),
            static_cast<short>(rootCenter.y - menuCenter.y));
        CUIDialog::SetBounds(&menuBounds, 1, 1);

    }
};

class MultiplayerEndWindow : public InterfaceDialog
{
public:
    virtual ~MultiplayerEndWindow();
    virtual int HandleEvent(void* event);
    MultiplayerEndWindow(CWindow* parent) : InterfaceDialog(parent)
    {
    }
};
#pragma pack(pop)

void DestroyPausedMenu();
void ShowPausedMenu();
bool IsPauseMenuPresent();
void InitializeEndGameMessage();
void DestroyEndGameMessage();
void OpenLoadDialogForCurrentGame();
void OpenSaveDialogForCurrentGame();
void ShowMultiplayerEndWindow();
void DestroyMultiplayerEndWindow();

extern const char* g_cvxGameAdvClassName;
extern const char* const kSingleGameClassName;
extern const char* const kMultiplayerGameClassName;
extern const char* const kEndGameMenuClassName;
extern const char* g_cvxUIGameMenuClassName;
extern PausedGameDialog* g_pausedMenu;
extern stl::string g_endGameMessage;
extern char* g_endGameMessageStorageEnd;
extern int g_endGameConfirmationAction;
extern int g_gameMenuPendingAction;
extern MultiplayerEndWindow* g_multiplayerEndWindow;
extern int g_gameSwitchRequested;
extern int g_restartRequested;
extern int g_showScriptCompilationErrorsInConsole;
