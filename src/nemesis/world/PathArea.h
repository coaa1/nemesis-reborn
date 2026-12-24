#pragma once
#include "stl/map.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/SortRecords.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
struct IntPair;
struct PathAreaLink;
class PathAreaRoute;
class PersistentUintVector;
class Point32;

#pragma pack(push, 2)
// Connecting-route record containing two-byte metadata, flags, and interior path points.
class PathAreaRoute
{
public:
    PathAreaRoute(const PathAreaRoute& source);
    PathAreaRoute() {}

    unsigned short pathLength;
    unsigned char closedForReconstruction;
    stl::vector<IntPair> path;
};

// A neighboring area index and the index of its shared route.
struct PathAreaLink
{

    unsigned short areaIndex;
    unsigned short linkDataIndex;
};

// Area record containing its center, adjacency links, index, and unidentified state.
class PathArea
{
public:
    PathArea(const PathArea& source);

    Point32 center;
    stl::vector<PathAreaLink> links;
    unsigned short index;
    unsigned char auxiliaryByteA;
    unsigned char auxiliaryByteB;
    unsigned int auxiliaryWordA;
    unsigned int auxiliaryWordB;
    unsigned int auxiliaryWordC;
    unsigned int auxiliaryWordD;
};

// Square source grid containing packed area identifiers and predecessor distances.
class PathAreaGrid
{
public:
    unsigned int* GetCell(int x, int y);
    void Serialize(CVXPersistStream* archive);
    ~PathAreaGrid()
    {
        delete[] cells;
    }

    unsigned int* cells;
    int size;
};

// Smart-path graph node as the node vector copies it: position, link vector, id, flags and search state (laid out as SmartPathNode).
class SmartPathNodeRecord
{
public:
    SmartPathNodeRecord* Assign(const SmartPathNodeRecord* source);

    unsigned int firstWord;
    unsigned int secondWord;
    stl::vector<unsigned int> links;
    unsigned short shortAttribute;
    unsigned char firstByteAttribute;
    unsigned char secondByteAttribute;
    unsigned int wordAttribute;
    unsigned int clearedWord;
    int negativeSentinel;
    unsigned int lastWord;
};
#pragma pack(pop)

Point32* PathCellToWorldCenter(Point32* destination, const Point32* source);
void PersistPathAreaRouteVector(stl::vector<PathAreaRoute>* routes, CVXPersistStream* stream);
void PersistUshortPersistentVectorMap(CVXPersistStream* stream, stl::map<unsigned short, PersistentUintVector>* entries, const char* name, const char* context);
