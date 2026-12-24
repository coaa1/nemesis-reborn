// The camera over the map: smooth scrolling and zoom. See camera.cpp.
#pragma once

namespace camera {
enum Direction { DOWN = 1, UP = 2, RIGHT = 4, LEFT = 8 };       // as in the game's own scroll state
bool wheel(int notches);                // zooms towards the mouse; false: the mouse is not over the map
bool mouseEvent(unsigned event, short x, short y);        // dragging with the middle button; true: the game must not see it
void forget();                          // the view is about to be destroyed
}
