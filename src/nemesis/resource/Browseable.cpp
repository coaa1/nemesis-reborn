#include "resource/Browseable.h"

#include "base/Object.h"

int CBrowseable::HasChildBrowseables()
{
    return GetFirstChildBrowseable() != nullptr;
}

const char* CBrowseable::GetClassName()
{
    return g_treeBrowseableClassName;
}

void* CBrowseable::CastTo(const char* className)
{
    if (className == g_treeBrowseableClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

int CBrowseable::WriteObjectPath(unsigned int** cursor, CBrowseable* target, unsigned int rootValue)
{
    CBrowseable* parent = GetParentBrowseable();
    if (!parent || !parent->WriteObjectPath(cursor, this, rootValue))
    {
        **cursor = rootValue;
        ++*cursor;
    }
    return 1;
}

CBrowseable* CBrowseable::ResolveObjectPath(const unsigned int* path, int prepare)
{
    return reinterpret_cast<CBrowseable*>(*path);
}
