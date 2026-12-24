#include "resource/ShadowFile.h"

#include "base/Algorithms.h"
#include "base/Memory.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptRegistry.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int RangeCapacityIncrement = 256;
const unsigned int CommitBufferSize = 32768;

enum FileSeekOrigin
{
    SeekFromBeginning = 0,
    SeekFromCurrent = 1,
    SeekFromEnd = 2
};
}

const char* CShadowFile::GetClassName()
{
    return g_shadowFileClassName;
}

void* CShadowFile::CastTo(const char* className)
{
    if (className == g_shadowFileClassName)
        return this;
    return CFile::CastTo(className);
}

CShadowFile::CShadowFile(CFile* shadowFile, CFile* baseFile, unsigned int blockSize,
                         unsigned int ownsBaseFile)
    : CFile(baseFile, ownsBaseFile)
{
    signature = shadowFile;
    size = ownedObject->GetSize();
    originalSize = size;
    position = ownedObject->GetPosition();
    shadowRangeCapacity = RangeCapacityIncrement;
    shadowRangeCount = 0;
    shadowRanges = static_cast<ShadowRange*>(
        GetMemoryPool()->Allocate(shadowRangeCapacity * sizeof(ShadowRange)));
    shadowEndOffset = 0;
    this->blockSize = blockSize;
    void* buffer = blockSize > 1 ? GetMemoryPool()->Allocate(this->blockSize) : nullptr;
    paddingBytes = 0;
    shadowTransferCallCount = 0;
    baseReadCallCount = 0;
    readCallCount = 0;
    blockBuffer = buffer;
    ready = 1;
}

CShadowFile::~CShadowFile()
{
    if (shadowRanges)
    {
        GetMemoryPool()->Free(shadowRanges);
        shadowRanges = nullptr;
    }
    if (signature)
    {
        delete GetShadowFile();
        signature = nullptr;
    }
    if (blockBuffer)
    {
        GetMemoryPool()->Free(blockBuffer);
        blockBuffer = nullptr;
    }
}

const char* CShadowFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    unsigned int searchPosition = position;
    unsigned int index = BinarySearchOrInsertionIndex(
        shadowRanges, sizeof(ShadowRange), shadowRangeCount, &searchPosition, CompareUnsignedIntegers);
    if (index && shadowRanges[index - 1].fileOffset + shadowRanges[index - 1].length > searchPosition)
        --index;

    ShadowRange* range = shadowRanges + index;
    const char* error = nullptr;
    if (size <= position)
    {
        if (bytesRead)
            *bytesRead = 0;
        return g_errorReadPastEnd;
    }
    if (position + count > size)
        count = size - position;
    unsigned int remaining = count;
    if (bytesRead)
        *bytesRead = count;
    unsigned char* output = static_cast<unsigned char*>(destination);
    while (remaining)
    {
        unsigned int transferred;
        if (range >= shadowRanges + shadowRangeCount)
        {
            transferred = remaining;
            error = ownedObject->ReadAt(output, position, remaining, &transferred);
            ++baseReadCallCount;
        }
        else
        {
            if (position < range->fileOffset)
            {
                transferred = stl::min(remaining, range->fileOffset - position);
                error = ownedObject->ReadAt(output, position, transferred, &transferred);
                ++baseReadCallCount;
            }
            else
            {
                transferred = stl::min(remaining, range->length - position + range->fileOffset);
                error = GetShadowFile()->ReadAt(
                    output, range->shadowOffset - range->fileOffset + position, transferred, &transferred);
                ++range;
                ++shadowTransferCallCount;
            }
        }
        if (error || transferred == 0)
            break;
        position += transferred;
        remaining -= transferred;
        output += transferred;
    }
    if (bytesRead)
        *bytesRead -= remaining;
    ++readCallCount;
    return error;
}

const char* CShadowFile::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    unsigned int searchPosition = position;
    unsigned int index = BinarySearchOrInsertionIndex(
        shadowRanges, sizeof(ShadowRange), shadowRangeCount, &searchPosition, CompareUnsignedIntegers);
    if (index && shadowRanges[index - 1].fileOffset + shadowRanges[index - 1].length > searchPosition)
        --index;

    ShadowRange* range = shadowRanges + index;
    unsigned int remaining = count;
    const char* error = nullptr;
    const unsigned char* input = static_cast<const unsigned char*>(source);
    if (bytesWritten)
        *bytesWritten = remaining;
    while (remaining)
    {
        if (range == shadowRanges + shadowRangeCount)
        {
            unsigned int end = shadowRangeCount ? range[-1].fileOffset + range[-1].length : 0;
            if (end <= size)
                end = size;
            if (position > size)
                range = InsertModifiedRange(range, end, position - end + remaining, &error);
            else
                range = InsertModifiedRange(range, position, remaining, &error);
            if (error)
                return error;
        }
        if (position < range->fileOffset)
        {
            count = stl::min(remaining, range->fileOffset - position);
            range = InsertModifiedRange(range, position, count, &error);
            if (error)
                return error;
        }
        count = stl::min(remaining, range->length - position + range->fileOffset);
        error = GetShadowFile()->WriteAt(
            input, range->shadowOffset - range->fileOffset + position, count, &count);
        ++range;
        ++shadowTransferCallCount;
        if (error || count == 0)
            break;
        position += count;
        input += count;
        remaining -= count;
    }
    if (bytesWritten)
        *bytesWritten -= remaining;
    ++readCallCount;
    if (size <= position)
        size = position;
    return error;
}

