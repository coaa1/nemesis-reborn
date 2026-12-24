#pragma once
#include "base/Geometry.h"
#include "game/Unit.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXUnit;
class Point32;

#pragma pack(push, 2)
// Search origin and minimum squared object distance, capped by supplied bound.
struct NearestObjectDistance
{

    Point32 origin;
    int distanceSquared;
};

// Object picking context retaining masks, query coordinates, filter, and best candidates.
class ObjectPickState
{
public:
    bool ConsiderObject(CVXMapObj* object);

    unsigned int objectMask;
    unsigned int factionMask;
    CVXMapObj* bestVisualHit;
    CVXUnit* nearestUnit;
    int bestHitPriority;
    int bestHitY;
    int bestHitX;
    int distanceSquared;
    int screenX;
    int screenY;
    int worldX;
    int worldY;
    unsigned int (__cdecl *filter)(CVXMapObj*);
};
#pragma pack(pop)
