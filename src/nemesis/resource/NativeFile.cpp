#include "resource/NativeFile.h"

#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "engine/ScriptCompiler.h"
#include "game/NamedQuery.h"
#include "game/ScriptEnvironment.h"
#include "graphics/TextImage.h"
#include "media/AudioStream.h"
#include "platform/Diagnostics.h"
#include "platform/NativeWindowPlatform.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/PersistStream.h"

namespace
{
const unsigned int kNativeHandleCount = 64;
const unsigned char kPathEscape = 0xa0;
const unsigned char kPathExtendedBegin = 0x80;
const unsigned char kPathExtendedEnd = 0xa0;
const unsigned char kPathExtendedAdjustment = 0x20;

const char* TranslateNativeFileError(DWORD error, const char* fallback)
{
    switch (error)
    {
    case ERROR_SUCCESS: return nullptr;
    case ERROR_FILE_NOT_FOUND: return g_fileNotFoundError;
    case ERROR_PATH_NOT_FOUND: return g_errorPathNotFound;
    case ERROR_TOO_MANY_OPEN_FILES: return g_errorTooManyOpenFiles;
    case ERROR_ACCESS_DENIED: return g_errorAccessDenied;
    case ERROR_INVALID_DRIVE: return g_errorInvalidDrive;
    case ERROR_NO_MORE_FILES: return g_errorNoMoreFiles;
    case ERROR_WRITE_PROTECT: return g_readOnlyError;
    case ERROR_NOT_READY: return g_errorDeviceNotReady;
    case ERROR_NOT_DOS_DISK: return g_errorNotDosDisk;
    case ERROR_SHARING_VIOLATION: return g_errorSharingViolation;
    case ERROR_FILE_EXISTS: return g_errorFileExists;
    case ERROR_DISK_FULL: return g_errorDiskFull;
    case ERROR_NEGATIVE_SEEK: return g_errorSeekFailed;
    case ERROR_ALREADY_EXISTS: return g_errorAlreadyExists;
    default: return fallback;
    }
}

struct NativeFileLockGuard
{
    NativeFileLockGuard()
    {
        g_audioDecoderLock.Enter();
    }

    ~NativeFileLockGuard()
    {
        g_audioDecoderLock.Leave();
    }
};

constexpr unsigned char kFilenameEscape = 0xa0;
constexpr unsigned char kFirstEscapedFilenameByte = 0x80;

short CompareFileNames(const char* left, const char* right)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(left),
                          reinterpret_cast<const unsigned char*>(right));
}

struct NativeFileSearch
{
    CFileService* owner;
    HANDLE handle;
    WIN32_FIND_DATAA* data;
    DWORD attributes;
    char* filename;
};

enum NativeOpenFlags
{
    OpenForReading = 0x01,
    OpenForWriting = 0x02,
    CreateNewFile = 0x04,
    ReplaceExistingFile = 0x08,
    SequentialAccess = 0x10,
    RandomAccess = 0x20,
    ShareForReading = 0x40,
    ShareForWriting = 0x80
};

const unsigned int NativeHandleProperty = 0x10000001;

const DWORD SearchAttributeMask =
    FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_DIRECTORY |
    FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_READONLY |
    FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY;

const char* EncodeNativeFilename(const char* filename, unsigned char* output)
{
    unsigned char* beginning = output;
    for (; *filename; ++filename)
    {
        unsigned char character = static_cast<unsigned char>(*filename);
        if (character >= 0x80 && character < 0xa0)
        {
            *output++ = 0xa0;
            character = static_cast<unsigned char>(character + 0x20);
        }
        *output++ = character;
    }
    *output = 0;
    return reinterpret_cast<const char*>(beginning);
}

