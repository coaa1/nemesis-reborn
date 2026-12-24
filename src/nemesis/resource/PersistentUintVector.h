#pragma once
#include "stl/vector.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;
class CVXPersistent;

#pragma pack(push, 2)
class PersistentUintVector : public CVXPersistent
{
public:
    virtual ~PersistentUintVector()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    PersistentUintVector() : CVXPersistent() {}

    stl::vector<unsigned int> values;
};
#pragma pack(pop)
