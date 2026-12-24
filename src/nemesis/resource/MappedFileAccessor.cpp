#include "resource/MappedFileAccessor.h"

#include "platform/NativeFileMapping.h"

void* MappedFileAccessor::GetAddress(int offset)
{
    if (!mappedFile)
        return nullptr;

    const void* data = mappedFile->GetData();
    if (!data)
        return nullptr;

    return const_cast<char*>(static_cast<const char*>(data)) + offset;
}

MappedFileAccessor* OpenMappedFileAccessor(const char* filename)
{
    MappedFileAccessor* accessor = new MappedFileAccessor;
    MappedFile* mappedFile = OpenMappedFile(filename);
    if (!mappedFile)
    {
        delete accessor;
        return nullptr;
    }

    accessor->mappedFile = mappedFile;
    return accessor;
}