void DecodeNativeFilename(char* filename)
{
    unsigned char* output = g_filenameConversionBuffer;
    for (const unsigned char* input = reinterpret_cast<const unsigned char*>(filename); *input; ++input)
    {
        unsigned char character = *input;
        if (character == 0xa0)
            character = static_cast<unsigned char>(*++input - 0x20);
        *output++ = character;
    }
    *output = 0;
    strcpy(filename, reinterpret_cast<const char*>(g_filenameConversionBuffer));
}

// The search record is allocated without the tail padding of WIN32_FIND_DATAA.
#pragma pack(push, 1)

struct PackedFindData
{
    DWORD attributes;
    FILETIME creationTime;
    FILETIME lastAccessTime;
    FILETIME lastWriteTime;
    DWORD fileSizeHigh;
    DWORD fileSizeLow;
    DWORD reserved[2];
    char filename[MAX_PATH];
    char alternateFilename[14];
};

struct PackedNativeFileSearch
{
    NativeFileService* owner;
    HANDLE handle;
    PackedFindData* data;
    DWORD attributes;
    char* filename;
};

const DWORD kReportedAttributes = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM
    | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_TEMPORARY
    | FILE_ATTRIBUTE_COMPRESSED;

const unsigned char kFirstEscapedCharacter = 0x80;
const unsigned char kEscapedCharacterShift = 0x20;

const char* EncodeFilename(const char* filename)
{
    unsigned char* output = g_filenameConversionBuffer;
    for (; *filename; ++filename)
    {
        unsigned char character = *filename;
        if (character >= kFirstEscapedCharacter && character < kFilenameEscape)
        {
            *output++ = kFilenameEscape;
            character += kEscapedCharacterShift;
        }
        *output++ = character;
    }
    *output = 0;
    return reinterpret_cast<const char*>(g_filenameConversionBuffer);
}

void DecodeFilenameInPlace(char* filename)
{
    unsigned char* output = g_filenameConversionBuffer;
    for (const char* input = filename; *input; ++input)
    {
        unsigned char character = *input;
        if (character == kFilenameEscape)
            character = *++input - kEscapedCharacterShift;
        *output++ = character;
    }
    *output = 0;
    strcpy(filename, reinterpret_cast<const char*>(g_filenameConversionBuffer));
}

bool IsSameFilename(const char* left, const char* right)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(left),
                          reinterpret_cast<const unsigned char*>(right)) == 0;
}

const char* DescribeLastFileError()
{
    switch (GetLastError())
    {
    case ERROR_SUCCESS:
        return nullptr;
    case ERROR_FILE_NOT_FOUND:
        return g_fileNotFoundError;
    case ERROR_PATH_NOT_FOUND:
        return g_errorPathNotFound;
    case ERROR_TOO_MANY_OPEN_FILES:
        return g_errorTooManyOpenFiles;
    case ERROR_ACCESS_DENIED:
        return g_errorAccessDenied;
    case ERROR_INVALID_DRIVE:
        return g_errorInvalidDrive;
    case ERROR_NO_MORE_FILES:
        return g_errorNoMoreFiles;
    case ERROR_WRITE_PROTECT:
        return g_readOnlyError;
    case ERROR_NOT_READY:
        return g_errorDeviceNotReady;
    case ERROR_NOT_DOS_DISK:
        return g_errorNotDosDisk;
    case ERROR_SHARING_VIOLATION:
        return g_errorSharingViolation;
    case ERROR_FILE_EXISTS:
        return g_errorFileExists;
    case ERROR_DISK_FULL:
        return g_errorDiskFull;
    case ERROR_NEGATIVE_SEEK:
        return g_errorSeekFailed;
    case ERROR_ALREADY_EXISTS:
        return g_errorAlreadyExists;
    default:
        return g_fileOperationError;
    }
}

constexpr unsigned char kFilenameByteAdjustment = 0x20;
constexpr unsigned int kFullPathProperty = 0x02df88ef;
constexpr unsigned int kCreationTimeProperty = 0x1986e85b;
constexpr DWORD kFullPathCapacity = 256;

