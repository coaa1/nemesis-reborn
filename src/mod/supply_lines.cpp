// The zoomed-out map's supply lines are toggled by a deliberate tap of Alt on its own, and by nothing else.
//
// ZoomMapView::HandleHotkey flipped connectionsEnabled whenever Alt came up, so Alt+Tab, Alt held while clicking, or any
// Alt shortcut hid the lines between settlements without the player meaning to (in the base game as well). The flag is
// not saved: every game, new or loaded, builds a fresh ZoomMapView with the lines on, and this handler is the only code
// that ever clears it. So lines that are gone after loading a save were switched off by an Alt event taken for a tap.
//
// The first version of this fix counted a tap as Alt going down and up with no other key pressed in between. That still
// let through every chord whose other key was pressed before Alt or never reached the game:
//   - Shift+Alt or Alt+Shift, Windows' keyboard layout switch, when Shift goes down first;
//   - AltGr, which Windows sends as Left Ctrl followed by Right Alt;
//   - Ctrl+Alt and Win+Alt shortcuts (Game Bar's Win+Alt+R and Win+Alt+PrtScn are swallowed by Windows);
//   - a quick Alt+Tab, whose Tab the game never sees.
// It also kept the press time of an Alt whose release went to another window after Alt+Tab, so the next real tap was lost.
//
// Now a tap must start with no other modifier held, see no other key go down or up, end with no modifier or mouse button
// held, stay within TapMilliseconds, and keep the game window in front from press to release.
#include "game/ScriptObjectLists.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/ZoomMapView.h"

extern "C" __declspec(dllimport) unsigned long __stdcall GetTickCount();
extern "C" __declspec(dllimport) short __stdcall GetKeyState(int key);

namespace
{
const short AltKey = 0x12;                // VK_MENU
const int ShiftKey = 0x10;                // VK_SHIFT
const int ControlKey = 0x11;              // VK_CONTROL, also held by AltGr
const int LeftWindowsKey = 0x5b;          // VK_LWIN
const int RightWindowsKey = 0x5c;         // VK_RWIN
const int LeftMouseButton = 0x01;         // VK_LBUTTON
const int RightMouseButton = 0x02;        // VK_RBUTTON
const int MiddleMouseButton = 0x04;       // VK_MBUTTON
const unsigned int KeyPressed = 0x201;
const unsigned int KeyReleased = 0x202;
const unsigned long TapMilliseconds = 400;
// Windows repeats a held key at least once a second; an Alt press later than this after the last one is a new press,
// whose release the game missed (it went to another window after Alt+Tab).
const unsigned long LongestRepeatMilliseconds = 1500;

bool g_altDown = false;
bool g_altAlone = false;
unsigned long g_altPressedAt = 0;
unsigned long g_altLastSeenAt = 0;
HWND g_altWindow = nullptr;

bool isHeld(int key)
{
    return GetKeyState(key) < 0;
}

bool otherKeyHeld()
{
    return isHeld(ShiftKey) || isHeld(ControlKey) || isHeld(LeftWindowsKey) || isHeld(RightWindowsKey) ||
           isHeld(LeftMouseButton) || isHeld(RightMouseButton) || isHeld(MiddleMouseButton);
}

// Watches every key for a lone tap of Alt; true when one has just ended.
bool endsAltTap(unsigned int message, short key)
{
    const unsigned long now = GetTickCount();
    if (message == KeyPressed) {
        if (key != AltKey) {
            g_altAlone = false;                     // part of a shortcut
            return false;
        }
        if (!g_altDown || now - g_altLastSeenAt > LongestRepeatMilliseconds) {
            g_altDown = true;                       // a new press, not the keyboard's repeat
            g_altAlone = !otherKeyHeld();
            g_altPressedAt = now;
            g_altWindow = GetForegroundWindow();
        }
        g_altLastSeenAt = now;
        return false;
    }
    if (message != KeyReleased)
        return false;
    if (key != AltKey) {
        g_altAlone = false;                         // a key held before Alt and let go during it
        return false;
    }
    const bool tap = g_altDown && g_altAlone && now - g_altPressedAt <= TapMilliseconds && !otherKeyHeld() &&
                     GetForegroundWindow() == g_altWindow;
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
