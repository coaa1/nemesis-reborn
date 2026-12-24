// Moving part of a 16-bit picture within itself, as the map's picture and the terrain's are moved on every step of scrolling:
// on all cores. Zoomed out these pictures are tens of megabytes, too much for one core to move at the pace of the screen.
//
// Each core takes a band of rows, moved in the order the game's own function uses (from the side the picture moves towards),
// so that inside a band nothing is read after it has been written. The few rows a band reads that the next band writes are
// put aside before any band starts. The result is the game's, byte for byte.
#include "scaler.h"

#include "base/HandlePool.h"
#include "graphics/Bitmap.h"
#include "platform/Win32.h"

#include <string.h>

namespace
{
const unsigned int SmallestSharedMove = 1u << 20;   // bytes: smaller moves stay on this core
const int LargestSharedShift = 64;                  // rows up or down: beyond that the rows put aside would cost more than they save

struct Move
{
    unsigned char* pixels;
    int pitch, height;                              // pitch below zero: the picture is stored bottom row first
    int sourceX, sourceY, destinationX, destinationY;
    unsigned int bytesPerRow;
    int rows, shift;                                // shift: destinationY - sourceY
    int parts;
    unsigned char* aside;                           // for each part, the rows it reads that a neighbouring part writes
};

Move g_move;                                        // moves happen on the main thread only
unsigned char* g_aside;
unsigned int g_asideCapacity;

unsigned char* rowOf(const Move& move, int y)
{
    return move.pitch > 0 ? move.pixels + y * move.pitch : move.pixels + (move.height - 1 - y) * -move.pitch;
}

int firstRowOf(const Move& move, int part)
{
    return move.rows * part / move.parts;
}

unsigned char* asideRow(const Move& move, int part, int index)
{
    const int shift = move.shift < 0 ? -move.shift : move.shift;
    return move.aside + (part * shift + index) * move.bytesPerRow;
}

// What part `part` reads from the band of a neighbouring part, which that part may overwrite first. Places are rows of the
// destination numbered from 0: the source row a destination row comes from lies `shift` places away.
void putAside(void*, int part, int parts)
{
    const Move& move = g_move;
    if ((move.shift < 0 && part == parts - 1) || (move.shift > 0 && part == 0))
        return;
    const int first = firstRowOf(move, part), end = firstRowOf(move, part + 1);
    const int shift = move.shift < 0 ? -move.shift : move.shift;
    for (int k = 0; k < shift; ++k) {
        // Moving up, a part reads the places just below its band; moving down, the places just above it.
        const int place = move.shift < 0 ? end + k : first - shift + k;
        memcpy(asideRow(move, part, k), rowOf(move, move.destinationY + place) + move.sourceX * 2, move.bytesPerRow);
    }
}

void movePart(void*, int part, int parts)
{
    const Move& move = g_move;
    const int first = firstRowOf(move, part), end = firstRowOf(move, part + 1);
    const int shift = move.shift < 0 ? -move.shift : move.shift;
    const bool upwards = move.shift < 0 || (move.shift == 0 && move.destinationX <= move.sourceX);
    for (int n = 0; n < end - first; ++n) {
        const int row = upwards ? first + n : end - 1 - n;          // a row of the destination, numbered from 0
        const int read = row - move.shift;                           // the row of the move it comes from
        const unsigned char* from = rowOf(move, move.sourceY + row) + move.sourceX * 2;
        if (move.shift < 0 && read >= end && part != parts - 1)
            from = asideRow(move, part, read - end);
        else if (move.shift > 0 && read < first && part != 0)
            from = asideRow(move, part, read - (first - shift));
        memmove(rowOf(move, move.destinationY + row) + move.destinationX * 2, from, move.bytesPerRow);
    }
}

bool makeRoomAside(unsigned int bytes)
{
    if (bytes <= g_asideCapacity)
        return true;
    if (g_aside)
        VirtualFree(g_aside, 0, MEM_RELEASE);
    g_aside = static_cast<unsigned char*>(VirtualAlloc(0, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    g_asideCapacity = g_aside ? bytes : 0;
    return g_aside != 0;
}
}

// The game's: moves `rows` rows of `width` pixels from (sourceX, sourceY) to (destinationX, destinationY) of the same picture.
void Move16BitSurfaceRectangle(CBitmap* surface, int sourceX, int sourceY, int destinationX, int destinationY, unsigned int width,
                               unsigned int rows)
{
    unsigned char* pixels = static_cast<unsigned char*>(LockMemory(surface->pixelsHandle));
    if (!pixels)
        return;
    Move& move = g_move;
    move.pixels = pixels;
    move.pitch = surface->pitch;
    move.height = surface->height;
    move.sourceX = sourceX, move.sourceY = sourceY, move.destinationX = destinationX, move.destinationY = destinationY;
    move.bytesPerRow = width * 2;
    move.rows = static_cast<int>(rows);
    move.shift = destinationY - sourceY;
    const int shift = move.shift < 0 ? -move.shift : move.shift;
    move.parts = 1;
    if (move.bytesPerRow * rows >= SmallestSharedMove && shift <= LargestSharedShift) {
        const int parts = scaler::parts();
        if (move.rows >= parts * (2 * shift + 1) && makeRoomAside(parts * shift * move.bytesPerRow + 1))
            move.parts = parts;
    }
    move.aside = g_aside;
    // Moving down, the game goes from the bottom row up; moving up, or within the rows, from the top down. With one part the
    // same order is kept; with several each band keeps it, and what a band reads of its neighbours is put aside first.
    if (move.parts == 1) {
        movePart(nullptr, 0, 1);
    } else {
        if (shift)
            scaler::onAllCores(putAside, nullptr);
        scaler::onAllCores(movePart, nullptr);
    }
    UnlockMemory(surface->pixelsHandle);
}
