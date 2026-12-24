#include "resource/FileService.h"

#include "base/Algorithms.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "base/ValueList.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptRegistry.h"
#include "game/NamedQuery.h"
#include "graphics/TextImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "resource/NativeFile.h"
#include "resource/PackFileSystem.h"
#include "resource/TranslatedFileSystem.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int RegistryBufferSize = 384;
const unsigned int RegistryWorkspaceSize = 8448;
const unsigned int PathLengthLimit = 1023;
const unsigned short MaximumPrefixLength = 65535;

bool NeedsCompactionRecovery(
    const PoolFreeExtent& extent, unsigned int position, unsigned int recordOffset, unsigned int allocationSize)
{
    return extent.offset > position ||
        (extent.size < allocationSize && recordOffset > extent.offset + extent.size);
}

const unsigned int kAllRemainingBytes = ~0u;
const unsigned int kUnboundedExtent = ~0u;
const unsigned int kInvalidCompactionIndex = ~0u;
const unsigned int kAllocationHeaderSize = sizeof(unsigned int);
const unsigned int kInitialCompactionPosition = 36;
const unsigned int kCompactionBatchCapacity = 64;
const unsigned int kCompactionByteLimit = 1024;
const unsigned int kFreeExtentGrowth = 32;

unsigned int AlignedAllocationSize(unsigned int size, unsigned int granularity)
{
    return ((granularity + size + kAllocationHeaderSize - 1) / granularity) * granularity;
}

const unsigned short kUnmatchedPrefixLength = 0xffff;

IniRecord* IniEntryFromWord(unsigned int entry)
{
    return reinterpret_cast<IniRecord*>(entry);
}

char* SkipServiceWhitespace(char* text)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    return text;
}

struct DirectoryPathStorage
{
    explicit DirectoryPathStorage(unsigned int size)
        : text(new char[size])
    {
    }

    ~DirectoryPathStorage()
    {
        delete[] text;
    }

    char* text;
};

const unsigned int kPoolSignatureSize = 4;

short CompareFileSignature(const void* signature, const void* expected)
{
    return CompareMemory(static_cast<const unsigned char*>(signature),
                         static_cast<const unsigned char*>(expected), kPoolSignatureSize);
}

char* SkipServiceKind(char* text, int length)
{
    text = SkipServiceWhitespace(text + length);
    if (*text == ',')
        text = SkipServiceWhitespace(text + 1);
    return text;
}

const char* HpfsServiceKind()
{
    return reinterpret_cast<const char*>(&g_hpfsSignature);
}

short CompareServiceKind(const char* kind, const char* text, int length)
{
    return CompareBytesIgnoreCase(reinterpret_cast<const unsigned char*>(kind),
                                  reinterpret_cast<const unsigned char*>(text), length);
}

const unsigned int kReadFileFlags = 0x41;
const unsigned int kDirectoryAttribute = 0x10;
const unsigned int kMinimumPayloadOffset = 4;
const unsigned int kOpenPoolFileFlags = 0xc3;

char* CopyServiceName(const char* name)
{
    int length = StringLength(name);
    char* copy = new char[length + 1];
    if (copy)
        CopyString(copy, name);
    return copy;
}

const char* RegisterHpfsService(char* path, char* name)
{
    const char* error = nullptr;
    char signature[kPoolSignatureSize];
    signature[0] = '\0';
    CFile* file = g_openFile(path, kOpenPoolFileFlags, &error);
    if (!file)
        return error;

    CHandlePool* resource = nullptr;
    file->Read(signature, kPoolSignatureSize, nullptr);
    if (CompareFileSignature(signature, HpfsServiceKind()) == 0)
    {
        CBFHP* pool = new CBFHP(nullptr, 1);
        resource = pool;
        if (pool)
            error = pool->Open(file);
        else
        {
            error = g_outOfMemoryError;
            delete file;
        }
    }
    else if (CompareFileSignature(signature, g_poolSignature) == 0)
    {
        CFileHandlePool* pool = new CFileHandlePool;
        if (pool)
        {
            error = pool->Open(file, nullptr, nullptr, 0);
            if (!error)
            {
                resource = new IndexedHandlePool(pool);
                if (!resource)
                    error = g_outOfMemoryError;
            }
            else
            {
                delete pool;
            }
        }
        else
        {
            error = g_outOfMemoryError;
            delete file;
        }
    }
    else
    {
        delete file;
    }

    if (error)
    {
        if (resource)
            delete resource;
        return error;
    }
    if (!resource)
        return nullptr;

    CHPFS* service = new CHPFS(resource);
    if (!service)
    {
        delete resource;
        return g_outOfMemoryError;
    }
    char* key = CopyServiceName(name);
    if (!key)
        return g_outOfMemoryError;
    RegisterFileService(key, service, 0);
    return nullptr;
}

const char* RegisterTranslatedService(char* path, char* name)
{
    unsigned short prefixLength = kUnmatchedPrefixLength;
    unsigned short entryIndex = 0;
    CFileService* source = MatchFileServicePrefix(&path, &prefixLength, &entryIndex);
    if (!source)
        return g_iniKeyNotFoundError;

    char* key = CopyServiceName(name);
    if (!key)
        return g_outOfMemoryError;

    CTransFS* service = new CTransFS(path, source);
    RegisterFileService(key, service, 0);
    return nullptr;
}

const char* RegisterCompositeService(char* names, char* name)
{
    const char* error = nullptr;
    int length = StringLength(names);
    char* buffer = static_cast<char*>(GetMemoryPool()->Allocate(length + 1));
    ValueList* services = new ValueList(0);
    if (!services || !buffer)
    {
        error = g_outOfMemoryError;
        if (services)
            services->Destroy(1);
    }
    else
    {
        CopyString(buffer, names);
        char* item = buffer;
        while (*item)
        {
            char* next = FindStringCharacter(item, ',');
            if (next)
                *next++ = '\0';
            else
            {
                next = item;
                while (*next)
                    ++next;
            }
            unsigned short prefixLength = kUnmatchedPrefixLength;
            unsigned short entryIndex = 0;
            CFileService* source = MatchFileServicePrefix(&item, &prefixLength, &entryIndex);
            if (!source)
            {
                error = g_iniKeyNotFoundError;
                break;
            }
            services->Append(reinterpret_cast<unsigned int>(source));
            item = next;
        }
        char* key = CopyServiceName(name);
        if (!key)
        {
            error = g_outOfMemoryError;
            services->Destroy(1);
        }
        else
        {
            CompositeFileService* service = new CompositeFileService(services, 1);
            RegisterFileService(key, service, 0);
        }
    }

    if (buffer)
        GetMemoryPool()->Free(buffer);
    return error;
}

