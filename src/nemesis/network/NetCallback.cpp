#include "network/NetCallback.h"

#include "base/Object.h"

const char* CNetCallback::GetClassName()
{
    return g_netCallbackClassName;
}

void* CNetCallback::CastTo(const char* className)
{
    if (className == g_netCallbackClassName)
    {
        return this;
    }

    return CObject::CastTo(className);
}
