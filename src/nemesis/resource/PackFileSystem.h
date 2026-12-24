#pragma once
#include "base/PrefixCompressedStringTable.h"
#include "resource/File.h"
#include "resource/FileService.h"

class CFile;
class CFileService;
class PrefixCompressedStringTable;

#pragma pack(push, 2)
class CPackFS : public CFileService
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CPackFS();
    virtual CFile* OpenFile(const char* filename, unsigned int flags, const char** error);
    virtual int Exists(const char* filename);
    virtual const char* FindFirst(void* searchState, const char* path);
    virtual const char* FindNext(void* searchState);
    virtual const char* FindClose(void* search);
    virtual unsigned int GetFileOffset(const char* filename, const char** error);
    const char* LoadArchive(CFile* file);
    CPackFS() : archiveFile(nullptr), entries(nullptr)
    {
    }

    CFile* archiveFile;
    PrefixCompressedStringTable* entries;
};

// State and returned entry information for a packed archive search.
struct PackFileSearchState
{

    CFileService* owner;
    unsigned int prefixLength;
    char* buffer;
    unsigned int attributes;
    char* name;
};
#pragma pack(pop)

char* ConvertClassifiedPathCharactersInPlace(char* text);
const char* RegisterPackFileService(CFile* file, const char* name);
void UnregisterPackFileService(const char* name);

extern const char* g_archiveWriteNotSupportedError;
extern const char* g_packFSClassName;
extern const char kPackArchiveSignature[];
extern unsigned char g_nameRecordBuffer[255];
