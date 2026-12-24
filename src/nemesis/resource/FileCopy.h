#pragma once
#include "resource/File.h"

class CFile;
struct PathMapping;

#pragma pack(push, 2)
// Buffered incremental file copier owning optional buffer and opened file endpoints.
class FileCopy
{
public:
    virtual ~FileCopy();
    FileCopy(const char* destinationName, const char* sourceName, unsigned int requestedBufferSize, void* suppliedBuffer, int unwrap);
    int CopyNextChunk();

    void* buffer;
    unsigned int bufferSize;
    int ownsBuffer;
    CFile* sourceFile;
    CFile* readFile;
    CFile* destinationFile;
    int ownsFiles;
    const char* error;
    unsigned int bytesCopied;
    unsigned int sourceSize;
};

// Maps a source path suffix into a destination path buffer.
struct PathMapping
{

    unsigned int sourcePrefixLength;
    char destination[1024];
    unsigned int destinationLength;
};
#pragma pack(pop)

const char* CopyFile(const char* sourceName, const char* destinationName, unsigned int bufferSize);
const char* CopyDirectory(const char* sourceRoot, const char* destination, int recursive);
const char* CopyDirectoryContentsMapped(const char* directory, PathMapping mapping, int recursive, unsigned int allowedAttributes);
const char* CopyFileContents(const char* destination, const char* source);
