#pragma once
#include "base/Geometry.h"
#include "engine/ScriptArguments.h"
#include "graphics/VXImage.h"
#include "ui/Control.h"

class CVXImage;
class Point32;
class Rect16;
class TaggedArgumentList;

#pragma pack(push, 2)
class WorldImageControl : public CUIControl
{
public:
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void AppendActionArguments(TaggedArgumentList* arguments);
    WorldImageControl(int x, int y, void* image);
    void SetWorldPosition(const Point32* position);
    void SetImageFrame(unsigned int column, unsigned int row);
    WorldImageControl(const Point32& position, CVXImage* image) : WorldImageControl(position.x, position.y, image)
    {
    }

    int worldX;
    int worldY;
    CVXImage* image;
    unsigned int imageColumn;
    unsigned int imageRow;
};
#pragma pack(pop)
