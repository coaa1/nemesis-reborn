#include "editor/ScriptObjectNameCollector.h"

#include "resource/XmlParser.h"

#include "stl/string.h"

const char* ScriptObjectNameCollector::ParseTag(unsigned int unused, void* node)
{
    const XmlElement* element = static_cast<const XmlElement*>(node);
    if (_stricmp(element->name, "scriptobj") != 0)
    {
        return 0;
    }

    stl::string displayName;
    for (unsigned int index = 0; index < element->attributeCount; ++index)
    {
        const XmlAttribute& attribute = element->attributes[index];
        if (_stricmp(attribute.name, "display_name") == 0)
        {
            displayName = UnescapeXmlText(attribute.value).c_str();
        }
    }

    if (displayName != "")
    {
        names.push_back(displayName);
    }
    return 0;
}
