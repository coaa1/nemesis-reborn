#include "base/Strings.h"

#include "platform/CRuntime.h"
#include "platform/Win32.h"

namespace
{
unsigned char FoldAsciiCase(unsigned char character)
{
    return character >= 'A' && character <= 'Z' ? character + ('a' - 'A') : character;
}

void CopyThroughTerminator(char*& destination, const char* source)
{
    do
    {
        *destination++ = *source;
    } while (*source++ != '\0');
}

void WritePackedDecimal(char* destination, unsigned int packedDigits)
{
    memcpy(destination, &packedDigits, sizeof(packedDigits));
}

const unsigned int DecimalChunkBase = 1000;
const unsigned int DecimalMillion = 1000000;
const unsigned int DecimalBillion = 1000000000;
const unsigned int SourceAlignment = 4;
const unsigned int ByteHighBits = 0x80808080U;
const unsigned int ByteLowBits = 0x7f7f7f7fU;

void CopyAlignedThroughTerminator(char*& destination, const char* source)
{
    unsigned int characters;
    memcpy(&characters, source, sizeof(characters));
    while (((((characters & ByteLowBits) + ByteLowBits) | characters) & ByteHighBits) == ByteHighBits)
    {
        memcpy(destination, &characters, sizeof(characters));
        destination += SourceAlignment;
        source += SourceAlignment;
        memcpy(&characters, source, sizeof(characters));
    }
    char character;
    do
    {
        *destination = *source;
        character = *destination;
        ++source;
        ++destination;
    } while (character != '\0');
}

const unsigned int kDecimalChunkBase = 1000;
const unsigned int kDecimalChunkDigits = 3;
const unsigned int kMillion = 1000000;
const unsigned int kBillion = 1000000000;
const unsigned int kHexDigitMask = 15;
const int kHexDigitBits = 4;
const int kHighestHexDigitShift = 28;
const int kFloatPrecision = 6;

void AppendPackedDecimalChunk(char*& output, unsigned int packedDigits, unsigned int digitCount)
{
    memcpy(output, &packedDigits, sizeof(packedDigits));
    output += digitCount;
}

void AppendRetainedUnsignedDecimal(char*& output, unsigned int value)
{
    if (value < kDecimalChunkBase)
    {
        AppendPackedDecimalChunk(output, g_packedDecimalStrings[value], g_decimalDigitCounts[value]);
        return;
    }

    if (value < kMillion)
    {
        g_decimalChunkScratch = value / kDecimalChunkBase;
        g_decimalRemainderScratch = value % kDecimalChunkBase;
        const unsigned int leading = value / kDecimalChunkBase;
        AppendPackedDecimalChunk(output, g_packedDecimalStrings[leading], g_decimalDigitCounts[leading]);
        AppendPackedDecimalChunk(output, g_packedThreeDigitDecimalStrings[g_decimalRemainderScratch], kDecimalChunkDigits);
        return;
    }

    if (value < kBillion)
    {
        g_decimalRemainderScratch = value % kMillion;
        const unsigned int leading = value / kMillion;
        AppendPackedDecimalChunk(output, g_packedDecimalStrings[leading], g_decimalDigitCounts[leading]);
    }
    else
    {
        *output++ = static_cast<char>(value / kBillion + '0');
        const unsigned int remainder = value % kBillion;
        g_decimalRemainderScratch = remainder % kMillion;
        AppendPackedDecimalChunk(output, g_packedThreeDigitDecimalStrings[remainder / kMillion], kDecimalChunkDigits);
    }

    const unsigned int remainder = g_decimalRemainderScratch;
    const unsigned int middle = remainder / kDecimalChunkBase;
    const unsigned int last = remainder % kDecimalChunkBase;
    const unsigned int middleDigits = g_packedThreeDigitDecimalStrings[middle];
    g_decimalMiddleChunk = middle;
    g_decimalChunkScratch = last;
    AppendPackedDecimalChunk(output, middleDigits, kDecimalChunkDigits);
    AppendPackedDecimalChunk(output, g_packedThreeDigitDecimalStrings[g_decimalChunkScratch], kDecimalChunkDigits);
}

int MakePrefixComparisonResult(unsigned int foldedCharacter, short ordering)
{
    const unsigned int lowWordMask = 0xffffu;
    return static_cast<int>((foldedCharacter & ~lowWordMask) | static_cast<unsigned short>(ordering));
}
}

unsigned int FormatSharedString(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    unsigned int count = vsprintf(g_sharedFormatBuffer, format, arguments);
    va_end(arguments);
    return count;
}

