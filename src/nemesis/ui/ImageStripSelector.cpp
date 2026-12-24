#include "ui/ImageStripSelector.h"

#include "base/Geometry.h"
#include "graphics/MemoryDC.h"
#include "ui/Control.h"
#include "ui/Window.h"

namespace
{
const unsigned int kImageStripInitialFlags = 2;
const unsigned int kSelectImageStripFrameMessage = 0x111;
const unsigned int kImageStripDrawOptions = ~0u;
const unsigned int kCoordinateWordBits = 16;
const unsigned int kUpperWordMask = 0xffff0000u;

unsigned int PackImageStripPosition(short x, short y)
{
    return static_cast<unsigned short>(x)
        | (static_cast<unsigned int>(static_cast<unsigned short>(y)) << kCoordinateWordBits);
}
}

ImageStripSelector::ImageStripSelector(CWindow* parent)
    : CUIControl(parent, nullptr, kImageStripInitialFlags, 0, 0, nullptr),
      selectedIndex(0)
{
}

void ImageStripSelector::Draw(void* renderer, Rect16* bounds)
{
    CDC* drawingContext = static_cast<CDC*>(renderer);
    const unsigned int packedPosition = PackImageStripPosition(CWindow::bounds[0], CWindow::bounds[1]);
    const unsigned short top = CWindow::bounds[1];
    for (int index = 0; index < frameCount; ++index)
    {
        const unsigned int encodedWidth = (static_cast<unsigned int>(frameCount) & kUpperWordMask)
            | static_cast<unsigned short>(frameWidth);
        const unsigned int frame = static_cast<unsigned short>(frames[index]);
        const unsigned short sourceX = frame * static_cast<unsigned short>(frameWidth);
        const int sourceY = index == selectedIndex ? frameHeight : 0;
        drawingContext->DrawBitmapRegion(image, packedPosition + encodedWidth * index, top,
            encodedWidth, static_cast<unsigned short>(frameHeight), sourceX, sourceY, kImageStripDrawOptions, 0);
    }
}

void ImageStripSelector::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == kSelectImageStripFrameMessage)
    {
        const Point16* position = reinterpret_cast<const Point16*>(argument);
        selectedIndex = (position->x - bounds[0]) / frameWidth;
        Invalidate(nullptr, 1);
    }
    CUIControl::HandleInputMessage(message, argument);
}
