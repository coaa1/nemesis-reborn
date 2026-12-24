#include "game/ScriptObjectClassCollector.h"

#include "base/Object.h"
#include "game/ScriptClass.h"
#include "world/MapObject.h"
#include "world/World.h"

namespace
{
const unsigned int excludedFromClassCollection = 0x08000000u;
}

int ScriptObjectClassCollector::CollectObject(CVXMapObj* object)
{
    CObject* baseObject = object;
    CVXScriptObj* scriptObject = baseObject
        ? static_cast<CVXScriptObj*>(baseObject->CastTo(g_scriptObjClassName))
        : nullptr;

    if (IsNullOrDead(scriptObject))
    {
        return 1;
    }

    ScriptClassDefinition* objectClass = reinterpret_cast<ScriptClassDefinition*>(object->definition);
    if (!objectClass->IsDerivedFrom(classFilter))
    {
        return 1;
    }
    if (object->dwFlags & excludedFromClassCollection)
    {
        return 1;
    }

    output->objectIds.push_back(static_cast<unsigned short>(object->Handle));
    return 1;
}
