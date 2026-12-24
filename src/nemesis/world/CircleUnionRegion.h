#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;
class Circle;
class Point32;
class Rect32;
class ScriptObjectList;

#pragma pack(push, 2)
class CircleUnionRegion : public CVXPersistent
{
public:
    virtual ~CircleUnionRegion()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    CircleUnionRegion(ScriptObjectList objects);
    Rect32* GetBounds(Rect32* destination);
    int ClassifyPoint(const Point32* point);
    bool IntersectsBounds(const Rect32* rectangle);

    stl::vector<Circle> circles;
    Rect32 bounds;
};

// A squad's packed id as it is passed by value; only the lower half is ever set.
struct PackedSquadId
{
    explicit PackedSquadId(unsigned short squadId) : id(squadId)
    {
    }

    unsigned short id;
    unsigned char reserved[2];   // upper half of the 4-byte by-value argument slot: callers 006b4de0/006b4e10 store only the low word, and DumpSquad 006b4c00 masks the value to its low 16 bits (and 0xf, shr 4 / and 0xfff)
};
#pragma pack(pop)