const char* CShadowFile::Seek(int offset, unsigned long origin)
{
    switch (static_cast<short>(origin))
    {
    case SEEK_SET: position = static_cast<unsigned int>(offset); break;
    case SEEK_CUR: position += static_cast<unsigned int>(offset); break;
    case SEEK_END: position = size + static_cast<unsigned int>(offset); break;
    }
    if (static_cast<int>(position) < 0)
    {
        position = 0;
    }
    return nullptr;
}

const char* CShadowFile::Flush()
{
    return signature ? GetShadowFile()->Flush() : nullptr;
}

const char* CShadowFile::TruncateAtPosition()
{
    unsigned int searchPosition = position;
    unsigned int index = BinarySearchOrInsertionIndex(
        shadowRanges, sizeof(ShadowRange), shadowRangeCount, &searchPosition, CompareUnsignedIntegers);
    if (index && shadowRanges[index - 1].fileOffset + shadowRanges[index - 1].length > searchPosition)
        --index;
    ShadowRange* range = shadowRanges + index;
    if (range < shadowRanges + shadowRangeCount)
    {
        if (range->fileOffset < position && position < range->fileOffset + range->length)
        {
            range->length = position - range->fileOffset;
            range->length = blockSize - (range->length - 1) % blockSize + range->length - 1;
            ++range;
        }
        shadowRangeCount = range - shadowRanges;
    }
    size = position;
    return nullptr;
}

const char* CShadowFile::SetBaseFile(CFile* baseFile, unsigned int ownsBaseFile)
{
    if (!baseFile || !baseFile->ready)
        return g_invalidCompressionArgumentError;
    if (!shadowRangeCount && size == originalSize)
    {
        originalSize = baseFile->GetSize();
        size = originalSize;
    }
    if (ownsObject && ownedObject)
    {
        delete ownedObject;
        ownedObject = nullptr;
    }
    ownedObject = baseFile;
    ownsObject = ownsBaseFile;
    return nullptr;
}

void CShadowFile::DiscardChanges()
{
    size = originalSize;
    shadowRangeCount = 0;
    shadowEndOffset = 0;
    GetShadowFile()->Seek(0, SeekFromBeginning);
    GetShadowFile()->TruncateAtPosition();
}

ShadowRange* CShadowFile::InsertModifiedRange(
    ShadowRange* insertionPosition, unsigned int fileOffset, unsigned int length, const char** error)
{
    unsigned int index = insertionPosition - shadowRanges;
    if (blockSize > 1)
    {
        unsigned int prefix = fileOffset % blockSize;
        if (prefix)
        {
            fileOffset -= prefix;
            length += prefix;
            ownedObject->ReadAt(blockBuffer, fileOffset, prefix, nullptr);
            *error = GetShadowFile()->WriteAt(blockBuffer, shadowEndOffset, prefix, nullptr);
            if (*error)
                return nullptr;
            ++baseReadCallCount;
            ++shadowTransferCallCount;
            paddingBytes += prefix;
        }
        unsigned int suffix = blockSize - (length - 1) % blockSize - 1;
        if (suffix)
        {
            ownedObject->ReadAt(blockBuffer, fileOffset + length, suffix, nullptr);
            *error = GetShadowFile()->WriteAt(blockBuffer, shadowEndOffset + length, suffix, nullptr);
            if (*error)
                return nullptr;
            ++baseReadCallCount;
            length += suffix;
            ++shadowTransferCallCount;
            paddingBytes += suffix;
        }
    }
    *error = nullptr;
    if (insertionPosition > shadowRanges)
    {
        ShadowRange* previous = insertionPosition - 1;
        if (previous->fileOffset + previous->length == fileOffset &&
            previous->shadowOffset + previous->length == shadowEndOffset)
        {
            shadowEndOffset += length;
            previous->length += length;
            return previous;
        }
    }
    if (shadowRangeCount + 1 >= shadowRangeCapacity)
    {
        shadowRangeCapacity += RangeCapacityIncrement;
        ShadowRange* resized = static_cast<ShadowRange*>(
            GetMemoryPool()->Reallocate(shadowRanges, shadowRangeCapacity * sizeof(ShadowRange)));
        if (!resized)
            return nullptr;
        shadowRanges = resized;
        insertionPosition = resized + index;
    }
    MoveMemory(insertionPosition + 1, insertionPosition, (shadowRangeCount - index) * sizeof(ShadowRange));
    insertionPosition->fileOffset = fileOffset;
    insertionPosition->length = length;
    insertionPosition->shadowOffset = shadowEndOffset;
    ++shadowRangeCount;
    shadowEndOffset += length;
    return insertionPosition;
}

const char* CShadowFile::CommitChanges()
{
    void* buffer = GetMemoryPool()->Allocate(CommitBufferSize);
    if (!buffer)
        return g_outOfMemoryError;
    for (unsigned int index = 0; index < shadowRangeCount; ++index)
    {
        ShadowRange& range = shadowRanges[index];
        while (range.length)
        {
            unsigned int chunk = stl::min(range.length, CommitBufferSize);
            const char* error = GetShadowFile()->ReadAt(buffer, range.shadowOffset, chunk, &chunk);
            if (!error)
                error = ownedObject->WriteAt(buffer, range.fileOffset, chunk, nullptr);
            if (error)
            {
                GetMemoryPool()->Free(buffer);
                return error;
            }
            range.length -= chunk;
            range.fileOffset += chunk;
            range.shadowOffset += chunk;
        }
    }
    ownedObject->Seek(size, SeekFromBeginning);
    originalSize = size;
    ownedObject->TruncateAtPosition();
    ownedObject->Flush();
    shadowRangeCount = 0;
    shadowEndOffset = 0;
    GetShadowFile()->Seek(0, SeekFromBeginning);
    GetShadowFile()->TruncateAtPosition();
    GetMemoryPool()->Free(buffer);
    return nullptr;
}
