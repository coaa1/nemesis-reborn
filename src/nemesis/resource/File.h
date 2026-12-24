#pragma once
#include "base/Object.h"

class CFile;
class FileReadCursor;

#pragma pack(push, 2)
class CFile : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* ReadAt(void* destination, unsigned int offset, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* WriteAt(const void* source, unsigned int offset, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    virtual const char* CopyRange(unsigned int destinationOffset, unsigned int sourceOffset, unsigned int count, unsigned int bufferSize, void* buffer);
    virtual const char* AcquireReadBuffer(unsigned int offset, unsigned int size, void** output);
    virtual int ReleaseReadBuffer(void* buffer);
    virtual void* GetByteString();
    virtual int GetBufferCapacity();
    virtual const char* GetProperty(unsigned int propertyId, unsigned int* value, unsigned int unused);
    virtual const char* SetProperty(unsigned int propertyId, unsigned int value, unsigned int unused);
    CFile(CFile* object, unsigned int takeOwnership);

    unsigned short bufferState;
    unsigned int ready;
    unsigned short outstandingReadBufferCount;
    CFile* ownedObject;
    unsigned int ownsObject;
};

class CBufFile : public CFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CBufFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* TruncateAtPosition();
    virtual const char* CopyRange(unsigned int destinationOffset, unsigned int sourceOffset, unsigned int count, unsigned int bufferSize, void* buffer);
    CBufFile(void* buffer, unsigned int size);

    void* signature;
    unsigned int bufferSize;
    unsigned int position;
};

// Owns a file target and forwards stream operations to it.
class DelegatingFileStream
{
public:
    virtual ~DelegatingFileStream();
    virtual bool OpenFileAndStoreResult(const char* filename, int mode);
    virtual bool TestTargetFirstTernaryCallForZero(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual bool Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual void Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual bool Flush();
    virtual bool TruncateAtPosition();
    DelegatingFileStream();

    CFile* target;
};

// Provisional polymorphic base whose table is restored during FileReadCursor destruction.
class FileReadCursorBase
{
public:
    virtual unsigned int Read(void* buffer, unsigned int count) = 0;
    virtual ~FileReadCursorBase();
};

class ArchiveMemberFile : public CFile
{
public:
    virtual ~ArchiveMemberFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    ArchiveMemberFile(CFile* archive, unsigned int offset, unsigned int size)
        : CFile(archive, 0), archiveOffset(offset), length(size), position(0)
    {
        ready = 1;
    }

    unsigned int archiveOffset;
    unsigned int length;
    unsigned int position;
};

// Polymorphic stream owner tracking position across exact byte reads.
class FileReadCursor : public FileReadCursorBase
{
public:
    virtual unsigned int Read(void* buffer, unsigned int count);
    virtual ~FileReadCursor();
    FileReadCursor() : stream(nullptr), position(static_cast<unsigned int>(-1))
    {
    }

    CFile* stream;
    unsigned int position;
};
#pragma pack(pop)

void WriteFormattedText(CFile* output, const char* format, ...);
FileReadCursor* OpenFileReadCursor(const char* path);

extern const void* const kFileReadCursorBaseVtable[2];
extern const char* g_cBufFileClassName;
extern const char* g_cFileClassName;
extern const char* g_errorSetEndOfFileFailed;
extern const char* g_errorUnsupportedFileProperty;
