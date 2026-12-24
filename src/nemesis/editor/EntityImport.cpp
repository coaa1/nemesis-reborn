#include "editor/EntityImport.h"

#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

#include "stl/string.h"

bool ClassInstanceCollector::CollectObject(CVXMapObj* object)
{
    if (static_cast<const void*>(object->definition) == classDefinition)
    {
        results->objectIds.push_back(object->Handle);
    }
    return true;
}

void ClassListWriter::AppendClassName(stl::string name, ScriptClassDefinition* classDefinition)
{
    if (!classDefinition->GetEntityResource())
    {
        return;
    }

    if (!output->empty())
    {
        output->append(kDumpLineBreak);
    }
    output->append(name);
}
