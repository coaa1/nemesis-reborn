#include "base/StringUtilities.h"

#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"

namespace
{
constexpr unsigned int Utf8ContinuationMask = 0xC0;
constexpr unsigned int Utf8ContinuationPrefix = 0x80;
constexpr unsigned int Utf8PayloadMask = 0x3F;
constexpr unsigned int Utf8PayloadBits = 6;
constexpr unsigned int Utf8AsciiLimit = 0x80;
constexpr unsigned int Utf8TwoByteLimit = 0x800;
constexpr unsigned int IntegerShiftMask = 31;
constexpr int NullTerminated = -1;

bool IsUtf8Continuation(unsigned char byte)
{
    return (byte & Utf8ContinuationMask) == Utf8ContinuationPrefix;
}

unsigned int CountUtf8LeadBytes(const unsigned char* text)
{
    unsigned int count = 0;
    for (; *text != 0; ++text)
    {
        if (!IsUtf8Continuation(*text))
        {
            ++count;
        }
    }
    return count;
}
}

char* FormatLong(long value, char* buffer)
{
    sprintf(buffer, "%ld", value);
    return buffer;
}

char* AllocateStringCopy(const char* text)
{
    const unsigned int length = static_cast<unsigned int>(StringLength(text));
    CPtrPool* pool = GetMemoryPool();
    const unsigned int size = length + 1;
    char* copy = static_cast<char*>(pool->Allocate(size));
    if (copy != nullptr)
    {
        CopyMemory(copy, text, size);
    }
    return copy;
}

int CompareSignedByteStrings(const char* left, const char* right)
{
    while (*left != 0 && *left == *right)
    {
        ++left;
        ++right;
    }
    return static_cast<signed char>(*left) - static_cast<signed char>(*right);
}

int CountUtf8Characters(const unsigned char* text)
{
    return static_cast<int>(CountUtf8LeadBytes(text));
}

int EncodeUcs2ToUtf8(
    unsigned char* destination, unsigned int capacity, const unsigned short* source, int count)
{
    unsigned int remaining = static_cast<unsigned int>(count);
    if (count == NullTerminated)
    {
        remaining = static_cast<unsigned int>(GetWideStringLength(reinterpret_cast<const short*>(source))) + 1;
    }

    unsigned int written = 0;
    for (; remaining != 0; --remaining, ++source)
    {
        unsigned short character = *source;
        if (character < Utf8AsciiLimit)
        {
            destination[written++] = static_cast<unsigned char>(character);
            continue;
        }

        const unsigned int byteCount = character > Utf8TwoByteLimit ? 3 : 2;
        const unsigned int nextWritten = written + byteCount;
        if (nextWritten > capacity)
        {
            return 0;
        }

        unsigned char* output = destination + written;
        output[0] = static_cast<unsigned char>(
            (character >> (byteCount * Utf8PayloadBits - Utf8PayloadBits)) | Utf8ContinuationPrefix);
        unsigned char prefixBit = 0x40;
        for (unsigned int index = byteCount; index > 1;)
        {
            output[0] |= prefixBit;
            const unsigned char lowByte = static_cast<unsigned char>(character);
            character >>= Utf8PayloadBits;
            prefixBit >>= 1;
            output[--index] = static_cast<unsigned char>((lowByte & Utf8PayloadMask) | Utf8ContinuationPrefix);
        }
        output[0] &= static_cast<unsigned char>(~prefixBit);
        written = nextWritten;
    }
    return 1;
}

int DecodeUtf8ToUcs2(
    unsigned short* destination, int capacity, const unsigned char* source, int characterCount)
{
    if (characterCount == 0)
    {
        return 1;
    }
    if (characterCount == NullTerminated)
    {
        characterCount = static_cast<int>(CountUtf8LeadBytes(source) + 1);
    }
    if (characterCount > capacity)
    {
        return 0;
    }

    for (unsigned int remaining = static_cast<unsigned int>(characterCount); remaining != 0; --remaining)
    {
        unsigned int value = *source;
        if ((value & Utf8ContinuationPrefix) != 0)
        {
            unsigned char prefixBit = Utf8ContinuationPrefix;
            unsigned int byteCount = 0;
            while ((value & prefixBit) != 0)
            {
                value &= static_cast<unsigned char>(~prefixBit);
                prefixBit >>= 1;
                ++byteCount;
            }

            value <<= ((byteCount * Utf8PayloadBits - Utf8PayloadBits) & IntegerShiftMask);
            unsigned int index = byteCount;
            unsigned int shift = 0;
            do
            {
                value |= static_cast<unsigned int>(source[index - 1] & Utf8PayloadMask)
                    << (shift & IntegerShiftMask);
                --index;
                shift += Utf8PayloadBits;
            } while (index > 1);
            source += byteCount - 1;
        }
        *destination++ = static_cast<unsigned short>(value);
        ++source;
    }
    return 1;
}

char* AdvanceUtf8Characters(char* position, int characterOffset)
{
    if (characterOffset < 0)
    {
        for (unsigned int remaining = 0u - static_cast<unsigned int>(characterOffset); remaining != 0; --remaining)
        {
            do
            {
                --position;
            } while (IsUtf8Continuation(static_cast<unsigned char>(*position)));
        }
    }
    else
    {
        for (unsigned int remaining = static_cast<unsigned int>(characterOffset); remaining != 0; --remaining)
        {
            do
            {
                ++position;
            } while (IsUtf8Continuation(static_cast<unsigned char>(*position)));
        }
    }
    return position;
}

char* CopyUtf8StringTruncated(char* destination, const char* source, int capacity)
{
    const char* end = source;
    if (*end != '\0')
    {
        do
        {
            ++end;
            while (IsUtf8Continuation(static_cast<unsigned char>(*end)))
            {
                ++end;
            }
        } while (static_cast<int>(end - source) < capacity && *end != '\0');

        const int maximumLength = static_cast<int>(static_cast<unsigned int>(capacity) - 1);
        if (end != source && static_cast<int>(end - source) > maximumLength)
        {
            do
            {
                --end;
            } while (IsUtf8Continuation(static_cast<unsigned char>(*end)));
        }
    }

    const int length = static_cast<int>(end - source);
    strncpy(destination, source, static_cast<unsigned int>(length));
    destination[length] = '\0';
    return destination;
}
