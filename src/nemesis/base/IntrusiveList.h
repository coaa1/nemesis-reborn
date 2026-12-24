#pragma once

struct SortableList;
struct SortableListNode;

#pragma pack(push, 2)
// Singly linked list using storage-relative node offsets and a removal callback.
class OffsetLinkedList
{
public:
    virtual void Clear();
    virtual int InsertAfter(unsigned int nodeOffset, unsigned int afterOffset);
    virtual const char* InsertBefore(unsigned int nodeOffset, unsigned int beforeOffset);
    virtual int RemoveAfter(unsigned int previousOffset);
    virtual unsigned int GetPreviousNode(unsigned int targetOffset);
    virtual unsigned int GetNextOffset(unsigned int nodeOffset);
    virtual const char* Sort(int (*compare)(const void*, const void*));
    virtual void RelocateNodes(int adjustment);
    unsigned int& NextLink(unsigned int nodeOffset)
    {
        return *reinterpret_cast<unsigned int*>(storage + nodeOffset);
    }
    OffsetLinkedList(void (*dispose)(unsigned int, unsigned int), unsigned char* linkStorage)
        : count(0), headOffset(0), tailOffset(0), onRemove(dispose), storage(linkStorage), removeContext(0)
    {
    }
    ~OffsetLinkedList()
    {
        if (onRemove)
        {
            while (headOffset)
            {
                unsigned int nodeOffset = headOffset;
                headOffset = NextLink(nodeOffset);
                onRemove(nodeOffset, removeContext);
            }
        }
    }

    unsigned int count;
    unsigned int headOffset;
    unsigned int tailOffset;
    void (*onRemove)(unsigned int, unsigned int);
    unsigned char* storage;
    unsigned int removeContext;
};

// Polymorphic singly linked container with configurable link offset and removal callback.
class IntrusiveSinglyLinkedList : public OffsetLinkedList
{
public:
    virtual int InsertAfter(unsigned int nodeOffset, unsigned int afterOffset);
    virtual const char* InsertBefore(unsigned int nodeOffset, unsigned int beforeOffset);
    virtual unsigned int GetPreviousNode(unsigned int targetOffset);
    virtual const char* Sort(int (*compare)(const void*, const void*));
    virtual void RelocateNodes(int adjustment);
    IntrusiveSinglyLinkedList(void (*dispose)(unsigned int, unsigned int), unsigned char* forwardLinks, unsigned char* backwardLinks);
    ~IntrusiveSinglyLinkedList();
    int Remove(void* node);
    unsigned int& PreviousLink(unsigned int nodeOffset)
    {
        return *reinterpret_cast<unsigned int*>(previousStorage + nodeOffset);
    }

    unsigned char* previousStorage;
};

// A node in the fixed-link list accepted by SortLinkedList.
struct SortableListNode
{

    SortableListNode* parent;
    SortableListNode* firstChild;
    SortableListNode* next;
};

// A list exposing its first node for pointer-array sorting.
struct SortableList
{

    SortableListNode* parent;
    SortableListNode* head;
};

#pragma pack(push, 1)
// Tag class naming the link members of intrusive lists; no object of it exists.
struct IntrusiveListNode
{
};
#pragma pack(pop)
#pragma pack(pop)

int CompareListSortEntries(const void* first, const void* second);
void __stdcall SortLinkedList(SortableList* list, int (__cdecl *compare)(const void*, const void*), int keepLast);

extern int (*g_listSortComparison)(const void*, const void*);
