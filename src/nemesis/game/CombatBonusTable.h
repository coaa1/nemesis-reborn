#pragma once
#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "game/ScriptClass.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"

class CVXMapObj;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Provisional polymorphic owner mapping ordered class identifier pairs to unsigned values.
class ClassPairValueTable : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ClassPairValueTable();
    ~ClassPairValueTable();
    void AddFilteredClassPairs(ScriptClassDefinition* firstFilter, ScriptClassDefinition* secondFilter, const unsigned int* value, unsigned int unused);
    const char* LoadFromFile(const char* filename);
    int GetObjectBonus(const CVXMapObj* attacker, const CVXMapObj* defender);
    unsigned int GetBonus(unsigned int attackerKey, unsigned int defenderKey);

    stl::map<stl::pair<ScriptClassDefinition*, ScriptClassDefinition*>, unsigned int> entries;
    unsigned char reserved[2];   // upper half of the map's 4-byte key-compare slot (+0xc), which the constructor clears as one dword; never read
    unsigned int pairAllocationState;
};

// Attacker and defender class keys paired with a combat bonus.
struct CombatBonusEntry
{

    void* attackerClass;
    void* defenderClass;
    int bonusPercent;
};

// Record containing two twelve-byte strings separated by two unsigned integers.
class StringValueRecord
{
public:
    StringValueRecord(const StringValueRecord& source);

    stl::string firstText;
    unsigned int firstValue;
    unsigned int secondValue;
    stl::string secondText;
};
#pragma pack(pop)
