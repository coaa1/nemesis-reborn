#pragma once
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/set.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"

class CVXScriptObj;
struct DisplayResolution;
class EntityResource;
class Point32;

extern unsigned int g_stdHashtablePrimes[28];
extern unsigned int g_stdHashtableLargestPrime;
extern void* g_stdAllocatorFreeLists[16];
extern void* g_stdAllocatorFreeList16;
extern void* g_stdAllocatorFreeList24;
extern void* g_stdAllocatorFreeList32;
extern void* g_stdAllocator40FreeList;
extern void* g_stdAllocatorFreeList48;
extern void* g_stdAllocatorFreeList56;
extern void* g_stdAllocatorFreeList72;
extern void* g_stdAllocator80FreeList;
extern void* g_stdAllocatorFreeList96;
extern void* g_stdAllocatorSequenceBlockFreeHead;
extern void* g_stdAllocatorDequeBlockFreeList;
extern void* volatile g_stdAllocator128FreeList;
extern unsigned int g_stdAllocatorHeapSize;
extern unsigned char* g_stdAllocatorPoolBegin;
extern unsigned char* g_stdAllocatorPoolEnd;
extern unsigned char g_objectIdVectorDestructionFlags;
extern stl::vector<unsigned short> g_minimapSourceIds;
extern unsigned short* g_objectIdVectorCapacityEnd;
extern stl::map<EntityResource*, stl::string> g_entityResourcePaths;
extern unsigned int g_resourceNamesByPointerEntryCount;
extern unsigned char g_resourceNamesByPointerTreeState;
extern unsigned int g_resourcesByNameEntryCount;
extern unsigned char g_resourcesByNameTreeState;
extern unsigned char g_resourcesByNameDestructionGuard;
extern unsigned char g_resourceNamesByPointerDestructionGuard;
extern unsigned char g_staticIntVectorDestructionFlags;
extern CVXScriptObj** g_fogRevealSourcesCapacityEnd;
extern stl::vector<Point32> g_pathfindingScratchPoints;
extern Point32* g_pathSearchPointVectorEnd;
extern Point32* g_pathSearchPointVectorCapacityEnd;
extern unsigned char g_recordListDestructionFlags;
extern DisplayResolution* g_displayResolutionsEnd;
extern DisplayResolution* g_displayResolutionsCapacityEnd;
extern stl::set<stl::string> g_aiStateAndScriptConstantNames;
extern unsigned int g_aiStateAndScriptConstantNameCount;
extern unsigned char g_aiStateNameTreeAllocatorTag;
extern stl::set<stl::string> g_aiVariableNames;
extern unsigned int g_aiVariableNameCount;
extern unsigned char g_aiVariableNameTreeAllocatorTag;
extern void* g_exitReleasedSequenceBegin;
extern void* g_exitReleasedSequenceEnd;
extern void* g_exitReleasedSequenceCapacityEnd;
extern unsigned char g_emptyUintDequeIteratorInitializationFlags;
extern stl::deque<unsigned int>::iterator g_emptyUintDequeIterator;
extern unsigned int* g_emptyUintDequeBlockBegin;
extern unsigned int* g_emptyUintDequeBlockEnd;
extern unsigned int** g_emptyUintDequeMapEntry;
