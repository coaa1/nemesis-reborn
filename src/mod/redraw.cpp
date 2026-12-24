// Which parts of the view have to be drawn again: a table of 128 x 75 squares. They were 16 pixels wide, which covers 2048 x 1200;
// on anything larger the game wrote past the table. Now the squares are as large as the view needs: 32 covers 4096 x 2400, and so on.

#include "ui/MapView.h"

#include "base/BitMask128.h"
#include "base/Geometry.h"

namespace
{
const int Columns = 128;
const int Rows = 75;
const int Words = Columns / 32;
const int SmallestSquareShift = 4;                  // squares of 16 pixels, as the game had them

int SquareShift(const MapView* view)
{
    int width = view->viewport.right - view->viewport.left + 1, height = view->viewport.bottom - view->viewport.top + 1;
    int shift = SmallestSquareShift;
    while (width > Columns << shift || height > Rows << shift)
        ++shift;
    return shift;
}

// The bits of columns first to last that are in one word.
unsigned int ColumnBits(int first, int last, int word)
{
    first -= word * 32;
    last -= word * 32;
    if (first > 31 || last < 0 || first > last)
        return 0;
    return (~0u << (first < 0 ? 0 : first)) & (~0u >> (last > 31 ? 0 : 31 - last));
}

bool IsMarked(const BitMask128& row, int column)
{
    return (row.words[column >> 5] >> (column & 31)) & 1;
}
}

// The squares a rectangle touches: a mask of the columns, and the first and last row. False: it is not in view.
int MapView::GetRectangleCellCoverage(const Rect32* rectangle, BitMask128* columnMask, unsigned int* rowRange)
{
    const Rect32& v = viewport;
    const Rect32* r = rectangle;
    if (r->left > v.right || r->right < v.left || r->top > v.bottom || r->bottom < v.top || r->left > r->right || r->top > r->bottom)
        return 0;
    int shift = SquareShift(this);
    int first = r->left > v.left ? (r->left - v.left) >> shift : 0;
    int last = r->right <= v.right ? (r->right - v.left) >> shift : Columns - 1;
    for (int i = 0; i < Words; ++i)
        columnMask->words[i] = ColumnBits(first, last, i);
    rowRange[0] = r->top < v.top ? 0 : (r->top - v.top) >> shift;
    rowRange[1] = ((r->bottom < v.bottom ? r->bottom : v.bottom) - v.top) >> shift;
    return 1;
}

// Takes marked areas out of the table as rectangles, at most `capacity` of them. Returns how many.
unsigned int MapView::ExtractDirtyRectangles(Rect32* output, unsigned int capacity)
{
    if (!hasDirtyRegions)
        return 0;
    const Rect32& v = viewport;
    if (g_forceFullViewRedraw) {
        *output = v;
        hasDirtyRegions = 0;
        return 1;
    }
    int shift = SquareShift(this);
    unsigned int count = 0;
    for (int top = 0; count < capacity;) {
        int first = 0;
        while (top < Rows && !(dirtyRegionMasks[top].words[0] | dirtyRegionMasks[top].words[1] |
                               dirtyRegionMasks[top].words[2] | dirtyRegionMasks[top].words[3]))
            ++top;
        if (top == Rows) {
            hasDirtyRegions = 0;
            break;
        }
        while (!IsMarked(dirtyRegionMasks[top], first))
            ++first;
        int last = first;
        while (last + 1 < Columns && IsMarked(dirtyRegionMasks[top], last + 1))
            ++last;

        // down while the rows below have the same run, with nothing marked on either side of it
        BitMask128 run, around;
        for (int i = 0; i < Words; ++i) {
            run.words[i] = ColumnBits(first, last, i);
            around.words[i] = ColumnBits(first ? first - 1 : 0, last < Columns - 1 ? last + 1 : last, i);
        }
        int end = top;
        for (bool same = true; same;) {
            for (int i = 0; i < Words; ++i)
                dirtyRegionMasks[end].words[i] &= ~around.words[i];
            if (++end == Rows)
                break;
            for (int i = 0; i < Words; ++i)
                same = same && (dirtyRegionMasks[end].words[i] & around.words[i]) == run.words[i];
        }

        Rect32 r((first << shift) + v.left, (top << shift) + v.top, ((last + 1) << shift) + v.left - 1, (end << shift) + v.top - 1);
        if (r.right > v.right)
            r.right = v.right;
        if (r.bottom > v.bottom)
            r.bottom = v.bottom;
        if (r.left <= r.right && r.top <= r.bottom)
            output[count++] = r;
    }
    return count;
}
