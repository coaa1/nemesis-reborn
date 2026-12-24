#include "base/TextBuffer.h"

#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "platform/CRuntime.h"
#include "platform/Win32.h"
#include "resource/File.h"

#include "stl/string.h"

namespace
{
const unsigned int TextScratchCapacity = 4096;
}

PrefixedTextBuffer::PrefixedTextBuffer(unsigned int requestedCapacity)
    : capacity(requestedCapacity), length(0), auxiliaryState(0)
{
    data = static_cast<char*>(GetMemoryPool()->Allocate(capacity));
    scratchBuffer = GetMemoryPool()->Allocate(TextScratchCapacity);
    strcpy(data, g_textBufferPrefix);
    length += strlen(g_textBufferPrefix);
}

PrefixedTextBuffer::~PrefixedTextBuffer()
{
    if (data)
    {
        GetMemoryPool()->Free(data);
        data = nullptr;
    }
    if (scratchBuffer)
    {
        GetMemoryPool()->Free(scratchBuffer);
        scratchBuffer = nullptr;
    }
}

StringRing::StringRing(unsigned int requestedCapacity)
    : entries(requestedCapacity, stl::string()), capacity(requestedCapacity), first(0), count(0)
{
}

void StringRing::Clear()
{
    const unsigned int entryCount = entries.size();
    count = 0;
    first = 0;
    entries.clear();
    entries.resize(entryCount);
}

unsigned int AppendFormattedStringToRing(StringRing* ring, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    FormatString(g_stringRingFormatBuffer, format, reinterpret_cast<const unsigned int*>(arguments));
    va_end(arguments);

    ring->entries[(ring->first + ring->count) % ring->capacity] = g_stringRingFormatBuffer;
    if (ring->count < ring->capacity)
    {
        return ++ring->count;
    }

    const unsigned int next = ring->first + 1;
    ring->first = next % ring->capacity;
    return next / ring->capacity;
}

const char* StringRing::WriteTo(CFile* destination)
{
    for (unsigned int offset = 0; offset < count; ++offset)
    {
        const stl::string& entry = entries[(first + offset) % capacity];
        const char* error = destination->Write(entry.data(), entry.size(), nullptr);
        if (error)
        {
            return error;
        }
    }
    return nullptr;
}

int CompareStringsUnsigned(const unsigned char* left, const unsigned char* right)
{
    for (; *left == *right; ++left, ++right)
    {
        if (*left == 0)
        {
            return 0;
        }
    }
    return *left < *right ? -1 : 1;
}
