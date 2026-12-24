#include "resource/File.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "engine/ScriptCompiler.h"
#include "resource/CompressedFile.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    FormattedTextCapacity = 512,
    CursorOpenMode = 14
};

enum
{
    FileSeekBeginning = 0
};

struct ScopedFileCopyBuffer
{
    void* memory;

    ~ScopedFileCopyBuffer()
    {
        if (memory)
        {
            GetMemoryPool()->Free(memory);
        }
    }
};

const unsigned int InvalidReadPosition = static_cast<unsigned int>(-1);
}

const char* CFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    return nullptr;
}

const char* CBufFile::GetClassName()
{
    return g_cBufFileClassName;
}

void* CBufFile::CastTo(const char* className)
{
    if (className == g_cBufFileClassName)
        return this;
    return CFile::CastTo(className);
}

CBufFile::CBufFile(void* buffer, unsigned int size)
    : CFile(nullptr, 1), bufferSize(size), position(0)
{
    signature = static_cast<unsigned char*>(buffer);
}

const char* CFile::GetProperty(unsigned int propertyId, unsigned int* value, unsigned int unused)
{
    return g_errorUnsupportedFileProperty;
}

const char* CBufFile::TruncateAtPosition()
{
    return g_errorSetEndOfFileFailed;
}

const char* CBufFile::Seek(int offset, unsigned long origin)
{
    switch (static_cast<short>(origin))
    {
    case SEEK_SET:
        if (offset < 0 || offset >= static_cast<int>(bufferSize))
        {
            return g_errorSeekFailed;
        }
        position = static_cast<unsigned int>(offset);
        break;
    case SEEK_CUR:
        if (offset > 0 && position + static_cast<unsigned int>(offset) >= bufferSize)
        {
            return g_errorSeekFailed;
        }
        position += offset;
        break;
    case SEEK_END:
        if (offset < 0 || offset >= static_cast<int>(bufferSize))
        {
            return g_errorSeekFailed;
        }
        position = bufferSize - static_cast<unsigned int>(offset) - 1;
        break;
    }
    return nullptr;
}

const char* CBufFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    if (bytesRead)
    {
        count = stl::min(count, bufferSize - position);
        CopyMemory(destination, static_cast<unsigned char*>(signature) + position, count);
        position += count;
        *bytesRead = count;
        return nullptr;
    }
    if (position + count > bufferSize)
        return g_errorReadFailed;
    CopyMemory(destination, static_cast<unsigned char*>(signature) + position, count);
    return nullptr;
}

const char* CBufFile::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    if (bytesWritten)
    {
        count = stl::min(count, bufferSize - position);
        CopyMemory(static_cast<unsigned char*>(signature) + position, source, count);
        position += count;
        *bytesWritten = count;
        return nullptr;
    }
    if (position + count > bufferSize)
        return g_errorWriteFailed;
    CopyMemory(static_cast<unsigned char*>(signature) + position, source, count);
    return nullptr;
}

const char* CBufFile::CopyRange(unsigned int destinationOffset, unsigned int sourceOffset,
                              unsigned int count, unsigned int scratchSize, void* scratchBuffer)
{
    if (sourceOffset + count > bufferSize || destinationOffset + count > bufferSize)
        return g_errorReadFailed;
    CopyMemory(static_cast<unsigned char*>(signature) + destinationOffset,
               static_cast<unsigned char*>(signature) + sourceOffset, count);
    return nullptr;
}

const char* CFile::GetClassName()
{
    return g_cFileClassName;
}

