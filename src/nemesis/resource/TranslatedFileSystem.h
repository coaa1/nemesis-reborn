#pragma once
#include "stl/set.h"
#include "stl/string.h"
#include "base/ValueList.h"
#include "platform/CRuntime.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/FileService.h"

class CFile;
class CFileService;
struct CaseInsensitiveFileNameOrder;
struct DialogFileSearch;
class ValueList;

#pragma pack(push, 2)
class CTransFS : public CFileService
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CTransFS();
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
    CTransFS(const char* prefix, CFileService* provider)
        : CFileService(), provider(provider)
    {
        if (prefix)
            strcpy(pathPrefix, prefix);
        else
            pathPrefix[0] = '\0';
    }

    char pathPrefix[256];
    CFileService* provider;
};

#pragma pack(push, 1)
// Orders file names using case-insensitive comparison.
struct CaseInsensitiveFileNameOrder
{
    using is_transparent = void;

    bool operator()(const stl::string& left, const stl::string& right) const
    {
        return _stricmp(left.c_str(), right.c_str()) < 0;
    }

    bool operator()(const stl::string& left, const char* right) const
    {
        return _stricmp(left.c_str(), right) < 0;
    }

    bool operator()(const char* left, const stl::string& right) const
    {
        return _stricmp(left, right.c_str()) < 0;
    }
    bool operator()(const stl::string& left, const DialogFileSearch& right) const
    {
        return _stricmp(left.c_str(), right.filename) < 0;
    }

    bool operator()(const DialogFileSearch& left, const stl::string& right) const
    {
        return _stricmp(left.filename, right.c_str()) < 0;
    }
};
#pragma pack(pop)

class CompositeFileService : public CFileService
{
public:
    virtual ~CompositeFileService();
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
    virtual CFileService* GetFirstFileService();
    virtual CFileService* GetNextFileService();
    CompositeFileService(ValueList* fileServices, unsigned int ownsFileServices);

    ValueList* providers;
    unsigned int ownsProviders;
    CFileService* searchProvider;
    CFileService* searchCursor;
    char searchPattern[256];
    stl::set<stl::string, CaseInsensitiveFileNameOrder>* seenFileNames;
};
#pragma pack(pop)

int RegisterFileServiceAlias(const char* name, const char* targetPath);

extern const char* g_transFSClassName;
