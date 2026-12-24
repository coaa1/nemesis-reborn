#pragma once
#include "stl/string.h"

struct KeyedSignatureEntry;
class RecordComparisonKey;
class ScriptLookupKey;

#pragma pack(push, 2)
// A fixed-size signature record compared by its leading key.
struct KeyedSignatureEntry
{

    unsigned short key;
    int isOut;
    char name[40];
};

// Fixed comparison data containing a primary key, count, and keyed entries.
class RecordComparisonKey
{
public:
    bool Less(const RecordComparisonKey* other);

    unsigned short primaryKey;
    unsigned short entryCount;
    int returnIsOut;
    KeyedSignatureEntry entries[16];
};

// Method name and signature containing metadata and sixteen forty-six-byte parameter records.
struct ScriptMethodKey
{

    stl::string name;
    unsigned short signatureKind;
    unsigned short parameterCount;
    int returnIsOut;
    KeyedSignatureEntry parameters[16];
};

// Composite ordered key containing a string and fixed comparison data.
struct StringRecordKey
{

    stl::string text;
    RecordComparisonKey recordKey;
};
#pragma pack(pop)

bool CompareScriptMethodKeys(const ScriptLookupKey* left, const ScriptLookupKey* right);
