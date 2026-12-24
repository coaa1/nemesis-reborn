#include "base/ValueList.h"

#include "base/StandardContainers.h"
#include "ui/BasicGame.h"

#include "stl/deque.h"

namespace
{
const unsigned char kEmptyIteratorInitialized = 1;

void RemoveValueListHead(ValueList& list)
{
    ValueListNode* node = list.head;
    if (!node)
        return;

    list.head = node->next;
    if (list.destroyValue)
        list.destroyValue(node->value);
    delete node;
    --list.count;
}

enum
{
    kFreeMemory = 1
};

void RemoveHead(ValueList& list)
{
    ValueListNode* removed = list.head;
    list.head = removed->next;
    if (list.destroyValue)
        list.destroyValue(removed->value);
    delete removed;
    --list.count;
}
}

ValueList::ValueList(unsigned int configuration)
    : compareValues(nullptr), destroyValue(nullptr), count(0), head(nullptr), current(nullptr), sorted(configuration)
{
}

unsigned int ValueList::InsertEntry(unsigned int entry)
{
    return Insert(entry);
}

unsigned int ValueList::RemoveValue(unsigned int value)
{
    return EraseValue(value);
}

void ValueList::RemoveNode(ValueListNode* target)
{
    ValueListNode* previous = nullptr;
    ValueListNode* node = head;
    while (node && node != target)
    {
        previous = node;
        node = node->next;
    }
    if (!node)
        return;

    if (previous)
        previous->next = node->next;
    else
        head = node->next;
    if (destroyValue)
        destroyValue(target->value);
    delete node;
    --count;
}

unsigned int ValueList::GetValueAt(unsigned int index)
{
    if (index >= count)
        return 0;

    ValueListNode* node = head;
    for (; index != 0; --index)
        node = node->next;
    return node->value;
}

void ValueList::RemoveFirst()
{
    RemoveValueListHead(*this);
}

void ValueList::RemoveFirstIgnoringArgument(int unused)
{
    RemoveValueListHead(*this);
}

ValueList* ValueList::Destroy(unsigned char flags)
{
    while (head)
        RemoveHead(*this);
    this->~ValueList();
    if (flags & kFreeMemory)
        ::operator delete(this);
    return this;
}

unsigned int ValueList::Insert(unsigned int value)
{
    ValueListNode* node = new ValueListNode;
    node->value = value;
    if (!sorted)
    {
        node->next = head;
        head = node;
        ++count;
        return value;
    }

    ValueListNode* previous = nullptr;
    ValueListNode* position = head;
    if (compareValues)
    {
        while (position && compareValues(value, position->value) > 0)
        {
            previous = position;
            position = position->next;
        }
    }
    else
    {
        while (position && value >= position->value)
        {
            previous = position;
            position = position->next;
        }
    }

    if (previous)
        previous->next = node;
    else
        head = node;
    node->next = position;
    ++count;
    return value;
}

unsigned int ValueList::Append(unsigned int value)
{
    if (count == 0 || sorted)
    {
        Insert(value);
        return value;
    }

    ValueListNode* node = new ValueListNode;
    node->value = value;
    node->next = nullptr;
    ValueListNode* tail = head;
    while (tail->next)
        tail = tail->next;
    tail->next = node;
    ++count;
    return value;
}

unsigned int ValueList::EraseValue(unsigned int value)
{
    ValueListNode* previous = nullptr;
    ValueListNode* node = head;
    if (compareValues)
    {
        while (node && compareValues(value, node->value) != 0)
        {
            previous = node;
            node = node->next;
        }
    }
    else
    {
        while (node && value != node->value)
        {
            previous = node;
            node = node->next;
        }
    }
    if (!node)
        return 0;

    if (previous)
        previous->next = node->next;
    else
        head = node->next;
    if (destroyValue)
    {
        destroyValue(value);
        value = 0;
    }
    delete node;
    --count;
    return value;
}

unsigned int ValueList::GetFirst()
{
    current = head;
    return current ? current->value : 0;
}

unsigned int ValueList::GetNext()
{
    current = current->next;
    return current ? current->value : 0;
}

void InitializeEmptyUintDequeIterator()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kEmptyIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kEmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

void RegisterEmptyUintDequeIteratorCleanup()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kEmptyIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kEmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

unsigned int ReturnUnsignedArgumentUnchanged(unsigned int argument)
{
    return argument;
}
