#include "resource/PackFileSystem.h"

#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/PrefixCompressedStringTable.h"
#include "base/Strings.h"
#include "engine/ScriptRegistry.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"

namespace
{
enum
{
    RegisteredNameExtraCapacity = 2
};

enum
{
    NameRecordBufferSize = 255,
    ArchivePathBufferSize = 256,
    ArchiveWriteFlag = 2,
    ArchiveIndexInterval = 100
};

struct ArchiveHeader
{
    char signature[32];
    unsigned int entryCount;
    unsigned int dataSize;
};

struct ArchiveEntry
{
    unsigned int offset;
    unsigned int size;
};

const unsigned short ArchiveEntryPayloadSize = 8;
const unsigned int ArchivePayloadElementSize = 4;

void ReplaceForwardSlashes(char* path)
{
    for (char* character = path; *character; ++character)
    {
        if (*character == '/')
            *character = '\\';
    }
}

struct PackFileEntry
{
    unsigned int offset;
    unsigned int size;
};

enum
{
    ArchivePathCapacity = 256,
    ArchiveSearchBufferCapacity = 320,
    ArchiveFileAttributes = 1,
    ArchiveDirectoryAttributes = 0x11
};

void NormalizeArchivePath(char* destination, const char* path)
{
    CopyStringBoundedAndGetEnd(destination, path, ArchivePathCapacity);
    destination[ArchivePathCapacity - 1] = '\0';
    ConvertClassifiedPathCharactersInPlace(destination);
    for (char* character = destination; *character; ++character)
    {
        if (*character == '/')
            *character = '\\';
    }
}

const char* SetArchiveSearchResult(
    PrefixCompressedStringTable* entries, PackFileSearchState& search, char* candidate)
{
    char* separator = strchr(search.buffer + search.prefixLength, '\\');
    if (!separator)
    {
        search.attributes = ArchiveFileAttributes;
        search.name = search.buffer + search.prefixLength;
        return nullptr;
    }

    const unsigned int directoryEnd = static_cast<unsigned int>(separator - search.buffer) + 1;
    search.attributes = ArchiveDirectoryAttributes;
    while (entries->GetNextEntryName(search.buffer, candidate))
    {
        if (memcmp(search.buffer, candidate, directoryEnd) != 0)
            break;
        strcpy(search.buffer, candidate);
    }

    const unsigned int nameLength = directoryEnd - search.prefixLength - 1;
    char* directoryName = search.buffer + ArchivePathCapacity;
    memcpy(directoryName, search.buffer + search.prefixLength, nameLength);
    directoryName[nameLength] = '\0';
    search.name = directoryName;
    return nullptr;
}

enum
{
    ArchiveExistencePathCapacity = 256,
    ArchiveExistenceSearchCapacity = 320,
    TranslatedExistencePathCapacity = 512
};

enum
{
    ArchivePayloadSize = 8,
    NoPrefixLength = 0xffff
};
}

char* ConvertClassifiedPathCharactersInPlace(char* text)
{
    for (char* character = text; *character; ++character)
    {
        if (isalnum(static_cast<signed char>(*character)))
        {
            *character = static_cast<char>(toupper(static_cast<signed char>(*character)));
        }
    }
    return text;
}

const char* CPackFS::GetClassName()
{
    return g_packFSClassName;
}

void* CPackFS::CastTo(const char* className)
{
    if (className == g_packFSClassName)
        return this;
    return CFileService::CastTo(className);
}

const char* CPackFS::LoadArchive(CFile* file)
{
    delete archiveFile;
    archiveFile = nullptr;
    delete entries;
    entries = nullptr;

    ArchiveHeader header;
    archiveFile = file;
    const char* error = file->ReadAt(&header, 0, sizeof(header), nullptr);
    if (error)
        return error;
    if (strcmp(header.signature, kPackArchiveSignature))
        return g_variantSelectionError;

    unsigned int handle = AllocateMemoryHandle(header.dataSize);
    if (!handle)
        return g_outOfMemoryError;

    void* data = LockMemory(handle);
    if (data)
    {
        error = archiveFile->ReadAt(data, sizeof(header), header.dataSize, nullptr);
        UnlockMemory(handle);
    }
    else
    {
        error = g_errorHandleLockFailed;
    }

    if (!error)
    {
        entries = new PrefixCompressedStringTable(
            ArchiveEntryPayloadSize, ArchivePayloadElementSize, handle, header.dataSize,
            header.entryCount, 0, 0, ArchiveIndexInterval);
    }
    if (!entries)
        error = g_outOfMemoryError;
    if (error)
        FreeMemoryHandle(handle);
    return error;
}