const char* RegisterConfiguredService(char* value, char* name)
{
    int length = StringLength(g_packServiceKind);
    char* cursor = SkipServiceWhitespace(value);
    if (CompareServiceKind(g_packServiceKind, cursor, length) == 0)
    {
        cursor = SkipServiceKind(cursor, length);
        CFile* file = g_openFile(cursor, kReadFileFlags, nullptr);
        return RegisterPackFileService(file, name);
    }

    length = StringLength(HpfsServiceKind());
    cursor = SkipServiceWhitespace(value);
    if (CompareServiceKind(HpfsServiceKind(), cursor, length) == 0)
        return RegisterHpfsService(SkipServiceKind(cursor, length), name);

    length = StringLength(g_transServiceKind);
    cursor = SkipServiceWhitespace(value);
    if (CompareServiceKind(g_transServiceKind, cursor, length) == 0)
        return RegisterTranslatedService(SkipServiceKind(cursor, length), name);

    length = StringLength(g_multiServiceKind);
    cursor = SkipServiceWhitespace(value);
    if (CompareServiceKind(g_multiServiceKind, cursor, length) == 0)
        return RegisterCompositeService(SkipServiceKind(cursor, length), name);

    return nullptr;
}

const unsigned int PoolMagic = 0x4c4f4f50;
const unsigned int UnboundedExtent = ~0u;
const unsigned int AllocationHeaderSize = sizeof(unsigned int);
const unsigned int LockedBlockGrowth = 32;

struct FilePoolHeader
{
    unsigned int magic;
    unsigned int tableOffset;
    unsigned int extentCount;
    unsigned int allocationCount;
    unsigned int compactionHandleIndex;
    unsigned int compactionPosition;
    int defaultAllocationSize;
    unsigned int allocationGranularity;
    unsigned int headerAllocation;
};

unsigned int GetReservedSize(unsigned int size, unsigned int granularity)
{
    return ((granularity + size + AllocationHeaderSize - 1) / granularity) * granularity;
}

const unsigned int kUnboundedPoolExtent = ~0u;
const unsigned int kUseDefaultAllocationSize = ~0u;
const unsigned int kUnknownCompactionHandleIndex = ~0u;
const unsigned int kPoolSignature = 0x4c4f4f50;
const unsigned int kPoolCopyBufferSize = 0x8000;

struct FilePoolFreeExtentHeader
{
    unsigned int signature;
    unsigned int freeExtentTableOffset;
    unsigned int freeExtentCount;
    unsigned int allocationCount;
    unsigned int compactionHandleIndex;
    unsigned int compactionPosition;
    int defaultAllocationSize;
    unsigned int allocationGranularity;
    unsigned int headerAllocation;
};

void ReleaseFreeExtentStorage(PoolFreeExtent*& freeExtents)
{
    if (!freeExtents)
        return;

    GetMemoryPool()->Free(freeExtents);
    freeExtents = nullptr;
}

void RemoveFreeExtent(
    PoolFreeExtent* extents, unsigned int& count, int& metadataDirty, unsigned int index)
{
    metadataDirty = 1;
    --count;
    MoveMemory(&extents[index], &extents[index + 1], (count - index) * sizeof(PoolFreeExtent));
}

unsigned int RoundUpToGranularity(unsigned int size, unsigned int granularity)
{
    return (size + granularity - 1) / granularity * granularity;
}

// The last free extent is unbounded, so the search always ends.
PoolFreeExtent* FindExtentFrom(PoolFreeExtent* extents, unsigned int extentCount, unsigned int minimumOffset,
                                      unsigned int size)
{
    PoolFreeExtent* extent = extents;
    if (minimumOffset != 0)
        extent += BinarySearchOrInsertionIndex(extents, sizeof(PoolFreeExtent), extentCount, &minimumOffset,
                                               CompareUnsignedIntegers);
    while (extent->size < size)
        ++extent;
    return extent;
}
}

const char* DeleteDirectoryContents(const char* path, int removeDirectory, int recursive)
{
    DialogFileSearch search;
    char fullPath[1024];
    const unsigned int excludedAttributes = recursive ? 0 : FILE_ATTRIBUTE_DIRECTORY;
    unsigned int prefixLength = StringLength(path);
    const char* error = nullptr;
    if (prefixLength >= PathLengthLimit)
    {
        error = g_pathTooLongError;
        if (error)
            return error;
    }
    else
    {
        if (prefixLength != 0)
        {
            CopyMemory(fullPath, path, prefixLength);
            if (fullPath[prefixLength - 1] != '/')
                fullPath[prefixLength++] = '/';
        }
        const char* status = g_findFirst(&search, path);
        while (!status)
        {
            unsigned int nameLength = StringLength(search.filename);
            if (prefixLength + nameLength + 1 >= PathLengthLimit)
            {
                g_findClose(&search);
                error = g_pathTooLongError;
                break;
            }
            CopyMemory(fullPath + prefixLength, search.filename, nameLength + 1);
            if ((search.attributes & excludedAttributes) == 0)
            {
                if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
                    error = DeleteDirectoryContents(fullPath, 1, 1);
                else
                    error = g_deleteFile(fullPath);
                if (error)
                {
                    g_findClose(&search);
                    break;
                }
            }
            status = g_findNext(&search);
        }
        if (status)
            g_findClose(&search);
        if (error)
            return error;
    }
    if (!removeDirectory)
        return nullptr;
    const char* separator = FindLastStringCharacter(path, '/');
    const char* name = path;
    if (separator)
    {
        unsigned int parentLength = static_cast<unsigned int>(separator - path);
        if (parentLength != 0)
            CopyMemory(fullPath, path, parentLength);
        fullPath[parentLength] = '\0';
        name = separator + 1;
    }
    else
    {
        fullPath[0] = '\0';
    }
    return g_removeDirectory(fullPath, name);
}

int InitializeFileServiceRegistry(unsigned short capacity)
{
    g_fileServiceCapacity = capacity;
    unsigned int registrySize = capacity * sizeof(FileServiceRegistryEntry);
    g_fileServiceRegistry = static_cast<FileServiceRegistryEntry*>(GetMemoryPool()->Allocate(registrySize));
    FillMemory(g_fileServiceRegistry, 0, registrySize);
    FillMemory(&g_fileRegistryClearedWorkspace, 0, RegistryWorkspaceSize);
    g_fileRegistryFirstAllocatedBuffer = GetMemoryPool()->Allocate(RegistryBufferSize);
    g_fileRegistryMiddleAllocatedBuffer = GetMemoryPool()->Allocate(RegistryBufferSize);
    g_fileRegistryLastAllocatedBuffer = GetMemoryPool()->Allocate(RegistryBufferSize);
    FillMemory(g_fileRegistryFirstAllocatedBuffer, 0, RegistryBufferSize);
    FillMemory(g_fileRegistryMiddleAllocatedBuffer, 0, RegistryBufferSize);
    FillMemory(g_fileRegistryLastAllocatedBuffer, 0, RegistryBufferSize);
    return 0;
}

