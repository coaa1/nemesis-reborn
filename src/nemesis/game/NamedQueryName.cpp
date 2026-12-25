// @exceptions: built with C++ exception handling, as the original was

#include "game/NamedQuery.h"

#include "stl/string.h"

stl::string CVXNamedObjQuery::GetName()
{
    const auto& names = g_namedObjectQueryRegistry->registryMode == 0
        ? g_namedObjectQueryRegistry->secondaryQueries
        : g_namedObjectQueryRegistry->queries;
    for (const auto& entry : names)
    {
        if (entry.second == this)
        {
            return stl::string(entry.first, stl::with_exceptions);
        }
    }
    return stl::string(g_fallbackNameStringBegin.text, stl::with_exceptions);
}
