#include "ui/Menu.h"

#include "base/Geometry.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "resource/IniConfiguration.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/LoadGameDialog.h"
#include "ui/MainMenu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

namespace
{
const unsigned int kDisabledControlFlag = 0x200;

enum MenuCompletionStatus
{
    kMenuPending = -1,
    kMenuCancelled,
    kMenuAccepted
};

const unsigned int kSettingsSectionCapacity = 32;
const unsigned int kSettingsEntryCapacity = 128;

Rect16 MakeFlankingControlBounds(int x, int y, int width, int height)
{
    Rect16 bounds;
    bounds.left = static_cast<short>(x);
    bounds.top = static_cast<short>(y);
    bounds.right = static_cast<short>(width + x);
    bounds.bottom = static_cast<short>(height + y);
    return bounds;
}

constexpr unsigned int MenuTransitionNotification = 0x35430000;
constexpr unsigned int HiddenWindowFlag = 1;

Point16 CalculateMenuFrameCenter(const Rect16& bounds)
{
    return {static_cast<short>((static_cast<int>(bounds.left) + bounds.right) / 2),
            static_cast<short>((static_cast<int>(bounds.top) + bounds.bottom) / 2)};
}
}

void SetMenuButtonEnabled(unsigned int id, int enabled)
{
    if (!g_menuButtonLookupOwner)
    {
        return;
    }

    CWindow* button = static_cast<CWindow*>(
        g_menuButtonLookupOwner->FindChildOfClass(id, g_cUIButtonClassName));
    if (!button)
    {
        return;
    }
    const bool disabled = enabled == 0;
    button->ModifyFlags(disabled ? 0 : kDisabledControlFlag,
                        disabled ? kDisabledControlFlag : 0, 1);
}

const char* CVXUIMenu::GetClassName()
{
    return g_cVXUIMenuClassName;
}

void* CVXUIMenu::CastTo(const char* className)
{
    if (className == g_cVXUIMenuClassName)
    {
        return this;
    }
    return CUIDialog::CastTo(className);
}

CVXUIMenu::CVXUIMenu() : InterfaceDialog(*g_menuFrame)
{
}

const char* CVXUIMenuFrame::GetClassName()
{
    return kMenuFrameClassName;
}

void* CVXUIMenuFrame::CastTo(const char* className)
{
    if (className == kMenuFrameClassName)
    {
        return this;
    }
    return CUIDialog::CastTo(className);
}

CVXUIMenuFrame::CVXUIMenuFrame(unsigned int* destination) : InterfaceDialog(g_uiRootWindow),
    resultDestination(destination)
{
    LocalizeProfileStatisticLabels();
    currentMenu = nullptr;
    completionStatus = kMenuPending;
    settings = new IniFile(kSettingsSectionCapacity, kSettingsEntryCapacity, g_memoryPointerPool, false);
    settings->LoadFromFile("Settings.ini");
}

CVXUIMenuFrame::~CVXUIMenuFrame()
{
    FreeProfileStatisticRowBuffers();
    reinterpret_cast<IniConfiguration*>(settings)->SaveToFile("Settings.ini");
    if (settings)
    {
        delete settings;
        settings = nullptr;
    }
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(previousFocus);
}

void CVXUIMenuFrame::AcceptResult(unsigned int result)
{
    completionStatus = kMenuAccepted;
    *resultDestination = result;
}

void CVXUIMenuFrame::Cancel()
{
    completionStatus = kMenuCancelled;
}

int CVXUIMenuFrame::Initialize()
{
    InterfaceDialog::Initialize();
    Rect16 rootBounds;
    g_uiRootWindow->GetBounds(&rootBounds);
    SetBounds(&rootBounds, 1, 1);
    previousFocus = static_cast<CDesktop*>(g_uiRootWindow)->GetFocus();
    return 0;
}

int CVXUIMenuFrame::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    if (notification.notificationCode == MenuTransitionNotification)
    {
        delete currentMenu;
        currentMenu = reinterpret_cast<CVXUIMenu*>(notification.firstParameter);
        currentMenu->LoadMenu();
        currentMenu->Initialize();

        Rect16 rootBounds;
        Rect16 menuBounds;
        g_uiRootWindow->GetBounds(&rootBounds);
        currentMenu->GetBounds(&menuBounds);
        const Point16 rootCenter = CalculateMenuFrameCenter(rootBounds);
        Point16 menuCenter;
        menuBounds.GetCenter(&menuCenter);
        menuBounds.Translate(static_cast<short>(rootCenter.x - menuCenter.x),
                             static_cast<short>(rootCenter.y - menuCenter.y));
        currentMenu->SetBounds(&menuBounds, 1, 1);
        currentMenu->ModifyFlags(2, 0, HiddenWindowFlag);

        CWindow* focusedWindow = static_cast<CDesktop*>(g_uiRootWindow)->focusedWindow;
        if (!focusedWindow || !focusedWindow->CastTo(g_cUITextWClassName))
        {
            static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(currentMenu);
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

const char* CVXUIMenuBack::GetClassName()
{
    return g_cvxUIMenuBackClassName;
}

void* CVXUIMenuBack::CastTo(const char* className)
{
    if (className == g_cvxUIMenuBackClassName)
    {
        return this;
    }
    return CUIControl::CastTo(className);
}

void CVXUIMenuBack::LayoutFlankingControls()
{
    int startX;
    int endX;
    layoutAnchor->GetTextPositionMetrics(0, &startX, nullptr, nullptr, nullptr, nullptr);
    layoutAnchor->GetTextPositionMetrics(
        layoutAnchor->textLength, &endX, nullptr, nullptr, nullptr, nullptr);

    int width = leftControl->image->width;
    int height = leftControl->image->height;
    int x = layoutAnchor->bounds[0] + startX - horizontalSpacing - width;
    int y = layoutAnchor->bounds[1] + verticalOffset;
    Rect16 controlBounds = MakeFlankingControlBounds(x, y, width, height);
    leftControl->SetBounds(&controlBounds, 1, 0);

    x = layoutAnchor->bounds[0] + horizontalSpacing + endX;
    y = layoutAnchor->bounds[1] + verticalOffset;
    width = rightControl->image->width;
    height = rightControl->image->height;
    controlBounds = MakeFlankingControlBounds(x, y, width, height);
    rightControl->SetBounds(&controlBounds, 1, 0);
}
