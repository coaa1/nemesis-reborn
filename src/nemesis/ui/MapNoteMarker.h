#pragma once
#include "stl/string.h"
#include "graphics/VXImage.h"
#include "ui/WorldImageControl.h"

class CVXImage;

#pragma pack(push, 2)
class MapNoteMarker : public WorldImageControl
{
public:
    virtual ~MapNoteMarker();
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    MapNoteMarker(stl::string noteName, CVXImage* image);

    stl::string noteName;
};
#pragma pack(pop)

void CreateCurrentMapNoteMarkers();
