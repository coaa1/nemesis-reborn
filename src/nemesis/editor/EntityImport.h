#pragma once
#include "stl/string.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptClass.h"
#include "world/MapObject.h"

class CVXMapObj;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
// Spatial visitor collecting identifiers of objects matching a class definition.
class ClassInstanceCollector
{
public:
    bool CollectObject(CVXMapObj* object);

    unsigned int objectMask;
    ScriptClassDefinition* classDefinition;
    ScriptObjectList* results;
};

// String-output context appending names of classes with entity resources.
class ClassListWriter
{
public:
    void AppendClassName(stl::string name, ScriptClassDefinition* classDefinition);

    stl::string* output;
};
#pragma pack(pop)

extern char g_savedUnitImportPath[2048];
extern char g_savedUnitImportName[2048];
extern char g_savedUnitImportSecondaryText[2048];
extern char g_savedUnitImportAnimationTexts[18][2048];
extern int g_savedUnitImportAttackStateIndex;
extern unsigned int g_savedUnitImportExtendedState;
extern int g_savedUnitImportIdleStateIndex;
extern int g_hasSavedUnitImportState;
