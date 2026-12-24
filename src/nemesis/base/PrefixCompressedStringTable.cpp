#include "base/PrefixCompressedStringTable.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "resource/PackFileSystem.h"

namespace
{
enum
{
    NameRecordBufferSize = 255,
    ArchivePathBufferSize = 256,
    ArchiveWriteFlag = 2,
    ArchiveIndexInterval = 100
};

struct StringTableIndexEntry
{
    unsigned int recordOffset;
    char* text;
};

enum
{
    RecordLength = 0,
    RecordPrefixLength = 1,
    RecordHeaderSize = 2,
    ExpandedTextCapacity = 256,
    SearchBufferSize = 255
};

unsigned char* LockStringTableData(PrefixCompressedStringTable& table)
{
    if (table.lockCount == 0)
        table.lockedData = static_cast<unsigned char*>(LockMemory(table.dataHandle));
    ++table.lockCount;
    return table.lockedData;
}

void UnlockStringTableData(PrefixCompressedStringTable& table)
{
    if (--table.lockCount == 0)
    {
        UnlockMemory(table.dataHandle);
        table.lockedData = nullptr;
    }
}

void ClearStringTableIndex(PrefixCompressedStringTable& table)
{
    StringTableIndexEntry* entries = static_cast<StringTableIndexEntry*>(LockMemory(table.indexHandle));
    if (entries)
    {
        while (table.indexCount != 0)
        {
            GetMemoryPool()->Free(entries[table.indexCount - 1].text);
            --table.indexCount;
        }
    }
    UnlockMemory(table.indexHandle);
    FreeMemoryHandle(table.indexHandle);
    table.indexHandle = 0;
    table.indexCapacity = 0;
}
}

PrefixCompressedStringTable::PrefixCompressedStringTable(
    unsigned short payloadSize, unsigned int elementSize, unsigned int sourceDataHandle,
    unsigned int sourceDataSize, unsigned int entryCount, unsigned int sourceIndexHandle,
    unsigned int sourceIndexSize, unsigned int indexInterval)
{
    payloadElementSize = static_cast<unsigned char>(elementSize);
    dataSize = sourceDataSize;
    dataCapacity = sourceDataSize;
    dataHandle = sourceDataHandle;
    indexStride = static_cast<unsigned short>(indexInterval);
    lockedData = nullptr;
    lockCount = 0;
    recordPayloadSize = payloadSize;
    ownsDataHandle = 1;
    indexCount = 0;
    indexHandle = 0;
    indexCapacity = 0;
    if (!sourceDataHandle || entryCount)
        recordCount = entryCount;
    else
    {
        recordCount = 0;
        unsigned int nextOffset = 1;
        for (unsigned int offset = 0;; offset = nextOffset)
        {
            ReadNameRecord(offset, reinterpret_cast<signed char*>(g_nameRecordBuffer), &nextOffset);
            ++recordCount;
            if (offset == nextOffset)
                break;
        }
    }
    if (sourceIndexHandle)
        LoadIndex(sourceIndexHandle, sourceIndexSize);
    if (!indexHandle && dataHandle)
        BuildIndex(static_cast<unsigned short>(indexInterval));
}

PrefixCompressedStringTable::~PrefixCompressedStringTable()
{
    if (indexHandle)
    {
        StringTableIndexEntry* entries = static_cast<StringTableIndexEntry*>(LockMemory(indexHandle));
        if (entries)
        {
            while (indexCount != 0)
            {
                GetMemoryPool()->Free(entries[indexCount - 1].text);
                --indexCount;
            }
        }
        UnlockMemory(indexHandle);
        FreeMemoryHandle(indexHandle);
        indexHandle = 0;
        indexCapacity = 0;
    }
    else
    {
        indexCapacity = 0;
        indexCount = 0;
    }

    if (ownsDataHandle && dataHandle)
        FreeMemoryHandle(dataHandle);
}

__declspec(noinline) int PrefixCompressedStringTable::ReadNameRecord(
    unsigned int offset, signed char* buffer, unsigned int* nextOffset)
{
    if (!dataCapacity || offset >= dataSize)
        return 0;
    if (!lockCount)
        lockedData = static_cast<unsigned char*>(LockMemory(dataHandle));
    ++lockCount;
    if (!lockedData)
        return 0;

    unsigned int count = dataCapacity - offset;
    if (count > NameRecordBufferSize)
        count = NameRecordBufferSize;
    memcpy(buffer, lockedData + offset, count);

    bool hasName = buffer[0] != 0;
    if (hasName)
    {
        unsigned int next = offset + recordPayloadSize - int(buffer[1]) + int(buffer[0]) + 2;
        *nextOffset = next < dataSize ? next : offset;
    }

    if (!--lockCount)
    {
        UnlockMemory(dataHandle);
        lockedData = nullptr;
    }
    return hasName;
}