CFile* CPackFS::OpenFile(const char* filename, unsigned int flags, const char** error)
{
    if (flags & ArchiveWriteFlag)
    {
        if (error)
            *error = g_archiveWriteNotSupportedError;
        return nullptr;
    }

    char path[ArchivePathBufferSize];
    CopyString(path, filename);
    ConvertClassifiedPathCharactersInPlace(path);
    ReplaceForwardSlashes(path);

    ArchiveEntry entry;
    if (!entries || !entries->GetEntryData(path, &entry))
    {
        if (error)
            *error = g_fileNotFoundError;
        return nullptr;
    }

    if (error)
        *error = nullptr;
    return new ArchiveMemberFile(archiveFile, entry.offset, entry.size);
}

unsigned int CPackFS::GetFileOffset(const char* filename, const char** error)
{
    char path[256];
    CopyString(path, filename);
    ConvertClassifiedPathCharactersInPlace(path);
    ReplaceForwardSlashes(path);

    PackFileEntry entry;
    if (entries && entries->GetEntryData(path, &entry) == 0)
    {
        if (error)
            *error = nullptr;
        return entry.offset;
    }
    if (error)
        *error = g_fileNotFoundError;
    return 0;
}

const char* CPackFS::FindFirst(void* searchState, const char* path)
{
    char normalizedPath[ArchivePathCapacity];
    NormalizeArchivePath(normalizedPath, path);
    PackFileSearchState& search = *static_cast<PackFileSearchState*>(searchState);
    unsigned int prefixLength = strlen(normalizedPath);
    search.owner = this;
    search.prefixLength = prefixLength;
    if (prefixLength && normalizedPath[prefixLength - 1] != '\\')
    {
        normalizedPath[prefixLength++] = '\\';
        search.prefixLength = prefixLength;
        normalizedPath[prefixLength] = '\0';
    }

    search.buffer = static_cast<char*>(GetMemoryPool()->Allocate(ArchiveSearchBufferCapacity));
    if (!search.buffer)
        return g_outOfMemoryError;

    int ordinal;
    if (!entries->FindFirstWithPrefix(normalizedPath, search.buffer, &ordinal))
        return g_fileNotFoundError;
    if (memcmp(normalizedPath, search.buffer, search.prefixLength) != 0)
        return g_fileNotFoundError;

    return SetArchiveSearchResult(entries, search, normalizedPath);
}

const char* CPackFS::FindNext(void* searchState)
{
    PackFileSearchState& search = *static_cast<PackFileSearchState*>(searchState);
    if (!search.buffer)
        return g_outOfMemoryError;

    char candidate[ArchivePathCapacity];
    strcpy(candidate, search.buffer);
    if (!entries->GetNextEntryName(candidate, search.buffer))
        return g_fileNotFoundError;
    if (memcmp(search.buffer, candidate, search.prefixLength) != 0)
        return g_fileNotFoundError;

    return SetArchiveSearchResult(entries, search, candidate);
}

int CPackFS::Exists(const char* filename)
{
    char normalizedPath[ArchiveExistencePathCapacity];
    char matchedPath[ArchiveExistenceSearchCapacity];
    NormalizeArchivePath(normalizedPath, filename);
    const unsigned int prefixLength = strlen(normalizedPath);
    int ordinal;
    if (!entries->FindFirstWithPrefix(normalizedPath, matchedPath, &ordinal))
        return 0;
    if (memcmp(normalizedPath, matchedPath, prefixLength) != 0)
        return 0;

    return matchedPath[strlen(matchedPath) - 1] != '\\';
}

const char* RegisterPackFileService(CFile* file, const char* name)
{
    CPackFS* service = new CPackFS;
    if (!service)
    {
        return g_outOfMemoryError;
    }
    if (!file)
    {
        return g_variantSelectionError;
    }
    if (!file->ready)
    {
        delete file;
        return g_variantSelectionError;
    }

    const char* error = service->LoadArchive(file);
    if (error)
    {
        delete service;
        return error;
    }

    int nameCapacity = static_cast<short>(strlen(name)) + RegisteredNameExtraCapacity;
    char* registeredName = new char[nameCapacity];
    if (!registeredName)
    {
        delete service;
        return g_outOfMemoryError;
    }
    strcpy(registeredName, name);
    RegisterFileService(registeredName, service, 0);
    return nullptr;
}

void UnregisterPackFileService(const char* name)
{
    char path[ArchivePathBufferSize];
    strcpy(path, name);
    char* suffix = path;
    unsigned short prefixLength = NoPrefixLength;
    unsigned short entryIndex = 0;
    CFileService* service = MatchFileServicePrefix(&suffix, &prefixLength, &entryIndex);
    if (!service || !service->CastTo(g_packFSClassName))
        return;

    char* registeredName = g_fileServiceRegistry[entryIndex].prefix;
    delete UnregisterFileService(path);
    delete[] registeredName;
}