void ConvertWindows9xFilename(const char* filename, unsigned char* destination)
{
    for (; *filename; ++filename)
    {
        unsigned char character = static_cast<unsigned char>(*filename);
        if (character >= kFirstEscapedFilenameByte && character < kFilenameEscape)
        {
            *destination++ = kFilenameEscape;
            character += kFilenameByteAdjustment;
        }
        *destination++ = character;
    }
    *destination = 0;
}

bool IsValidDirectoryChild(const char* name)
{
    for (; *name; ++name)
    {
        if (*name == '\\' || *name == ':')
            return false;
    }
    return true;
}

void JoinDirectoryPath(char* path, const char* parentPath, const char* name)
{
    CopyString(path, parentPath);
    if (path[0] && path[StringLength(path) - 1] != '\\')
        AppendString(path, kDirectoryPathSeparator);
    AppendString(path, name);
}

const char* FileOperationError(DWORD error)
{
    switch (error)
    {
    case ERROR_SUCCESS: return nullptr;
    case ERROR_FILE_NOT_FOUND: return g_fileNotFoundError;
    case ERROR_PATH_NOT_FOUND: return g_errorPathNotFound;
    case ERROR_TOO_MANY_OPEN_FILES: return g_errorTooManyOpenFiles;
    case ERROR_ACCESS_DENIED: return g_errorAccessDenied;
    case ERROR_INVALID_DRIVE: return g_errorInvalidDrive;
    case ERROR_NO_MORE_FILES: return g_errorNoMoreFiles;
    case ERROR_WRITE_PROTECT: return g_readOnlyError;
    case ERROR_NOT_READY: return g_errorDeviceNotReady;
    case ERROR_NOT_DOS_DISK: return g_errorNotDosDisk;
    case ERROR_SHARING_VIOLATION: return g_errorSharingViolation;
    case ERROR_FILE_EXISTS: return g_errorFileExists;
    case ERROR_DISK_FULL: return g_errorDiskFull;
    case ERROR_NEGATIVE_SEEK: return g_errorSeekFailed;
    case ERROR_ALREADY_EXISTS: return g_errorAlreadyExists;
    default: return g_fileOperationError;
    }
}
}

int RegisterNativeFileService()
{
    SetHandleCount(kNativeHandleCount);
    RegisterFileService(kEmptyTextLiteral, new NativeFileService, 0);
    return 0;
}

int UnregisterNativeFileService()
{
    delete UnregisterFileService(kEmptyTextLiteral);
    return 0;
}

const char* NativeFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    DWORD transferred;
    DWORD* output = bytesRead ? reinterpret_cast<DWORD*>(bytesRead) : &transferred;
    if (ReadFile(signature, destination, count, output, nullptr))
    {
        return *output == count ? nullptr : g_errorReadPastEnd;
    }
    return TranslateNativeFileError(GetLastError(), g_errorReadFailed);
}

const char* NativeFile::ReadAt(void* destination, unsigned int offset, unsigned int count, unsigned int* bytesRead)
{
    NativeFileLockGuard lock;
    const char* error = Seek(static_cast<int>(offset), FILE_BEGIN);
    if (error)
    {
        return error;
    }
    return Read(destination, count, bytesRead);
}

const char* NativeFile::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    DWORD transferred;
    DWORD* output = bytesWritten ? reinterpret_cast<DWORD*>(bytesWritten) : &transferred;
    if (WriteFile(signature, source, count, output, nullptr))
    {
        return nullptr;
    }
    return TranslateNativeFileError(GetLastError(), g_errorWriteFailed);
}

const char* NativeFile::WriteAt(const void* source, unsigned int offset, unsigned int count, unsigned int* bytesWritten)
{
    NativeFileLockGuard lock;
    const char* error = Seek(static_cast<int>(offset), FILE_BEGIN);
    if (error)
    {
        return error;
    }
    return Write(source, count, bytesWritten);
}

