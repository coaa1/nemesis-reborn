#include "resource/FileCopy.h"

#include "base/Memory.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptRegistry.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "world/MapFileCodec.h"

namespace
{
enum
{
    FileCopyBufferSize = 0x8000,
    DirectoryCopyBufferSize = 0x100000,
    CopyContentsBufferSize = 0x1000,
    CopyPathCapacity = 1024,
    CopyPathLimit = 1023,
    DirectoryAttribute = 0x10,
    CopySourceOpenMode = 0x41,
    CopyDestinationOpenMode = 0x0f,
    IncrementalSourceOpenMode = 0xd1,
    IncrementalDestinationOpenMode = 0xcf,
    ContentsSourceOpenMode = 0xc1,
    ContentsDestinationOpenMode = 0x0e
};

const char* CreateCopyDirectory(const char* path, char* parent)
{
    char* slash = FindLastStringCharacter(path, '/');
    const char* leaf = path;
    if (slash)
    {
        unsigned int parentLength = slash - path;
        if (parentLength)
            CopyMemory(parent, path, parentLength);
        parent[parentLength] = 0;
        leaf = slash + 1;
    }
    else
    {
        parent[0] = 0;
    }
    return g_createDirectory(parent, leaf);
}
}

const char* CopyFile(const char* sourceName, const char* destinationName, unsigned int bufferSize)
{
    const char* error = sourceName;
    CFile* volatile source = g_openFile(sourceName, CopySourceOpenMode, &error);
    if (error)
        return error;

    CFile* volatile destination = g_openFile(destinationName, CopyDestinationOpenMode, &error);
    if (error)
    {
        delete source;
        return error;
    }

    unsigned int remaining = source->GetSize();
    if (!remaining)
    {
        delete source;
        delete destination;
        return nullptr;
    }
    if (bufferSize > remaining)
        bufferSize = remaining;
    void* buffer = GetMemoryPool()->Allocate(bufferSize);
    if (!buffer)
    {
        delete source;
        delete destination;
        return g_outOfMemoryError;
    }

    while (remaining)
    {
        unsigned int count = remaining < bufferSize ? remaining : bufferSize;
        error = source->Read(buffer, count, nullptr);
        if (!error)
            error = destination->Write(buffer, count, nullptr);
        if (error)
        {
            delete source;
            delete destination;
            GetMemoryPool()->Free(buffer);
            return error;
        }
        remaining -= count;
    }

    GetMemoryPool()->Free(buffer);
    delete destination;
    delete source;
    return nullptr;
}

const char* CopyDirectory(const char* sourceRoot, const char* destination, int recursive)
{
    char sourcePath[CopyPathCapacity];
    char parentPath[CopyPathCapacity];
    const char* error = CreateCopyDirectory(destination, sourcePath);
    if (error)
        return error;

    PathMapping initial;
    initial.sourcePrefixLength = StringLength(sourceRoot);
    initial.destinationLength = StringLength(destination);
    if (initial.destinationLength)
        CopyMemory(initial.destination, destination, initial.destinationLength);

    unsigned int allowedAttributes = recursive ? ~0u : ~static_cast<unsigned int>(DirectoryAttribute);
    PathMapping mapping = initial;
    DialogFileSearch search;
    unsigned int prefixLength = StringLength(sourceRoot);
    if (prefixLength >= CopyPathLimit)
        return g_pathTooLongError;
    if (prefixLength)
    {
        CopyMemory(sourcePath, sourceRoot, prefixLength);
        if (sourcePath[prefixLength - 1] != '/')
            sourcePath[prefixLength++] = '/';
    }

    const char* status = g_findFirst(&search, sourceRoot);
    while (!status)
    {
        unsigned int nameLength = StringLength(search.filename);
        if (prefixLength + nameLength + 1 >= CopyPathLimit)
        {
            g_findClose(&search);
            return g_pathTooLongError;
        }
        CopyMemory(sourcePath + prefixLength, search.filename, nameLength + 1);
        unsigned int attributes = search.attributes;
        if (!(attributes & ~allowedAttributes))
        {
            CopyString(mapping.destination + mapping.destinationLength, sourcePath + mapping.sourcePrefixLength);
            if (attributes & DirectoryAttribute)
                CreateCopyDirectory(mapping.destination, parentPath);
            else
            {
                error = CopyFile(sourcePath, mapping.destination, DirectoryCopyBufferSize);
                if (error)
                {
                    g_findClose(&search);
                    return error;
                }
            }
        }
        if (recursive && (search.attributes & DirectoryAttribute))
            CopyDirectoryContentsMapped(sourcePath, mapping, recursive, allowedAttributes);
        status = g_findNext(&search);
    }
    g_findClose(&search);
    return nullptr;
}

