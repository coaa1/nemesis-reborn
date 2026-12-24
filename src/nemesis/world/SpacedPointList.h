#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;
class Point32;

#pragma pack(push, 2)
class SpacedPointList : public CVXPersistent
{
public:
    virtual ~SpacedPointList() = default;
    virtual void Persist(CVXPersistStream* stream);
    int TryAddPoint(int x, int y);
    Point32* SelectDistanceWeightedPoint(Point32* result, const Point32* origin);
    Point32* GetNearestPoint(Point32* result, int x, int y);
    SpacedPointList(int minimumDistance) : minimumDistance(minimumDistance)
    {
    }

    stl::vector<Point32> points;
    int minimumDistance;
};
#pragma pack(pop)

extern const double kDistanceWeightEpsilon;
