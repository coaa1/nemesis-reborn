#include "game/CounterUnitTable.h"

#include "base/TextParsing.h"
#include "engine/ScriptArrays.h"
#include "game/CommandRegistry.h"
#include "game/Party.h"
#include "game/PlayerProfile.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "resource/HPFileSystem.h"
#include "resource/XmlParser.h"

#include "stl/algorithm.h"

namespace
{
const int kCounterRuleCount = 30;
const int kUnitGroupCount = 4;
const int kUnitsPerGroup = 6;
const int kUnitClassNameCapacity = 16;
const int kCombatPlayerCount = 14;
const int kActivePlayerState = 1;
const unsigned int kExcludedDiplomacyFlag = 1;
const int kCounterWeightFractionBits = 10;
const unsigned int kXmlBufferCapacity = 4096;
const int kReducedCostTrainingGroup = 1;
const int kReducedCostDivisor = 10;
const int kDefaultThresholdGold = 2000;

// Gold and food needed to train one unit of the class, or fallbackCost when no command trains it.
int GetTrainingCost(const char* className, int fallbackCost)
{
    int groupIndex = -1;
    int unitIndex = -1;
    const char* commandName = FindUnitTrainingCommand(className, &groupIndex, &unitIndex);
    if (!commandName && (strcmp(className, "TeutonWolf") == 0 || strcmp(className, "TeutonArcher") == 0))
        commandName = kFallbackCounterTrainingName;
    if (!commandName)
        return fallbackCost;

    const CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName);
    if (!command)
        return fallbackCost;

    const int cost = command->goldCost + command->foodCost;
    const bool hasReducedCost = groupIndex == kReducedCostTrainingGroup && unitIndex < 0;
    return hasReducedCost ? cost / kReducedCostDivisor : cost;
}

// The more a unit costs, the lower its threshold, but never below one.
int GetDefaultThreshold(int gold)
{
    const int threshold = gold != 0 ? kDefaultThresholdGold / gold : 0;
    return threshold > 0 ? threshold : 1;
}

// Returns the attribute at index and moves past it, or nullptr if it has another name.
const XmlAttribute* TakeAttribute(const XmlElement& element, unsigned int& index, const char* name)
{
    if (index >= element.attributeCount || stricmp(element.attributes[index].name, name) != 0)
        return nullptr;
    return &element.attributes[index++];
}

int ParseDecimalValue(const XmlAttribute& attribute)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
}

int ParseCoefficient(const XmlAttribute& attribute)
{
    return atol(UnescapeXmlText(attribute.value).c_str());
}

int ParseUnitClass(CounterUnitTable& table, const XmlAttribute& attribute)
{
    return table.FindOrAddUnitClass(UnescapeXmlText(attribute.value).c_str(), true);
}

const char* ParseUnitRule(CounterUnitTable& table, const XmlElement& element)
{
    int unitClass = -1;
    int threshold = 0;
    int gold = 0;
    unsigned int index = 0;
    while (index < element.attributeCount)
    {
        const unsigned int startIndex = index;
        if (const XmlAttribute* attribute = TakeAttribute(element, index, "class"))
            unitClass = ParseUnitClass(table, *attribute);
        if (const XmlAttribute* attribute = TakeAttribute(element, index, "threshold"))
            threshold = ParseDecimalValue(*attribute);
        if (const XmlAttribute* attribute = TakeAttribute(element, index, "gold"))
            gold = ParseDecimalValue(*attribute);
        if (index == startIndex)
            ++index;
    }
    if (unitClass < 0)
        return g_variantSelectionError;

    CounterUnitRule& rule = table.rules[unitClass];
    if (gold <= 0)
        gold = GetTrainingCost(rule.className, gold);
    if (threshold <= 0)
        threshold = GetDefaultThreshold(gold);

    rule.threshold = threshold;
    rule.gold = gold;
    table.currentUnitClass = unitClass;
    return nullptr;
}

const char* ParseCounterRule(CounterUnitTable& table, const XmlElement& element)
{
    int unitClass = -1;
    int coefficient = 0;
    unsigned int index = 0;
    while (index < element.attributeCount)
    {
        const unsigned int startIndex = index;
        if (const XmlAttribute* attribute = TakeAttribute(element, index, "class"))
        {
            unitClass = ParseUnitClass(table, *attribute);
            if (unitClass < 0)
                return g_variantSelectionError;
        }
        if (const XmlAttribute* attribute = TakeAttribute(element, index, "coeff"))
            coefficient = ParseCoefficient(*attribute);
        if (index == startIndex)
            ++index;
    }

    if (unitClass >= 0 && unitClass < table.unitClassCount && coefficient > 0)
        table.rules[table.currentUnitClass].counterCoefficients[unitClass] = coefficient;
    return nullptr;
}
}

void InitializeGlobalCounterUnitTable()
{
    new (&g_counterUnitTable) CounterUnitTable;
    atexit(FinalizeGlobalCounterUnitTable);
}

void FinalizeGlobalCounterUnitTable()
{
    g_counterUnitTable.~CounterUnitTable();
}

