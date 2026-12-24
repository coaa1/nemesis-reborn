#include "world/PathArea.h"

#include "base/Geometry.h"
#include "game/Command.h"
#include "resource/PersistStream.h"
#include "resource/PersistentUintVector.h"
#include "resource/XmlParser.h"
#include "world/Path.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/vector.h"

namespace
{
const int kPathCellSize = 16;
const int kPathCellCenterOffset = kPathCellSize / 2;

void CopyLinks(stl::vector<unsigned int>& target, const stl::vector<unsigned int>& source)
{
    const unsigned int linkCount = source.size();
    if (target.capacity() < linkCount)
    {
        target = source;
        return;
    }

    const int reusedCount = stl::min<unsigned int>(target.size(), linkCount);
    for (int index = 0; index < reusedCount; ++index)
    {
        target[index] = source[index];
    }
    for (unsigned int index = reusedCount; index < linkCount; ++index)
    {
        target.push_back(source[index]);
    }
    target.erase(target.begin() + linkCount, target.end());
}
}

Point32* PathCellToWorldCenter(Point32* destination, const Point32* source)
{
    const unsigned int x = static_cast<unsigned int>(source->x);
    const unsigned int y = static_cast<unsigned int>(source->y);
    destination->x = static_cast<int>(x * kPathCellSize + kPathCellCenterOffset);
    destination->y = static_cast<int>(y * kPathCellSize + kPathCellCenterOffset);
    return destination;
}

unsigned int* PathAreaGrid::GetCell(int x, int y)
{
    const unsigned int cellIndex = static_cast<unsigned int>(size) * static_cast<unsigned int>(y)
        + static_cast<unsigned int>(x);
    return &cells[cellIndex];
}

void PathAreaGrid::Serialize(CVXPersistStream* archive)
{
    PersistTagScope scope(archive, "smartpathgrid");
    archive->SerializeLong(&size, "size");
    unsigned int byteCount = static_cast<unsigned int>(size) * static_cast<unsigned int>(size) * sizeof(*cells);
    if (archive->loading == 1)
    {
        delete[] cells;
        cells = new unsigned int[byteCount / sizeof(*cells)];
    }
    archive->SerializeBytes(cells, byteCount, "data");
}

void PersistPathAreaRouteVector(stl::vector<PathAreaRoute>* routes, CVXPersistStream* stream)
{
    PersistTagScope vectorScope(stream, "vector");
    int count;
    {
        XmlTagScope propertiesScope(stream, "properties");
        if (!stream->loading)
        {
            count = routes->size();
            stream->SerializeInt(&count, "count");
        }
        else
        {
            stream->SerializeInt(&count, "count");
            routes->clear();
        }
    }

    for (unsigned int routeIndex = 0; routeIndex < static_cast<unsigned int>(count); ++routeIndex)
    {
        XmlTagScope objectScope(stream, "object");
        if (!stream->loading)
        {
            PathAreaRoute& route = (*routes)[routeIndex];
            stream->SerializeUShort(&route.pathLength, "pathlength");
            stream->SerializeUChar(&route.closedForReconstruction, "closed_for_reconstruction");
            PersistPointVector(stream, &route.path, "path", "point");
        }
        else
        {
            PathAreaRoute route;
            stream->SerializeUShort(&route.pathLength, "pathlength");
            stream->SerializeUChar(&route.closedForReconstruction, "closed_for_reconstruction");
            PersistPointVector(stream, &route.path, "path", "point");
            routes->push_back(route);
        }
    }
}

void PersistUshortPersistentVectorMap(CVXPersistStream* stream,
    stl::map<unsigned short, PersistentUintVector>* entries, const char* name, const char* context)
{
    PersistTagScope mapScope(stream, name);
    XmlTagScope propertiesScope(stream, "properties");
    unsigned int count;
    if (!stream->loading)
    {
        count = entries->size();
        stream->SerializeInt(&count, "count");
        for (const auto& entry : *entries)
        {
            unsigned short key = entry.first;
            PersistentUintVector value(entry.second);
            {
                XmlTagScope keyScope(stream, "key");
                DoNothing();
                stream->SerializeUShort(&key, context);
            }
            {
                XmlTagScope valueScope(stream, "value");
                DoNothing();
                stream->SerializeObjectReference(&value, context);
            }
        }
        return;
    }

    stream->SerializeInt(&count, "count");
    entries->clear();
    for (unsigned int entryIndex = 0; entryIndex != count; ++entryIndex)
    {
        unsigned short key;
        PersistentUintVector value;
        {
            XmlTagScope keyScope(stream, "key");
            DoNothing();
            stream->SerializeUShort(&key, context);
        }
        {
            XmlTagScope valueScope(stream, "value");
            DoNothing();
            stream->SerializeObjectReference(&value, context);
        }
        (*entries)[key] = value;
    }
}

PathAreaRoute::PathAreaRoute(const PathAreaRoute& source)
    : pathLength(source.pathLength),
      closedForReconstruction(source.closedForReconstruction),
      path(source.path)
{
}

PathArea::PathArea(const PathArea& source)
    : center(source.center),
      links(source.links),
      index(source.index),
      auxiliaryByteA(source.auxiliaryByteA),
      auxiliaryByteB(source.auxiliaryByteB),
      auxiliaryWordA(source.auxiliaryWordA),
      auxiliaryWordB(source.auxiliaryWordB),
      auxiliaryWordC(source.auxiliaryWordC),
      auxiliaryWordD(source.auxiliaryWordD)
{
}

SmartPathNodeRecord* SmartPathNodeRecord::Assign(const SmartPathNodeRecord* source)
{
    firstWord = source->firstWord;
    secondWord = source->secondWord;
    if (&source->links != &links)
    {
        CopyLinks(links, source->links);
    }
    shortAttribute = source->shortAttribute;
    firstByteAttribute = source->firstByteAttribute;
    secondByteAttribute = source->secondByteAttribute;
    wordAttribute = source->wordAttribute;
    clearedWord = source->clearedWord;
    negativeSentinel = source->negativeSentinel;
    lastWord = source->lastWord;
    return this;
}
