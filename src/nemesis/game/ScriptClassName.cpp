// @exceptions: built with C++ exception handling, as the original was

#include "game/ScriptClass.h"

#include "stl/string.h"

stl::string ScriptClassDefinition::ReadDefinitionName()
{
    return stl::string(className, stl::with_exceptions);
}
