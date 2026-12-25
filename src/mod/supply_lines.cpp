// The zoomed-out map's supply lines are toggled by a quick tap of Alt on its own, not by every release of Alt.
//
// ZoomMapView::HandleHotkey flipped connectionsEnabled whenever Alt came up, so Alt+Tab, Alt held while clicking, or any
// Alt shortcut hid the lines between settlements without the player meaning to (in the base game as well). A tap now
// counts only when Alt went down and up again with no other key in between and within TapMilliseconds.
#include "game/ScriptObjectLists.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/ZoomMapView.h"

extern "C" __declspec(dllimport) unsigned long __stdcall GetTickCount();
extern "C" __declspec(dllimport) short __stdcall GetKeyState(int key);

namespace
{
const short AltKey = 0x12;               // VK_MENU
const int LeftMouseButton = 0x01;        // VK_LBUTTON
const int RightMouseButton = 0x02;       // VK_RBUTTON
const unsigned int KeyPressed = 0x201;
const unsigned int KeyReleased = 0x202;
const unsigned long TapMilliseconds = 400;

bool g_altDown = false;
bool g_altAlone = false;
unsigned long g_altPressedAt = 0;

// Watches every key for a lone tap of Alt; true when one has just ended.
bool endsAltTap(unsigned int message, short key)
{
    if (message == KeyPressed) {
        if (key == AltKey) {
            if (!g_altDown) {                       // the first press, not the keyboard's repeat
                g_altDown = true;
                g_altAlone = true;
                g_altPressedAt = GetTickCount();
            }
        } else {
            g_altAlone = false;                     // part of a shortcut
        }
        return false;
    }
    if (message != KeyReleased || key != AltKey)
        return false;
    const bool tap = g_altDown && g_altAlone && GetTickCount() - g_altPressedAt <= TapMilliseconds &&
                     GetKeyState(LeftMouseButton) >= 0 && GetKeyState(RightMouseButton) >= 0;
    g_altDown = false;
    g_altAlone = false;
    return tap;
}
}

void ZoomMapView::HandleHotkey(unsigned int message, unsigned int key, unsigned int)
{
    const short pressedKey = static_cast<short>(key);
    const bool altTap = endsAltTap(message, pressedKey);
    if (hotkeyDisabled || g_editorMode)
        return;

    const bool isHotkey = pressedKey == primaryHotkey || pressedKey == secondaryHotkey;
    if (message == KeyPressed) {
        if (!isHotkey || hotkeyPressed)
            return;
        hotkeyPressed = 1;
        if (!visible) {
            // Shown while held; a short press leaves it open until the next one.
            hotkeyPressTime = g_keyboardInput->GetEventStamp();
            Show();
            return;
        }
    } else if (message == KeyReleased) {
        if (!isHotkey) {
            if (altTap)
                connectionsEnabled = !connectionsEnabled;
            return;
        }
        hotkeyPressed = 0;
        if (g_keyboardInput->GetEventStamp() - hotkeyPressTime <= static_cast<unsigned int>(toggleThreshold))
            return;
    } else {
        return;
    }

    Hide();
    g_mapView->CenterOn(viewCenter.x, viewCenter.y, 0);
}
