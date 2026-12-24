#include "base/ValueHeap.h"

#include "base/Memory.h"
#include "base/TaggedRecordQueue.h"
#include "engine/ScriptRegistry.h"
#include "resource/HPFileSystem.h"

#include "stl/algorithm.h"

namespace
{
void SiftValueUp(ValueHeap& heap, unsigned int position)
{
    if (position <= 1)
        return;

    TaggedRecord** child = &heap.items[position - 1];
    while (position > 1)
    {
        position /= 2;
        TaggedRecord** parent = &heap.items[position - 1];
        if (heap.compare(*parent, *child) < 0)
            break;

        stl::swap(*parent, *child);
        child = parent;
    }
}
}

ValueHeap::ValueHeap(unsigned int capacity,
                     short (__cdecl *compare)(const TaggedRecord*, const TaggedRecord*),
                     void (__cdecl *destroyItem)(TaggedRecord*, int))
    : capacity(capacity), count(0), compare(compare), destroyItem(destroyItem)
{
    items = static_cast<TaggedRecord**>(GetMemoryPool()->Allocate(capacity * sizeof(*items)));
}

ValueHeap::~ValueHeap()
{
    if (destroyItem)
    {
        if (!items)
            return;

        for (unsigned int index = 0; index < count; ++index)
            destroyItem(items[index], 0);
    }

    if (items)
    {
        GetMemoryPool()->Free(items);
        items = nullptr;
    }
}

const char* ValueHeap::Insert(TaggedRecord* value)
{
    if (!items)
        return g_outOfMemoryError;
    if (count >= capacity)
        return g_variantSelectionError;

    items[count] = value;
    ++count;
    if (count == 1)
        return nullptr;
    if (!items)
        return g_outOfMemoryError;

    SiftValueUp(*this, count);
    return nullptr;
}

TaggedRecord* ValueHeap::ExtractMinimum()
{
    if (count == 0)
        return nullptr;

    TaggedRecord* minimum = items[0];
    --count;
    if (count != 0)
    {
        items[0] = items[count];
        SiftDown(1, count);
    }
    return minimum;
}

const char* ValueHeap::Compact(unsigned int rebuildMode)
{
    if (!items)
        return g_outOfMemoryError;

    count = static_cast<unsigned int>(stl::remove(items, items + count, static_cast<TaggedRecord*>(nullptr)) - items);
    if (rebuildMode)
    {
        for (unsigned int index = count / 2; index != 0; --index)
            SiftDown(index, count);
    }
    else
    {
        for (unsigned int index = 2; index <= count; --index)
        {
            if (items && index <= count)
                SiftValueUp(*this, index);
        }
    }
    return nullptr;
}

const char* ValueHeap::SiftDown(unsigned int index, unsigned int end)
{
    if (!items || end > count)
        return g_variantSelectionError;

    TaggedRecord** parent = &items[index - 1];
    for (;;)
    {
        index *= 2;
        if (index > end)
            return nullptr;

        const unsigned int rightIndex = index + 1;
        TaggedRecord** child = &items[index - 1];
        if (rightIndex <= end)
        {
            TaggedRecord** right = &items[rightIndex - 1];
            if (compare(*right, *child) < 0)
            {
                index = rightIndex;
                child = right;
            }
        }
        if (compare(*child, *parent) >= 0)
            return nullptr;

        stl::swap(*child, *parent);
        parent = child;
    }
}

void* ValueHeap::Grow(unsigned int additionalCapacity)
{
    if (!items)
    {
        return const_cast<char*>(g_outOfMemoryError);
    }

    TaggedRecord** replacement = static_cast<TaggedRecord**>(
        GetMemoryPool()->Allocate((capacity + additionalCapacity) * sizeof(*items)));
    if (!replacement)
    {
        return const_cast<char*>(g_outOfMemoryError);
    }

    stl::copy(items, items + count, replacement);
    capacity += additionalCapacity;
    void* releaseResult = GetMemoryPool()->Free(items);
    items = replacement;
    return releaseResult;
}
