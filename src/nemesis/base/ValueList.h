#pragma once

struct ValueListNode;

#pragma pack(push, 2)
// Singly linked node containing a 32-bit value and next pointer.
struct ValueListNode
{

    unsigned int value;
    ValueListNode* next;
};

// Custom singly linked value container with callbacks, iteration cursor, optional sorting.
class ValueList
{
public:
    virtual ValueList* Destroy(unsigned char flags);
    virtual unsigned int InsertEntry(unsigned int entry);
    virtual void RemoveNode(ValueListNode* target);
    virtual unsigned int RemoveValue(unsigned int value);
    virtual unsigned int GetValueAt(unsigned int index);
    virtual void RemoveFirstIgnoringArgument(int unused);
    virtual void RemoveFirst();
    ValueList(unsigned int configuration);
    unsigned int Insert(unsigned int value);
    unsigned int Append(unsigned int value);
    unsigned int EraseValue(unsigned int value);
    unsigned int GetFirst();
    unsigned int GetNext();
    ~ValueList()
    {
    }

    short (__cdecl *compareValues)(unsigned int, unsigned int);
    void (__cdecl *destroyValue)(unsigned int);
    unsigned int count;
    ValueListNode* head;
    ValueListNode* current;
    unsigned int sorted;
};
#pragma pack(pop)

void InitializeEmptyUintDequeIterator();
void RegisterEmptyUintDequeIteratorCleanup();
unsigned int ReturnUnsignedArgumentUnchanged(unsigned int argument);
