#pragma once
#include "base/Object.h"
#include "game/GameSettings.h"
#include "resource/IniConfiguration.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/IconControl.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CUIControl;
class CUIDarkFrame;
class CUIFrame;
class CUITextW;
class CVXUIMenu;
class CWindow;
class IniFile;
class SentinelIndexIconControl;
class TVXBasicGameSettings;

#pragma pack(push, 2)
class CVXUIMenu : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIMenu()
    {
    }
    virtual const char* LoadMenu() = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIMenu();
    void RequestMenuChange(CVXUIMenu* menu)
    {
        CWindow::RequestMenuChange(menu);
    }
};

class CVXUIMenuBack : public CUIControl, virtual public CObject
{
public:
    virtual ~CVXUIMenuBack();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void LayoutFlankingControls();
    CVXUIMenuBack(CWindow* parent)
        : CUIControl(parent, nullptr, 2, 0, 0, nullptr), layoutAnchor(nullptr), leftControl(nullptr),
          rightControl(nullptr), darkFrame(nullptr), backgroundFrame(nullptr), verticalOffset(0), horizontalSpacing(0)
    {
    }

    CUITextW* layoutAnchor;
    SentinelIndexIconControl* leftControl;
    SentinelIndexIconControl* rightControl;
    CUIDarkFrame* darkFrame;
    CUIFrame* backgroundFrame;
    int verticalOffset;
    int horizontalSpacing;
};

class CVXUIMenuFrame : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIMenuFrame();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIMenuFrame(unsigned int* destination);
    void AcceptResult(unsigned int result);
    void Cancel();
    void AcceptResult(TVXBasicGameSettings* gameSettings)
    {
        AcceptResult(reinterpret_cast<unsigned int>(gameSettings));
    }

    unsigned int* resultDestination;
    CWindow* previousFocus;
    CVXUIMenu* currentMenu;
    int completionStatus;
    IniFile* settings;
};
#pragma pack(pop)

void SetMenuButtonEnabled(unsigned int id, int enabled);

extern const char* g_cVXUIMenuClassName;
extern const char* const kMenuFrameClassName;
extern const char* g_cvxUIMenuBackClassName;