int PrefixCompressedStringTable::GetNextEntryName(const char* currentName, char* output)
{
    if (!recordCount)
        return 0;
    int offset = 0;
    unsigned int indexBlock = 0;
    unsigned int nextOffset = 0;
    if (!lockCount)
        lockedData = static_cast<unsigned char*>(LockMemory(dataHandle));
    unsigned char* data = lockedData;
    ++lockCount;
    if (!data)
        return 0;

    bool success = false;
    signed char* record = reinterpret_cast<signed char*>(g_nameRecordBuffer);
    if (!currentName)
    {
        ReadNameRecord(0, record, &nextOffset);
        success = true;
    }
    else
    {
        unsigned char length = static_cast<unsigned char>(strlen(currentName));
        FillMemory(g_nameRecordBuffer, 0, NameRecordBufferSize);
        record[0] = static_cast<signed char>(length);
        memcpy(record + 2, currentName, length);
        if (FindRecord(g_nameRecordBuffer, &offset, 0, &indexBlock))
        {
            ReadNameRecord(offset, record, &nextOffset);
            if (static_cast<unsigned int>(offset) != nextOffset)
            {
                unsigned int count = dataCapacity - nextOffset;
                if (count > NameRecordBufferSize)
                    count = NameRecordBufferSize;
                memcpy(record, data + nextOffset, count);
                memmove(record + 2 + record[1], record + 2, int(record[0]) - int(record[1]));
                memcpy(record + 2, currentName, int(record[1]));
                success = true;
            }
        }
    }

    if (success)
    {
        memset(output, 0, int(record[0]) + 1);
        memcpy(output, record + 2, int(record[0]));
    }

    if (!--lockCount)
    {
        UnlockMemory(dataHandle);
        lockedData = nullptr;
    }
    return success;
}

int PrefixCompressedStringTable::GetEntryData(const char* name, void* destination)
{
    if (!destination || !recordCount || !name)
        return 0;
    unsigned char length = static_cast<unsigned char>(strlen(name));
    int offset = 0;
    unsigned int indexBlock = 0;
    FillMemory(g_nameRecordBuffer, 0, NameRecordBufferSize);
    g_nameRecordBuffer[0] = length;
    memcpy(g_nameRecordBuffer + 2, name, length);
    if (!FindRecord(g_nameRecordBuffer, &offset, 0, &indexBlock))
        return 0;

    if (!lockCount)
        lockedData = static_cast<unsigned char*>(LockMemory(dataHandle));
    ++lockCount;
    if (!lockedData)
        return 0;

    unsigned char* entry = lockedData + offset;
    CopyMemory(destination, entry + 2 + int(entry[0]) - int(entry[1]), recordPayloadSize);
    volatile int elementCount = int(recordPayloadSize) / int(payloadElementSize);
    if (!--lockCount)
    {
        UnlockMemory(dataHandle);
        lockedData = nullptr;
    }
    return 1;
}

