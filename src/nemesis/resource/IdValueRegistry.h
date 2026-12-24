#pragma once
#include "stl/map.h"
#include "resource/Persistent.h"

struct ClassRegistration;

#pragma pack(push, 2)
// Provisional polymorphic registry with reciprocal ID/value maps, associated data, and registration counter.
class IdValueRegistry
{
public:
    virtual ~IdValueRegistry();
    void RegisterValue(unsigned short id, const char* name, void* (__cdecl*factory)());
    IdValueRegistry() : registrationCount(0)
    {
    }

    stl::map<const char*, unsigned short> classIds;
    stl::map<unsigned short, ClassRegistration> factories;
    unsigned int registrationCount;
};
#pragma pack(pop)