int ShutdownFileServiceRegistry()
{
    if (g_fileRegistryFirstAllocatedBuffer)
    {
        GetMemoryPool()->Free(g_fileRegistryFirstAllocatedBuffer);
        g_fileRegistryFirstAllocatedBuffer = nullptr;
    }
    if (g_fileRegistryMiddleAllocatedBuffer)
    {
        GetMemoryPool()->Free(g_fileRegistryMiddleAllocatedBuffer);
        g_fileRegistryMiddleAllocatedBuffer = nullptr;
    }
    if (g_fileRegistryLastAllocatedBuffer)
    {
        GetMemoryPool()->Free(g_fileRegistryLastAllocatedBuffer);
        g_fileRegistryLastAllocatedBuffer = nullptr;
    }
    for (unsigned short index = 0; index < g_fileServiceCount; ++index)
    {
        if (g_fileServiceRegistry[index].data)
        {
            delete g_fileServiceRegistry[index].data;
            g_fileServiceRegistry[index].data = nullptr;
        }
    }
    if (g_fileServiceRegistry)
    {
        GetMemoryPool()->Free(g_fileServiceRegistry);
        g_fileServiceRegistry = nullptr;
    }
    return 0;
}

CFileService* MatchFileServicePrefix(char** input, unsigned short* length, unsigned short* entryIndex)
{
    unsigned short bestIndex = *entryIndex;
    short bestLength = -1;
    for (unsigned short index = bestIndex; index < g_fileServiceCount; ++index)
    {
        short candidateLength = static_cast<short>(StringLength(g_fileServiceRegistry[index].prefix));
        if (candidateLength != 0 &&
            CompareBytesIgnoreCase(reinterpret_cast<const unsigned char*>(g_fileServiceRegistry[index].prefix),
                                   reinterpret_cast<const unsigned char*>(*input), candidateLength) != 0)
            continue;
        if (bestLength >= candidateLength)
            continue;
        if (candidateLength > static_cast<int>(*length))
            break;
        bestLength = candidateLength;
        bestIndex = index;
    }
    *entryIndex = bestIndex;
    if (bestLength == -1)
        return nullptr;
    *input += bestLength;
    *length = static_cast<unsigned short>(bestLength);
    return g_fileServiceRegistry[bestIndex].data;
}

void RegisterFileService(const char* prefix, CFileService* service, unsigned int data)
{
    unsigned short insertionIndex = g_fileServiceCount;
    for (unsigned short index = 0; index < g_fileServiceCount; ++index)
    {
        if (CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(prefix),
                                          reinterpret_cast<const unsigned char*>(g_fileServiceRegistry[index].prefix)) < 0)
        {
            MoveMemory(&g_fileServiceRegistry[index + 1], &g_fileServiceRegistry[index],
                       (g_fileServiceCount - index) * sizeof(FileServiceRegistryEntry));
            insertionIndex = index;
            break;
        }
    }
    g_fileServiceRegistry[insertionIndex].prefix = const_cast<char*>(prefix);
    g_fileServiceRegistry[insertionIndex].data = service;
    g_fileServiceRegistry[insertionIndex].service = data;
    ++g_fileServiceCount;
}

CFileService* UnregisterFileService(const char* prefix)
{
    unsigned short index = 0;
    unsigned short length = MaximumPrefixLength;
    char* remainingPrefix = const_cast<char*>(prefix);
    CFileService* service = MatchFileServicePrefix(&remainingPrefix, &length, &index);
    if (!service || *remainingPrefix != '\0')
        return nullptr;
    MoveMemory(&g_fileServiceRegistry[index], &g_fileServiceRegistry[index + 1],
               (g_fileServiceCount - index) * sizeof(FileServiceRegistryEntry));
    --g_fileServiceCount;
    return service;
}

const char* CFileService::GetClassName()
{
    return kFileServiceClassNamePointer;
}

void* CFileService::CastTo(const char* className)
{
    if (className == kFileServiceClassNamePointer)
        return this;
    return CObject::CastTo(className);
}

unsigned int CFileService::GetFileOffset(const char* filename, const char** error)
{
    if (error)
        *error = nullptr;
    return 0;
}

CFileService::CFileService()
{
}

CFileService::~CFileService()
{
}

const char* CFileService::GetProperty(const char* filename, unsigned int propertyId, void* output)
{
    return g_missingScriptValueSerializerError;
}

CFile* OpenFileThroughMatchedService(const char* path, unsigned int flags, const char** error)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    char* pathCursor = const_cast<char*>(path);
    CFileService* service = MatchFileServicePrefix(&pathCursor, &length, &index);
    path = pathCursor;
    if (!service)
        return nullptr;
    return service->OpenFile(path, flags, error);
}

const char* DeleteFileThroughMatchedService(const char* path)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    char* pathCursor = const_cast<char*>(path);
    CFileService* service = MatchFileServicePrefix(&pathCursor, &length, &index);
    path = pathCursor;
    if (!service)
        return g_fileOperationError;
    return service->DeleteFile(path);
}

const char* RenameFileWithinMatchedService(const char* sourcePath, const char* destinationPath)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    char* sourcePathCursor = const_cast<char*>(sourcePath);
    CFileService* sourceService = MatchFileServicePrefix(&sourcePathCursor, &length, &index);
    sourcePath = sourcePathCursor;
    length = MaximumPrefixLength;
    index = 0;
    char* destinationPathCursor = const_cast<char*>(destinationPath);
    CFileService* destinationService = MatchFileServicePrefix(&destinationPathCursor, &length, &index);
    destinationPath = destinationPathCursor;
    if (sourceService && sourceService == destinationService)
        return sourceService->RenameFile(sourcePath, destinationPath);
    return g_missingScriptValueSerializerError;
}

const char* FindFirstThroughMatchedService(DialogFileSearch* search, const char* path)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    search->owner = nullptr;
    char* pathCursor = const_cast<char*>(path);
    CFileService* service = MatchFileServicePrefix(&pathCursor, &length, &index);
    path = pathCursor;
    if (!service)
        return g_fileOperationError;
    return service->FindFirst(search, path);
}

const char* FindNextThroughSearchOwner(DialogFileSearch* search)
{
    if (!search->owner)
        return g_fileOperationError;
    return search->owner->FindNext(search);
}

const char* FindCloseThroughSearchOwner(DialogFileSearch* search)
{
    if (!search->owner)
        return g_fileOperationError;
    return search->owner->FindClose(search);
}

const char* CreateDirectoryThroughMatchedService(const char* parentPath, const char* name)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    char* parentPathCursor = const_cast<char*>(parentPath);
    CFileService* service = MatchFileServicePrefix(&parentPathCursor, &length, &index);
    parentPath = parentPathCursor;
    if (!service)
        return g_fileOperationError;
    return service->CreateDirectoryEntry(parentPath, name);
}