const char* NativeFile::Seek(int offset, unsigned long origin)
{
    switch (static_cast<short>(origin))
    {
    case FILE_BEGIN: origin = FILE_BEGIN; break;
    case FILE_CURRENT: origin = FILE_CURRENT; break;
    case FILE_END: origin = FILE_END; break;
    }

    if (SetFilePointer(signature, offset, nullptr, static_cast<DWORD>(origin)) != INVALID_SET_FILE_POINTER)
    {
        return nullptr;
    }
    return TranslateNativeFileError(GetLastError(), g_errorSeekFailed);
}

unsigned int NativeFile::GetSize()
{
    return GetFileSize(signature, nullptr);
}

unsigned int NativeFile::GetPosition()
{
    return SetFilePointer(signature, 0, nullptr, FILE_CURRENT);
}

const char* NativeFile::Flush()
{
    if (FlushFileBuffers(signature))
    {
        return nullptr;
    }
    return TranslateNativeFileError(GetLastError(), g_errorFlushFailed);
}

const char* NativeFile::TruncateAtPosition()
{
    if (SetEndOfFile(signature))
        return nullptr;
    return TranslateNativeFileError(GetLastError(), g_errorSetEndOfFileFailed);
}

const char* NativeFile::GetProperty(unsigned int propertyId, unsigned int* value, unsigned int unused)
{
    if (propertyId != NativeHandleProperty)
        return g_errorUnsupportedFileProperty;
    *value = reinterpret_cast<unsigned int>(signature);
    return nullptr;
}

CFile* NativeFileService::OpenFile(const char* filename, unsigned int flags, const char** error)
{
    if (IsWindows9x())
        filename = EncodeNativeFilename(filename, g_filenameConversionBuffer);
    if (error)
        *error = nullptr;

    const unsigned short openFlags = static_cast<unsigned short>(flags);
    DWORD access = 0;
    DWORD attributes = FILE_ATTRIBUTE_NORMAL;
    DWORD disposition = OPEN_EXISTING;
    DWORD sharing = 0;
    if (openFlags & OpenForReading)
        access = GENERIC_READ;
    if (openFlags & OpenForWriting)
        access |= GENERIC_WRITE;
    if (openFlags & CreateNewFile)
        disposition = CREATE_NEW;
    if ((openFlags & (CreateNewFile | ReplaceExistingFile)) == (CreateNewFile | ReplaceExistingFile))
        disposition = CREATE_ALWAYS;
    if (openFlags & RandomAccess)
        attributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS;
    if (openFlags & SequentialAccess)
        attributes |= FILE_FLAG_SEQUENTIAL_SCAN;
    if (openFlags & ShareForReading)
        sharing = FILE_SHARE_READ;
    if (openFlags & ShareForWriting)
        sharing |= FILE_SHARE_WRITE;

    HANDLE handle = CreateFileA(filename, access, sharing, nullptr, disposition, attributes, nullptr);
    DWORD lastError = GetLastError();
    if (handle != INVALID_HANDLE_VALUE)
        return new NativeFile(handle, openFlags);
    if (error)
        *error = TranslateNativeFileError(lastError, g_fileOpenError);
    return nullptr;
}

const char* NativeFileService::DeleteFile(const char* filename)
{
    if (IsWindows9x())
        filename = EncodeNativeFilename(filename, g_filenameConversionBuffer);
    if (DeleteFileA(filename))
        return nullptr;
    return TranslateNativeFileError(GetLastError(), g_fileOperationError);
}

const char* NativeFileService::RenameFile(const char* sourceName, const char* destinationName)
{
    if (IsWindows9x())
    {
        sourceName = EncodeNativeFilename(sourceName, g_filenameConversionBuffer);
        destinationName = EncodeNativeFilename(destinationName, g_secondFilenameConversionBuffer);
    }
    if (MoveFileA(sourceName, destinationName))
        return nullptr;
    return TranslateNativeFileError(GetLastError(), g_fileOperationError);
}

