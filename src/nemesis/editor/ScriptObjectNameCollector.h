#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "game/PlayerProfile.h"
#include "resource/XmlParser.h"

class XmlParseContext;

#pragma pack(push, 2)
// Polymorphic XML collector owning a vector of script-object display names.
class ScriptObjectNameCollector : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    void LoadXml(stl::string path)
    {
        const unsigned int inputBufferCapacity = 2048;
        XmlParseContext parser(this, g_memoryPointerPool, 0);
        parser.ParseFile(path.c_str(), inputBufferCapacity);
    }
    ~ScriptObjectNameCollector() {}

    stl::vector<stl::string> names;
};
#pragma pack(pop)