const char* RemoveDirectoryThroughMatchedService(const char* parentPath, const char* name)
{
    unsigned short length = MaximumPrefixLength;
    unsigned short index = 0;
    char* parentPathCursor = const_cast<char*>(parentPath);
    CFileService* service = MatchFileServicePrefix(&parentPathCursor, &length, &index);
    parentPath = parentPathCursor;
    if (!service)
        return g_fileOperationError;
    return service->RemoveDirectory(parentPath, name);
}

int CheckExistenceThroughMatchedService(char* path)
{
    unsigned short prefixLength = kUnmatchedPrefixLength;
    unsigned short entryIndex = 0;
    CFileService* service = MatchFileServicePrefix(&path, &prefixLength, &entryIndex);
    return service ? service->Exists(path) : 0;
}

const char* DispatchMatchedServiceFirstFallbackOperation(char* path, unsigned int propertyId, void* output)
{
    unsigned short prefixLength = kUnmatchedPrefixLength;
    unsigned short entryIndex = 0;
    CFileService* service = MatchFileServicePrefix(&path, &prefixLength, &entryIndex);
    return service ? service->GetProperty(path, propertyId, output) : g_fileOperationError;
}

const char* DispatchMatchedServiceSecondFallbackOperation(char* path, unsigned int propertyId, void* value)
{
    unsigned short prefixLength = kUnmatchedPrefixLength;
    unsigned short entryIndex = 0;
    CFileService* service = MatchFileServicePrefix(&path, &prefixLength, &entryIndex);
    return service ? service->SetProperty(path, propertyId, value) : g_fileOperationError;
}

char* LoadFileToBuffer(const char* path, unsigned int unused, const char** error)
{
    const char* localError;
    const char** status = error ? error : &localError;
    CFile* file = g_openFile(path, kReadFileFlags, status);
    if (!file)
        return nullptr;

    unsigned int length = file->GetSize();
    CPtrPool* allocator = GetMemoryPool();
    char* buffer = static_cast<char*>(allocator->Allocate(length + 1));
    if (!buffer)
    {
        delete file;
        *status = g_outOfMemoryError;
        return nullptr;
    }

    *status = file->Read(buffer, length, nullptr);
    buffer[length] = '\0';
    delete file;
    if (*status)
    {
        GetMemoryPool()->Free(buffer);
        return nullptr;
    }
    return buffer;
}

int DirectoryExists(const char* path)
{
    DialogFileSearch search;
    char name[128];
    char directory[500];
    int length = StringLength(path);
    if (!length)
        return 1;

    MoveMemory(directory, path, length + 1);
    if (directory[length - 1] == '/')
        directory[--length] = '\0';
    if (!length)
        return 1;

    char* separator = FindLastStringCharacter(directory, '/');
    if (!separator)
    {
        CopyString(name, directory);
        directory[0] = '\0';
    }
    else
    {
        ++separator;
        CopyString(name, separator);
        *separator = '\0';
    }

    const char* error = g_findFirst(&search, directory);
    while (!error)
    {
        if ((search.attributes & kDirectoryAttribute) &&
            CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(search.filename),
                                          reinterpret_cast<const unsigned char*>(name)) == 0)
        {
            g_findClose(&search);
            return 1;
        }
        error = g_findNext(&search);
    }
    g_findClose(&search);
    return 0;
}

const char* UnregisterFileServicesFromIniSection(IniConfiguration* config, char* section)
{
    if (!config || !section)
        return g_invalidCompressionArgumentError;

    const char* error = nullptr;
    for (IniRecord* entry = IniEntryFromWord(config->FindSectionResultWord(section)); entry;
         entry = IniEntryFromWord(ReadOptionalRecordLeadingWord(entry)))
    {
        char* key = GetOptionalRecordKeyMember(entry);
        if (!key || !*key)
            continue;

        char* value = GetIniValueText(entry);
        int prefixLength = StringLength(g_packServiceKind);
        value = SkipServiceWhitespace(value);
        if (CompareBytesIgnoreCase(g_packServiceKind, value, prefixLength) == 0)
        {
            value = SkipServiceWhitespace(value + prefixLength);
            if (*value == ',')
                value = SkipServiceWhitespace(value + 1);
            UnregisterPackFileService(key);
            continue;
        }

        unsigned short matchedLength = kUnmatchedPrefixLength;
        unsigned short entryIndex = 0;
        section = key;
        CFileService* service = MatchFileServicePrefix(&section, &matchedLength, &entryIndex);
        if (!*section && service)
        {
            void* registrationData = g_fileServiceRegistry[entryIndex].data;
            delete UnregisterFileService(key);
            if (registrationData)
                ::operator delete(registrationData);
        }
        else if (g_iniKeyNotFoundError)
        {
            error = g_iniKeyNotFoundError;
        }
    }
    return error;
}

const char* RegisterFileServicesFromIniSection(IniConfiguration* config, char* section)
{
    if (!config || !section)
        return g_invalidCompressionArgumentError;

    const char* lastError = nullptr;
    for (IniRecord* entry = IniEntryFromWord(config->FindSectionResultWord(section)); entry;
         entry = IniEntryFromWord(ReadOptionalRecordLeadingWord(entry)))
    {
        char* name = GetOptionalRecordKeyMember(entry);
        if (!name || !*name)
            continue;

        char* value = GetIniValueText(entry);
        const char* error = RegisterConfiguredService(value, name);
        if (error)
            lastError = error;
    }
    return lastError;
}

const char* CFileHandlePool::GetClassName()
{
    return g_classNameCFileHandlePool;
}

void* CFileHandlePool::CastTo(const char* className)
{
    if (className == g_classNameCFileHandlePool)
        return this;
    return CHandlePool::CastTo(className);
}

CFileHandlePool::CFileHandlePool()
    : CHandlePool(0)
{
    backingFile = nullptr;
    metadataDirty = 0;
    freeExtents = nullptr;
    headerAllocation = 0;
    lastError = nullptr;
    lockedBlockCount = 0;
    lockedBlocks = nullptr;
    compactionHandleIndex = 0;
    readOnly = 1;
    compactionPosition = kInitialCompactionPosition;
}

CFileHandlePool::~CFileHandlePool()
{
    CFileHandlePool::Flush();
    if (freeExtents)
    {
        GetMemoryPool()->Free(freeExtents);
        freeExtents = nullptr;
    }
    if (backingFile)
    {
        delete backingFile;
        backingFile = nullptr;
    }
    for (unsigned int index = 0; index < lockedBlockCount; ++index)
    {
        if (lockedBlocks[index].data)
        {
            GetMemoryPool()->Free(lockedBlocks[index].data);
            lockedBlocks[index].data = nullptr;
        }
    }
    if (lockedBlocks)
    {
        GetMemoryPool()->Free(lockedBlocks);
        lockedBlocks = nullptr;
    }
}

