#pragma once
#include "resource/File.h"

class CFile;
struct ShadowRange;

#pragma pack(push, 2)
// A modified file range and its corresponding shadow file offset.
struct ShadowRange
{

    unsigned int fileOffset;
    unsigned int length;
    unsigned int shadowOffset;
};

class CShadowFile : public CFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CShadowFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    virtual const char* SetBaseFile(CFile* baseFile, unsigned int ownsBaseFile);
    virtual void DiscardChanges();
    virtual const char* CommitChanges();
    CShadowFile(CFile* shadowFile, CFile* baseFile, unsigned int blockSize, unsigned int ownsBaseFile);
    ShadowRange* InsertModifiedRange(ShadowRange* insertionPosition, unsigned int fileOffset, unsigned int length, const char** error);
    CFile* GetShadowFile() const
    {
        return static_cast<CFile*>(signature);
    }

    void* signature;
    ShadowRange* shadowRanges;
    unsigned int shadowRangeCount;
    unsigned int shadowRangeCapacity;
    unsigned int originalSize;
    unsigned int size;
    unsigned int position;
    unsigned int shadowEndOffset;
    unsigned int blockSize;
    void* blockBuffer;
    unsigned int paddingBytes;
    unsigned int readCallCount;
    unsigned int shadowTransferCallCount;
    unsigned int baseReadCallCount;
};
#pragma pack(pop)

extern const char* g_shadowFileClassName;
