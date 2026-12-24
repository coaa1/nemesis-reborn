#include "ui/ConfirmDialog.h"

#include "base/Geometry.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

namespace
{
const unsigned int kConfirmationTextId = 0x1007f;
const unsigned int kFirstPositionedControlId = 0x75ee;
const unsigned int kSecondPositionedControlId = 0x75ef;
const unsigned int kConfirmCommandId = 0x1003;
const unsigned int kCancelCommandId = 0x1002;
const unsigned int kControlCommandNotification = 0x12345604;
const unsigned int kConfirmationResultNotification = 0x02dfbdfd;
const unsigned int kConfirmationFlagArgument = 0x400;
const unsigned int kHiddenFlag = 1;
}

const char* CVXUIConfirm::GetClassName()
{
    return g_cVXUIConfirmClassName;
}

void* CVXUIConfirm::CastTo(const char* className)
{
    if (className == g_cVXUIConfirmClassName)
    {
        return this;
    }
    return CUIDialog::CastTo(className);
}

CVXUIConfirm::CVXUIConfirm(unsigned int context) : InterfaceDialog(g_uiRootWindow)
{
    notificationContext = context;
}

void CVXUIConfirm::LoadMenu()
{
    InterfaceDialog::LoadFromFile("menuini/confirm.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

unsigned int CVXUIConfirm::ShowConfirmation(const char* text, CWindow* target)
{
    ModifyFlags(kConfirmationFlagArgument, 0, 1);
    CUITextW* message = static_cast<CUITextW*>(FindChildOfClass(kConfirmationTextId, g_cUITextWClassName));
    if (message)
        message->SetText(reinterpret_cast<const unsigned char*>(text), 1);

    PositionNamedControlsBesideDialogText(this, kConfirmationTextId, kFirstPositionedControlId, kSecondPositionedControlId);
    const unsigned int status = InterfaceDialog::Initialize();

    Rect16 bounds;
    GetBounds(&bounds);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    Rect16 rootBounds;
    g_uiRootWindow->GetBounds(&rootBounds);

    Point16 rootCenter;
    rootCenter.x = static_cast<short>((static_cast<int>(rootBounds.left) + rootBounds.right) / 2);
    rootCenter.y = static_cast<short>((static_cast<int>(rootBounds.top) + rootBounds.bottom) / 2);
    Point16 center;
    bounds.GetCenter(&center);
    const short deltaX = static_cast<short>(rootCenter.x - center.x);
    const short deltaY = static_cast<short>(rootCenter.y - center.y);
    bounds.top = static_cast<short>(bounds.top + deltaY);
    bounds.bottom = static_cast<short>(bounds.bottom + deltaY);
    bounds.left = static_cast<short>(bounds.left + deltaX);
    bounds.right = static_cast<short>(bounds.right + deltaX);
    SetBounds(&bounds, 1, 1);

    notificationTarget = reinterpret_cast<unsigned int>(target);
    return status;
}

int CVXUIConfirm::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == kControlCommandNotification)
    {
        const unsigned int command = notification.source->GetId();
        if (command == kCancelCommandId || command == kConfirmCommandId)
        {
            PostNotification(notificationTarget, kConfirmationResultNotification,
                command == kConfirmCommandId ? 1 : 0, notificationContext, 0);
            Invalidate(nullptr, kHiddenFlag);
            delete this;
            return 0;
        }
    }
    return InterfaceDialog::HandleEvent(event);
}