const char* CFileHandlePool::Open(
    CFile* file,
    const char* (__cdecl *relocationCallback)(unsigned int, unsigned int, void*),
    unsigned int (__cdecl *transform)(unsigned int, void*), int openReadOnly)
{
    if (backingFile)
    {
        delete backingFile;
        backingFile = nullptr;
    }
    ReleaseFreeExtentStorage(freeExtents);
    if (!file)
        return g_invalidCompressionArgumentError;

    reservedValue = relocationCallback;
    handleTransform = transform;
    readOnly = openReadOnly;

    FilePoolFreeExtentHeader header;
    const char* error = file->ReadAt(&header, 0, sizeof(header), nullptr);
    if (error)
        return error;
    if (header.signature != kPoolSignature)
        return g_invalidPoolFormatError;

    freeExtentCount = header.freeExtentCount;
    allocationGranularity = header.allocationGranularity;
    freeExtentCapacity = ((allocationGranularity + freeExtentCount - 1) / allocationGranularity)
        * allocationGranularity;
    freeExtents = static_cast<PoolFreeExtent*>(GetMemoryPool()->Allocate(
        freeExtentCapacity * sizeof(PoolFreeExtent)));
    if (!freeExtents)
        return g_outOfMemoryError;

    error = file->ReadAt(freeExtents, header.freeExtentTableOffset,
                         freeExtentCount * sizeof(PoolFreeExtent), nullptr);
    if (error)
    {
        ReleaseFreeExtentStorage(freeExtents);
        return error;
    }
    if (freeExtents[freeExtentCount - 1].size != kUnboundedPoolExtent)
    {
        ReleaseFreeExtentStorage(freeExtents);
        return g_variantSelectionError;
    }

    headerAllocation = header.headerAllocation;
    defaultAllocationSize = header.defaultAllocationSize;
    compactionPosition = header.compactionPosition;
    dataStartOffset = sizeof(FilePoolFreeExtentHeader);
    allocationCount = header.allocationCount;
    compactionHandleIndex = header.compactionHandleIndex;
    lockedBlockCount = 0;
    lockedBlockCapacity = 0;
    lockedBlocks = nullptr;
    backingFile = file;
    metadataDirty = 1;
    return nullptr;
}

const char* CFileHandlePool::Flush()
{
    if (!backingFile || !metadataDirty || readOnly)
        return nullptr;
    FilePoolHeader header;
    header.magic = PoolMagic;
    header.extentCount = freeExtentCount;
    header.allocationCount = allocationCount;
    header.compactionHandleIndex = compactionHandleIndex;
    header.compactionPosition = compactionPosition;
    header.defaultAllocationSize = defaultAllocationSize;
    header.allocationGranularity = allocationGranularity;
    header.headerAllocation = headerAllocation;
    unsigned int extentIndex = 0;
    while (freeExtents[extentIndex].size < freeExtentCount * sizeof(PoolFreeExtent))
        ++extentIndex;
    header.tableOffset = freeExtents[extentIndex].offset;
    const char* error = backingFile->WriteAt(&header, 0, sizeof(header), nullptr);
    if (error)
        return error;
    error = backingFile->WriteAt(freeExtents, header.tableOffset,
        freeExtentCount * sizeof(PoolFreeExtent), nullptr);
    if (error)
        return error;
    unsigned int endOffset = freeExtents[extentIndex].size == UnboundedExtent
        ? freeExtents[extentIndex].offset + freeExtentCount * sizeof(PoolFreeExtent)
        : freeExtents[freeExtentCount - 1].offset;
    backingFile->Seek(endOffset, 0);
    error = backingFile->TruncateAtPosition();
    if (error)
        return error;
    metadataDirty = 0;
    return nullptr;
}

unsigned int CFileHandlePool::Allocate(unsigned int size)
{
    if (!backingFile || readOnly)
        return 0;
    metadataDirty = 1;
    if (size == UnboundedExtent)
        size = defaultAllocationSize;
    unsigned int reservedSize = GetReservedSize(size, allocationGranularity);
    unsigned int extentIndex = 0;
    while (freeExtents[extentIndex].size < reservedSize)
        ++extentIndex;
    PoolFreeExtent& extent = freeExtents[extentIndex];
    if (extent.size == UnboundedExtent)
    {
        lastError = backingFile->WriteAt(&size, extent.offset + reservedSize - 1, 1, nullptr);
        if (lastError)
            return 0;
    }
    unsigned int storedSize = size;
    lastError = backingFile->WriteAt(&storedSize, extent.offset, AllocationHeaderSize, nullptr);
    if (lastError)
        return 0;
    unsigned int handle = extent.offset + AllocationHeaderSize;
    if (extent.size > reservedSize)
    {
        extent.offset += reservedSize;
        if (extent.size != UnboundedExtent)
            extent.size -= reservedSize;
    }
    else
    {
        metadataDirty = 1;
        --freeExtentCount;
        MoveMemory(&freeExtents[extentIndex], &freeExtents[extentIndex + 1],
            (freeExtentCount - extentIndex) * sizeof(PoolFreeExtent));
    }
    ++allocationCount;
    RestartCompaction();
    return handle;
}

unsigned int CFileHandlePool::Reallocate(unsigned int handle, unsigned int size)
{
    if (!backingFile || readOnly)
        return 0;

    metadataDirty = 1;
    if (size == kUseDefaultAllocationSize)
        size = defaultAllocationSize;

    unsigned int headerOffset = handle - kAllocationHeaderSize;
    unsigned int oldSize;
    lastError = backingFile->ReadAt(&oldSize, headerOffset, sizeof(oldSize), nullptr);
    if (lastError)
        return 0;
    if (oldSize == size)
        return handle;

    unsigned int oldExtent = AlignedAllocationSize(oldSize, allocationGranularity);
    unsigned int newExtent = AlignedAllocationSize(size, allocationGranularity);
    if (newExtent != oldExtent && headerOffset < compactionPosition)
    {
        compactionPosition = headerOffset;
        if (oldExtent + headerOffset == headerOffset && compactionHandleIndex != kUnknownCompactionHandleIndex)
            --compactionHandleIndex;
        else
            compactionHandleIndex = kUnknownCompactionHandleIndex;
    }

    if (newExtent <= oldExtent)
    {
        lastError = backingFile->WriteAt(&size, headerOffset, sizeof(size), nullptr);
        if (lastError)
            return 0;
        if (newExtent < oldExtent)
            AddFreeRange(newExtent + headerOffset, oldExtent - newExtent);
        return handle;
    }

    unsigned int followingOffset = oldExtent + headerOffset;
    int freeExtentIndex = BinarySearchOrInsertionIndex(freeExtents, sizeof(PoolFreeExtent), freeExtentCount,
                                                      &followingOffset, CompareUnsignedIntegers);
    PoolFreeExtent& freeRange = freeExtents[freeExtentIndex];
    unsigned int growth = newExtent - oldExtent;
    if (freeRange.offset == followingOffset && freeRange.size >= growth)
    {
        lastError = backingFile->WriteAt(&size, headerOffset, sizeof(size), nullptr);
        if (lastError)
            return 0;
        if (freeRange.size == growth)
        {
            RemoveFreeExtent(freeExtents, freeExtentCount, metadataDirty, freeExtentIndex);
        }
        else
        {
            freeRange.offset += growth;
            if (freeRange.size != kUnboundedPoolExtent)
                freeRange.size = freeRange.size - newExtent + oldExtent;
        }
        return handle;
    }

    unsigned int replacement = Allocate(size);
    if (!replacement || lastError)
        return 0;

    if (reservedValue)
        lastError = reservedValue(handle, replacement, handleTransformContext);
    if (lastError)
    {
        Free(replacement);
        return 0;
    }

    lastError = backingFile->CopyRange(
        replacement, handle, oldExtent - kAllocationHeaderSize, kPoolCopyBufferSize, nullptr);
    if (lastError)
    {
        Free(replacement);
        return 0;
    }

    Free(handle);
    return replacement;
}

