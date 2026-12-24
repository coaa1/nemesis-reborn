#pragma once

class MappedFile;

#pragma pack(push, 2)
// Defines access to mapped file data, its size, and mapping destruction.
class FileMapping
{
public:
    virtual const void* GetData() = 0;
    virtual unsigned int GetSize() = 0;
    virtual ~FileMapping();
};

// Polymorphic read-only mapped file owning a view, handles, and file size.
class MappedFile : public FileMapping
{
public:
    virtual const void* GetData();
    virtual unsigned int GetSize();
    virtual ~MappedFile();
    bool Open(const char* filename);
    MappedFile() : mappedView(nullptr), fileSize(0)
    {
    }

    const void* mappedView;
    void* fileHandle;
    void* mappingHandle;
    unsigned long fileSize;
};
#pragma pack(pop)

MappedFile* OpenMappedFile(const char* filename);

extern const void* const kMappedAccessorBaseVTable[4];
