#include "world/SpacedPointList.h"

#include "base/Geometry.h"
#include "game/Command.h"
#include "game/ScriptAI.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"

namespace
{
unsigned int SquaredPointDistance(int x, int y, const Point32& point)
{
    unsigned int dx = static_cast<unsigned int>(x) - static_cast<unsigned int>(point.x);
    unsigned int dy = static_cast<unsigned int>(y) - static_cast<unsigned int>(point.y);
    return dx * dx + dy * dy;
}

const int kDistanceWeightDrawLimit = 10000;
}

int SpacedPointList::TryAddPoint(int x, int y)
{
    for (int index = 0; index < static_cast<int>(points.size()); ++index)
    {
        if (static_cast<int>(IntegerSquareRoot(SquaredPointDistance(x, y, points[index]))) <= minimumDistance)
            return false;
    }

    points.push_back(Point32(x, y));
    return true;
}

Point32* SpacedPointList::SelectDistanceWeightedPoint(Point32* result, const Point32* origin)
{
    double total = 0.0;
    for (unsigned int index = 0; index < points.size(); ++index)
    {
        double distanceSquared = static_cast<int>(SquaredPointDistance(origin->x, origin->y, points[index]));
        total += 1.0 / (distanceSquared * distanceSquared + kDistanceWeightEpsilon);
    }

    int draw = g_game->randomGenerators[0].NextInt(0, kDistanceWeightDrawLimit);
    double threshold = static_cast<double>(draw) * kVectorNearZeroTolerance * total;
    double cumulative = 0.0;
    for (unsigned int index = 0; index < points.size(); ++index)
    {
        double distanceSquared = static_cast<int>(SquaredPointDistance(origin->x, origin->y, points[index]));
        double adjustedDistance = distanceSquared + kDistanceWeightEpsilon;
        cumulative += 1.0 / (adjustedDistance * adjustedDistance + kDistanceWeightEpsilon);
        if (cumulative > threshold)
        {
            *result = points[index];
            return result;
        }
    }

    *result = points.back();
    return result;
}

Point32* SpacedPointList::GetNearestPoint(Point32* result, int x, int y)
{
    unsigned int bestDistance = ~0u;
    Point32 nearest;
    for (unsigned int index = 0; index < points.size(); ++index)
    {
        unsigned int distance = IntegerSquareRoot(SquaredPointDistance(x, y, points[index]));
        if (distance < bestDistance)
        {
            bestDistance = distance;
            nearest = points[index];
        }
    }

    *result = nearest;
    return result;
}

void SpacedPointList::Persist(CVXPersistStream* stream)
{
    {
        PersistTagScope listScope(stream, "point_list");
        int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (stream->loading)
            {
                stream->SerializeInt(&count, "count");
                points.clear();
            }
            else
            {
                count = static_cast<int>(points.size());
                stream->SerializeInt(&count, "count");
            }
        }

        for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeIntPair(&points[index].x, "point");
            }
            else
            {
                Point32 point;
                DoNothing();
                stream->SerializeIntPair(&point.x, "point");
                points.push_back(point);
            }
        }
    }

    stream->SerializeLong(&minimumDistance, "mindist");
}
