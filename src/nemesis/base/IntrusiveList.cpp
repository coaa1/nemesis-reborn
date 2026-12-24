#include "base/IntrusiveList.h"

#include "base/Algorithms.h"
#include "base/Memory.h"
#include "engine/ScriptRegistry.h"
#include "resource/FileService.h"
#include "resource/IndexedHandlePool.h"

namespace
{
unsigned int& LinkAt(unsigned char* links, unsigned int nodeOffset)
{
    return *reinterpret_cast<unsigned int*>(links + nodeOffset);
}

struct SortNodeArray
{
    explicit SortNodeArray(unsigned int count)
        : nodes(new SortableListNode*[count])
    {
    }

    ~SortNodeArray()
    {
        delete[] nodes;
    }

    SortableListNode** nodes;
};

unsigned int ReadLink(const unsigned char* storage, unsigned int nodeOffset)
{
    unsigned int link;
    memcpy(&link, &storage[nodeOffset], sizeof(link));
    return link;
}

void WriteLink(unsigned char* storage, unsigned int nodeOffset, unsigned int link)
{
    memcpy(&storage[nodeOffset], &link, sizeof(link));
}

void DisposeListNodes(OffsetLinkedList& list)
{
    if (!list.onRemove)
    {
        return;
    }
    while (list.headOffset)
    {
        unsigned int nodeOffset = list.headOffset;
        list.headOffset = list.NextLink(nodeOffset);
        list.onRemove(nodeOffset, list.removeContext);
    }
}
}

int OffsetLinkedList::InsertAfter(unsigned int newOffset, unsigned int afterOffset)
{
    if (!afterOffset)
    {
        afterOffset = tailOffset;
    }

    if (!afterOffset)
    {
        headOffset = newOffset;
        tailOffset = newOffset;
        LinkAt(storage, newOffset) = 0;
        ++count;
        return 0;
    }

    if (afterOffset == tailOffset)
    {
        tailOffset = newOffset;
    }

    LinkAt(storage, newOffset) = LinkAt(storage, afterOffset);
    LinkAt(storage, afterOffset) = newOffset;
    ++count;
    return 0;
}

const char* OffsetLinkedList::InsertBefore(unsigned int nodeOffset, unsigned int beforeOffset)
{
    if (!beforeOffset)
    {
        beforeOffset = headOffset;
    }
    NextLink(nodeOffset) = beforeOffset;

    if (!beforeOffset)
    {
        tailOffset = nodeOffset;
        headOffset = nodeOffset;
        ++count;
        return nullptr;
    }
    if (beforeOffset == headOffset)
    {
        headOffset = nodeOffset;
        ++count;
        return nullptr;
    }

    for (unsigned int previousOffset = headOffset; previousOffset; previousOffset = NextLink(previousOffset))
    {
        if (NextLink(previousOffset) == beforeOffset)
        {
            NextLink(previousOffset) = nodeOffset;
            ++count;
            return nullptr;
        }
    }
    return g_invalidCompressionArgumentError;
}

int OffsetLinkedList::RemoveAfter(unsigned int previousOffset)
{
    if (!previousOffset)
    {
        const unsigned int removedOffset = headOffset;
        if (tailOffset == removedOffset)
        {
            tailOffset = 0;
        }
        headOffset = NextLink(removedOffset);
        if (onRemove)
        {
            onRemove(removedOffset, removeContext);
        }
    }
    else if (const unsigned int removedOffset = NextLink(previousOffset))
    {
        // The callback may free the node, so its successor is read first.
        const unsigned int nextOffset = NextLink(removedOffset);
        if (tailOffset == removedOffset)
        {
            tailOffset = previousOffset;
        }
        if (onRemove)
        {
            onRemove(removedOffset, removeContext);
        }
        NextLink(previousOffset) = nextOffset;
    }
    --count;
    return 0;
}

unsigned int OffsetLinkedList::GetNextOffset(unsigned int nodeOffset)
{
    return NextLink(nodeOffset);
}

unsigned int OffsetLinkedList::GetPreviousNode(unsigned int targetOffset)
{
    if (headOffset == targetOffset)
    {
        return 0;
    }

    for (unsigned int nodeOffset = headOffset; nodeOffset; nodeOffset = NextLink(nodeOffset))
    {
        if (NextLink(nodeOffset) == targetOffset)
        {
            return nodeOffset;
        }
    }
    return 0;
}

unsigned int CompareListSortEntries(const void* const* first, const void* const* second)
{
    return g_listSortComparison(*first, *second);
}

const char* OffsetLinkedList::Sort(int (*comparison)(const void*, const void*))
{
    if (!headOffset)
    {
        return nullptr;
    }

    unsigned int* nodes = static_cast<unsigned int*>(GetMemoryPool()->Allocate(count * sizeof(unsigned int)));
    if (!nodes)
    {
        return g_outOfMemoryError;
    }

    unsigned int copied = 0;
    unsigned int nodeOffset = headOffset;
    while (nodeOffset && copied < count)
    {
        nodes[copied++] = nodeOffset;
        nodeOffset = NextLink(nodeOffset);
    }
    if (nodeOffset || copied != count)
    {
        GetMemoryPool()->Free(nodes);
        return g_outOfBoundsError;
    }

    g_listSortComparison = comparison;
    QuickSort(nodes, sizeof(unsigned int), count, CompareListSortEntries);
    g_listSortComparison = nullptr;

    headOffset = nodes[0];
    NextLink(nodes[count - 1]) = 0;
    for (unsigned int index = 0; index + 1 < count; ++index)
    {
        NextLink(nodes[index]) = nodes[index + 1];
    }

    GetMemoryPool()->Free(nodes);
    return nullptr;
}

