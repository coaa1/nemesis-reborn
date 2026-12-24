// Scales 15-bit pictures, sharply and on all processor cores.
#pragma once

namespace scaler {
const int MOST_PARTS = 16;          // threads, the calling one among them, that work is shared out to
struct Picture {                    // 555 pixels; row(y) = first + y * pitch
    const unsigned char* first;
    int pitch, width, height;
};
struct Target {                     // 555 pixels, or 32-bit ones
    unsigned char* first;
    int pitch;
    bool wide;
};
struct Area { int left, top, right, bottom; };          // right and bottom are outside

// Fills `area` of the target. Its pixel (0, 0) shows the source from (x, y) on, and every pixel is `step` source pixels wide.
void scale(const Picture& source, double x, double y, double step, const Target& target, const Area& area);

// Calls work(what, part, parts) for every part, at the same time on as many cores as there are, up to MOST_PARTS.
void onAllCores(void (*work)(void* what, int part, int parts), void* what);
int parts();                        // how many parts onAllCores shares work out to
}