void FormatString(char* destination, const char* format, const unsigned int* arguments)
{
    unsigned int retainedDecimalValue = reinterpret_cast<unsigned int>(destination);
    while (*format != '\0')
    {
        const char character = *format++;
        if (character != '%')
        {
            *destination++ = character;
            continue;
        }

        const char specifier = *format++;
        if (specifier == '\0')
        {
            break;
        }

        switch (specifier)
        {
        case 's':
        {
            const char* source;
            memcpy(&source, arguments++, sizeof(source));
            if (reinterpret_cast<unsigned int>(source) % alignof(unsigned int) == 0)
            {
                CopyThroughTerminator(destination, source);
            }
            else if (CopyStringPrefixToSourceAlignment(&destination, &source))
            {
                CopyAlignedString(&destination, source);
            }
            --destination;
            break;
        }

        case 'd':
            retainedDecimalValue = *arguments++;
            if (static_cast<int>(retainedDecimalValue) < 0)
            {
                *destination++ = '-';
                AppendUnsignedDecimal(0U - retainedDecimalValue, &destination);
            }
            else
            {
                AppendUnsignedDecimal(retainedDecimalValue, &destination);
            }
            break;

        case 'x':
        case 'p':
        {
            const unsigned int value = *arguments++;
            for (int shift = kHighestHexDigitShift; shift >= 0; shift -= kHexDigitBits)
            {
                *destination++ = g_hexDigits[(value >> shift) & kHexDigitMask];
            }
            *destination = '\0';
            break;
        }

        case 'u':
            // Unsigned formatting consumes an argument but retains the preceding decimal value.
            ++arguments;
            AppendRetainedUnsignedDecimal(destination, retainedDecimalValue);
            break;

        case 'f':
        case 'g':
        {
            double value;
            memcpy(&value, arguments, sizeof(value));
            arguments += sizeof(value) / sizeof(*arguments);
            _gcvt(value, kFloatPrecision, destination);
            destination += strlen(destination);
            break;
        }
        }
    }
    *destination = '\0';
}

void AppendUnsignedDecimal(unsigned int value, char** output)
{
    if (value < DecimalChunkBase)
    {
        WritePackedDecimal(*output, g_packedDecimalStrings[value]);
        *output += g_decimalDigitCounts[value];
        return;
    }
    if (value < DecimalMillion)
    {
        g_decimalChunkScratch = value / DecimalChunkBase;
        g_decimalRemainderScratch = value % DecimalChunkBase;
        WritePackedDecimal(*output, g_packedDecimalStrings[g_decimalChunkScratch]);
        *output += g_decimalDigitCounts[g_decimalChunkScratch];
        WritePackedDecimal(*output, g_packedThreeDigitDecimalStrings[g_decimalRemainderScratch]);
        *output += 3;
        return;
    }
    if (value < DecimalBillion)
    {
        g_decimalChunkScratch = value / DecimalMillion;
        g_decimalRemainderScratch = value % DecimalMillion;
        WritePackedDecimal(*output, g_packedDecimalStrings[g_decimalChunkScratch]);
        *output += g_decimalDigitCounts[g_decimalChunkScratch];
    }
    else
    {
        *(*output)++ = static_cast<char>('0' + value / DecimalBillion);
        unsigned int remainder = value % DecimalBillion;
        g_decimalChunkScratch = remainder / DecimalMillion;
        g_decimalRemainderScratch = remainder % DecimalMillion;
        WritePackedDecimal(*output, g_packedThreeDigitDecimalStrings[g_decimalChunkScratch]);
        *output += 3;
    }
    unsigned int remainder = g_decimalRemainderScratch;
    g_decimalMiddleChunk = remainder / DecimalChunkBase;
    g_decimalChunkScratch = remainder % DecimalChunkBase;
    WritePackedDecimal(*output, g_packedThreeDigitDecimalStrings[g_decimalMiddleChunk]);
    *output += 3;
    WritePackedDecimal(*output, g_packedThreeDigitDecimalStrings[g_decimalChunkScratch]);
    *output += 3;
}

int CopyStringPrefixToSourceAlignment(char** destination, const char** source)
{
    **destination = **source;
    unsigned int prefixLength = (SourceAlignment - reinterpret_cast<size_t>(*source) % SourceAlignment)
        % SourceAlignment;
    for (unsigned int copied = 0; copied < prefixLength; ++copied)
    {
        char character = **destination;
        ++*destination;
        if (character == '\0')
            return 0;
        ++*source;
        **destination = **source;
    }
    return 1;
}

void CopyAlignedString(char** destination, const char* source)
{
    CopyAlignedThroughTerminator(*destination, source);
}

