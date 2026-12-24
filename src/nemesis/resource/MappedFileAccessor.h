#pragma once
#include "platform/NativeFileMapping.h"

class MappedFile;
class MappedFileAccessor;

#pragma pack(push, 2)
// Provisional polymorphic base whose table is restored during MappedFileAccessor destruction.
class MappedFileAccessorBase
{
public:
    virtual void* GetAddress(int offset) = 0;
    virtual ~MappedFileAccessorBase()
    {
    }
};

// Polymorphic mapped-file owner exposing addresses at requested offsets.
class MappedFileAccessor : public MappedFileAccessorBase
{
public:
    virtual void* GetAddress(int offset);
    virtual ~MappedFileAccessor()
    {
        delete mappedFile;
    }
    MappedFileAccessor() : mappedFile(nullptr)
    {
    }

    MappedFile* mappedFile;
};
#pragma pack(pop)

MappedFileAccessor* OpenMappedFileAccessor(const char* filename);

extern const void* const kMappedFileAccessorBaseVtable[2];
