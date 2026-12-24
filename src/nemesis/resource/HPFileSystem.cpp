#include "resource/HPFileSystem.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "game/NamedQuery.h"
#include "graphics/TextImage.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/NativeFile.h"

#include "stl/algorithm.h"

namespace
{
enum
{
    DirectoryRecordHeaderSize = 8,
    SeekFromBeginning = 0,
    SeekFromPosition = 1,
    SeekFromEnd = 2,
    UnlockModified = 1,
    UnlockUnmodified = 0
};

enum HPEntryFlags
{
    HPDirectory = 1,
    HPRoot = 2
};

enum HPOpenFlags
{
    HPRead = 1,
    HPWrite = 2,
    HPCreate = 4,
    HPTruncate = 8,
    HPShareRead = 64,
    HPShareWrite = 128
};

const unsigned int HPWholePath = ~0u;
const unsigned int HPDirectoryAttribute = 0x10;
const unsigned int HPRecordHeaderSize = 8;

bool IsHPPathSeparator(char character)
{
    return character == '/' || character == '\\';
}

bool EqualHPPathPrefix(const char* left, const char* right, unsigned int length)
{
    return CompareBytesIgnoreCase(reinterpret_cast<const unsigned char*>(left),
                                  reinterpret_cast<const unsigned char*>(right), length) == 0;
}

const unsigned int EntireArchivePath = ~0u;
}

const char* CHPFSFile::GetClassName()
{
    return g_chpfsFileClassName;
}

void* CHPFSFile::CastTo(const char* className)
{
    if (className == g_chpfsFileClassName)
        return this;
    return CHPFile::CastTo(className);
}

const char* CHPFS::GetClassName()
{
    return g_chpfsClassName;
}

void* CHPFS::CastTo(const char* className)
{
    if (className == g_chpfsClassName)
        return this;
    return CFileService::CastTo(className);
}

CHPFS::CHPFS(CHandlePool* storage)
    : backend(storage)
{
    rootDirectoryHandle = backend->GetHeaderAllocation();
    if (!rootDirectoryHandle)
    {
        rootDirectoryHandle = backend->Allocate(0);
        backend->SetHeaderAllocation(rootDirectoryHandle);
    }
    openFiles = nullptr;
    pathCache = nullptr;
    pathCacheCount = 0;
    pathCache = static_cast<HPPathCacheEntry*>(GetMemoryPool()->Allocate(sizeof(HPPathCacheEntry)));
    if (pathCache)
    {
        pathCacheCount = 1;
        FillMemory(pathCache, 0, sizeof(HPPathCacheEntry));
    }
}

CFile* CHPFS::OpenFile(const char* filename, unsigned int flags, const char** error)
{
    struct
    {
        unsigned int entryOffset;
        unsigned int directoryHandle;
        const char* localError;
        HPDirectoryEntry entry;
    } lookup;
    if (!error)
        error = &lookup.localError;
    const char* status = ResolvePath(filename, &lookup.directoryHandle, &lookup.entryOffset, &lookup.entry, HPWholePath);
    *error = status;
    if (!status && (lookup.entry.flags & HPDirectory))
    {
        *error = g_variantSelectionError;
        return nullptr;
    }

    unsigned int handle;
    if ((flags & HPCreate) && status)
    {
        handle = backend->Allocate(0);
        if (!handle)
        {
            *error = backend->GetAllocationCount();
            return nullptr;
        }
        *error = AddDirectoryEntryByPath(filename, handle, 0);
    }
    else
    {
        handle = lookup.entry.handle;
    }
    if (*error)
        return nullptr;

    *error = g_variantSelectionError;
    unsigned int sharedAccess = HPShareRead | HPShareWrite;
    unsigned int requestedAccess = 0;
    for (CHPFSFile* file = openFiles; file; file = file->nextOpenFile)
    {
        if (file->handle == handle)
        {
            sharedAccess &= file->bufferState;
            requestedAccess |= file->bufferState;
        }
    }
    if (((flags & HPWrite) && !(sharedAccess & HPShareWrite)) ||
        ((flags & HPRead) && !(sharedAccess & HPShareRead)) ||
        ((requestedAccess & HPWrite) && !(flags & HPShareWrite)) ||
        ((requestedAccess & HPRead) && !(flags & HPShareRead)))
        return nullptr;

    if (flags & (HPCreate | HPTruncate))
        backend->Reallocate(handle, 0);
    *error = nullptr;
    CHPFSFile* file = new CHPFSFile(backend, handle, static_cast<unsigned short>(flags));
    file->nextOpenFile = openFiles;
    openFiles = file;
    file->fileService = this;
    return file;
}

