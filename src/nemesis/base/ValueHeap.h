#pragma once

struct TaggedRecord;

#pragma pack(push, 2)
// Allocator-backed binary min-heap of 32-bit values with comparison and destruction callbacks.
class ValueHeap
{
public:
    ValueHeap(unsigned int capacity, short (__cdecl *compare)(const TaggedRecord*, const TaggedRecord*), void (__cdecl *destroyItem)(TaggedRecord*, int));
    ~ValueHeap();
    const char* Insert(TaggedRecord* value);
    TaggedRecord* ExtractMinimum();
    const char* Compact(unsigned int rebuildMode);
    const char* SiftDown(unsigned int index, unsigned int end);
    void* Grow(unsigned int additionalCapacity);

    TaggedRecord** items;
    unsigned int capacity;
    unsigned int count;
    short (__cdecl *compare)(const TaggedRecord*, const TaggedRecord*);
    void (__cdecl *destroyItem)(TaggedRecord*, int);
};
#pragma pack(pop)
