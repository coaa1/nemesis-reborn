// The menus are made for a screen of 1024 x 768. They get a picture of that size, which is scaled to fill the window.
#pragma once
#include "display.h"

namespace menus {
const int WIDTH = 1024, HEIGHT = 768;
extern bool open;                       // the main menu is up, rather than a game
void place();                           // gives the game the picture it needs now: the menus' or the whole window (screen.cpp)
}
