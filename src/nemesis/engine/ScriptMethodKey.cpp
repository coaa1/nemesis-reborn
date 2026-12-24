#include "engine/ScriptMethodKey.h"

bool CompareScriptMethodKeys(const ScriptMethodKey* left, const ScriptMethodKey* right)
{
    if (left->name < right->name)
        return true;
    if (right->name < left->name)
        return false;
    if (left->signatureKind != right->signatureKind)
        return left->signatureKind < right->signatureKind;
    if (left->parameterCount != right->parameterCount)
        return left->parameterCount < right->parameterCount;

    for (unsigned int index = 0; index < left->parameterCount; ++index)
    {
        if (left->parameters[index].key != right->parameters[index].key)
            return left->parameters[index].key < right->parameters[index].key;
    }
    return false;
}

bool RecordComparisonKey::Less(const RecordComparisonKey* other)
{
    if (primaryKey != other->primaryKey)
        return primaryKey < other->primaryKey;
    if (entryCount != other->entryCount)
        return entryCount < other->entryCount;

    for (unsigned int index = 0; index < entryCount; ++index)
    {
        if (entries[index].key != other->entries[index].key)
            return entries[index].key < other->entries[index].key;
    }
    return false;
}