const char* NativeFileService::FindFirst(void* searchState, const char* path)
{
    if (IsWindows9x())
        path = EncodeFilename(path);
    if (!path)
        return g_invalidCompressionArgumentError;

    PackedNativeFileSearch* search = static_cast<PackedNativeFileSearch*>(searchState);
    FillMemory(search, 0, sizeof(*search));

    char pattern[512];
    CopyString(pattern, path);
    if (pattern[0] && pattern[StringLength(pattern) - 1] != '\\')
        AppendString(pattern, kDirectoryPathSeparator);
    AppendString(pattern, "*.*");

    PackedFindData* data = new PackedFindData;
    HANDLE handle = FindFirstFileA(pattern, reinterpret_cast<WIN32_FIND_DATAA*>(data));
    if (handle == INVALID_HANDLE_VALUE)
    {
        if (data)
            delete data;
        return DescribeLastFileError();
    }

    search->owner = this;
    search->handle = handle;
    search->data = data;
    search->attributes = data->attributes & kReportedAttributes;
    search->filename = data->filename;

    if (IsSameFilename(data->filename, kDirectoryAndExtensionDot)
        || !IsSameFilename(search->filename, kParentDirectory))
        return FindNext(search);

    if (IsWindows9x())
        DecodeFilenameInPlace(search->filename);
    return nullptr;
}

const char* NativeFileService::FindNext(void* searchState)
{
    NativeFileSearch* search = static_cast<NativeFileSearch*>(searchState);
    if (!search->data)
        return g_invalidCompressionArgumentError;
    if (IsWindows9x())
        strcpy(search->filename, EncodeNativeFilename(search->filename, g_filenameConversionBuffer));

    for (;;)
    {
        if (!FindNextFileA(search->handle, search->data))
            return TranslateNativeFileError(GetLastError(), g_fileOperationError);
        search->attributes = search->data->dwFileAttributes & SearchAttributeMask;
        if (CompareFileNames(search->filename, ".") != 0 && CompareFileNames(search->filename, "..") != 0)
            break;
    }
    if (IsWindows9x())
        DecodeNativeFilename(search->filename);
    return nullptr;
}

const char* NativeFileService::FindClose(void* searchState)
{
    NativeFileSearch* search = static_cast<NativeFileSearch*>(searchState);
    if (IsWindows9x())
        strcpy(search->filename, EncodeNativeFilename(search->filename, g_filenameConversionBuffer));
    if (!search->data)
        return g_invalidCompressionArgumentError;
    bool closed = ::FindClose(search->handle) != FALSE;
    delete search->data;
    FillMemory(search, 0, sizeof(*search));
    if (closed)
        return nullptr;
    return TranslateNativeFileError(GetLastError(), g_fileOperationError);
}

const char* NativeFileService::CreateDirectoryEntry(const char* parentPath, const char* name)
{
    if (IsWindows9x())
    {
        ConvertWindows9xFilename(parentPath, g_filenameConversionBuffer);
        parentPath = reinterpret_cast<const char*>(g_filenameConversionBuffer);
        ConvertWindows9xFilename(name, g_secondFilenameConversionBuffer);
        name = reinterpret_cast<const char*>(g_secondFilenameConversionBuffer);
    }

    if (!parentPath || !name || !IsValidDirectoryChild(name))
        return g_invalidCompressionArgumentError;

    char path[256];
    JoinDirectoryPath(path, parentPath, name);
    if (CreateDirectoryA(path, nullptr))
        return nullptr;
    return FileOperationError(GetLastError());
}

