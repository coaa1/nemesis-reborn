// Display modes of the game: windowed or full screen, at any resolution the monitor offers.
#pragma once

struct Size { int width, height; };
struct WinRect { long left, top, right, bottom; };
struct WinPoint { long x, y; };

namespace display {
extern Size screen;                 // the area the game may use: the window's inside, or the whole monitor
extern bool windowed;

void init();                        // once, before any window exists
Size desktop();                     // the monitor as the user has it, whatever the game has switched to
bool useScreen(int width, int height, void* window);    // false: the monitor cannot show it
void restoreDesktop();
WinRect outerRect(void* window, unsigned long style, unsigned long exStyle);    // where the main window goes
unsigned long windowStyle(unsigned long gameStyle);
unsigned long windowExStyle(unsigned long gameExStyle);
void confineMouse(void* window, bool active);
bool mouseInside(void* window);
Size defaultResolution();
bool savedResolution(Size& size);       // the one last used in this mode, windowed or full screen
void saveResolution(int width, int height);
void saveWindowed();
int listModes(Size* sizes, int room);   // every resolution to offer, smallest first
}
