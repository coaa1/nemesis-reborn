#pragma once
#include "base/ValueHeap.h"
#include "graphics/Image.h"
#include "world/DecorObject.h"
#include "platform/Win32.h"

class CImage;
struct TaggedCallbackEntry;
struct TaggedRecord;
class TaggedRecordQueue;
class ValueHeap;

#pragma pack(push, 2)
// A callback and its dispatch priority.
struct TaggedCallbackEntry
{

    int priority;
    int (__cdecl *callback)(void*);
};

// A packed record containing two tagged arguments, a category, and ordering keys.
struct TaggedRecord
{

    unsigned short leadingTag;
    int leadingArgument;
    unsigned short secondTag;
    int secondArgument;
    int category;
    unsigned int timerEvent;
    unsigned int timerContext;
    unsigned int timestamp;
    unsigned int orderingKey;
    unsigned int secondaryOrderingKey;
};

// Provisional polymorphic tagged-record heap owner with an auxiliary allocation and short counters.
class TaggedRecordQueue
{
public:
    virtual ~TaggedRecordQueue();
    virtual int DispatchRecord(void* record);
    virtual void DispatchThroughKeyLimit(unsigned int limit, unsigned int maximumCount);
    virtual unsigned int GetMinimumOrderingKey();
    virtual void ClearIndexedLeadingArgument(unsigned int index);
    virtual void ClearMatchingArguments(int argument);
    virtual const char* RegisterCallback(int (__cdecl *callback)(void*), int priority);
    virtual const char* UnregisterCallback(int (__cdecl *callback)(void*));
    virtual char* CopyAndEnqueueTaggedRecord(const void* source);
    virtual short* ProcessText(short* text);
    virtual void* AllocateTaggedQueueRecord();
    virtual void FreeDecorEntryStorage(void* storage);
    virtual void PurgeClearedRecordsAndEnsureRoom();
    TaggedRecordQueue(unsigned int initialCapacity, short entryCapacity);
    void ClearMatchingArgumentsInCategory(int argument, int category);
    TaggedRecord* GetIndexedRecord(unsigned int index);

    ValueHeap records;
    unsigned char reserved[8];   // allocated by the original, never read or written
    TaggedCallbackEntry* auxiliaryEntries;
    short auxiliaryCapacity;
    short auxiliaryCount;
};

// Packed heap element containing four unsigned integers and one unsigned short.
struct HeapEntry18
{

    const char* text;
    CImage* image;
    unsigned short flags;
    SYSTEMTIME* modificationTime;
    char* noteKey;
};

// A tagged record whose leading argument is a direct callback.
struct DirectCallbackRecord
{

    unsigned short tag;
    int (__cdecl *callback)(void*);
};

// A tagged record whose leading argument is a receiving queue.
struct ReceiverCallbackRecord
{

    unsigned short tag;
    TaggedRecordQueue* receiver;
};
#pragma pack(pop)

short CompareRecordOrderingKeys(const TaggedRecord* left, const TaggedRecord* right);

extern const char* const kHeapAllocationFailureReturnText;
