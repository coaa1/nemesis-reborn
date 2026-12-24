// Which way the player wants the view to go: the arrow keys, and the mouse at the screen's edge. camera.cpp does the moving.
#include "camera.h"
#include "display.h"

#include "game/MultiplayerSynchronizer.h"
#include "platform/Win32.h"
#include "ui/BasicGame.h"
#include "ui/MapViewportWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"

void* mainWindow();

namespace
{
const unsigned int MouseMoved = 0x101;
const unsigned int KeyPressed = 0x201;
const unsigned int KeyReleased = 0x202;

unsigned int byKeys, byMouse;

unsigned int DirectionOf(unsigned int key)
{
    switch (key) {
    case VK_LEFT: return camera::LEFT;
    case VK_UP: return camera::UP;
    case VK_RIGHT: return camera::RIGHT;
    case VK_DOWN: return camera::DOWN;
    }
    return 0;
}
}

// Sees every message to the game's windows while a map is open.
int HandleMapScrollMessage(void* message)
{
    const WindowEvent& event = *static_cast<WindowEvent*>(message);
    if (event.notificationCode == MouseMoved) {
        const int x = short(event.firstParameter + g_viewportOffsetX);
        const int y = short((event.firstParameter >> 16) + g_viewportOffsetY);
        const int edge = g_mapScrollBorderWidth;
        byMouse = (x < edge ? camera::LEFT : x > g_displayWidth - edge ? camera::RIGHT : 0) |
                  (y < edge ? camera::UP : y > g_displayHeight - edge ? camera::DOWN : 0);
    } else if (event.notificationCode == KeyPressed) {
        if (!g_viewLocked && static_cast<CDesktop*>(g_uiRootWindow)->GetFocus() == g_mapViewport)
            byKeys |= DirectionOf(event.firstParameter >> 16);
    } else if (event.notificationCode == KeyReleased) {
        byKeys &= ~DirectionOf(event.firstParameter >> 16);
    }
    return 1;
}

unsigned int scrollDirections()
{
    if (byKeys | byMouse) {
        void* front = GetForegroundWindow();
        if (front && front != mainWindow())
            byKeys = byMouse = 0;                               // another program: the keys will be let go there
        if (byMouse && display::windowed && !display::mouseInside(mainWindow()))
            byMouse = 0;
    }
    return byKeys | byMouse;
}
