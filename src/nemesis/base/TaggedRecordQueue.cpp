#include "base/TaggedRecordQueue.h"

#include "base/Memory.h"
#include "resource/HPFileSystem.h"
#include "world/DecorObject.h"

namespace
{
union TaggedCallback
{
    int (__cdecl *invoke)(void*);
    int (__cdecl *process)(short*, short**);
};

const unsigned short kDirectCallbackTag = 2;
const unsigned short kReceiverCallbackTag = 3;

void ClearSecondArgument(TaggedRecord& record)
{
    record.secondTag = 0;
    record.secondArgument = 0;
}

void ClearLeadingArgument(TaggedRecord& record)
{
    record.leadingTag = 0;
    record.leadingArgument = 0;
}

const unsigned int rebuildHeapAfterRemoval = 1;
}

short CompareRecordOrderingKeys(const TaggedRecord* left, const TaggedRecord* right)
{
    if (left->orderingKey != right->orderingKey)
    {
        return left->orderingKey < right->orderingKey ? -1 : 1;
    }
    if (left->secondaryOrderingKey != right->secondaryOrderingKey)
    {
        return left->secondaryOrderingKey < right->secondaryOrderingKey ? -1 : 1;
    }
    return 0;
}

TaggedRecordQueue::TaggedRecordQueue(unsigned int initialCapacity, short entryCapacity)
    : records(initialCapacity, CompareRecordOrderingKeys, nullptr),
      auxiliaryEntries(static_cast<TaggedCallbackEntry*>(
          operator new(static_cast<unsigned int>(entryCapacity) * sizeof(TaggedCallbackEntry)))),
      auxiliaryCapacity(entryCapacity),
      auxiliaryCount(0)
{
}

// Compiler gap: not proven equal to the original (different: 83 of 85 trials agree. First difference: call #0 to 00433d10: ecx is 0x0 in the original, 0x4 in the rebuilt). The game runs the original machine code for this function.
TaggedRecordQueue::~TaggedRecordQueue()
{
    if (auxiliaryEntries != nullptr)
    {
        operator delete(auxiliaryEntries);
        auxiliaryEntries = nullptr;
    }
}

int TaggedRecordQueue::DispatchRecord(void* record)
{
    TaggedRecord* taggedRecord = static_cast<TaggedRecord*>(record);
    if (taggedRecord->leadingTag == kDirectCallbackTag)
        return static_cast<DirectCallbackRecord*>(record)->callback(record);
    if (taggedRecord->leadingTag == kReceiverCallbackTag)
        return static_cast<ReceiverCallbackRecord*>(record)->receiver->DispatchRecord(record);
    return 0;
}

void TaggedRecordQueue::DispatchThroughKeyLimit(unsigned int limit, unsigned int maximumCount)
{
    for (unsigned int dispatchedCount = 0;
         dispatchedCount < maximumCount && records.count != 0 && records.items[0]->orderingKey <= limit;
         ++dispatchedCount)
    {
        TaggedRecord* record = records.ExtractMinimum();
        ProcessText(reinterpret_cast<short*>(record));
        FreeDecorEntryStorage(record);
    }
}

unsigned int TaggedRecordQueue::GetMinimumOrderingKey()
{
    if (records.count == 0 || records.items == nullptr)
        return 0;
    return records.items[0]->orderingKey;
}

void TaggedRecordQueue::ClearIndexedLeadingArgument(unsigned int index)
{
    if (index <= records.count)
    {
        TaggedRecord* record = records.items[index - 1];
        ClearLeadingArgument(*record);
    }
}

void TaggedRecordQueue::ClearMatchingArguments(int argument)
{
    if (records.items == nullptr)
        return;
    for (unsigned int index = 0; index < records.count; ++index)
    {
        TaggedRecord* record = records.items[index];
        if (record->leadingArgument == argument)
        {
            ClearLeadingArgument(*record);
        }
        if (record->secondArgument == argument)
        {
            ClearSecondArgument(*record);
        }
    }
}

void TaggedRecordQueue::ClearMatchingArgumentsInCategory(int argument, int category)
{
    if (records.items == nullptr)
        return;
    for (unsigned int index = 0; index < records.count; ++index)
    {
        TaggedRecord* record = records.items[index];
        if (record->category != category)
            continue;
        if (record->leadingArgument == argument)
        {
            ClearLeadingArgument(*record);
        }
        if (record->secondArgument == argument)
        {
            ClearSecondArgument(*record);
        }
    }
}

const char* TaggedRecordQueue::RegisterCallback(int (__cdecl *callback)(void*), int priority)
{
    if (auxiliaryEntries == nullptr)
        return g_variantSelectionError;
    const short count = auxiliaryCount;
    if (count >= auxiliaryCapacity)
        return g_variantSelectionError;
    short position = 0;
    while (position < count && priority < auxiliaryEntries[position].priority)
        ++position;
    MoveMemory(auxiliaryEntries + position + 1, auxiliaryEntries + position,
               static_cast<unsigned int>(count - position) * sizeof(TaggedCallbackEntry));
    auxiliaryEntries[position].priority = priority;
    auxiliaryEntries[position].callback = callback;
    ++auxiliaryCount;
    return nullptr;
}

const char* TaggedRecordQueue::UnregisterCallback(int (__cdecl *callback)(void*))
{
    const short count = auxiliaryCount;
    short position = 0;
    while (position < count && auxiliaryEntries[position].callback != callback)
        ++position;
    if (position >= count)
        return g_variantSelectionError;
    MoveMemory(auxiliaryEntries + position, auxiliaryEntries + position + 1,
               static_cast<unsigned int>(count - position) * sizeof(TaggedCallbackEntry));
    --auxiliaryCount;
    return nullptr;
}

char* TaggedRecordQueue::CopyAndEnqueueTaggedRecord(const void* source)
{
    if (records.count == records.capacity)
        PurgeClearedRecordsAndEnsureRoom();
    const TaggedRecord* sourceRecord = static_cast<const TaggedRecord*>(source);
    if (sourceRecord->leadingTag == 0)
        return nullptr;
    TaggedRecord* record = static_cast<TaggedRecord*>(AllocateTaggedQueueRecord());
    if (record == nullptr)
        return const_cast<char*>(kHeapAllocationFailureReturnText);
    *record = *sourceRecord;
    return const_cast<char*>(records.Insert(record));
}

short* TaggedRecordQueue::ProcessText(short* text)
{
    if (*text == 0)
        return nullptr;
    short* processedText = text;
    for (short index = 0; index < auxiliaryCount; ++index)
    {
        TaggedCallback callback;
        callback.invoke = auxiliaryEntries[index].callback;
        if (callback.process(text, &processedText) == 0)
            return processedText;
    }
    return reinterpret_cast<short*>(DispatchRecord(text));
}

void* TaggedRecordQueue::AllocateTaggedQueueRecord()
{
    return new TaggedRecord;
}

void TaggedRecordQueue::PurgeClearedRecordsAndEnsureRoom()
{
    bool removed = false;
    for (unsigned int index = 0; index < records.count; ++index)
    {
        TaggedRecord* record = records.items[index];
        if (record->leadingTag == 0)
        {
            FreeDecorEntryStorage(record);
            records.items[index] = nullptr;
            removed = true;
        }
    }

    if (removed)
    {
        records.Compact(rebuildHeapAfterRemoval);
    }

    if (records.count == records.capacity)
    {
        records.Grow(records.capacity);
    }
}

TaggedRecord* TaggedRecordQueue::GetIndexedRecord(unsigned int index)
{
    return records.items[index - 1];
}
