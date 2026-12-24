#include "base/Object.h"

const char* CObject::GetClassName()
{
    return g_cObjectClassName;
}

void* CObject::CastTo(const char* className)
{
    return className == g_cObjectClassName ? this : nullptr;
}

void ReturnWithoutAction()
{
}
