#include "editor/TemplateUnitValidation.h"

#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "resource/XmlParser.h"

#include "stl/hash_map.h"
#include "stl/string.h"

namespace
{
const unsigned int kTemplateUnitFlag = 0x08000000;
const unsigned int kValidationBufferCapacity = 2048;
const int kValidationMessageSeverity = 1;
const unsigned int kValidationMessageCapacity = 256;
typedef stl::hash_map<unsigned int, TemplateUnitValidationRecord> TemplateUnitMap;

// Walks the attributes of an element; tests made in the usual attribute order find each one at the first try.
class XmlAttributeReader
{
public:
    explicit XmlAttributeReader(const XmlElement& source) : element(source), index(0), tookAttribute(false)
    {
    }

    bool AtEnd() const
    {
        return index >= element.attributeCount;
    }

    // Moves past the current attribute and hands out its value if it has the given name.
    bool Take(const char* name, const char*& value)
    {
        if (AtEnd() || stricmp(element.attributes[index].name, name) != 0)
        {
            return false;
        }
        value = element.attributes[index].value;
        ++index;
        tookAttribute = true;
        return true;
    }

    // Ends a round of tests: an attribute that none of them wanted is passed over.
    void FinishRound()
    {
        if (!tookAttribute)
        {
            ++index;
        }
        tookAttribute = false;
    }

private:
    const XmlElement& element;
    unsigned int index;
    bool tookAttribute;
};

int ParseInteger(const stl::string& text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

void CollectTemplateUnit(const XmlElement& element, TemplateUnitMap& templateUnits)
{
    unsigned int objectNumber;
    unsigned int flags = 0;
    TemplateUnitValidationRecord unit;
    const char* value;
    for (XmlAttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
    {
        if (attributes.Take("class", value))
        {
            unit.className = UnescapeXmlText(value).c_str();
        }
        if (attributes.Take("x", value))
        {
            unit.x = ParseInteger(UnescapeXmlText(value));
        }
        if (attributes.Take("y", value))
        {
            unit.y = ParseInteger(UnescapeXmlText(value));
        }
        if (attributes.Take("num", value))
        {
            objectNumber = ParseInteger(UnescapeXmlText(value));
        }
        if (attributes.Take("flags", value))
        {
            flags = ParseInteger(UnescapeXmlText(value));
        }
    }

    if (flags & kTemplateUnitFlag)
    {
        templateUnits[objectNumber] = unit;
    }
}

void ReadGroupName(const XmlElement& element, stl::string& groupName)
{
    const char* value;
    for (XmlAttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
    {
        if (attributes.Take("name", value))
        {
            groupName = UnescapeXmlText(value).c_str();
        }
    }
}

unsigned int ReadObjectNumber(const XmlElement& element)
{
    unsigned int objectNumber;
    const char* value;
    for (XmlAttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
    {
        if (attributes.Take("num", value))
        {
            objectNumber = ParseInteger(UnescapeXmlText(value));
        }
    }
    return objectNumber;
}
}

void* ValidateTemplateUnitGroups(int* errorCount, void (*report)(stl::string*, const char*, int))
{
    TemplateUnitValidationXmlReader context;
    context.errorCount = errorCount;
    context.report = report;
    context.inGroup = 0;
    context.templateUnits.clear();
    context.collectTemplateUnits = 1;

    void* error;
    {
        XmlParseContext parser(&context, g_memoryPointerPool, 0);
        error = parser.ParseFile("CurrentMap/map.obj.xml", kValidationBufferCapacity);
    }
    if (error)
    {
        return error;
    }

    context.collectTemplateUnits = 0;
    {
        XmlParseContext parser(&context, g_memoryPointerPool, 0);
        error = parser.ParseFile("CurrentMap/map.obj.xml", kValidationBufferCapacity);
    }
    if (error)
    {
        return error;
    }

    for (const auto& entry : context.templateUnits)
    {
        const TemplateUnitValidationRecord& unit = entry.second;
        if (unit.hasGroupReference)
        {
            continue;
        }

        char buffer[kValidationMessageCapacity];
        sprintf(buffer, "[Tmpl] Template unit '%s' at %d,%d has no group",
            unit.className.c_str(), unit.x, unit.y);
        stl::string message(buffer);
        if (context.errorCount)
        {
            ++*context.errorCount;
        }
        if (context.report)
        {
            context.report(&message, "02w", kValidationMessageSeverity);
        }
    }
    return nullptr;
}

const char* TemplateUnitValidationXmlReader::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);

    if (collectTemplateUnits)
    {
        if (stricmp(element.name, "scriptobj") == 0)
        {
            CollectTemplateUnit(element, templateUnits);
        }
        return 0;
    }

    if (stricmp(element.name, "group") == 0)
    {
        inGroup = 1;
        groupHasNoObjects = 1;
        ReadGroupName(element, groupName);
        return 0;
    }

    if (stricmp(element.name, "obj") == 0)
    {
        const unsigned int objectNumber = ReadObjectNumber(element);
        groupHasNoObjects = 0;
        if (templateUnits.find(objectNumber) != templateUnits.end())
        {
            templateUnits[objectNumber].hasGroupReference = 1;
        }
    }
    return 0;
}

const char* TemplateUnitValidationXmlReader::EndTag(unsigned int unused, void* element)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(element);
    if (stricmp(tag.name, "group") == 0)
    {
        inGroup = 0;
    }
    return nullptr;
}

TemplateUnitValidationRecord::TemplateUnitValidationRecord(const TemplateUnitValidationRecord& source)
    : hasGroupReference(source.hasGroupReference),
      className(source.className),
      x(source.x),
      y(source.y)
{
}
