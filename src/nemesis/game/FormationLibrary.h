#pragma once
#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "base/Memory.h"
#include "game/ScriptClass.h"
#include "resource/XmlParser.h"

class FormationDefinition;
struct FormationDeleter;
struct FormationRule;
struct FormationRuleDeleter;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Class matching rule with weights for perimeter, center and flanks; FormationDefinition::ParseTag allocates 0x14 bytes, the last word is never set.
struct FormationRule
{
    FormationRule() : unitClass(0)
    {
        FillMemory(&perimeterWeight, 0, 3 * sizeof(int));
    }

    ScriptClassDefinition* unitClass;
    int perimeterWeight;
    int centerWeight;
    int flankWeight;
    unsigned char reserved[4];   // allocated by the original, never read or written
};

#pragma pack(push, 1)
// Stateless function object that deletes a class rule.
struct FormationRuleDeleter
{
    void operator()(FormationRule* rule) const
    {
        delete rule;
    }
};
#pragma pack(pop)

// Provisional polymorphic formation configuration owning class rules and two strings.
class FormationDefinition : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    FormationDefinition();
    ~FormationDefinition()
    {
        DeleteClassRules();
    }
    static FormationRuleDeleter DeleteClassRules(stl::list<FormationRule*>::iterator first, stl::list<FormationRule*>::iterator last, FormationRuleDeleter deleter)
    {
        for (; first != last; ++first)
        {
            deleter(*first);
        }
        return deleter;
    }
    void DeleteClassRules()
    {
        FormationRuleDeleter deleter;
        DeleteClassRules(classRules.begin(), classRules.end(), deleter);
    }

    stl::list<FormationRule*> classRules;
    stl::string name;
    stl::string description;
    int width;
    int height;
    int offsetFrontLineByY;
    int offsetWingsByX;
    int offsetWingsByY;
    int bonusAttack;
    int bonusDefencePierce;
    int bonusDefenceSlash;
    int bonusRange;
};

// Polymorphic XML formation library owning a default name and definition registry.
class FormationLibrary : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    FormationLibrary();
    ~FormationLibrary();
    FormationDefinition* FindFormation(const char* name);
    const char* Load(const char* filename);

    stl::string defaultName;
    stl::map<stl::string, FormationDefinition*> formations;
};

// Name and text value of an XML attribute.
struct FormationClassXmlAttribute
{

    const char* name;
    const char* value;
};

#pragma pack(push, 1)
// Stateless function object that deletes the formation of a registry entry.
struct FormationDeleter
{
    void operator()(stl::pair<const stl::string, FormationDefinition*>& entry) const
    {
        delete entry.second;
    }
    template <class Entry>
    void operator()(Entry& entry) const
    {
        delete entry.second;
    }
};
#pragma pack(pop)
#pragma pack(pop)

FormationDeleter DestroyFormationRange(stl::map<stl::string, FormationDefinition*>::iterator first, stl::map<stl::string, FormationDefinition*>::iterator last, FormationDeleter deleter);

extern const char* const kFormationParseFailureMessage;
extern const char* const kFormationParseFailureText;
extern const char* const kUnregisteredFormationUnitClassMessage;