void OffsetLinkedList::RelocateNodes(int adjustment)
{
    if (adjustment == 0)
    {
        return;
    }
    if (tailOffset != 0)
    {
        tailOffset += adjustment;
    }
    while (headOffset != 0)
    {
        headOffset += adjustment;
        headOffset = ReadLink(storage, headOffset);
    }
}

IntrusiveSinglyLinkedList::IntrusiveSinglyLinkedList(
    void (*dispose)(unsigned int, unsigned int), unsigned char* forwardLinks, unsigned char* backwardLinks)
    : OffsetLinkedList(dispose, forwardLinks),
      previousStorage(backwardLinks)
{
}

IntrusiveSinglyLinkedList::~IntrusiveSinglyLinkedList()
{
    DisposeListNodes(*this);
}

int IntrusiveSinglyLinkedList::InsertAfter(unsigned int nodeOffset, unsigned int afterOffset)
{
    if (!afterOffset)
    {
        afterOffset = tailOffset;
        if (!afterOffset)
        {
            tailOffset = nodeOffset;
            headOffset = nodeOffset;
            NextLink(nodeOffset) = 0;
            PreviousLink(nodeOffset) = 0;
            ++count;
            return 0;
        }
    }

    NextLink(nodeOffset) = NextLink(afterOffset);
    PreviousLink(nodeOffset) = afterOffset;
    NextLink(afterOffset) = nodeOffset;

    unsigned int successorOffset = NextLink(nodeOffset);
    if (!successorOffset)
    {
        tailOffset = nodeOffset;
    }
    else
    {
        PreviousLink(successorOffset) = nodeOffset;
    }

    ++count;
    return 0;
}

const char* IntrusiveSinglyLinkedList::InsertBefore(unsigned int nodeOffset, unsigned int beforeOffset)
{
    if (!beforeOffset)
    {
        beforeOffset = headOffset;
    }
    if (!beforeOffset)
    {
        tailOffset = nodeOffset;
        headOffset = nodeOffset;
        LinkAt(previousStorage, nodeOffset) = 0;
        NextLink(nodeOffset) = 0;
        ++count;
        return nullptr;
    }

    NextLink(nodeOffset) = beforeOffset;
    LinkAt(previousStorage, nodeOffset) = LinkAt(previousStorage, beforeOffset);
    const unsigned int previousOffset = LinkAt(previousStorage, nodeOffset);
    if (previousOffset)
    {
        NextLink(previousOffset) = nodeOffset;
    }
    else
    {
        headOffset = nodeOffset;
    }
    LinkAt(previousStorage, beforeOffset) = nodeOffset;
    ++count;
    return nullptr;
}

int IntrusiveSinglyLinkedList::Remove(void* node)
{
    unsigned int nodeOffset = reinterpret_cast<unsigned int>(node);
    unsigned int next = NextLink(nodeOffset);
    if (next)
        PreviousLink(next) = PreviousLink(nodeOffset);
    else
        tailOffset = PreviousLink(nodeOffset);

    unsigned int previous = PreviousLink(nodeOffset);
    if (previous)
        NextLink(previous) = NextLink(nodeOffset);
    else
        headOffset = NextLink(nodeOffset);

    if (onRemove)
        onRemove(nodeOffset, removeContext);
    --count;
    return 0;
}

unsigned int IntrusiveSinglyLinkedList::GetPreviousNode(unsigned int targetOffset)
{
    return LinkAt(previousStorage, targetOffset);
}

const char* IntrusiveSinglyLinkedList::Sort(int (*compare)(const void*, const void*))
{
    if (!headOffset)
    {
        return nullptr;
    }

    const char* error = OffsetLinkedList::Sort(compare);
    if (error)
    {
        return error;
    }

    // The base class only orders the forward links.
    unsigned int previousOffset = 0;
    for (unsigned int nodeOffset = headOffset; nodeOffset; nodeOffset = LinkAt(storage, nodeOffset))
    {
        LinkAt(previousStorage, nodeOffset) = previousOffset;
        previousOffset = nodeOffset;
    }
    tailOffset = previousOffset;
    return nullptr;
}

void IntrusiveSinglyLinkedList::RelocateNodes(int adjustment)
{
    if (adjustment == 0)
    {
        return;
    }
    if (tailOffset != 0)
    {
        tailOffset += adjustment;
    }
    while (headOffset != 0)
    {
        headOffset += adjustment;
        const unsigned int previousOffset = ReadLink(previousStorage, headOffset);
        if (previousOffset != 0)
        {
            WriteLink(previousStorage, headOffset, previousOffset + adjustment);
        }
        headOffset = ReadLink(storage, headOffset);
    }
}

void __stdcall SortLinkedList(SortableList* list, int (__cdecl *compare)(const void*, const void*), int keepLast)
{
    if (!list->head)
        return;

    unsigned int nodeCount = 0;
    for (SortableListNode* node = list->head; node; node = node->next)
        ++nodeCount;

    SortNodeArray sortedNodes(nodeCount);
    unsigned int index = 0;
    for (SortableListNode* node = list->head; node; node = node->next)
        sortedNodes.nodes[index++] = node;

    list->head = nullptr;
    BubbleSort(sortedNodes.nodes, sizeof(SortableListNode*), nodeCount - (keepLast != 0), compare);

    SortableListNode* tail = nullptr;
    for (unsigned int position = 0; position < nodeCount; ++position)
    {
        SortableListNode* node = sortedNodes.nodes[position];
        if (tail)
            tail->next = node;
        else
            list->head = node;
        tail = node;
    }
    tail->next = nullptr;
}