int PrefixCompressedStringTable::FindFirstWithPrefix(const char* prefix, char* output, int* ordinal)
{
    unsigned char* data = LockStringTableData(*this);
    if (!data)
        return 0;

    *ordinal = 0;
    unsigned int blockNumber = 0;
    unsigned int recordOffset = 0;
    unsigned char suffixPosition = 0;
    unsigned char prefixPosition = 0;
    bool found = false;
    *output = 0;
    char indexedWord[ExpandedTextCapacity];
    indexedWord[0] = 0;

    if (prefix)
    {
        unsigned char length = static_cast<unsigned char>(strlen(prefix));
        FillMemory(g_nameRecordBuffer, 0, SearchBufferSize);
        g_nameRecordBuffer[RecordLength] = length;
        for (unsigned int character = 0; character < length; ++character)
            g_nameRecordBuffer[RecordHeaderSize + character] = static_cast<unsigned char>(prefix[character]);
    }

    const unsigned char* suffix = data + RecordHeaderSize;
    if (*prefix == 0)
    {
        CopyMemory(output, data + RecordHeaderSize, data[RecordLength]);
        output[data[RecordLength]] = 0;
        UnlockStringTableData(*this);
        return 1;
    }

    if (indexHandle && FindIndexBlock(g_nameRecordBuffer, &recordOffset, indexedWord, &blockNumber))
    {
        suffix = reinterpret_cast<const unsigned char*>(indexedWord);
        *ordinal = indexStride * blockNumber;
        unsigned char wordLength = static_cast<unsigned char>(strlen(indexedWord));
        signed char keyLength = static_cast<signed char>(g_nameRecordBuffer[RecordLength]);
        unsigned char compareLength = static_cast<int>(wordLength) < keyLength
            ? wordLength : static_cast<unsigned char>(keyLength);
        while (g_nameRecordBuffer[RecordHeaderSize + prefixPosition]
                   == static_cast<unsigned char>(indexedWord[prefixPosition])
               && prefixPosition < compareLength)
        {
            output[prefixPosition] = static_cast<char>(g_nameRecordBuffer[RecordHeaderSize + prefixPosition]);
            ++prefixPosition;
            ++suffixPosition;
        }
    }

    if (static_cast<unsigned int>(prefixPosition)
        == static_cast<int>(static_cast<signed char>(g_nameRecordBuffer[RecordLength])))
    {
        UnlockStringTableData(*this);
        CopyString(output, indexedWord);
        return 1;
    }

    unsigned char* record = data + recordOffset;
    for (;;)
    {
        unsigned char wanted = g_nameRecordBuffer[RecordHeaderSize + prefixPosition];
        unsigned char current = suffix[suffixPosition];
        if (current == wanted && record[RecordPrefixLength] <= prefixPosition)
        {
            ++prefixPosition;
            if (static_cast<unsigned int>(prefixPosition)
                == static_cast<int>(static_cast<signed char>(g_nameRecordBuffer[RecordLength])))
            {
                CopyMemory(output + static_cast<unsigned int>(prefixPosition) - 1,
                           suffix + suffixPosition,
                           static_cast<unsigned int>(record[RecordLength])
                               - record[RecordPrefixLength] - suffixPosition);
                found = true;
                output[record[RecordLength]] = 0;
                break;
            }
            output[static_cast<unsigned int>(prefixPosition) - 1] = static_cast<char>(current);
            ++suffixPosition;
            if (static_cast<int>(suffixPosition)
                < static_cast<int>(static_cast<unsigned int>(record[RecordLength]) - record[RecordPrefixLength]))
                continue;
        }
        else if (current > wanted && record[RecordPrefixLength] <= prefixPosition)
        {
            break;
        }

        record += recordPayloadSize - record[RecordPrefixLength] + record[RecordLength] + RecordHeaderSize;
        ++*ordinal;
        if (record >= data + dataSize || record[RecordPrefixLength] < prefixPosition)
            break;
        suffixPosition = 0;
        suffix = record + RecordHeaderSize;
    }

    UnlockStringTableData(*this);
    return found;
}

