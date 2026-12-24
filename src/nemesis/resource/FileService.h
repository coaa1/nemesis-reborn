#pragma once
#include "base/HandlePool.h"
#include "base/Object.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "resource/HandleObject.h"

class CFile;
class CFileHandlePool;
class CFileService;
struct DialogFileSearch;
struct FileServiceRegistryEntry;
class IniConfiguration;
struct PoolFreeExtent;
struct PoolLockedBlock;

#pragma pack(push, 2)
// A free file range, with an unbounded final range.
struct PoolFreeExtent
{

    unsigned int offset;
    unsigned int size;
};

// A buffered allocation and its reference count.
struct PoolLockedBlock
{

    unsigned int handle;
    void* data;
    unsigned int references;
    unsigned int size;
};

class CFileHandlePool : public CHandlePool, virtual public CObject
{
public:
    virtual ~CFileHandlePool();
    virtual unsigned int Allocate(unsigned int size);
    virtual unsigned int Reallocate(unsigned int handle, unsigned int size);
    virtual void Free(unsigned int handle);
    virtual void* Lock(unsigned int handle);
    virtual void Unlock(unsigned int handle, int flags);
    virtual void* ResolveHandle(unsigned int handle);
    virtual unsigned int FindHandle(const void* buffer);
    virtual unsigned int GetSize(unsigned int handle);
    virtual const char* Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size);
    virtual const char* Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size);
    virtual const char* CompactStep();
    virtual const char* Flush();
    virtual void SetHeaderAllocation(unsigned int allocation);
    virtual unsigned int GetHeaderAllocation();
    virtual int RestartCompaction();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CFileHandlePool();
    const char* Open(CFile* file, const char* (__cdecl *relocationCallback)(unsigned int, unsigned int, void*), unsigned int (__cdecl *transform)(unsigned int, void*), int readOnly);
    void AddFreeRange(unsigned int start, unsigned int length);
    const char* CollectAllocationBatch(unsigned int startOffset, unsigned int* offsets, unsigned int* count, unsigned int capacity, unsigned int* bytesUsed, unsigned int byteLimit, const unsigned int* endOffset);
    const char* RelocateAllocationBatch(PoolFreeExtent* freeRange, unsigned int sourceOffset, unsigned int byteCount, const unsigned int* offsets, unsigned int count);
    const char* CollectConsecutiveHandleAllocations(unsigned int firstHandle, unsigned int* offsets, unsigned int* count, unsigned int capacity, unsigned int* bytesUsed, unsigned int byteLimit);
    const char* CompactHandleBatch(unsigned int offset, unsigned int* offsets, unsigned int capacity);

    CFile* backingFile;
    int readOnly;
    int metadataDirty;
    PoolFreeExtent* freeExtents;
    unsigned int freeExtentCapacity;
    unsigned int freeExtentCount;
    unsigned int dataStartOffset;
    unsigned int allocationGranularity;
    unsigned int allocationCount;
    unsigned int headerAllocation;
    unsigned int compactionHandleIndex;
    unsigned int compactionPosition;
    unsigned int lockedBlockCount;
    unsigned int lockedBlockCapacity;
    PoolLockedBlock* lockedBlocks;
};

class CFileService : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CFileService();
    virtual CFile* OpenFile(const char* filename, unsigned int flags, const char** error);
    virtual int Exists(const char* filename);
    virtual const char* DeleteFile(const char* filename);
    virtual const char* RenameFile(const char* sourceName, const char* destinationName);
    virtual const char* CreateDirectoryEntry(const char* parentPath, const char* name);
    virtual const char* RemoveDirectory(const char* parentPath, const char* name);
    virtual const char* FindFirst(void* searchState, const char* path);
    virtual const char* FindNext(void* searchState);
    virtual const char* FindClose(void* search);
    virtual const char* GetProperty(const char* filename, unsigned int propertyId, void* output);
    virtual const char* SetProperty(const char* filename, unsigned int propertyId, void* value);
    virtual unsigned int GetFileOffset(const char* filename, const char** error);
    CFileService();
};

// A file service registration containing its prefix, service and user data.
struct FileServiceRegistryEntry
{

    unsigned int service;
    char* prefix;
    CFileService* data;
};
#pragma pack(pop)

const char* DeleteDirectoryContents(const char* path, int removeDirectory, int recursive);
int InitializeFileServiceRegistry(unsigned short capacity);
int ShutdownFileServiceRegistry();
CFileService* MatchFileServicePrefix(char** input, unsigned short* length, unsigned short* entryIndex);
void RegisterFileService(const char* prefix, CFileService* service, unsigned int data);
CFileService* UnregisterFileService(const char* prefix);
CFile* OpenFileThroughMatchedService(const char* path, unsigned int flags, const char** error);
const char* DeleteFileThroughMatchedService(const char* path);
const char* RenameFileWithinMatchedService(const char* sourcePath, const char* destinationPath);
const char* FindFirstThroughMatchedService(DialogFileSearch* search, const char* path);
const char* FindNextThroughSearchOwner(DialogFileSearch* search);
const char* FindCloseThroughSearchOwner(DialogFileSearch* search);
const char* CreateDirectoryThroughMatchedService(const char* parentPath, const char* name);
const char* RemoveDirectoryThroughMatchedService(const char* parentPath, const char* name);
int CheckExistenceThroughMatchedService(char* path);
const char* DispatchMatchedServiceFirstFallbackOperation(char* path, unsigned int propertyId, void* output);
const char* DispatchMatchedServiceSecondFallbackOperation(char* path, unsigned int propertyId, void* value);
char* LoadFileToBuffer(const char* path, unsigned int unused, const char** error);
int DirectoryExists(const char* path);
const char* UnregisterFileServicesFromIniSection(IniConfiguration* config, char* section);
const char* RegisterFileServicesFromIniSection(IniConfiguration* config, char* section);
short TestHandleBeforeCompactionPosition(unsigned int handle, CFileHandlePool* pool, void* context);
void CreateDirectories(const char* path);

extern const char* g_outOfBoundsError;
extern const char* const kFileServiceClassNamePointer;
extern const char* g_fileOperationError;
extern const char* g_poolNotOpenError;
extern const char* g_invalidPoolFormatError;
extern char g_poolSignature[5];
extern char g_packServiceKind[5];
extern char g_multiServiceKind[6];
extern char g_transServiceKind[6];
extern unsigned int g_hpfsSignature;
extern const char* g_classNameCFileHandlePool;
extern void* g_fileRegistryMiddleAllocatedBuffer;
extern int g_fileRegistryClearedWorkspace;
extern void* g_fileRegistryLastAllocatedBuffer;
extern void* g_fileRegistryFirstAllocatedBuffer;
extern FileServiceRegistryEntry* g_fileServiceRegistry;
extern unsigned short g_fileServiceCount;
extern unsigned short g_fileServiceCapacity;
