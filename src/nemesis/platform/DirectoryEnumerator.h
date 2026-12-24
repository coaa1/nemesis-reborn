#pragma once
#include "stl/memory.h"
#include "resource/FileService.h"

class CFileService;
struct DialogFileSearch;

#pragma pack(push, 2)
// File enumeration state with the current filename.
struct DialogFileSearch
{

    CFileService* owner;
    void* handle;
    void* findData;
    unsigned int attributes;
    char* filename;
};

#pragma pack(push, 1)
// Packed depth-first directory enumerator with search stack, wildcard filter, and current path.
class DirectoryEnumerator
{
public:
    virtual ~DirectoryEnumerator();
    DirectoryEnumerator(const char* directory, const char* pattern, int includeDirectories, short maximumDepth);
    int Advance();
    DirectoryEnumerator()
    {
    }
    DirectoryEnumerator* Initialize(const char* directory, const char* pattern,
        int includeDirectories, short maximumDepth)
    {
        return new (this) DirectoryEnumerator(directory, pattern, includeDirectories, maximumDepth);
    }

    DialogFileSearch* searchStack;
    short depth;
    short maximumDepth;
    int finished;
    int includeDirectories;
    char pattern[129];
    char path[501];
    int currentMatches;
    unsigned short directoryPrefixLength;
    unsigned short rootPrefixLength;
    DialogFileSearch* currentEntry;
    const char* error;
};
#pragma pack(pop)
#pragma pack(pop)

const char* DeleteDirectoryRecursively(const char* parent, const char* name);

extern const char* (__cdecl *g_findFirst)(DialogFileSearch*, const char*);
extern void (__cdecl *g_findClose)(void*);
extern const char* (__cdecl *g_removeDirectory)(const char*, const char*);