void* CFile::CastTo(const char* className)
{
    if (className == g_cFileClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CFile::CFile(CFile* object, unsigned int takeOwnership)
    : bufferState(0), ready(0), outstandingReadBufferCount(0),
      ownedObject(object), ownsObject(takeOwnership)
{
}

CFile::~CFile()
{
    if (ownsObject)
    {
        delete ownedObject;
    }
}

const char* CFile::ReadAt(void* destination, unsigned int offset, unsigned int count, unsigned int* bytesRead)
{
    const char* error = Seek(offset, FileSeekBeginning);
    if (error)
    {
        return error;
    }
    return Read(destination, count, bytesRead);
}

const char* CFile::WriteAt(const void* source, unsigned int offset, unsigned int count,
                         unsigned int* bytesWritten)
{
    const char* error = Seek(offset, FileSeekBeginning);
    if (error)
    {
        return error;
    }
    return Write(source, count, bytesWritten);
}

const char* CFile::CopyRange(unsigned int destinationOffset, unsigned int sourceOffset,
                           unsigned int count, unsigned int bufferSize, void* buffer)
{
    if (sourceOffset > GetSize())
    {
        return nullptr;
    }
    if (sourceOffset + count > GetSize())
    {
        count = GetSize() - sourceOffset;
    }
    if (!count)
    {
        return nullptr;
    }

    ScopedFileCopyBuffer allocation = {nullptr};
    if (!buffer)
    {
        allocation.memory = GetMemoryPool()->Allocate(bufferSize);
        if (!allocation.memory)
        {
            return g_errorOutOfMemory;
        }
        buffer = allocation.memory;
    }

    const bool backwards = sourceOffset < destinationOffset;
    if (backwards)
    {
        destinationOffset += count;
        sourceOffset += count;
    }

    do
    {
        const unsigned int chunkSize = stl::min(bufferSize, count);
        if (backwards)
        {
            destinationOffset -= chunkSize;
            sourceOffset -= chunkSize;
        }
        const char* error = ReadAt(buffer, sourceOffset, chunkSize, nullptr);
        if (error)
        {
            return error;
        }
        error = WriteAt(buffer, destinationOffset, chunkSize, nullptr);
        if (error)
        {
            return error;
        }
        if (!backwards)
        {
            destinationOffset += chunkSize;
            sourceOffset += chunkSize;
        }
        count -= chunkSize;
    } while (count);

    return nullptr;
}

const char* CFile::AcquireReadBuffer(unsigned int offset, unsigned int size, void** output)
{
    *output = GetMemoryPool()->Allocate(size);
    if (!*output)
    {
        return g_errorOutOfMemory;
    }
    const char* error = ReadAt(*output, offset, size, nullptr);
    if (error)
    {
        GetMemoryPool()->Free(*output);
        *output = nullptr;
        return error;
    }
    ++outstandingReadBufferCount;
    return nullptr;
}

int CFile::ReleaseReadBuffer(void* buffer)
{
    GetMemoryPool()->Free(buffer);
    --outstandingReadBufferCount;
    return 0;
}

DelegatingFileStream::DelegatingFileStream()
    : target(nullptr)
{
}

bool DelegatingFileStream::OpenFileAndStoreResult(const char* filename, int mode)
{
    const char* error = reinterpret_cast<const char*>(mode);
    target = g_openFile(filename, mode, &error);
    return error == nullptr;
}

bool DelegatingFileStream::TestTargetFirstTernaryCallForZero(void* destination, unsigned int count,
                                                          unsigned int* bytesRead)
{
    return target->Read(destination, count, bytesRead) == nullptr;
}

bool DelegatingFileStream::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    return target->Write(source, count, bytesWritten) == nullptr;
}

void DelegatingFileStream::Seek(int offset, unsigned long origin)
{
    target->Seek(offset, origin);
    GetPosition();
}

unsigned int DelegatingFileStream::GetSize()
{
    return target->GetSize();
}

unsigned int DelegatingFileStream::GetPosition()
{
    return target->GetPosition();
}

bool DelegatingFileStream::Flush()
{
    return target->Flush() == nullptr;
}

bool DelegatingFileStream::TruncateAtPosition()
{
    return target->TruncateAtPosition() == nullptr;
}

const char* ArchiveMemberFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    if (bytesRead)
        *bytesRead = 0;
    const unsigned int readPosition = position;
    if (readPosition >= length)
        return g_errorReadPastEnd;
    if (readPosition + count > length)
    {
        if (!bytesRead)
            return g_errorReadPastEnd;
        count = length - readPosition;
    }
    const char* error = ownedObject->ReadAt(destination, archiveOffset + readPosition, count, nullptr);
    if (error)
        return error;
    position += count;
    if (bytesRead)
        *bytesRead = count;
    return nullptr;
}

const char* ArchiveMemberFile::Seek(int offset, unsigned long origin)
{
    unsigned int newPosition = static_cast<unsigned int>(offset);
    const short seekOrigin = static_cast<short>(origin);
    if (seekOrigin == SEEK_CUR)
    {
        newPosition += position;
    }
    else if (seekOrigin == SEEK_END)
    {
        newPosition += length;
    }
    if (static_cast<int>(newPosition) < 0)
    {
        return g_variantSelectionError;
    }
    position = newPosition;
    return nullptr;
}

const char* ArchiveMemberFile::Flush()
{
    return ownedObject->Flush();
}

void WriteFormattedText(CFile* output, const char* format, ...)
{
    char buffer[FormattedTextCapacity];
    va_list arguments;
    va_start(arguments, format);
    _vsnprintf(buffer, FormattedTextCapacity, format, arguments);
    va_end(arguments);
    output->Write(buffer, strlen(buffer), nullptr);
}

unsigned int FileReadCursor::Read(void* buffer, unsigned int count)
{
    if (!stream)
    {
        return InvalidReadPosition;
    }

    const unsigned int previousPosition = position;
    unsigned int bytesTransferred = count;
    stream->Write(buffer, count, &bytesTransferred);
    if (bytesTransferred != count)
    {
        return InvalidReadPosition;
    }

    position += count;
    return previousPosition;
}

FileReadCursor* OpenFileReadCursor(const char* path)
{
    FileReadCursor* volatile cursor = new FileReadCursor;
    const char* error = path;
    cursor->stream = g_openFile(path, CursorOpenMode, &error);
    if (error)
    {
        delete cursor;
        return nullptr;
    }
    cursor->position = 0;
    return cursor;
}

int CFile::GetBufferCapacity()
{
    return 0;
}
