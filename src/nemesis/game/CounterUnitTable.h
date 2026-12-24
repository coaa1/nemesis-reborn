#pragma once
#include "engine/ScriptArrays.h"
#include "game/Settlement.h"
#include "resource/XmlParser.h"

class CVXSettlement;
struct CounterUnitRule;
class CounterUnitTable;
class ScriptIntArray;
struct XmlElement;

#pragma pack(push, 2)
// Named unit class with threshold, gold weighting, and thirty counter coefficients.
struct CounterUnitRule
{

    char className[16];
    int threshold;
    int gold;
    int counterCoefficients[30];
};

// Packed counter-unit XML table with thirty rules and four six-unit mappings.
class CounterUnitTable : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    unsigned char Load();
    int FindOrAddUnitClass(const char* name, bool addIfMissing);
    void AccumulateCounterUnitWeights(CVXSettlement* settlement, ScriptIntArray* weights);
    CounterUnitTable() : loaded(0), unitClassCount(0), currentUnitClass(-1)
    {
    }
    ~CounterUnitTable()
    {
    }
    const char* ParseUnit(const XmlElement& element)
    {
        return nullptr;
    }

    unsigned char loaded;
    int unitClassCount;
    int currentUnitClass;
    CounterUnitRule rules[30];
    int unitClassIndices[4][6];
};
#pragma pack(pop)

void InitializeGlobalCounterUnitTable();
void FinalizeGlobalCounterUnitTable();
void AccumulateGlobalCounterUnitWeights(CVXSettlement* settlement, ScriptIntArray* weights);
void LoadCounterUnits();
const char* FindUnitTrainingCommand(const char* unitName, int* groupIndex, int* unitIndex);

extern const char* g_unitTypeNames[];
extern const char* g_unitTrainingCommandNames[];
extern const char* const kFallbackCounterTrainingName;
extern const char* g_specialUnitTypeNames[4];
extern const char* g_specialUnitTrainingCommandNames[4];
extern CounterUnitTable g_counterUnitTable;
