#pragma once
#include "stl/hash_map.h"
#include "stl/string.h"
#include "resource/XmlParser.h"

class TemplateUnitValidationRecord;

#pragma pack(push, 2)
// Template-unit group-reference state, class name, and map coordinates.
class TemplateUnitValidationRecord
{
public:
    TemplateUnitValidationRecord(const TemplateUnitValidationRecord& source);
    TemplateUnitValidationRecord() : hasGroupReference(0), x(-1), y(-1)
    {
    }

    unsigned int hasGroupReference;
    stl::string className;
    int x;
    int y;
};

// Polymorphic two-pass XML validation context with template records and reporting callbacks.
class TemplateUnitValidationXmlReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    TemplateUnitValidationXmlReader()
    {
    }

    int collectTemplateUnits;
    stl::hash_map<unsigned int, TemplateUnitValidationRecord> templateUnits;
    unsigned int inGroup;
    stl::string groupName;
    unsigned int groupHasNoObjects;
    int* errorCount;
    void (*report)(stl::string*, const char*, int);
};
#pragma pack(pop)

unsigned int ValidateTemplateUnitGroups(int* errorCount, void (*report)(const stl::string*, const char*, int));