void AccumulateGlobalCounterUnitWeights(CVXSettlement* settlement, ScriptIntArray* weights)
{
    g_counterUnitTable.AccumulateCounterUnitWeights(settlement, weights);
}

void LoadCounterUnits()
{
    g_counterUnitTable.Load();
}

unsigned char CounterUnitTable::Load()
{
    if (loaded)
        return loaded;

    stl::fill_n(rules, kCounterRuleCount, CounterUnitRule{});
    {
        XmlParseContext parser(this, g_memoryPointerPool, 0);
        loaded = parser.ParseFile("data/CounterUnits.xml", kXmlBufferCapacity) == nullptr;
        if (loaded)
        {
            for (int group = 0; group < kUnitGroupCount; ++group)
                stl::fill_n(unitClassIndices[group], kUnitsPerGroup, 0);

            for (int group = 0; group < kUnitGroupCount; ++group)
            {
                for (int unit = 0; unit < kUnitsPerGroup; ++unit)
                {
                    unitClassIndices[group][unit] =
                        FindOrAddUnitClass(g_unitTypeNames[group * kUnitsPerGroup + unit], false);
                }
            }
        }
    }
    return loaded;
}

int CounterUnitTable::FindOrAddUnitClass(const char* name, bool addIfMissing)
{
    unsigned int length = strlen(name);
    if (length == 0 || length >= kUnitClassNameCapacity)
        return -1;

    for (int index = 0; index < unitClassCount; ++index)
    {
        if (memcmp(rules[index].className, name, length + 1) == 0)
            return index;
    }

    if (unitClassCount >= kCounterRuleCount || !addIfMissing)
        return -1;

    int index = unitClassCount++;
    memcpy(rules[index].className, name, length + 1);
    return index;
}

const char* FindUnitTrainingCommand(const char* unitName, int* groupIndex, int* unitIndex)
{
    for (int group = 0; group < kUnitGroupCount; ++group)
    {
        for (int unit = 0; unit < kUnitsPerGroup; ++unit)
        {
            int index = group * kUnitsPerGroup + unit;
            if (strcmp(unitName, g_unitTypeNames[index]) != 0)
                continue;

            if (groupIndex)
                *groupIndex = group;
            if (unitIndex)
                *unitIndex = unit;
            return g_unitTrainingCommandNames[index];
        }
    }

    if (unitIndex)
        *unitIndex = -1;

    for (int group = 0; group < kUnitGroupCount; ++group)
    {
        if (strcmp(unitName, g_specialUnitTypeNames[group]) != 0)
            continue;

        if (groupIndex)
            *groupIndex = group;
        return g_specialUnitTrainingCommandNames[group];
    }
    return nullptr;
}

const char* CounterUnitTable::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (stricmp(element.name, "counterunits") == 0)
        return nullptr;
    if (stricmp(element.name, "unit") == 0)
        return ParseUnitRule(*this, element);
    if (stricmp(element.name, "counter") == 0)
        return ParseCounterRule(*this, element);
    return nullptr;
}

void CounterUnitTable::AccumulateCounterUnitWeights(CVXSettlement* settlement, ScriptIntArray* weights)
{
    if (!loaded)
        return;

    PlayerState& player = *settlement->player;
    int mappingIndex = player.race;
    CVXArmy* army = player.army;
    unsigned int friendlyValues[kCounterRuleCount];
    for (int index = 0; index < kCounterRuleCount; ++index)
    {
        const CounterUnitRule& rule = rules[index];
        friendlyValues[index] = static_cast<unsigned int>(army->GetProperty(rule.className))
            * static_cast<unsigned int>(rule.gold);
    }

    for (int index = 0; index < kCounterRuleCount; ++index)
    {
        const CounterUnitRule& rule = rules[index];
        unsigned int enemyCount = 0;
        for (int otherIndex = 0; otherIndex < kCombatPlayerCount; ++otherIndex)
        {
            const PlayerState& other = g_game->players[otherIndex];
            if (other.status == kActivePlayerState
                && !(player.diplomacyFlags[other.playerIndex] & kExcludedDiplomacyFlag))
            {
                enemyCount += static_cast<unsigned int>(other.army->GetProperty(rule.className));
            }
        }

        if (static_cast<int>(enemyCount) < rule.threshold)
            continue;

        unsigned int deductions = 0;
        unsigned int amount = static_cast<unsigned int>(rule.gold) * enemyCount;
        for (int counter = 0; counter < kCounterRuleCount; ++counter)
        {
            if (rule.counterCoefficients[counter] != 0)
                deductions += friendlyValues[counter];
        }

        int increment = static_cast<int>(amount - deductions) >> kCounterWeightFractionBits;
        if (increment <= 0)
            continue;

        for (int unit = 0; unit < kUnitsPerGroup; ++unit)
        {
            int coefficient = rule.counterCoefficients[unitClassIndices[mappingIndex][unit]];
            if (coefficient <= 0)
                continue;

            int* destination = weights->GetOrCreateValuePointer(unit);
            *destination = static_cast<int>(static_cast<unsigned int>(*destination)
                + static_cast<unsigned int>(coefficient) * static_cast<unsigned int>(increment));
        }
    }
}
