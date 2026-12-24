#include "game/FormationLibrary.h"

#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptQueries.h"
#include "resource/XmlParser.h"

#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
int ParseFormationWeight(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text));
}

ScriptClassDefinition* FindFormationClass(const char* name)
{
    auto found = g_objectClassRegistry->classes.find(stl::string(name));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

const unsigned int kFormationXmlBufferCapacity = 2048;

int ParseFormationWeight(const stl::string& value)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(value.c_str()));
}

void ReadFormationText(stl::string& destination, const char* text)
{
    destination.assign(UnescapeXmlText(text).c_str());
}

int ClampFormationBonus(int bonus)
{
    const int maximumFormationBonus = 1000;
    return bonus < 0 ? 0 : bonus > maximumFormationBonus ? maximumFormationBonus : bonus;
}

FormationDefinition* ReadFormationDefinition(const XmlElement& element)
{
    FormationDefinition* formation = new FormationDefinition;
    enum AttributeKind
    {
        Name, Description, Width, Height, FrontLineY, WingsX, WingsY,
        Attack, DefencePierce, DefenceSlash, Defence, Range
    };
    const char* const names[] =
    {
        "Name", "Description", "Width", "Height", "OffsetFrontLineByY", "OffsetWingsByX", "OffsetWingsByY",
        "BonusAttack", "BonusDefencePierce", "BonusDefenceSlash", "BonusDefence", "BonusRange"
    };
    for (unsigned int index = 0; index < element.attributeCount;)
    {
        bool consumed = false;
        for (unsigned int kind = 0; kind < sizeof(names) / sizeof(*names) && index < element.attributeCount; ++kind)
        {
            const XmlAttribute& attribute = element.attributes[index];
            if (_stricmp(attribute.name, names[kind]) != 0)
            {
                continue;
            }

            const char* text = attribute.value;
            switch (kind)
            {
            case Name:
                ReadFormationText(formation->name, text);
                break;
            case Description:
                ReadFormationText(formation->description, text);
                break;
            case Width:
                formation->width = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case Height:
                formation->height = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case FrontLineY:
                formation->offsetFrontLineByY = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case WingsX:
                formation->offsetWingsByX = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case WingsY:
                formation->offsetWingsByY = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case Attack:
                formation->bonusAttack = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case DefencePierce:
                formation->bonusDefencePierce = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case DefenceSlash:
                formation->bonusDefenceSlash = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case Defence:
                formation->bonusDefenceSlash = formation->bonusDefencePierce = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            case Range:
                formation->bonusRange = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
                break;
            }
            ++index;
            consumed = true;
        }
        if (!consumed)
        {
            ++index;
        }
    }

    formation->bonusAttack = ClampFormationBonus(formation->bonusAttack);
    formation->bonusDefencePierce = ClampFormationBonus(formation->bonusDefencePierce);
    formation->bonusDefenceSlash = ClampFormationBonus(formation->bonusDefenceSlash);
    formation->bonusRange = ClampFormationBonus(formation->bonusRange);

    return formation;
}
}

// Compiler gap: not proven equal to the original (different: 189 of 205 trials agree. First difference: memory at 0x4: original leaves 0x0073b050, rebuilt leaves 0x00000100). The game runs the original machine code for this function.
FormationDefinition::FormationDefinition()
{
    width = 1;
    height = 1;
    offsetFrontLineByY = 0;
    offsetWingsByX = 0;
    offsetWingsByY = 0;
    bonusAttack = 0;
    bonusDefencePierce = 0;
    bonusDefenceSlash = 0;
    bonusRange = 0;
}

