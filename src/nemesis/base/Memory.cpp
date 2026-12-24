#include "base/Memory.h"

#include "base/PtrPool.h"
#include "game/PlayerProfile.h"
#include "network/NetShell.h"
#include "ui/List.h"

namespace
{
const unsigned int BytePatternMultiplier = 0x01010101u;
const unsigned int SmallFillLimit = 8;

unsigned int RoundedArrayCapacity(unsigned int count, unsigned int granularity)
{
    return ((0u - granularity) & (count - 1)) + granularity;
}

const unsigned int WORD_SIZE = sizeof(unsigned long);
const unsigned int SMALL_COPY_LIMIT = 8;
}

void __stdcall ConstructArrayElements(
    void* array, unsigned int elementSize, unsigned int count, void (__thiscall *constructor)(void*))
{
    if (static_cast<int>(count - 1) < 0)
    {
        return;
    }
    unsigned char* element = static_cast<unsigned char*>(array);
    for (unsigned int remaining = count; remaining != 0; --remaining)
    {
        constructor(element);
        element += elementSize;
    }
}

CPtrPool* GetMemoryPool()
{
    if (!g_memoryPointerPool)
    {
        new (&g_lazyPointerPool) LockedPtrPool;
        g_memoryPointerPool = &g_lazyPointerPool;
    }
    return g_memoryPointerPool;
}

unsigned int FillMemory(void* destination, unsigned char value, unsigned int count)
{
    memset(destination, value, count);
    return count <= SmallFillLimit ? value : value * BytePatternMultiplier;
}

// Built for size: the loops stay small and inline instead of being unrolled or turned into library calls.
#pragma optimize("s", on)
void CopyMemory(void* destination, const void* source, unsigned int count)
{
    unsigned char* target = static_cast<unsigned char*>(destination);
    const unsigned char* bytes = static_cast<const unsigned char*>(source);

    if (count > SMALL_COPY_LIMIT)
    {
        // Reading whole words is only fast from an aligned source.
        for (; reinterpret_cast<unsigned int>(bytes) % WORD_SIZE != 0; --count)
        {
            *target++ = *bytes++;
        }
        for (; count >= WORD_SIZE; count -= WORD_SIZE)
        {
            memcpy(target, bytes, WORD_SIZE);
            target += WORD_SIZE;
            bytes += WORD_SIZE;
        }
    }
    for (; count != 0; --count)
    {
        *target++ = *bytes++;
    }
}
#pragma optimize("", on)

void* MoveMemory(void* destination, const void* source, unsigned int byteCount)
{
    if (byteCount == 0 || source == destination)
    {
        return destination;
    }
    return memmove(destination, source, byteCount);
}

short CompareMemory(const unsigned char* left, const unsigned char* right, unsigned int count)
{
    for (unsigned int index = 0; index < count; ++index)
    {
        if (left[index] != right[index])
        {
            return left[index] < right[index] ? -1 : 1;
        }
    }
    return 0;
}

void* ResizeArrayStorage(
    void* memory, unsigned int oldCount, unsigned int newCount, unsigned int granularity, unsigned int elementSize)
{
    const unsigned int capacityMask = 0u - granularity;
    if (oldCount != 0 && newCount != 0 && (capacityMask & ((oldCount - 1) ^ (newCount - 1))) == 0)
    {
        return memory;
    }
    if (newCount == 0)
    {
        if (oldCount != 0)
        {
            GetMemoryPool()->Free(memory);
        }
        return nullptr;
    }
    const unsigned int byteCount = RoundedArrayCapacity(newCount, granularity) * elementSize;
    if (!memory)
    {
        return GetMemoryPool()->Allocate(byteCount);
    }
    return GetMemoryPool()->Reallocate(memory, byteCount);
}

void ReleaseAllocatedValue(CUISList* list, ListEntry* item)
{
    if (item->text)
    {
        GetMemoryPool()->Free(item->text);
        item->text = nullptr;
    }
}