const char* CHPFS::DeleteFile(const char* filename)
{
    struct
    {
        unsigned int directoryHandle;
        unsigned int entryOffset;
        HPDirectoryEntry entry;
    } lookup;
    const char* error = ResolvePath(filename, &lookup.directoryHandle, &lookup.entryOffset, &lookup.entry, HPWholePath);
    if (error)
        return error;
    if (lookup.entry.flags & HPDirectory)
        return g_variantSelectionError;
    for (CHPFSFile* file = openFiles; file; file = file->nextOpenFile)
    {
        if (file->handle == lookup.entry.handle)
            return g_variantSelectionError;
    }
    backend->Free(lookup.entry.handle);
    return RemoveDirectoryEntry(lookup.directoryHandle, lookup.entryOffset, &lookup.entry);
}

int CHPFS::Exists(const char* filename)
{
    unsigned int directoryHandle;
    unsigned int entryOffset;
    HPDirectoryEntry entry;
    return ResolvePath(filename, &directoryHandle, &entryOffset, &entry, EntireArchivePath) == nullptr;
}

const char* CHPFS::RenameFile(const char* sourceName, const char* destinationName)
{
    struct
    {
        unsigned int directoryHandle;
        unsigned int entryOffset;
        HPDirectoryEntry entry;
    } lookup;
    const char* error = ResolvePath(sourceName, &lookup.directoryHandle, &lookup.entryOffset, &lookup.entry, HPWholePath);
    if (error)
        return error;
    if (lookup.entry.flags & HPRoot)
        return g_variantSelectionError;

    error = RemoveDirectoryEntry(lookup.directoryHandle, lookup.entryOffset, &lookup.entry);
    if (error)
        return error;
    if (AddDirectoryEntryByPath(destinationName, lookup.entry.handle,
                                lookup.entry.flags | (static_cast<unsigned int>(lookup.entry.nameLength) << 16)))
    {
        AddDirectoryEntryByPath(sourceName, lookup.entry.handle,
                                lookup.entry.flags | (static_cast<unsigned int>(lookup.entry.nameLength) << 16));
        return g_variantSelectionError;
    }
    return nullptr;
}

const char* CHPFS::CreateDirectoryEntry(const char* parentPath, const char* name)
{
    unsigned int directoryHandle;
    unsigned int entryOffset;
    HPDirectoryEntry entry;
    const char* error = ResolvePath(parentPath, &directoryHandle, &entryOffset, &entry, HPWholePath);
    if (error)
        return error;
    unsigned int handle = backend->Allocate(0);
    if (!handle)
        return backend->GetAllocationCount();
    return AddDirectoryEntry(entry.handle, name, handle, HPDirectory);
}

const char* CHPFS::RemoveDirectory(const char* parentPath, const char* name)
{
    unsigned int directoryHandle;
    unsigned int entryOffset;
    HPDirectoryEntry entry;
    const char* error = ResolvePath(parentPath, &directoryHandle, &entryOffset, &entry, HPWholePath);
    if (error)
        return error;
    directoryHandle = entry.handle;
    error = FindDirectoryEntry(directoryHandle, name, &entryOffset, &entry, HPWholePath);
    if (error)
        return error;
    if (backend->GetSize(entry.handle))
        return g_variantSelectionError;
    backend->Free(entry.handle);
    return RemoveDirectoryEntry(directoryHandle, entryOffset, &entry);
}