void CFileHandlePool::Free(unsigned int handle)
{
    if (!backingFile)
        return;
    unsigned int headerOffset = handle - AllocationHeaderSize;
    metadataDirty = 1;
    lastError = backingFile->ReadAt(&handle, headerOffset, AllocationHeaderSize, nullptr);
    if (!lastError)
    {
        --allocationCount;
        AddFreeRange(headerOffset, GetReservedSize(handle, allocationGranularity));
    }
}

void* CFileHandlePool::Lock(unsigned int handle)
{
    if (!backingFile)
        return nullptr;
    unsigned int size = 0;
    for (; size < lockedBlockCount; ++size)
    {
        if (lockedBlocks[size].handle == handle)
        {
            ++lockedBlocks[size].references;
            return lockedBlocks[size].data;
        }
    }
    if (lockedBlockCount >= lockedBlockCapacity)
    {
        lockedBlockCapacity += LockedBlockGrowth;
        void* storage = lockedBlocks
            ? GetMemoryPool()->Reallocate(lockedBlocks, allocationCount * sizeof(PoolLockedBlock))
            : GetMemoryPool()->Allocate(lockedBlockCapacity * sizeof(PoolLockedBlock));
        if (!storage)
        {
            allocationCount -= LockedBlockGrowth;
            return nullptr;
        }
        lockedBlocks = static_cast<PoolLockedBlock*>(storage);
    }
    lastError = backingFile->ReadAt(&size, handle - AllocationHeaderSize, AllocationHeaderSize, nullptr);
    if (lastError)
        return nullptr;
    lockedBlocks[lockedBlockCount].data = GetMemoryPool()->Allocate(size);
    if (!lockedBlocks[lockedBlockCount].data)
        return nullptr;
    lastError = backingFile->ReadAt(lockedBlocks[lockedBlockCount].data, handle, size, nullptr);
    if (lastError)
    {
        GetMemoryPool()->Free(lockedBlocks[lockedBlockCount].data);
        return nullptr;
    }
    lockedBlocks[lockedBlockCount].size = size;
    lockedBlocks[lockedBlockCount].handle = handle;
    lockedBlocks[lockedBlockCount].references = 1;
    void* data = lockedBlocks[lockedBlockCount].data;
    ++lockedBlockCount;
    return data;
}

void CFileHandlePool::Unlock(unsigned int handle, int flags)
{
    for (unsigned int index = 0; index < lockedBlockCount; ++index)
    {
        PoolLockedBlock& block = lockedBlocks[index];
        if (block.handle != handle)
            continue;
        if (--block.references)
            return;
        if (!readOnly)
        {
            lastError = backingFile->WriteAt(block.data, block.handle, block.size, nullptr);
            GetMemoryPool()->Free(lockedBlocks[index].data);
        }
        --lockedBlockCount;
        lockedBlocks[index] = lockedBlocks[lockedBlockCount];
        if (lockedBlockCapacity - lockedBlockCount < LockedBlockGrowth * 2)
            return;
        unsigned int capacity = (lockedBlockCount + LockedBlockGrowth) & ~(LockedBlockGrowth - 1);
        PoolLockedBlock* storage = static_cast<PoolLockedBlock*>(
            GetMemoryPool()->Reallocate(lockedBlocks, capacity * sizeof(PoolLockedBlock)));
        if (storage)
        {
            lockedBlockCapacity = capacity;
            lockedBlocks = storage;
        }
        return;
    }
    lastError = g_iniKeyNotFoundError;
}

void* CFileHandlePool::ResolveHandle(unsigned int handle)
{
    if (backingFile)
    {
        for (unsigned int index = 0; index < lockedBlockCount; ++index)
        {
            if (lockedBlocks[index].handle == handle)
                return lockedBlocks[index].data;
        }
    }
    return nullptr;
}

unsigned int CFileHandlePool::FindHandle(const void* buffer)
{
    if (backingFile)
    {
        for (unsigned int index = 0; index < lockedBlockCount; ++index)
        {
            if (lockedBlocks[index].data == buffer)
                return lockedBlocks[index].handle;
        }
    }
    return 0;
}

unsigned int CFileHandlePool::GetSize(unsigned int handle)
{
    if (!backingFile)
        return 0;
    unsigned int size = 0;
    for (; size < lockedBlockCount; ++size)
    {
        if (lockedBlocks[size].handle == handle)
            return lockedBlocks[size].size;
    }
    lastError = backingFile->ReadAt(&size, handle - AllocationHeaderSize, AllocationHeaderSize, nullptr);
    return lastError ? 0 : size;
}

const char* CFileHandlePool::Read(unsigned int handle, void* destination, unsigned int offset, unsigned int size)
{
    if (!backingFile)
        return g_poolNotOpenError;
    for (unsigned int index = 0; index < lockedBlockCount; ++index)
    {
        const PoolLockedBlock& block = lockedBlocks[index];
        if (block.handle != handle)
            continue;
        if (offset > block.size)
            return g_outOfBoundsError;
        const char* error = nullptr;
        if (size == kAllRemainingBytes)
            size = block.size - offset;
        else if (offset + size > block.size)
        {
            size = block.size - offset;
            error = g_outOfBoundsError;
        }
        CopyMemory(destination, static_cast<const unsigned char*>(block.data) + offset, size);
        return error;
    }
    if (size == kAllRemainingBytes)
    {
        const char* error = backingFile->ReadAt(&size, handle - kAllocationHeaderSize,
                                              kAllocationHeaderSize, nullptr);
        if (error)
            return error;
        if (offset > size)
            return g_outOfBoundsError;
        size -= offset;
    }
    return backingFile->ReadAt(destination, handle + offset, size, nullptr);
}

