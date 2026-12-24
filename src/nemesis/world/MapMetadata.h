#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "resource/XmlParser.h"

class XmlTagHandler;

#pragma pack(push, 2)
// Map XML metadata containing dimensions, descriptive strings, exploration options, and starting coordinates; observed extent.
class MapMetadata : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* WriteXmlFile(const char* path);
    MapMetadata() : XmlTagHandler()
    {
    }
    ~MapMetadata()
    {
    }

    int width;
    int height;
    stl::string name;
    stl::string displayName;
    stl::string description;
    stl::string exploredArt;
    int noFog;
    int noExplore;
    int startX;
    int startY;
};

// Polymorphic XML reader retaining the map name and description.
class MapMetadataReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    MapMetadataReader() : XmlTagHandler()
    {
    }

    stl::string name;
    stl::string description;
};

// An XML attribute name and its encoded text value.
struct MapXmlAttribute
{

    const char* name;
    const char* value;
};
#pragma pack(pop)

const char* ReadMapNameFromXml(const char* filename, stl::string* destination);
const char* EnumerateMapNames(const char* directory, stl::map<stl::string, stl::string>* maps);

extern const char kMapSizeTag[5];
extern const char kMapTag[4];
extern const char kMapStartPointTag[9];
extern const char kMapExplorationTag[5];
extern const char kMapArtTag[9];