const char* CHPFS::FindFirst(void* searchState, const char* path)
{
    unsigned int directoryHandle;
    unsigned int entryOffset;
    HPDirectoryEntry entry;
    const char* error = ResolvePath(path, &directoryHandle, &entryOffset, &entry, HPWholePath);
    if (error)
        return error;

    HPFileSearchState& search = *static_cast<HPFileSearchState*>(searchState);
    search.buffer = nullptr;
    search.fileService = this;
    search.bufferSize = backend->GetSize(entry.handle);
    if (!search.bufferSize)
        return g_errorNoMoreFiles;
    search.buffer = static_cast<char*>(GetMemoryPool()->Allocate(search.bufferSize + 1));
    error = backend->Read(entry.handle, search.buffer, 0, search.bufferSize);
    if (error)
        return error;

    HPDirectoryEntry& first = *reinterpret_cast<HPDirectoryEntry*>(search.buffer);
    search.attributes = (first.flags & HPDirectory) ? HPDirectoryAttribute : 0;
    search.currentName = first.name;
    first.name[first.nameLength] = 0;
    return nullptr;
}

const char* CHPFS::FindNext(void* searchState)
{
    HPFileSearchState& search = *static_cast<HPFileSearchState*>(searchState);
    char* nextRecord = search.currentName + StringLength(search.currentName);
    if (static_cast<int>(nextRecord - search.buffer) >= static_cast<int>(search.bufferSize))
        return g_errorNoMoreFiles;
    HPDirectoryEntry& entry = *reinterpret_cast<HPDirectoryEntry*>(nextRecord);
    search.attributes = (entry.flags & HPDirectory) ? HPDirectoryAttribute : 0;
    search.currentName = entry.name;
    entry.name[entry.nameLength] = 0;
    return nullptr;
}

const char* CHPFS::FindDirectoryEntry(unsigned int directoryHandle, const char* path,
                                    unsigned int* entryOffset, void* entry, unsigned int length)
{
    if (!directoryHandle)
        return reinterpret_cast<const char*>(-1);
    if (length == HPWholePath)
        length = StringLength(path);
    unsigned int componentLength = 0;
    while (componentLength < length && !IsHPPathSeparator(path[componentLength]))
        ++componentLength;

    unsigned int size = backend->GetSize(directoryHandle);
    const char* data = static_cast<const char*>(backend->Lock(directoryHandle));
    if (data)
    {
        *entryOffset = 0;
        while (*entryOffset < size)
        {
            const HPDirectoryEntry& candidate = *reinterpret_cast<const HPDirectoryEntry*>(data + *entryOffset);
            unsigned int recordSize = candidate.nameLength + HPRecordHeaderSize;
            if (componentLength == candidate.nameLength &&
                EqualHPPathPrefix(path, candidate.name, componentLength))
            {
                stl::copy(data + *entryOffset, data + *entryOffset + recordSize, static_cast<char*>(entry));
                backend->Unlock(directoryHandle, 0);
                return nullptr;
            }
            *entryOffset += recordSize;
        }
        backend->Unlock(directoryHandle, 0);
    }
    return g_iniKeyNotFoundError;
}

const char* CHPFS::ResolvePath(const char* path, unsigned int* directoryHandle,
                             unsigned int* entryOffset, void* output, unsigned int length)
{
    if (length == HPWholePath)
        length = StringLength(path);
    *directoryHandle = rootDirectoryHandle;
    if (length && IsHPPathSeparator(*path))
    {
        --length;
        ++path;
    }
    HPDirectoryEntry& entry = *static_cast<HPDirectoryEntry*>(output);
    if (!length)
    {
        entry.handle = rootDirectoryHandle;
        entry.flags = HPDirectory | HPRoot;
        entry.nameLength = 0;
        return nullptr;
    }

    const char* originalPath = path;
    unsigned int bestLength = 0;
    unsigned int bestIndex = 0;
    for (unsigned int index = 0; index < pathCacheCount; ++index)
    {
        if (!pathCache[index].directoryHandle)
            continue;
        unsigned int prefixLength = StringLength(pathCache[index].path);
        if (prefixLength >= bestLength && prefixLength < length - 1 &&
            IsHPPathSeparator(path[prefixLength]) &&
            EqualHPPathPrefix(pathCache[index].path, path, prefixLength))
        {
            bestLength = prefixLength;
            bestIndex = index;
        }
    }
    if (bestLength)
    {
        ++pathCache[bestIndex].hits;
        *directoryHandle = pathCache[bestIndex].directoryHandle;
        path += bestLength + 1;
        length -= bestLength + 1;
    }

    const char* lastSeparator = nullptr;
    while (length)
    {
        if (!*directoryHandle)
            return g_variantSelectionError;
        const char* error = FindDirectoryEntry(*directoryHandle, path, entryOffset, &entry, length);
        if (error)
            return error;
        path += entry.nameLength;
        length -= entry.nameLength;
        if (!length)
            break;
        if (IsHPPathSeparator(*path))
        {
            if (!(entry.flags & HPDirectory))
                return g_variantSelectionError;
            lastSeparator = path;
            ++path;
            *directoryHandle = entry.handle;
            --length;
        }
    }
    if (lastSeparator)
        CacheDirectoryPath(*directoryHandle, originalPath, static_cast<int>(lastSeparator - originalPath));
    return nullptr;
}

