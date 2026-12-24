#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "platform/CRuntime.h"
#include "resource/XmlParser.h"

class CBitmap;
struct MinimapLabel;
class Point32;

#pragma pack(push, 2)
// Minimap label containing two integer coordinates and owned text.
struct MinimapLabel
{
    MinimapLabel(const char* sourceText, const Point32* position) : x(position->x), y(position->y), text(_strdup(sourceText))
    {
    }

    int x;
    int y;
    char* text;
};

// Provisional polymorphic XML handler referencing a minimap-label pointer vector.
class MinimapLabelXmlHandler : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* SaveFile(const char* filename);
    MinimapLabelXmlHandler(stl::vector<MinimapLabel*>* labels) : labels(labels)
    {
    }

    stl::vector<MinimapLabel*>* labels;
};
#pragma pack(pop)

void DrawMapLabels(CBitmap* surface, stl::vector<MinimapLabel*>* labels, unsigned int excludedIndex, bool translate);
void* LoadMapLabels(const char* filename, stl::vector<MinimapLabel*>* labels);

extern const char kLabelTag[6];
extern const char kRootTag[5];
