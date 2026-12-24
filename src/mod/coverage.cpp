// Which parts of the view objects cover, for the outlines of units behind buildings: rebuilt by MapView::SetViewport on every
// step of scrolling, from every object in view. The game set the bits of each object's mask one at a time, a column at a time;
// zoomed out, with thousands of objects in view, that took longer than drawing. Here they are merged 32 at a time, a row at a
// time. The result is the same: the mask's bits are added to those already set.
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/EntityResource.h"
#include "world/SpatialCoverage.h"

namespace
{
const int CellSize = 16;                            // pixels of the map a bit stands for
const int CoverageRadius = 64;                      // cells from an object's centre to the edges of its mask
const int WordBits = 32;

// 32 bits of a row of words, from bit `first` on; bits before the row's start or past its end are 0.
unsigned int bitsFrom(const unsigned int* row, int wordCount, int first)
{
    const int word = first >= 0 ? first / WordBits : (first - (WordBits - 1)) / WordBits;
    const int shift = first - word * WordBits;
    const unsigned int low = word >= 0 && word < wordCount ? row[word] : 0;
    const unsigned int high = word + 1 >= 0 && word + 1 < wordCount ? row[word + 1] : 0;
    return shift ? low >> shift | high << (WordBits - shift) : low;
}

// The bits of a word from `from` to before `to`.
unsigned int bitsBetween(int from, int to)
{
    const unsigned int below = to >= WordBits ? ~0u : (1u << to) - 1;
    return below & ~((1u << from) - 1);
}
}

void SpatialBitGrid::MergeEntityCoverage(EntityResource* resource, int x, int y)
{
    const SpatialBitGrid* mask = resource->coverageMask;
    if (!mask)
        return;

    // The cell of the view the object's centre is in: divided as the game divides, towards 0.
    const int centerX = (x - g_mapView->viewport.left) / CellSize;
    const int centerY = (y - g_mapView->viewport.top) / CellSize;
    const int columns = static_cast<int>(width) / CellSize, rows = static_cast<int>(height) / CellSize;
    const int startX = centerX - CoverageRadius > 0 ? centerX - CoverageRadius : 0;
    const int endX = centerX + CoverageRadius < columns ? centerX + CoverageRadius : columns;
    const int startY = centerY - CoverageRadius > 0 ? centerY - CoverageRadius : 0;
    const int endY = centerY + CoverageRadius < rows ? centerY + CoverageRadius : rows;
    if (startX >= endX)
        return;

    const int maskWords = static_cast<int>(mask->wordsPerRow);
    for (int row = startY; row < endY; ++row) {
        const unsigned int* from = mask->words + (row - centerY + CoverageRadius) * mask->wordsPerRow;
        unsigned int* to = words + row * wordsPerRow;
        for (int word = startX / WordBits; word * WordBits < endX; ++word) {
            const int first = word * WordBits;
            const int low = startX > first ? startX - first : 0;
            const int high = endX < first + WordBits ? endX - first : WordBits;
            to[word] |= bitsFrom(from, maskWords, first - centerX + CoverageRadius) & bitsBetween(low, high);
        }
    }
}
