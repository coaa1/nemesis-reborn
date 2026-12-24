#pragma once

class CBitmap;
class CPtrPool;
class CUISList;
struct ListEntry;

#pragma pack(push, 2)
// A list entry with text, a bitmap, and state flags.
struct ListEntry
{

    char* text;
    CBitmap* image;
    unsigned char flags;
    unsigned char stateExtension;
    int dataString;
    char* containingObject;
};

#pragma pack(push, 1)
// An empty object with a shared iterator cleanup destructor.
struct EmptyUintDequeIteratorCleanup
{
    void* Destroy(unsigned int flags)
    {
        if (flags & 1u)
        {
            delete this;
        }
        return this;
    }
};
#pragma pack(pop)
#pragma pack(pop)

void __stdcall CRT_VectorDestructorIterator(void* array, unsigned int elementSize, unsigned int count, void (__thiscall *destroy)(void*));
void __stdcall ConstructArrayElements(void* array, unsigned int elementSize, unsigned int count, void (__thiscall *constructor)(void*));
CPtrPool* GetMemoryPool();
unsigned int FillMemory(void* destination, unsigned char value, unsigned int count);
void CopyMemory(void* destination, const void* source, unsigned int count);
void* MoveMemory(void* destination, const void* source, unsigned int byteCount);
short CompareMemory(const unsigned char* left, const unsigned char* right, unsigned int count);
void* ResizeArrayStorage(void* memory, unsigned int oldCount, unsigned int newCount, unsigned int granularity, unsigned int elementSize);
void ReleaseAllocatedValue(CUISList* list, ListEntry* item);

extern const char* g_zeroAllocationSizeError;
extern const char* g_sizedBlockAllocationFailureError;
extern const char* g_nullSizedBlockPointerError;