const char* CFileHandlePool::Write(unsigned int handle, const void* source, unsigned int offset, unsigned int size)
{
    if (size == 0)
        return nullptr;
    if (!backingFile)
        return g_poolNotOpenError;
    if (readOnly)
        return g_readOnlyError;
    for (unsigned int index = 0; index < lockedBlockCount; ++index)
    {
        PoolLockedBlock& block = lockedBlocks[index];
        if (block.handle != handle)
            continue;
        if (offset > block.size)
            return g_outOfBoundsError;
        const char* error = nullptr;
        if (size == kAllRemainingBytes)
            size = block.size - offset;
        else if (offset + size > block.size)
        {
            size = block.size - offset;
            error = g_outOfBoundsError;
        }
        CopyMemory(static_cast<unsigned char*>(block.data) + offset, source, size);
        return error;
    }
    if (size == kAllRemainingBytes)
    {
        const char* error = backingFile->ReadAt(&size, handle - kAllocationHeaderSize,
                                              kAllocationHeaderSize, nullptr);
        if (error)
            return error;
        if (offset > size)
            return g_outOfBoundsError;
        size -= offset;
    }
    return backingFile->WriteAt(source, handle + offset, size, nullptr);
}

void CFileHandlePool::SetHeaderAllocation(unsigned int allocation)
{
    if (!readOnly && headerAllocation != allocation)
    {
        headerAllocation = allocation;
        metadataDirty = 1;
    }
}

unsigned int CFileHandlePool::GetHeaderAllocation()
{
    return headerAllocation;
}

int CFileHandlePool::RestartCompaction()
{
    compactionHandleIndex = 0;
    compactionPosition = kInitialCompactionPosition;
    metadataDirty = 1;
    return 0;
}

const char* CFileHandlePool::CompactStep()
{
    if (readOnly || allocationCount == 0)
        return g_poolCompactionComplete;
    metadataDirty = 1;
    if (!handleTransform)
        compactionHandleIndex = kInvalidCompactionIndex;
    else if (compactionHandleIndex == kInvalidCompactionIndex)
        compactionHandleIndex = BinarySearchIndicesOrInsertionIndex(
            allocationCount, this, TestHandleBeforeCompactionPosition, handleTransformContext);

    unsigned int* offsets = static_cast<unsigned int*>(
        GetMemoryPool()->Allocate(kCompactionBatchCapacity * sizeof(unsigned int)));
    if (!offsets)
        return g_outOfMemoryError;

    const char* error;
    unsigned int handle = 0;
    if (compactionHandleIndex != kInvalidCompactionIndex)
    {
        handle = handleTransform(compactionHandleIndex, handleTransformContext);
        offsets[0] = handle;
    }
    if (handle)
        error = CompactHandleBatch(handle, offsets, kCompactionBatchCapacity);
    else if (freeExtentCount <= 1)
        error = g_poolCompactionComplete;
    else
    {
        unsigned int count;
        unsigned int bytesUsed;
        error = CollectAllocationBatch(freeExtents[0].offset + freeExtents[0].size,
                                       offsets, &count, kCompactionBatchCapacity,
                                       &bytesUsed, kCompactionByteLimit, nullptr);
        if (!error)
            error = RelocateAllocationBatch(&freeExtents[0], freeExtents[0].offset + freeExtents[0].size,
                                            bytesUsed, offsets, count);
    }
    GetMemoryPool()->Free(offsets);
    return error;
}

void CFileHandlePool::AddFreeRange(unsigned int start, unsigned int length)
{
    metadataDirty = 1;
    if (start < compactionPosition)
    {
        compactionPosition = start;
        if (start + length == start && compactionHandleIndex != kInvalidCompactionIndex)
            --compactionHandleIndex;
        else
            compactionHandleIndex = kInvalidCompactionIndex;
    }
    int index = BinarySearchOrInsertionIndex(
        freeExtents, sizeof(PoolFreeExtent), freeExtentCount, &start, CompareUnsignedIntegers);
    PoolFreeExtent* position = &freeExtents[index];
    if (start + length != position->offset)
    {
        if (position <= freeExtents || position[-1].offset + position[-1].size != start)
        {
            if (freeExtentCount >= freeExtentCapacity)
            {
                freeExtentCapacity += kFreeExtentGrowth;
                PoolFreeExtent* replacement = static_cast<PoolFreeExtent*>(GetMemoryPool()->Reallocate(
                    freeExtents, freeExtentCapacity * sizeof(PoolFreeExtent) + 
                    kFreeExtentGrowth * sizeof(PoolFreeExtent)));
                if (!replacement)
                {
                    lastError = g_errorHandleReallocationFailed;
                    return;
                }
                freeExtentCapacity += kFreeExtentGrowth;
                position = &replacement[position - freeExtents];
                freeExtents = replacement;
            }
            MoveMemory(position + 1, position, (freeExtents + freeExtentCount - position) * sizeof(PoolFreeExtent));
            ++freeExtentCount;
            position->offset = start;
            position->size = length;
            return;
        }
        position[-1].size += length;
    }
    else
    {
        position->offset = start;
        if (position->size != kUnboundedExtent)
            position->size += length;
    }
    if (position != freeExtents && position[-1].offset + position[-1].size == position->offset)
    {
        if (position->size != kUnboundedExtent)
        {
            position[-1].size += position->size;
            metadataDirty = 1;
            --freeExtentCount;
            MoveMemory(position, position + 1, (freeExtents + freeExtentCount - position) * sizeof(PoolFreeExtent));
        }
        else
        {
            position[-1].size = kUnboundedExtent;
            --freeExtentCount;
        }
    }
}

short TestHandleBeforeCompactionPosition(unsigned int handle, CFileHandlePool* pool, void* context)
{
    unsigned int offset = pool->handleTransform(handle, context);
    return offset >= kMinimumPayloadOffset && offset < pool->compactionPosition ? 1 : -1;
}

const char* CFileHandlePool::CollectAllocationBatch(
    unsigned int startOffset, unsigned int* offsets, unsigned int* count, unsigned int capacity,
    unsigned int* bytesUsed, unsigned int byteLimit, const unsigned int* endOffset)
{
    unsigned int headerSize = startOffset;
    int index = BinarySearchOrInsertionIndex(
        freeExtents, sizeof(PoolFreeExtent), freeExtentCount, &headerSize, CompareUnsignedIntegers);
    unsigned int end = freeExtents[index].offset;
    if (endOffset && end > *endOffset - kAllocationHeaderSize)
        end = *endOffset - kAllocationHeaderSize;
    *bytesUsed = 0;
    *count = 0;
    while (*count < capacity)
    {
        if (*bytesUsed >= byteLimit)
            return nullptr;
        unsigned int position = *bytesUsed + startOffset;
        if (position >= end)
            return nullptr;
        const char* error = backingFile->ReadAt(&headerSize, position, kAllocationHeaderSize, nullptr);
        if (error)
            return error;
        headerSize = AlignedAllocationSize(headerSize, allocationGranularity);
        if (headerSize + *bytesUsed > byteLimit && *count != 0)
            return nullptr;
        offsets[*count] = *bytesUsed + startOffset + kAllocationHeaderSize;
        *bytesUsed += headerSize;
        ++*count;
    }
    return nullptr;
}

