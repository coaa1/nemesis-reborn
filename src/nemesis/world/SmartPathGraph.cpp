#include "world/SmartPathGraph.h"

#include "game/AI.h"
#include "game/GaikaManager.h"
#include "game/GlobalAI.h"
#include "game/ScriptGaika.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"

#include "stl/algorithm.h"
#include "stl/deque.h"

namespace
{
enum
{
    kNoCandidateDistance = -1,
    kUnvisitedGraphNode = 0xffff,
    kShipFilteredCategory = 1,
    kRestrictedExpansionCategory = 2
};
}

// Compiler gap: not proven equal to the original (different: 44 of 75 trials agree. First difference: call #10: original calls 0070aa80, rebuilt calls 00487c60). The game runs the original machine code for this function.
void SmartPathNode::Persist(CVXPersistStream* archive)
{
    archive->SerializeIntPair(&position.x, "center");
    {
        PersistTagScope vectorScope(archive, "vector");
        unsigned int count = 0;
        {
            XmlTagScope propertiesScope(archive, "properties");
            if (!archive->loading)
            {
                count = links.size();
                archive->SerializeInt(&count, "count");
            }
            else
            {
                archive->SerializeInt(&count, "count");
                links.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(archive, "object");
            if (!archive->loading)
            {
                archive->SerializeUShort(&links[index].destinationNode, "areaidx");
                archive->SerializeUShort(&links[index].connectionIndex, "linkdataidx");
            }
            else
            {
                SmartPathLink link;
                archive->SerializeUShort(&link.destinationNode, "areaidx");
                archive->SerializeUShort(&link.connectionIndex, "linkdataidx");
                links.push_back(link);
            }
        }
    }
    archive->SerializeUShort(&id, "idx");
}

SmartPathNode::SmartPathNode()
{
    search.heuristic = 0;
    search.cost = ~0u;
}

SmartPathNode::~SmartPathNode()
{
}

int FindFilteredGraphPathWithoutOutput(unsigned int source, unsigned int target, unsigned int playerIndex,
                                       const char* filter, int firstFilterOption, int secondFilterOption)
{
    return FindFilteredGraphPath(source, target, playerIndex, filter, firstFilterOption, secondFilterOption, nullptr);
}

int FindFilteredGraphPath(unsigned int source, unsigned int destination, unsigned int playerIndex,
                         const char* filter, int transportX, int transportY, stl::deque<unsigned short>* path)
{
    if (path)
    {
        path->clear();
    }
    if (source == destination)
    {
        if (path)
        {
            path->push_back(static_cast<unsigned short>(source));
        }
        return 1;
    }
    if (g_globalAI->regionCategories[source].category != g_globalAI->regionCategories[destination].category)
    {
        return 0;
    }

    stl::deque<unsigned short> queue;
    int bestDistance = kNoCandidateDistance;
    unsigned int bestNode = 0;
    if (g_graphPathWorkspaceNodeCount != static_cast<int>(g_globalAI->regionCategories.size()))
    {
        delete[] g_graphPathDistances;
        delete[] g_graphPathFilterResults;
        g_graphPathWorkspaceNodeCount = static_cast<int>(g_globalAI->regionCategories.size());
        g_graphPathDistances = new int[g_graphPathWorkspaceNodeCount];
        g_graphPathFilterResults = new int[g_graphPathWorkspaceNodeCount];
    }
    stl::fill_n(g_graphPathDistances, g_globalAI->regionCategories.size(), kUnvisitedGraphNode);
    stl::fill_n(g_graphPathFilterResults, g_globalAI->regionCategories.size(), kUnvisitedGraphNode);
    g_graphPathDistances[source] = 0;
    queue.push_back(static_cast<unsigned short>(source));

    while (!queue.empty())
    {
        unsigned int current = queue.front();
        queue.pop_front();
        LsaRegion& node = g_globalAI->regionCategories[current];
        for (int index = 0; index < node.neighborCount; ++index)
        {
            unsigned int neighbor = node.neighbors[index];
            if (g_globalAI->regionCategories[neighbor].category == kShipFilteredCategory)
            {
                if (g_graphPathDistances[current] + 1 < g_graphPathDistances[neighbor])
                {
                    if (g_graphPathFilterResults[neighbor] == kUnvisitedGraphNode)
                    {
                        g_graphPathFilterResults[neighbor] =
                            FindAvailableAITransportShip(neighbor, filter, transportX, transportY, playerIndex) != nullptr;
                    }
                    if (g_graphPathFilterResults[neighbor])
                    {
                        g_graphPathDistances[neighbor] = g_graphPathDistances[current] + 1;
                        queue.push_back(static_cast<unsigned short>(neighbor));
                    }
                }
                if (g_globalAI->regionCategories[neighbor].unitCounters[playerIndex] == 0 &&
                    (bestDistance == kNoCandidateDistance || g_graphPathDistances[neighbor] < bestDistance))
                {
                    bestDistance = g_graphPathDistances[neighbor];
                    bestNode = neighbor;
                }
            }
            else if (g_graphPathDistances[current] + 1 < g_graphPathDistances[neighbor] &&
                     g_globalAI->regionCategories[current].category != kRestrictedExpansionCategory)
            {
                g_graphPathDistances[neighbor] = g_graphPathDistances[current] + 1;
                queue.push_back(static_cast<unsigned short>(neighbor));
            }
        }
    }
    if (g_graphPathDistances[destination] == kUnvisitedGraphNode)
    {
        if (bestDistance != kNoCandidateDistance)
        {
            ++g_globalAI->regionCategories[bestNode].shipNeed[playerIndex];
        }
        return 0;
    }

    unsigned int current = destination;
    if (path)
    {
        path->push_front(static_cast<unsigned short>(destination));
    }
    int length = 1;
    bool reachedSource = false;
    do
    {
        for (int index = 0; index < g_globalAI->regionCategories[current].neighborCount; ++index)
        {
            unsigned int neighbor = g_globalAI->regionCategories[current].neighbors[index];
            if (g_graphPathDistances[neighbor] != g_graphPathDistances[current] - 1)
            {
                continue;
            }
            ++length;
            if (path)
            {
                path->push_front(static_cast<unsigned short>(neighbor));
            }
            if (neighbor == source)
            {
                reachedSource = true;
                break;
            }
            current = neighbor;
        }
    } while (!reachedSource && current != source);
    return length;
}
