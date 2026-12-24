#pragma once
#include "stl/deque.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class Point32;
struct SmartPathLink;
struct SmartPathNode;
struct SmartPathSearchRecord;

#pragma pack(push, 2)
// Adjacency entry containing destination node and connection-record indices.
struct SmartPathLink
{

    unsigned short destinationNode;
    unsigned short connectionIndex;
};

// Search state linking a graph node to its predecessor and accumulated and estimated costs.
struct SmartPathSearchRecord
{

    SmartPathNode* node;
    unsigned int heuristic;
    unsigned int cost;
    SmartPathSearchRecord* parent;
};

// Graph node containing a position, adjacency vector, and unidentified trailing data.
struct SmartPathNode
{
    void Persist(CVXPersistStream* archive);
    SmartPathNode();
    ~SmartPathNode();

    Point32 position;
    stl::vector<SmartPathLink> links;
    unsigned short id;
    bool isDestination;
    bool isNearStart;
    SmartPathSearchRecord search;
};
#pragma pack(pop)

int FindFilteredGraphPathWithoutOutput(unsigned int source, unsigned int target, unsigned int playerIndex, const char* filter, int option1, int option2);
int FindFilteredGraphPath(unsigned int source, unsigned int destination, unsigned int category, const char* filter, int option1, int option2, stl::deque<unsigned short>* path);

extern int* g_graphPathDistances;
extern int* g_graphPathFilterResults;
extern int g_graphPathWorkspaceNodeCount;
