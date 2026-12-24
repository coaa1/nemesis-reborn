#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/File.h"

class CFile;
class StringRing;

#pragma pack(push, 2)
// Allocated text buffer with capacity, length, and separate scratch storage.
class PrefixedTextBuffer
{
public:
    PrefixedTextBuffer(unsigned int capacity);
    ~PrefixedTextBuffer();
    typedef const char* ScopeStackEntry;
    operator ScopeStackEntry() const
    {
        return data;
    }

    char* data;
    void* scratchBuffer;
    unsigned int capacity;
    unsigned int length;
    unsigned int auxiliaryState;
};

// Circular string buffer backed by a vector, with capacity, first index, and count.
class StringRing
{
public:
    StringRing(unsigned int capacity);
    void Clear();
    const char* WriteTo(CFile* destination);

    stl::vector<stl::string> entries;
    unsigned int capacity;
    unsigned int first;
    unsigned int count;
};
#pragma pack(pop)

unsigned int AppendFormattedStringToRing(StringRing* ring, const char* format, ...);
int CompareStringsUnsigned(const void* left, const void* right);

extern char g_textBufferPrefix[];
extern char g_stringRingFormatBuffer[];
