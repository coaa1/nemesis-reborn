#include "game/CombatBonusTable.h"

#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "game/ScriptClass.h"
#include "game/ScriptQueries.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/MapObject.h"

#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int DefaultCombatBonus = 100;
const unsigned int XmlInputBufferCapacity = 2048;
const int kMissingBonus = -1;

bool IsAttribute(const XmlElement& tag, unsigned int index, const char* name)
{
    return index < tag.attributeCount && _stricmp(tag.attributes[index].name, name) == 0;
}

ScriptClassDefinition* FindClass(const stl::string& className)
{
    CVXSCRegistry& registry = *g_objectClassRegistry;
    stl::map<stl::string, ScriptClassDefinition*>::iterator found = registry.classes.find(className.c_str());
    return found == registry.classes.end() ? nullptr : found->second;
}
}

StringValueRecord::StringValueRecord(const StringValueRecord& source)
    : firstText(source.firstText), firstValue(source.firstValue), secondValue(source.secondValue),
      secondText(source.secondText)
{
}

// Compiler gap: not proven equal to the original (different: 77 of 205 trials agree. First difference: memory at this+0xc or 0x1004000c: original leaves 0x00000000, rebuilt leaves 0x0000c700). The game runs the original machine code for this function.
ClassPairValueTable::ClassPairValueTable()
    : reserved(), pairAllocationState(0)
{
}

ClassPairValueTable::~ClassPairValueTable()
{
}

void ClassPairValueTable::AddFilteredClassPairs(
    ScriptClassDefinition* firstFilter, ScriptClassDefinition* secondFilter,
    const unsigned int* value, unsigned int unused)
{
    for (const auto& first : g_objectClassRegistry->classes)
    {
        if (!firstFilter->IsBaseOf(first.second))
        {
            continue;
        }

        for (const auto& second : g_objectClassRegistry->classes)
        {
            if (secondFilter->IsBaseOf(second.second))
            {
                entries.insert(stl::make_pair(
                    stl::make_pair(first.second, second.second), *value));
            }
        }
    }
}

const char* ClassPairValueTable::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(node);
    if (_stricmp(tag.name, "bonus") != 0)
    {
        return nullptr;
    }

    stl::string attackerName;
    stl::string defenderName;
    int bonusPercent = kMissingBonus;
    unsigned int index = 0;
    while (index < tag.attributeCount)
    {
        const unsigned int firstUnread = index;
        if (IsAttribute(tag, index, "attacker"))
        {
            attackerName = UnescapeXmlText(tag.attributes[index++].value).c_str();
        }
        if (IsAttribute(tag, index, "defender"))
        {
            defenderName = UnescapeXmlText(tag.attributes[index++].value).c_str();
        }
        if (IsAttribute(tag, index, "bonus"))
        {
            bonusPercent = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(
                UnescapeXmlText(tag.attributes[index++].value).c_str()));
        }
        if (index == firstUnread)
        {
            ++index;
        }
    }

    ScriptClassDefinition* attackerClass = FindClass(attackerName);
    ScriptClassDefinition* defenderClass = FindClass(defenderName);
    if (!attackerClass || !defenderClass || bonusPercent < 0)
    {
        return g_iniInvalidIntegerError;
    }

    entries.insert(stl::make_pair(stl::make_pair(attackerClass, defenderClass), static_cast<unsigned int>(bonusPercent)));
    return nullptr;
}

const char* ClassPairValueTable::LoadFromFile(const char* filename)
{
    decltype(entries) explicitEntries;
    entries.clear();
    XmlParseContext parser(this, g_memoryPointerPool, 0);
    if (void* error = parser.ParseFile(filename, XmlInputBufferCapacity))
        return static_cast<const char*>(error);

    explicitEntries = entries;
    for (const auto& entry : explicitEntries)
        AddFilteredClassPairs(entry.first.first, entry.first.second, &entry.second, 1);
    return nullptr;
}

int ClassPairValueTable::GetObjectBonus(const CVXMapObj* attacker, const CVXMapObj* defender)
{
    const auto entry = entries.find(stl::make_pair(reinterpret_cast<ScriptClassDefinition*>(attacker->definition),
                                                  reinterpret_cast<ScriptClassDefinition*>(defender->definition)));
    return entry == entries.end() ? DefaultCombatBonus : entry->second;
}

unsigned int ClassPairValueTable::GetBonus(unsigned int attackerKey, unsigned int defenderKey)
{
    const auto entry = entries.find(stl::make_pair(reinterpret_cast<ScriptClassDefinition*>(attackerKey),
                                                  reinterpret_cast<ScriptClassDefinition*>(defenderKey)));
    return entry == entries.end() ? DefaultCombatBonus : entry->second;
}
