// Directed move orders: hold the right mouse button on the ground and drag to choose which way the army faces when it arrives.
#pragma once

namespace formationOrders
{
// A mouse message over the map, as camera.cpp receives it: `packedPoint` is the point in the map window, x in the low half.
// True: the message was the start, a step or the end of a directed order and must not reach the game's own handler.
bool handleMapMessage(unsigned int message, unsigned int packedPoint);
}