const char* CHPFS::AddDirectoryEntry(unsigned int directoryHandle, const char* name,
                                   unsigned int handle, unsigned short flags)
{
    if (!*name || !directoryHandle)
        return g_variantSelectionError;
    unsigned int position;
    HPDirectoryEntry entry;
    if (!FindDirectoryEntry(directoryHandle, name, &position, &entry, HPWholePath))
        return g_variantSelectionError;
    if (pathCache && pathCacheCount)
    {
        for (unsigned int index = 0; index < pathCacheCount; ++index)
        {
            if (pathCache[index].directoryHandle == directoryHandle)
            {
                backend->Unlock(directoryHandle, 0);
                pathCache[index].directoryHandle = 0;
                pathCache[index].hits = 0;
            }
        }
    }

    entry.handle = handle;
    entry.nameLength = static_cast<unsigned short>(StringLength(name));
    entry.flags = flags;
    CopyMemory(entry.name, name, entry.nameLength);
    position = backend->GetSize(directoryHandle);
    unsigned int destination = backend->Reallocate(directoryHandle, position + entry.nameLength + HPRecordHeaderSize);
    return backend->Write(destination, &entry, position, entry.nameLength + HPRecordHeaderSize);
}

const char* CHPFS::AddDirectoryEntryByPath(const char* path, unsigned int handle, unsigned int flags)
{
    short lastSeparator = -1;
    for (short index = 0; path[index]; ++index)
    {
        if (path[index] == '/' || path[index] == '\\')
            lastSeparator = index;
    }
    unsigned int directoryHandle = rootDirectoryHandle;
    if (lastSeparator >= 0)
    {
        unsigned int entryOffset;
        HPDirectoryRecord entry;
        const char* error = ResolvePath(path, &directoryHandle, &entryOffset, &entry, lastSeparator);
        if (error)
            return error;
        directoryHandle = entry.handle;
    }
    return AddDirectoryEntry(directoryHandle, path + lastSeparator + 1, handle,
                             static_cast<unsigned short>(flags));
}

const char* CHPFS::RemoveDirectoryEntry(unsigned int directoryHandle, unsigned int entryOffset, const void* entry)
{
    const HPDirectoryRecord* record = static_cast<const HPDirectoryRecord*>(entry);
    unsigned int recordSize = record->payloadLength + DirectoryRecordHeaderSize;
    unsigned int remaining = backend->GetSize(directoryHandle) - recordSize - entryOffset;
    unsigned char* data = static_cast<unsigned char*>(backend->Lock(directoryHandle));
    if (!data)
        return g_variantSelectionError;
    MoveMemory(data + entryOffset, data + entryOffset + recordSize, remaining);
    backend->Unlock(directoryHandle, UnlockModified);
    if (pathCache && pathCacheCount)
    {
        for (unsigned int index = 0; index < pathCacheCount; ++index)
        {
            HPPathCacheEntry& cached = pathCache[index];
            if (cached.directoryHandle == directoryHandle)
            {
                backend->Unlock(directoryHandle, UnlockUnmodified);
                cached.directoryHandle = 0;
                cached.hits = 0;
            }
        }
    }
    return backend->Reallocate(directoryHandle, remaining + entryOffset) ? nullptr : g_variantSelectionError;
}

