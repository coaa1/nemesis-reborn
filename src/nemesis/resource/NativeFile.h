#pragma once
#include "resource/File.h"
#include "resource/FileService.h"
#include "platform/Win32.h"

class CFile;
class CFileService;

#pragma pack(push, 2)
class NativeFileService : public CFileService
{
public:
    virtual ~NativeFileService();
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
    NativeFileService() : CFileService()
    {
    }
};

// Provides the polymorphic lifetime interface inherited by inline-path files.
class PathFileObject
{
public:
    virtual ~PathFileObject();
    virtual unsigned int InvokeRuntimePathOperation() = 0;
    virtual int OpenAppendTextAndSubmitArgument(const char* format) = 0;
};

#pragma pack(push, 1)
// Minimum observed polymorphic file wrapper with status bytes and an extensible filename starting at offset eleven.
class InlinePathFile : public PathFileObject
{
public:
    virtual unsigned int InvokeRuntimePathOperation();
    virtual int OpenAppendTextAndSubmitArgument(const char* format);
    InlinePathFile(const char* filename);

    bool enabled;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
    unsigned int pathOperationState;
    bool appendState;
    char path[257];
};
#pragma pack(pop)

class NativeFile : public CFile
{
public:
    virtual ~NativeFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* ReadAt(void* destination, unsigned int offset, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* WriteAt(const void* source, unsigned int offset, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    virtual const char* GetProperty(unsigned int propertyId, unsigned int* value, unsigned int unused);
    NativeFile(HANDLE handle, unsigned short flags) : CFile(nullptr, 1)
    {
        signature = handle;
        bufferState = flags;
        ready = 1;
    }

    void* signature;
};
#pragma pack(pop)

int RegisterNativeFileService();
int UnregisterNativeFileService();
const char* GetNativeFileLocalLastWriteTime(const char* filename, SYSTEMTIME* systemTime);

extern const char kDirectoryPathSeparator[2];
extern const char* g_errorSeekFailed;
extern const char* g_fileNotFoundError;
extern const char* g_errorFlushFailed;
extern const char* g_errorPathNotFound;
extern const char* g_errorAccessDenied;
extern const char* g_errorFileExists;
extern const char* g_errorNoMoreFiles;
extern const char* g_errorDeviceNotReady;
extern const char* g_errorInvalidDrive;
extern const char* g_errorTooManyOpenFiles;
extern const char* g_readOnlyError;
extern const char* g_errorNotDosDisk;
extern const char* g_errorDiskFull;
extern const char* g_errorSharingViolation;
extern const char* g_errorAlreadyExists;
extern const char kParentDirectory[3];
extern const char kDirectoryAndExtensionDot[2];
extern unsigned char g_filenameConversionBuffer[];
extern unsigned char g_secondFilenameConversionBuffer[];
