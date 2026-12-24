#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
class Rect16;

#pragma pack(push, 2)
class ImageStripSelector : public CUIControl
{
public:
    virtual ~ImageStripSelector();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    ImageStripSelector(CWindow* parent);

    CBitmap* image;
    short frameWidth;
    short frameHeight;
    int frames[7];
    int frameCount;
    int selectedIndex;
};
#pragma pack(pop)