int MatchesWildcard(const char* text, const char* pattern)
{
    if (!text || !pattern)
        return 0;
    for (;;)
    {
        if (*text == '\0' && *pattern == '\0')
            return 1;
        if (*pattern == '\0')
            return 0;
        if (*pattern == '*')
        {
            ++pattern;
            if (*pattern == '\0')
                return 1;
            for (unsigned short offset = 0; text[offset] != '\0'; ++offset)
            {
                if (MatchesWildcard(text + offset, pattern))
                    return 1;
            }
            return 0;
        }
        if (*text == '\0')
            return 0;
        unsigned short offset = 0;
        for (;; ++offset)
        {
            if (pattern[offset] == '\0')
                return text[offset] == '\0';
            if (static_cast<short>(CompareStringPrefixIgnoreCase(pattern + offset, text + offset, 1)) != 0
                && (pattern[offset] != '?' || text[offset] == '\0'))
                break;
        }
        if (pattern[offset] != '*')
            return 0;
        pattern += offset;
        text += offset;
    }
}

unsigned short CalculateStringChecksum(const char* text, unsigned short initialValue)
{
    unsigned short checksum = initialValue;
    while (*text)
    {
        int character = static_cast<signed char>(*text++);
        unsigned int rotated = (static_cast<unsigned int>(checksum) << 15) | (checksum >> 1);
        unsigned int contribution = (static_cast<unsigned int>(static_cast<unsigned short>(character)) << 1)
            | static_cast<unsigned short>(character >> 7);
        checksum = static_cast<unsigned short>(rotated + checksum + contribution);
    }
    return checksum;
}

int StringLength(const char* text)
{
    int length = 0;
    for (; *text; ++text)
        ++length;
    return length;
}

char* CopyString(char* destination, const char* source)
{
    char* start = destination;
    CopyThroughTerminator(destination, source);
    return start;
}

char* AppendString(char* destination, const char* source)
{
    char* end = destination;
    while (*end)
        ++end;
    CopyThroughTerminator(end, source);
    return destination;
}

short CompareStrings(const unsigned char* left, const unsigned char* right)
{
    for (;; ++left, ++right)
    {
        if (*left != *right)
            return *left < *right ? -1 : 1;
        if (*left == 0)
            return 0;
    }
}

char* FindStringCharacter(char* text, char character)
{
    for (; *text; ++text)
    {
        if (*text == character)
            return text;
    }
    return nullptr;
}

char* FindLastStringCharacter(char* text, char character)
{
    char* lastMatch = nullptr;
    for (; *text; ++text)
    {
        if (*text == character)
            lastMatch = text;
    }
    return lastMatch;
}

short CompareStringsIgnoreAsciiCase(const unsigned char* left, const unsigned char* right)
{
    for (;; ++left, ++right)
    {
        if (*left == *right)
        {
            if (*left == 0)
                return 0;
            continue;
        }
        if (*left == 0)
            return -1;
        if (*right == 0)
            return 1;
        unsigned char leftCharacter = FoldAsciiCase(*left);
        unsigned char rightCharacter = FoldAsciiCase(*right);
        if (leftCharacter != rightCharacter)
            return leftCharacter < rightCharacter ? -1 : 1;
    }
}

short CompareBytesIgnoreCase(const unsigned char* left, const unsigned char* right, unsigned int count)
{
    for (unsigned int index = 0; index < count; ++index)
    {
        const unsigned char foldedLeft = static_cast<unsigned char>(tolower(left[index]));
        const unsigned char foldedRight = static_cast<unsigned char>(tolower(right[index]));
        if (foldedLeft < foldedRight)
        {
            return -1;
        }
        if (foldedLeft > foldedRight)
        {
            return 1;
        }
    }
    return 0;
}

int CompareStringPrefixIgnoreCase(const char* left, const char* right, unsigned int count)
{
    for (unsigned int index = 0; index < count; ++index)
    {
        if (left[index] == '\0' || right[index] == '\0')
        {
            return static_cast<int>(left[index] != '\0') - static_cast<int>(right[index] != '\0');
        }

        const unsigned char foldedLeft =
            static_cast<unsigned char>(tolower(static_cast<signed char>(left[index])));
        const unsigned int foldedRight =
            static_cast<unsigned int>(tolower(static_cast<signed char>(right[index])));
        if (foldedLeft < static_cast<unsigned char>(foldedRight))
        {
            return MakePrefixComparisonResult(foldedRight, -1);
        }
        if (foldedLeft > static_cast<unsigned char>(foldedRight))
        {
            return MakePrefixComparisonResult(foldedRight, 1);
        }
    }
    return 0;
}

char* CopyStringBoundedAndGetEnd(char* destination, const char* source, unsigned int remaining)
{
    char character = *source;
    while (character != '\0' && remaining != 0)
    {
        *destination = character;
        character = source[1];
        ++destination;
        ++source;
        --remaining;
    }
    if (character == '\0' && remaining != 0)
    {
        *destination = '\0';
    }
    return destination;
}

int GetWideStringLength(const short* text)
{
    int length = 0;
    while (text[length] != 0)
    {
        ++length;
    }
    return length;
}

unsigned short* FindWideStringCharacter(unsigned short* text, unsigned short character)
{
    for (; *text != 0; ++text)
    {
        if (*text == character)
        {
            return text;
        }
    }
    return nullptr;
}
