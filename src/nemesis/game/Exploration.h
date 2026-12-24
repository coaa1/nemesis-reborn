#pragma once
#include "world/MapObject.h"

class CVXMapObj;

#pragma pack(push, 2)
// Spatial visitor context containing an object filter and exploration player mask.
class ExplorationSourceVisitor
{
public:
    bool AddObjectExploration(CVXMapObj* object);

    unsigned int objectMask;
    unsigned int playerMask;
};
#pragma pack(pop)

void AddExplorationFromMatchingOwners(unsigned char owner, unsigned int additionalMask);