void CHPFS::CacheDirectoryPath(unsigned int directoryHandle, const char* path, int length)
{
    if (!pathCache || !directoryHandle)
        return;
    if (!backend->GetSize(directoryHandle))
        return;
    if (static_cast<unsigned int>(length) + 1 > sizeof(pathCache->path))
        return;
    HPPathCacheEntry* replacement = nullptr;
    for (unsigned int index = 0; index < pathCacheCount; ++index)
    {
        HPPathCacheEntry& cached = pathCache[index];
        if (!replacement || replacement->hits > cached.hits || !cached.directoryHandle)
            replacement = &cached;
        if (cached.hits > pathCacheCount * 4U)
            cached.hits -= pathCacheCount;
        if (pathCache[index].directoryHandle == directoryHandle)
            return;
    }
    if (replacement->directoryHandle)
        backend->Unlock(replacement->directoryHandle, UnlockUnmodified);
    replacement->hits = 0;
    replacement->directoryHandle = directoryHandle;
    backend->Lock(directoryHandle);
    CopyStringBoundedAndGetEnd(replacement->path, path, length);
    replacement->path[length] = 0;
}

const char* CHPFS::FindClose(void* search)
{
    HPDirectorySearch* state = static_cast<HPDirectorySearch*>(search);
    if (state->allocation)
    {
        GetMemoryPool()->Free(state->allocation);
        state->allocation = nullptr;
    }
    return nullptr;
}

const char* CHPFile::GetClassName()
{
    return g_chpFileClassName;
}

__declspec(noinline) void* CHPFile::CastTo(const char* className)
{
    if (className == g_chpFileClassName)
        return this;
    return CFile::CastTo(className);
}

CHPFile::CHPFile(void* handlePool, unsigned int handle, unsigned short flags)
    : CFile(nullptr, 1)
{
    bufferState = flags;
    signature = handlePool;
    this->handle = handle;
    position = 0;
    size = GetHandlePool()->GetSize(handle);
    ready = 1;
}

CHPFSFile::~CHPFSFile()
{
}

const char* CHPFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    if (bytesRead)
        *bytesRead = 0;
    if (!handle)
        return g_rleMappingError;
    if (bytesRead)
    {
        if (position >= size)
            return nullptr;
        if (position + count > size)
            count = size - position;
        *bytesRead = count;
    }
    else if (position + count > size)
        return g_variantSelectionError;
    const char* error = GetHandlePool()->Read(handle, destination, position, count);
    if (!error)
    {
        position += count;
        return nullptr;
    }
    if (bytesRead)
        *bytesRead = 0;
    return error;
}

const char* CHPFile::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    if (bytesWritten)
        *bytesWritten = 0;
    if (!handle)
        return g_rleMappingError;
    if (bytesWritten)
        *bytesWritten = count;
    unsigned int required = position + count;
    if (required > size)
    {
        unsigned int resizedHandle = GetHandlePool()->Reallocate(handle, required);
        if (!resizedHandle)
            return GetHandlePool()->GetAllocationCount();
        size = GetHandlePool()->GetSize(handle);
        handle = resizedHandle;
    }
    const char* error = GetHandlePool()->Write(handle, source, position, count);
    if (!error)
    {
        position += count;
        return nullptr;
    }
    if (bytesWritten)
        *bytesWritten = 0;
    return error;
}

const char* CHPFile::Seek(int offset, unsigned long origin)
{
    switch (static_cast<short>(origin))
    {
    case SEEK_SET: position = offset; break;
    case SEEK_CUR: position += offset; break;
    case SEEK_END: position = size + offset; break;
    }
    return nullptr;
}

unsigned int CHPFile::GetSize()
{
    return size;
}

const char* CHPFile::Flush()
{
    GetHandlePool()->Flush();
    return g_missingScriptValueSerializerError;
}

const char* CHPFile::TruncateAtPosition()
{
    if (handle == 0)
    {
        return g_rleMappingError;
    }

    const unsigned int resizedHandle = GetHandlePool()->Reallocate(handle, position);
    if (resizedHandle == 0)
    {
        return g_variantSelectionError;
    }

    handle = resizedHandle;
    size = position;
    return nullptr;
}