const char* CopyDirectoryContentsMapped(
    const char* directory, PathMapping mapping, int recursive, unsigned int allowedAttributes)
{
    DialogFileSearch search;
    char sourcePath[CopyPathCapacity];
    char parentPath[CopyPathCapacity];
    unsigned int prefixLength = StringLength(directory);
    if (prefixLength >= CopyPathLimit)
        return g_pathTooLongError;

    if (prefixLength)
    {
        CopyMemory(sourcePath, directory, prefixLength);
        if (sourcePath[prefixLength - 1] != '/')
            sourcePath[prefixLength++] = '/';
    }

    const char* status = g_findFirst(&search, directory);
    while (!status)
    {
        unsigned int nameLength = StringLength(search.filename);
        if (prefixLength + nameLength + 1 >= CopyPathLimit)
        {
            g_findClose(&search);
            return g_pathTooLongError;
        }
        CopyMemory(sourcePath + prefixLength, search.filename, nameLength + 1);
        unsigned int attributes = search.attributes;
        if (!(attributes & ~allowedAttributes))
        {
            CopyString(mapping.destination + mapping.destinationLength, sourcePath + mapping.sourcePrefixLength);
            if (attributes & DirectoryAttribute)
                CreateCopyDirectory(mapping.destination, parentPath);
            else
            {
                const char* error = CopyFile(sourcePath, mapping.destination, DirectoryCopyBufferSize);
                if (error)
                {
                    g_findClose(&search);
                    return error;
                }
            }
        }
        if (recursive && (search.attributes & DirectoryAttribute))
            CopyDirectoryContentsMapped(sourcePath, mapping, recursive, allowedAttributes);
        status = g_findNext(&search);
    }
    g_findClose(&search);
    return nullptr;
}

FileCopy::FileCopy(
    const char* destinationName, const char* sourceName, unsigned int requestedBufferSize,
    void* suppliedBuffer, int unwrap)
{
    error = nullptr;
    ownsFiles = 1;
    readFile = nullptr;
    sourceFile = nullptr;
    destinationFile = nullptr;
    bufferSize = requestedBufferSize ? requestedBufferSize : FileCopyBufferSize;
    if (!suppliedBuffer)
    {
        buffer = GetMemoryPool()->Allocate(bufferSize);
        if (!buffer)
        {
            error = g_errorOutOfMemory;
            return;
        }
        ownsBuffer = 1;
    }
    else
    {
        ownsBuffer = 0;
        buffer = suppliedBuffer;
    }

    sourceFile = g_openFile(sourceName, IncrementalSourceOpenMode, &error);
    readFile = sourceFile;
    if (!sourceFile)
        return;

    if (unwrap && sourceFile->CastTo(g_lzssFileClassName))
        readFile = sourceFile->ownedObject;

    destinationFile = g_openFile(destinationName, IncrementalDestinationOpenMode, &error);
    if (destinationFile)
    {
        bytesCopied = 0;
        sourceSize = readFile->GetSize();
    }
    return;
}

int FileCopy::CopyNextChunk()
{
    if (error || bytesCopied >= sourceSize)
        return false;

    unsigned int remaining = sourceSize - bytesCopied;
    unsigned int count = bufferSize < remaining ? bufferSize : remaining;
    error = readFile->Read(buffer, count, nullptr);
    if (error)
        return false;

    error = destinationFile->Write(buffer, count, nullptr);
    if (error)
        return false;

    bytesCopied += count;
    return bytesCopied < sourceSize;
}

FileCopy::~FileCopy()
{
    if (ownsBuffer)
        GetMemoryPool()->Free(buffer);
    if (ownsFiles)
    {
        delete sourceFile;
        delete destinationFile;
    }
}