const char* NativeFileService::RemoveDirectory(const char* parentPath, const char* name)
{
    if (IsWindows9x())
    {
        ConvertWindows9xFilename(parentPath, g_filenameConversionBuffer);
        parentPath = reinterpret_cast<const char*>(g_filenameConversionBuffer);
        ConvertWindows9xFilename(name, g_secondFilenameConversionBuffer);
        name = reinterpret_cast<const char*>(g_secondFilenameConversionBuffer);
    }

    if (!parentPath || !name || !IsValidDirectoryChild(name))
        return g_invalidCompressionArgumentError;

    char path[256];
    JoinDirectoryPath(path, parentPath, name);
    if (RemoveDirectoryA(path))
        return nullptr;
    return FileOperationError(GetLastError());
}

int NativeFileService::Exists(const char* filename)
{
    if (IsWindows9x())
    {
        ConvertWindows9xFilename(filename, g_filenameConversionBuffer);
        filename = reinterpret_cast<const char*>(g_filenameConversionBuffer);
    }

    HANDLE file = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    return file != INVALID_HANDLE_VALUE;
}

const char* NativeFileService::GetProperty(const char* filename, unsigned int propertyId, void* output)
{
    if (IsWindows9x())
    {
        ConvertWindows9xFilename(filename, g_filenameConversionBuffer);
        filename = reinterpret_cast<const char*>(g_filenameConversionBuffer);
    }

    if (propertyId == kFullPathProperty)
    {
        char* buffer = static_cast<char*>(output);
        DWORD length = GetFullPathNameA(filename, kFullPathCapacity, buffer, nullptr);
        if (length > kFullPathCapacity)
            return g_variantSelectionError;
        buffer[length] = 0;
        return nullptr;
    }

    if (propertyId != kCreationTimeProperty)
        return g_missingScriptValueSerializerError;

    HANDLE file = CreateFileA(filename, GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return g_iniKeyNotFoundError;

    bool succeeded = GetFileTime(file, static_cast<FILETIME*>(output), nullptr, nullptr) != FALSE;
    CloseHandle(file);
    return succeeded ? nullptr : g_variantSelectionError;
}

const char* GetNativeFileLocalLastWriteTime(const char* filename, SYSTEMTIME* systemTime)
{
    if (IsWindows9x())
    {
        unsigned char* destination = g_filenameConversionBuffer;
        for (; *filename; ++filename)
        {
            unsigned char character = static_cast<unsigned char>(*filename);
            if (character >= kPathExtendedBegin && character < kPathExtendedEnd)
            {
                *destination++ = kPathEscape;
                character += kPathExtendedAdjustment;
            }
            *destination++ = character;
        }
        *destination = 0;
    }
    else
    {
        strcpy(reinterpret_cast<char*>(g_filenameConversionBuffer), filename);
    }

    FILETIME localTime;
    WIN32_FIND_DATAA findData = {};
    HANDLE search = FindFirstFileA(reinterpret_cast<const char*>(g_filenameConversionBuffer), &findData);
    if (search == INVALID_HANDLE_VALUE ||
        (findData.ftLastWriteTime.dwLowDateTime == 0 && findData.ftLastWriteTime.dwHighDateTime == 0) ||
        !FileTimeToLocalFileTime(&findData.ftLastWriteTime, &localTime) ||
        !FileTimeToSystemTime(&localTime, systemTime))
    {
        return g_variantSelectionError;
    }
    FindClose(search);
    return nullptr;
}

InlinePathFile::InlinePathFile(const char* filename)
{
    if (!filename)
    {
        __debugbreak();
    }
    strcpy(path, filename);
    pathOperationState = 0;
    enabled = false;
    appendState = false;
}

unsigned int InlinePathFile::InvokeRuntimePathOperation()
{
    return remove(path);
}

int InlinePathFile::OpenAppendTextAndSubmitArgument(const char* format)
{
    if (!format)
    {
        __debugbreak();
    }
    FILE* file = fopen(path, "at");
    if (!file)
    {
        __debugbreak();
    }
    fprintf(file, format);
    return fclose(file);
}
