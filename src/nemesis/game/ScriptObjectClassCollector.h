#pragma once
#include "engine/ScriptObjectList.h"
#include "game/ScriptClass.h"
#include "world/MapObject.h"

class CVXMapObj;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
// Spatial collection context containing object mask, script object list, and class filter.
class ScriptObjectClassCollector
{
public:
    int CollectObject(CVXMapObj* object);

    unsigned int objectMask;
    ScriptObjectList* output;
    ScriptClassDefinition* classFilter;
};
#pragma pack(pop)
