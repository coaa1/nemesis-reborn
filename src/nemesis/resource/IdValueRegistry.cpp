#include "resource/IdValueRegistry.h"

#include "resource/Persistent.h"

IdValueRegistry::~IdValueRegistry()
{
}

__declspec(noinline) void IdValueRegistry::RegisterValue(
    unsigned short id, const char* name, void* (__cdecl* factory)())
{
    classIds[name] = id;
    ClassRegistration& registration = factories[id];
    registration.name = name;
    registration.factory = factory;
    ++registrationCount;
}