int PrefixCompressedStringTable::FindRecord(
    unsigned char* key, int* offset, int prepareForInsertion, unsigned int* indexBlock)
{
    if (dataSize == 0)
    {
        *offset = 0;
        return 0;
    }
    *indexBlock = 0;
    unsigned char* data = LockStringTableData(*this);
    if (prepareForInsertion && indexHandle)
        ClearStringTableIndex(*this);

    unsigned char matched = 0;
    unsigned char prefixLength = 0;
    short comparison = 0;
    bool seeded = false;
    bool hasPosition = false;
    bool exact = false;
    unsigned char* record = data;
    unsigned int startOffset = 0;
    char expanded[ExpandedTextCapacity];

    if (indexHandle)
    {
        FindIndexBlock(key, &startOffset, expanded, indexBlock);
        record = data + startOffset;
        unsigned char length = record[RecordLength];
        while (matched < length && key[static_cast<unsigned int>(matched) + RecordHeaderSize]
                                       == static_cast<unsigned char>(expanded[matched]))
            ++matched;
        unsigned char compareLength = key[RecordLength] < length ? key[RecordLength] : length;
        comparison = CompareMemory(key + RecordHeaderSize,
                                   reinterpret_cast<const unsigned char*>(expanded), compareLength);
        prefixLength = matched;
        seeded = true;
        if (comparison == 0)
        {
            if (key[RecordLength] > record[RecordLength])
                comparison = 1;
            else if (key[RecordLength] < record[RecordLength])
                comparison = -1;
            else
            {
                hasPosition = true;
                exact = true;
                prefixLength = record[RecordPrefixLength];
            }
        }
    }

    if (!exact)
    {
        for (;;)
        {
            if (!seeded && prefixLength > record[RecordPrefixLength])
            {
                hasPosition = true;
                break;
            }
            if (prefixLength == record[RecordPrefixLength])
            {
                if (!seeded)
                {
                    matched = 0;
                    int suffixLength = record[RecordLength] - record[RecordPrefixLength];
                    while (matched < suffixLength
                           && key[static_cast<unsigned int>(matched) + prefixLength + RecordHeaderSize]
                               == record[static_cast<unsigned int>(matched) + RecordHeaderSize])
                        ++matched;
                    int compareLength = key[RecordLength] - key[RecordPrefixLength] - prefixLength;
                    if (compareLength >= suffixLength)
                        compareLength = suffixLength;
                    comparison = CompareMemory(key + prefixLength + RecordHeaderSize,
                                               record + RecordHeaderSize, compareLength);
                }
                if (comparison == 0)
                {
                    if (key[RecordLength] > record[RecordLength])
                        comparison = 1;
                    if (key[RecordLength] < record[RecordLength])
                    {
                        hasPosition = true;
                        break;
                    }
                    if (comparison == 0)
                    {
                        hasPosition = true;
                        exact = true;
                        prefixLength = record[RecordPrefixLength];
                        break;
                    }
                }
                if (comparison < 0)
                {
                    hasPosition = true;
                    break;
                }
            }
            record += recordPayloadSize - record[RecordPrefixLength] + record[RecordLength] + RecordHeaderSize;
            if (record >= data + dataSize)
            {
                prefixLength = static_cast<unsigned char>(prefixLength + matched);
                break;
            }
            if (!seeded)
                prefixLength = static_cast<unsigned char>(prefixLength + matched);
            matched = 0;
            seeded = false;
        }
    }
    *offset = static_cast<int>(record - data);
    UnlockStringTableData(*this);

    if (!prepareForInsertion)
        return exact;

    if (hasPosition)
        RecompressRecordForInsertion(key, *offset);
    if (prefixLength != 0 && *offset != 0)
    {
        key[RecordPrefixLength] = prefixLength;
        memmove(key + RecordHeaderSize, key + prefixLength + RecordHeaderSize,
                static_cast<unsigned int>(recordPayloadSize) + key[RecordLength] - prefixLength);
    }
    return hasPosition;
}

int PrefixCompressedStringTable::RecompressRecordForInsertion(const unsigned char* newRecord, int offset)
{
    if (!newRecord)
        return 0;

    unsigned char* data = LockStringTableData(*this);
    if (!data)
        return 0;

    unsigned int prefixLength = data[offset + RecordPrefixLength];
    unsigned char count = static_cast<unsigned char>(data[offset + RecordLength] - prefixLength);
    if (static_cast<int>(count) >= static_cast<int>(static_cast<signed char>(newRecord[RecordLength])))
        count = newRecord[RecordLength];
    unsigned char lastIndex = static_cast<unsigned char>(count - 1);
    unsigned char matched = 0;
    unsigned char* destination = data + offset + RecordHeaderSize;
    bool exhausted = false;

    while (*destination == newRecord[prefixLength + matched + RecordHeaderSize])
    {
        memmove(destination, destination + 1, dataSize - offset - RecordHeaderSize);
        ++data[offset + RecordPrefixLength];
        --dataSize;
        ++matched;
        if (matched > lastIndex)
        {
            exhausted = true;
            break;
        }
    }

    UnlockStringTableData(*this);
    return exhausted;
}