const char* FormationDefinition::ParseTag(unsigned int unused, void* node)
{
    XmlElement* element = static_cast<XmlElement*>(node);
    if (_stricmp(element->name, "Class") != 0)
    {
        return kFormationParseFailureMessage;
    }

    FormationRule* rule = new FormationRule;
    unsigned int index = 0;
    while (index < element->attributeCount)
    {
        bool recognized = false;
        if (_stricmp(element->attributes[index].name, "Name") == 0)
        {
            rule->unitClass = FindFormationClass(
                UnescapeXmlText(element->attributes[index].value).c_str());
            if (!rule->unitClass)
            {
                delete rule;
                return kUnregisteredFormationUnitClassMessage;
            }
            if (++index >= element->attributeCount)
            {
                break;
            }
            recognized = true;
        }
        if (_stricmp(element->attributes[index].name, "Wings") == 0)
        {
            rule->flankWeight = ParseFormationWeight(
                UnescapeXmlText(element->attributes[index].value).c_str());
            if (rule->flankWeight < 0)
            {
                delete rule;
                return kFormationParseFailureMessage;
            }
            if (++index >= element->attributeCount)
            {
                break;
            }
            recognized = true;
        }
        if (_stricmp(element->attributes[index].name, "FrontLine") == 0)
        {
            rule->centerWeight = ParseFormationWeight(
                UnescapeXmlText(element->attributes[index].value).c_str());
            if (rule->centerWeight < 0)
            {
                delete rule;
                return kFormationParseFailureMessage;
            }
            if (++index >= element->attributeCount)
            {
                break;
            }
            recognized = true;
        }
        if (_stricmp(element->attributes[index].name, "CentralBlock") == 0)
        {
            rule->perimeterWeight = ParseFormationWeight(
                UnescapeXmlText(element->attributes[index].value).c_str());
            if (rule->perimeterWeight < 0)
            {
                delete rule;
                return kFormationParseFailureMessage;
            }
            if (++index >= element->attributeCount)
            {
                break;
            }
            recognized = true;
        }
        if (!recognized)
        {
            ++index;
        }
    }

    auto position = classRules.begin();
    for (; position != classRules.end(); ++position)
    {
        if ((*position)->unitClass->IsBaseOf(rule->unitClass))
        {
            classRules.insert(position, rule);
            rule = nullptr;
            break;
        }
    }
    if (position == classRules.end())
    {
        classRules.insert(classRules.begin(), rule);
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 172 of 184 trials agree. First difference: memory at 0x14: original leaves 0xb0580000, rebuilt leaves 0x0d000000). The game runs the original machine code for this function.
FormationLibrary::FormationLibrary()
    : defaultName(), formations(stl::less<stl::string>())
{
}

FormationLibrary::~FormationLibrary()
{
    FormationDeleter deleter;
    DestroyFormationRange(formations.begin(), formations.end(), deleter);
}

FormationDefinition* FormationLibrary::FindFormation(const char* name)
{
    stl::map<stl::string, FormationDefinition*>::iterator found = formations.find(stl::string(name));
    return found == formations.end() ? nullptr : found->second;
}

const char* FormationLibrary::Load(const char* filename)
{
    XmlParseContext reader(this, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(reader.ParseFile(filename, kFormationXmlBufferCapacity));
    if (defaultName.c_str() != kEmptyTextLiteral)
    {
        if (error)
        {
            return error;
        }
        if (!formations.empty())
        {
            return 0;
        }
    }

    FormationDeleter deleter;
    DestroyFormationRange(formations.begin(), formations.end(), deleter);
    return kFormationParseFailureMessage;
}

// Compiler gap: not proven equal to the original (different: 264 of 269 trials agree. First difference: original: return ; rebuilt: fault access to 0x7301 (after 7 calls)). The game runs the original machine code for this function.
const char* FormationLibrary::ParseTag(unsigned int context, void* elementData)
{
    XmlElement* element = static_cast<XmlElement*>(elementData);
    if (_stricmp(element->name, "Default") == 0)
    {
        for (unsigned int index = 0; index < element->attributeCount; ++index)
        {
            const XmlAttribute& attribute = element->attributes[index];
            if (_stricmp(attribute.name, "Name") == 0)
            {
                ReadFormationText(defaultName, attribute.value);
            }
        }
        return 0;
    }

    if (_stricmp(element->name, "FormationClass") != 0)
    {
        return 0;
    }

    FormationDefinition* formation = ReadFormationDefinition(*element);

    if (formation->name.empty() || !formation->width || !formation->height)
    {
        delete formation;
        DestroyFormationRange(formations.begin(), formations.end(), FormationDeleter());
        return kFormationParseFailureMessage;
    }

    for (stl::map<stl::string, FormationDefinition*>::const_iterator entry = formations.begin();
         entry != formations.end(); ++entry)
    {
        if (entry->second->name == formation->name)
        {
            delete formation;
            DestroyFormationRange(formations.begin(), formations.end(), FormationDeleter());
            return kFormationParseFailureText;
        }
    }

    stl::map<stl::string, FormationDefinition*>::iterator position = formations.lower_bound(formation->name);
    if (position == formations.end() || formation->name < position->first)
    {
        position = formations.insert(position,
            stl::map<stl::string, FormationDefinition*>::value_type(formation->name, 0));
    }
    position->second = formation;
    reinterpret_cast<XmlResultState*>(context)->SetAlternateResult(reinterpret_cast<int>(formation));
    return 0;
}

FormationDeleter DestroyFormationRange(
    stl::map<stl::string, FormationDefinition*>::iterator first,
    stl::map<stl::string, FormationDefinition*>::iterator last,
    FormationDeleter deleter)
{
    for (; first != last; ++first)
    {
        delete first->second;
    }
    return deleter;
}
