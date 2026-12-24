#include "resource/TranslatedFileSystem.h"

#include "base/ValueList.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/NativeFile.h"

#include "stl/set.h"
#include "stl/string.h"

namespace
{
enum
{
    ArchiveExistencePathCapacity = 256,
    ArchiveExistenceSearchCapacity = 320,
    TranslatedExistencePathCapacity = 512
};
}

CompositeFileService::CompositeFileService(ValueList* fileServices, unsigned int ownsFileServices)
    : CFileService()
{
    if (fileServices)
    {
        providers = fileServices;
        ownsProviders = ownsFileServices;
    }
    else
    {
        providers = new ValueList(0);
        ownsProviders = 1;
    }
    searchProvider = nullptr;
    searchCursor = nullptr;
}

CFileService* CompositeFileService::GetFirstFileService()
{
    return reinterpret_cast<CFileService*>(providers->GetFirst());
}

CFileService* CompositeFileService::GetNextFileService()
{
    return reinterpret_cast<CFileService*>(providers->GetNext());
}

CFile* CompositeFileService::OpenFile(const char* filename, unsigned int flags, const char** error)
{
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        CFile* file = service->OpenFile(filename, flags, error);
        if (file)
            return file;
    }
    return nullptr;
}

int CompositeFileService::Exists(const char* filename)
{
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        if (service->Exists(filename))
            return 1;
    }
    return 0;
}

const char* CompositeFileService::DeleteFile(const char* filename)
{
    const char* error = filename;
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        error = service->DeleteFile(filename);
        if (!error)
            return nullptr;
    }
    return error;
}

const char* CompositeFileService::RenameFile(const char* sourceName, const char* destinationName)
{
    const char* error = destinationName;
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        error = service->RenameFile(sourceName, destinationName);
        if (!error)
            return nullptr;
    }
    return error;
}

const char* CompositeFileService::CreateDirectoryEntry(const char* parentPath, const char* name)
{
    const char* error = name;
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        error = service->CreateDirectoryEntry(parentPath, name);
        if (!error)
            return nullptr;
    }
    return error;
}

const char* CompositeFileService::RemoveDirectory(const char* parentPath, const char* name)
{
    const char* error = name;
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        error = service->RemoveDirectory(parentPath, name);
        if (!error)
            return nullptr;
    }
    return error;
}

