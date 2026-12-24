#include "platform/NativeFileMapping.h"

#include "platform/CRuntime.h"
#include "platform/Win32.h"

bool MappedFile::Open(const char* filename)
{
    fileHandle = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (fileHandle == INVALID_HANDLE_VALUE)
        return false;

    fileSize = GetFileSize(fileHandle, nullptr);
    mappingHandle = CreateFileMappingA(fileHandle, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mappingHandle == nullptr)
    {
        GetLastError();
        CloseHandle(fileHandle);
        return false;
    }

    mappedView = MapViewOfFile(mappingHandle, FILE_MAP_READ, 0, 0, 0);
    if (mappedView == nullptr)
    {
        CloseHandle(mappingHandle);
        CloseHandle(fileHandle);
    }
    return true;
}

const void* MappedFile::GetData()
{
    return mappedView;
}

MappedFile* OpenMappedFile(const char* filename)
{
    MappedFile* mapping = new MappedFile;
    if (mapping->Open(filename))
        return mapping;

    delete mapping;
    return nullptr;
}