int PrefixCompressedStringTable::BuildIndex(unsigned short interval)
{
    if (recordCount == 0 || recordCount < interval || interval == 0)
        return 0;

    unsigned int offset = 0;
    unsigned int nextOffset = 0;
    char previous[ExpandedTextCapacity];
    unsigned int nextSample = interval;

    if (indexHandle)
        ClearStringTableIndex(*this);
    else
    {
        indexCapacity = 0;
        indexCount = 0;
    }

    unsigned int allocationSize = (recordCount / interval) * sizeof(StringTableIndexEntry);
    indexHandle = AllocateMemoryHandle(allocationSize);
    StringTableIndexEntry* entries = static_cast<StringTableIndexEntry*>(LockMemory(indexHandle));
    memset(entries, 0, allocationSize);

    for (unsigned int record = 0; record < recordCount; ++record)
    {
        if (!ReadNameRecord(offset, reinterpret_cast<signed char*>(g_nameRecordBuffer), &nextOffset))
            return 0;

        int length = static_cast<signed char>(g_nameRecordBuffer[RecordLength]);
        if (g_packNameRecordPrefixLength != 0)
        {
            memmove(g_packNameRecordText + g_packNameRecordPrefixLength, g_packNameRecordText,
                    length - g_packNameRecordPrefixLength);
            memcpy(g_packNameRecordText, previous, static_cast<int>(g_packNameRecordPrefixLength));
        }

        if (record == 0 || record == nextSample)
        {
            if (indexCount == recordCount / interval)
                break;
            entries[indexCount].recordOffset = offset;
            entries[indexCount].text = static_cast<char*>(GetMemoryPool()->Allocate(length + 1));
            memset(entries[indexCount].text, 0, length + 1);
            memcpy(entries[indexCount].text, g_packNameRecordText, length);
            ++indexCount;
            if (record != 0)
                nextSample += interval;
        }
        offset = nextOffset;
        memset(previous, 0, length + 1);
        memcpy(previous, g_packNameRecordText, length);
    }
    UnlockMemory(indexHandle);
    return 1;
}

int PrefixCompressedStringTable::LoadIndex(unsigned int sourceHandle, unsigned int size)
{
    if (!sourceHandle || !size || !indexStride || size < sizeof(StringTableIndexEntry))
        return 0;

    unsigned char* source = static_cast<unsigned char*>(LockMemory(sourceHandle));
    if (indexHandle)
        ClearStringTableIndex(*this);

    indexHandle = AllocateMemoryHandle(size);
    StringTableIndexEntry* entries = static_cast<StringTableIndexEntry*>(LockMemory(indexHandle));
    memset(entries, 0, size);
    memcpy(&indexCount, source, sizeof(indexCount));
    indexCapacity = indexCount;
    source += sizeof(indexCount);

    for (unsigned int index = 0; index < indexCount; ++index)
    {
        int length = static_cast<signed char>(*source);
        memcpy(&entries[index].recordOffset, source + length + 1, sizeof(entries[index].recordOffset));
        entries[index].text = static_cast<char*>(GetMemoryPool()->Allocate(length + 1));
        memset(entries[index].text, 0, length + 1);
        memcpy(entries[index].text, source + 1, length);
        source += length + 1 + sizeof(entries[index].recordOffset);
    }

    UnlockMemory(indexHandle);
    UnlockMemory(sourceHandle);
    return 1;
}

int PrefixCompressedStringTable::FindIndexBlock(
    const unsigned char* key, unsigned int* recordOffset, char* text, unsigned int* blockIndex)
{
    *blockIndex = 0;
    if (!indexHandle)
        return 0;
    StringTableIndexEntry* entries = static_cast<StringTableIndexEntry*>(LockMemory(indexHandle));
    if (!entries)
        return 0;
    unsigned int upper = indexCount;
    if (!upper)
        return 0;

    unsigned int lower = 0;
    while (upper - lower != 1)
    {
        unsigned int middle = lower + ((upper - lower) >> 1);
        const char* candidate = entries[middle].text;
        unsigned int keyLength = key[RecordLength];
        unsigned int compareLength = keyLength < strlen(candidate) ? keyLength : strlen(candidate);
        short comparison = CompareMemory(key + RecordHeaderSize,
                                         reinterpret_cast<const unsigned char*>(candidate),
                                         static_cast<short>(compareLength));
        if (comparison == 0)
        {
            candidate = entries[middle].text;
            int signedLength = static_cast<signed char>(key[RecordLength]);
            if (static_cast<unsigned int>(signedLength) != strlen(candidate))
                comparison = static_cast<short>(static_cast<unsigned int>(signedLength) - strlen(candidate));
            if (comparison == 0)
            {
                lower = middle;
                upper = middle + 1;
            }
        }
        if (comparison < 0)
            upper = middle;
        if (comparison > 0)
            lower = middle;
    }

    *recordOffset = entries[lower].recordOffset;
    memcpy(text, entries[lower].text, strlen(entries[lower].text) + 1);
    *blockIndex = lower;
    UnlockMemory(indexHandle);
    return 1;
}