// Compiler gap: not proven equal to the original (different: 268 of 269 trials agree. First difference: memory at 0x4: original leaves 0x00000000, rebuilt leaves 0x00000001). The game runs the original machine code for this function.
const char* CompositeFileService::FindFirst(void* searchState, const char* path)
{
    strcpy(searchPattern, path);
    CFileService* provider = GetFirstFileService();
    if (!provider)
        return path;

    for (;;)
    {
        const char* error = provider->FindFirst(searchState, path);
        if (!error)
            break;

        provider = GetNextFileService();
        if (!provider)
            return error;
    }

    DialogFileSearch& search = *static_cast<DialogFileSearch*>(searchState);
    searchProvider = provider;
    searchCursor = search.owner;
    search.owner = this;
    CaseInsensitiveFileNameOrder filenameOrder;
    seenFileNames = new stl::set<stl::string, CaseInsensitiveFileNameOrder>(filenameOrder);
    seenFileNames->insert(stl::string(search.filename));
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 269 of 271 trials agree. First difference: call #78 to 0070da00: stack argument 1 is 0xa0000000 in the original, 0xa0000 in the rebuilt). The game runs the original machine code for this function.
const char* CompositeFileService::FindNext(void* searchState)
{
    DialogFileSearch& search = *static_cast<DialogFileSearch*>(searchState);
    for (;;)
    {
        search.owner = searchCursor;
        const char* error = searchProvider->FindNext(searchState);
        if (error)
        {
            search.owner = searchCursor;
            searchProvider->FindClose(searchState);

            CFileService* provider = GetFirstFileService();
            while (provider && provider != searchProvider)
                provider = GetNextFileService();
            if (!provider)
            {
                searchCursor = nullptr;
                return g_errorNoMoreFiles;
            }

            provider = GetNextFileService();
            for (;;)
            {
                searchProvider = provider;
                if (!provider)
                {
                    searchCursor = nullptr;
                    return g_errorNoMoreFiles;
                }

                error = provider->FindFirst(searchState, searchPattern);
                if (!error)
                    break;
                provider = GetNextFileService();
            }
        }

        searchCursor = search.owner;
        search.owner = this;
        if (seenFileNames->find(search.filename) != seenFileNames->end())
            continue;

        seenFileNames->insert(stl::string(search.filename));
        return nullptr;
    }
}

const char* CompositeFileService::FindClose(void* search)
{
    const char* error = nullptr;
    if (searchProvider)
    {
        *static_cast<void**>(search) = searchCursor;
        error = searchProvider->FindClose(search);
    }
    searchProvider = nullptr;
    searchCursor = nullptr;
    delete seenFileNames;
    seenFileNames = nullptr;
    return error;
}

const char* CompositeFileService::GetProperty(const char* filename, unsigned int propertyId, void* output)
{
    const char* error = static_cast<const char*>(output);
    for (CFileService* service = GetFirstFileService(); service; service = GetNextFileService())
    {
        error = service->GetProperty(filename, propertyId, output);
        if (!error)
            return nullptr;
    }
    return error;
}

const char* CompositeFileService::SetProperty(const char* filename, unsigned int propertyId, void* value)
{
    CFileService* provider = GetFirstFileService();
    const char* error = static_cast<const char*>(value);
    for (; provider; provider = GetNextFileService())
    {
        error = provider->SetProperty(filename, propertyId, value);
        if (!error)
        {
            return nullptr;
        }
    }
    return error;
}

const char* CTransFS::GetClassName()
{
    return g_transFSClassName;
}

void* CTransFS::CastTo(const char* className)
{
    if (className == g_transFSClassName)
        return this;
    return CFileService::CastTo(className);
}

CFile* CTransFS::OpenFile(const char* filename, unsigned int flags, const char** error)
{
    char path[512];
    strcpy(path, pathPrefix);
    strcat(path, filename);
    return provider->OpenFile(path, flags, error);
}

int CTransFS::Exists(const char* filename)
{
    char path[TranslatedExistencePathCapacity];
    strcpy(path, pathPrefix);
    strcat(path, filename);
    return provider->Exists(path);
}

const char* CTransFS::DeleteFile(const char* filename)
{
    char path[512];
    strcpy(path, pathPrefix);
    strcat(path, filename);
    return provider->DeleteFile(path);
}

const char* CTransFS::RenameFile(const char* sourceName, const char* destinationName)
{
    char destinationPath[512];
    char sourcePath[512];
    strcpy(destinationPath, pathPrefix);
    strcat(destinationPath, destinationName);
    strcpy(sourcePath, pathPrefix);
    strcat(sourcePath, sourceName);
    return provider->RenameFile(sourcePath, destinationPath);
}

const char* CTransFS::CreateDirectoryEntry(const char* parentPath, const char* name)
{
    char path[512];
    strcpy(path, pathPrefix);
    strcat(path, parentPath);
    return provider->CreateDirectoryEntry(path, name);
}

const char* CTransFS::RemoveDirectory(const char* parentPath, const char* name)
{
    char path[512];
    strcpy(path, pathPrefix);
    strcat(path, parentPath);
    return provider->RemoveDirectory(path, name);
}

const char* CTransFS::FindFirst(void* searchState, const char* path)
{
    char translatedPath[512];
    strcpy(translatedPath, pathPrefix);
    strcat(translatedPath, path);
    return provider->FindFirst(searchState, translatedPath);
}

const char* CTransFS::FindNext(void* searchState)
{
    return provider->FindNext(searchState);
}

const char* CTransFS::FindClose(void* search)
{
    return provider->FindClose(search);
}

const char* CTransFS::GetProperty(const char* filename, unsigned int propertyId, void* output)
{
    char translatedPath[512];
    strcpy(translatedPath, pathPrefix);
    strcat(translatedPath, filename);
    return provider->GetProperty(translatedPath, propertyId, output);
}

const char* CTransFS::SetProperty(const char* filename, unsigned int propertyId, void* value)
{
    char translatedPath[512];
    strcpy(translatedPath, pathPrefix);
    strcat(translatedPath, filename);
    return provider->SetProperty(translatedPath, propertyId, value);
}

int RegisterFileServiceAlias(const char* name, char* targetPath)
{
    unsigned short prefixLength = 0xffff;
    unsigned short entryIndex = 0;
    CFileService* provider = MatchFileServicePrefix(&targetPath, &prefixLength, &entryIndex);
    char* registeredName = new char[strlen(name) + 1];
    strcpy(registeredName, name);
    CTransFS* service = new CTransFS(targetPath, provider);
    RegisterFileService(registeredName, service, 0);
    return 0;
}