const char* CFileHandlePool::RelocateAllocationBatch(
    PoolFreeExtent* freeRange, unsigned int sourceOffset, unsigned int byteCount,
    const unsigned int* offsets, unsigned int count)
{
    if (reservedValue)
    {
        for (unsigned int completed = 0; completed < count; ++completed)
        {
            unsigned int handle = offsets[completed];
            const char* error = reservedValue(
                handle, freeRange->offset - sourceOffset + handle, handleTransformContext);
            if (!error)
                continue;

            while (completed)
            {
                handle = offsets[--completed];
                reservedValue(freeRange->offset - sourceOffset + handle, handle, handleTransformContext);
            }
            return error;
        }
    }

    const char* error = backingFile->CopyRange(
        freeRange->offset, sourceOffset, byteCount, kPoolCopyBufferSize, nullptr);
    if (error)
    {
        for (unsigned int index = 0; index < count; ++index)
        {
            unsigned int handle = offsets[index];
            reservedValue(freeRange->offset - sourceOffset + handle, handle, handleTransformContext);
        }
        return error;
    }

    unsigned int length = freeRange->size;
    unsigned int start = freeRange->offset;
    unsigned int rangeIndex = freeRange - freeExtents;
    freeRange->offset = start + byteCount;
    if (start + length == sourceOffset)
    {
        PoolFreeExtent& next = freeExtents[rangeIndex + 1];
        if (freeRange->offset + length != next.offset)
            return nullptr;

        if (next.size == kUnboundedPoolExtent)
        {
            freeRange->size = kUnboundedPoolExtent;
            --freeExtentCount;
            return nullptr;
        }

        freeRange->size = length + next.size;
        RemoveFreeExtent(freeExtents, freeExtentCount, metadataDirty, rangeIndex + 1);
        return nullptr;
    }

    if (length != kUnboundedPoolExtent)
        freeRange->size = length - byteCount;
    if (!freeRange->size)
    {
        RemoveFreeExtent(freeExtents, freeExtentCount, metadataDirty, rangeIndex);
    }
    AddFreeRange(sourceOffset, byteCount);
    return nullptr;
}

const char* CFileHandlePool::CollectConsecutiveHandleAllocations(
    unsigned int firstHandle, unsigned int* offsets, unsigned int* count, unsigned int capacity,
    unsigned int* bytesUsed, unsigned int byteLimit)
{
    unsigned int base = offsets[0] - kAllocationHeaderSize;
    int rangeIndex = BinarySearchOrInsertionIndex(
        freeExtents, sizeof(PoolFreeExtent), freeExtentCount, &base, CompareUnsignedIntegers);
    unsigned int boundary = freeExtents[rangeIndex].offset;
    unsigned int recordSize;
    while (*count < capacity)
    {
        if (*bytesUsed >= byteLimit || *bytesUsed + base >= boundary || *count + firstHandle >= allocationCount)
            return nullptr;
        if (handleTransform(*count + firstHandle, handleTransformContext) != *bytesUsed + base + kAllocationHeaderSize)
            return nullptr;
        const char* error = backingFile->ReadAt(&recordSize, *bytesUsed + base, kAllocationHeaderSize, nullptr);
        if (error)
            return error;
        recordSize = AlignedAllocationSize(recordSize, allocationGranularity);
        if (*bytesUsed + recordSize > byteLimit)
            return nullptr;
        offsets[*count] = *bytesUsed + base + kAllocationHeaderSize;
        *bytesUsed += recordSize;
        ++*count;
    }
    return nullptr;
}

const char* CFileHandlePool::CompactHandleBatch(unsigned int offset, unsigned int* offsets, unsigned int capacity)
{
    const unsigned int blockOffset = offset - kAllocationHeaderSize;
    unsigned int blockSize;
    const char* error = backingFile->ReadAt(&blockSize, blockOffset, kAllocationHeaderSize, nullptr);
    if (error)
        return error;

    unsigned int count;
    blockSize = RoundUpToGranularity(blockSize + kAllocationHeaderSize, allocationGranularity);
    if (blockOffset != compactionPosition
        && NeedsCompactionRecovery(*freeExtents, compactionPosition, blockOffset, blockSize))
    {
        const unsigned int obstacleOffset = freeExtents->offset > compactionPosition
            ? compactionPosition : freeExtents->offset + freeExtents->size;
        unsigned int obstacleSize;
        error = CollectAllocationBatch(obstacleOffset, offsets, &count, capacity, &obstacleSize,
                                       kCompactionByteLimit, &offset);
        if (error)
            return error;

        PoolFreeExtent* target = FindExtentFrom(freeExtents, freeExtentCount, compactionPosition + blockSize,
                                                obstacleSize);
        error = RelocateAllocationBatch(target, obstacleOffset, obstacleSize, offsets, count);
        if (error)
            return error;
    }

    if (blockOffset != compactionPosition
        && NeedsCompactionRecovery(*freeExtents, compactionPosition, blockOffset, blockSize))
        return nullptr;

    offsets[0] = offset;
    count = 1;
    error = CollectConsecutiveHandleAllocations(compactionHandleIndex, offsets, &count, capacity, &blockSize,
                                                stl::min(freeExtents->size, kCompactionByteLimit));
    if (blockOffset != compactionPosition)
        error = RelocateAllocationBatch(freeExtents, blockOffset, blockSize, offsets, count);
    if (error)
        return error;

    compactionHandleIndex += count;
    compactionPosition += blockSize;
    return nullptr;
}

const char* CFileService::DeleteFile(const char* filename)
{
    return g_missingScriptValueSerializerError;
}

void CreateDirectories(const char* path)
{
    unsigned int length = static_cast<unsigned int>(strlen(path));
    DirectoryPathStorage storage(length + 1);
    char* directory = storage.text;
    strcpy(directory, path);
    if (directory[length - 1] != '/')
    {
        directory[length + 1] = '\0';
        directory[length] = '/';
    }

    unsigned int separator = 0;
    while (directory[separator] && directory[separator] != '/')
        ++separator;
    while (directory[separator + 1])
    {
        unsigned int end = separator + 1;
        while (directory[end] != '/')
            ++end;
        directory[separator] = '\0';
        directory[end] = '\0';
        g_createDirectory(directory, directory + separator + 1);
        directory[separator] = '/';
        directory[end] = '/';
        separator = end;
    }
}
