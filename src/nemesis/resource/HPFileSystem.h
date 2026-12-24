#pragma once
#include "base/HandlePool.h"
#include "resource/File.h"
#include "resource/FileService.h"

class CFile;
class CHPFS;
class CHPFSFile;
class CHPFile;
class CHandlePool;
struct HPPathCacheEntry;

#pragma pack(push, 2)
class CHPFile : public CFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CHPFile()
    {
    }
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    CHPFile(void* handlePool, unsigned int handle, unsigned short flags);
    CHandlePool* GetHandlePool() const
    {
        return static_cast<CHandlePool*>(signature);
    }

    void* signature;
    unsigned int handle;
    unsigned int position;
    unsigned int size;
};

class CHPFSFile : public CHPFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CHPFSFile();
    CHPFSFile(CHandlePool* backend, unsigned int handle, unsigned short flags)
        : CHPFile(backend, handle, flags), nextOpenFile(nullptr), fileService(nullptr)
    {
    }

    CHPFSFile* nextOpenFile;
    CHPFS* fileService;
};

// A directory handle, usage count, and cached path prefix.
struct HPPathCacheEntry
{

    unsigned int directoryHandle;
    unsigned int hits;
    char path[80];
};

class CHPFS : public CFileService
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CHPFS();
    virtual CFile* OpenFile(const char* filename, unsigned int flags, const char** error);
    virtual int Exists(const char* filename);
    virtual const char* DeleteFile(const char* filename);
    virtual const char* RenameFile(const char* sourceName, const char* destinationName);
    virtual const char* CreateDirectoryEntry(const char* parentPath, const char* name);
    virtual const char* RemoveDirectory(const char* parentPath, const char* name);
    virtual const char* FindFirst(void* searchState, const char* path);
    virtual const char* FindNext(void* searchState);
    virtual const char* FindClose(void* search);
    CHPFS(CHandlePool* backend);
    const char* FindDirectoryEntry(unsigned int directoryHandle, const char* path, unsigned int* entryOffset, void* entry, unsigned int length);
    const char* ResolvePath(const char* path, unsigned int* directoryHandle, unsigned int* entryOffset, void* entry, unsigned int length);
    const char* AddDirectoryEntry(unsigned int directoryHandle, const char* name, unsigned int handle, unsigned short flags);
    const char* AddDirectoryEntryByPath(const char* path, unsigned int handle, unsigned int flags);
    const char* RemoveDirectoryEntry(unsigned int directoryHandle, unsigned int entryOffset, const void* entry);
    void CacheDirectoryPath(unsigned int directoryHandle, const char* path, int length);

    CHandlePool* backend;
    unsigned int rootDirectoryHandle;
    CHPFSFile* openFiles;
    HPPathCacheEntry* pathCache;
    unsigned int pathCacheCount;
};

// A packed directory record with a handle, flags, and a counted name.
struct HPDirectoryEntry
{

    unsigned int handle;
    unsigned short flags;
    unsigned short nameLength;
    char name[252];
};

// The directory buffer and current name exposed by file enumeration.
struct HPFileSearchState
{

    CHPFS* fileService;
    unsigned int bufferSize;
    char* buffer;
    unsigned int attributes;
    char* currentName;
};

// A directory record with a handle, flags, and variable length payload.
struct HPDirectoryRecord
{

    unsigned int handle;
    unsigned short flags;
    unsigned short payloadLength;
    char payload[252];
};

// Directory enumeration state owning a memory pool allocation.
struct HPDirectorySearch
{

    CHPFS* fileService;
    unsigned int bufferSize;
    void* allocation;
};
#pragma pack(pop)

extern const char* g_variantSelectionError;
extern const char* g_rleMappingError;
extern const char* g_chpfsFileClassName;
extern const char* g_chpfsClassName;
extern const char* g_chpFileClassName;
