#include "base/TextParsing.h"

#include "platform/CRuntime.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int kByteValueLimit = 256;
const unsigned int kHexDigitBits = 4;
const unsigned int kTokenCapacity = 512;

bool IsTokenWhitespace(char character)
{
    return character == ' ' || character == '\t';
}

const char* ExtractDelimitedToken(const char* source, char* destination)
{
    if (!source)
    {
        *destination = '\0';
        return source;
    }

    while (IsTokenWhitespace(*source))
        ++source;
    while (*source != ',' && *source != ';' && *source != '\0')
        *destination++ = *source++;
    if (*source == ',' || *source == ';')
        ++source;
    while (IsTokenWhitespace(*source))
        ++source;

    *destination = '\0';
    return source;
}

bool ParseShortToken(const char* text, short& value)
{
    return sscanf(text, "0x%hx", &value) > 0 || sscanf(text, "%hd", &value) > 0;
}

bool ParseByteToken(const char* text, unsigned short& value)
{
    return (sscanf(text, "0x%hx", &value) > 0 || sscanf(text, "%hu", &value) != 0)
        && value < kByteValueLimit;
}

bool IsTrimmedCharacter(char character)
{
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}
}

int ParseHexUnsigned(char** cursor, unsigned int* value)
{
    while (IsTokenWhitespace(**cursor))
        ++*cursor;

    if (g_hexDigitValues[0] == 0)
    {
        stl::fill_n(g_hexDigitValues, 256, static_cast<signed char>(-1));
        for (int character = '0'; character <= '9'; ++character)
            g_hexDigitValues[character] = static_cast<signed char>(character - '0');
        for (int character = 'a'; character <= 'f'; ++character)
            g_hexDigitValues[character] = static_cast<signed char>(character - 'a' + 10);
        for (int character = 'A'; character <= 'F'; ++character)
            g_hexDigitValues[character] = static_cast<signed char>(character - 'A' + 10);
    }

    if (g_hexDigitValues[static_cast<signed char>(**cursor)] == -1)
        return 0;

    *value = 0;
    while (g_hexDigitValues[static_cast<signed char>(**cursor)] != -1)
    {
        *value = (*value << kHexDigitBits) + g_hexDigitValues[static_cast<signed char>(**cursor)];
        ++*cursor;
    }
    return 1;
}

int ParseDecimalTextInteger(const unsigned char* text)
{
    return static_cast<int>(atol(reinterpret_cast<const char*>(text)));
}

void ParseDelimitedToken(char* source, char* destination, char** next)
{
    *next = const_cast<char*>(ExtractDelimitedToken(source, destination));
}

int ParseUnsignedLong(const char* text, unsigned long* result)
{
    if (!text)
        return 0;

    unsigned long value;
    if (sscanf(text, "0x%lx", &value) <= 0 && sscanf(text, "%lu", &value) == 0)
        return 0;

    *result = value;
    return 1;
}

int ParseShort(const char* text, short* result)
{
    if (!text)
        return 0;

    short value;
    if (!ParseShortToken(text, value))
        return 0;

    *result = value;
    return 1;
}

int ParseByte(const char* text, unsigned char* result)
{
    if (!text)
        return 0;

    unsigned short value;
    if (!ParseByteToken(text, value))
        return 0;

    *result = static_cast<unsigned char>(value);
    return 1;
}

int ParseShortPair(const char* text, short* values)
{
    if (!text)
        return 0;

    char token[kTokenCapacity];
    text = ExtractDelimitedToken(text, token);
    short value;
    if (!ParseShortToken(token, value))
        return 0;

    values[0] = value;
    if (!text || !ParseShortToken(text, value))
        return 0;

    values[1] = value;
    return 1;
}

int ParseRgbColor(const char* text, IniColor* color)
{
    if (!text)
        return 0;

    color->reserved = 0;
    char token[kTokenCapacity];
    unsigned short value;
    text = ExtractDelimitedToken(text, token);
    bool redValid = ParseByteToken(token, value);
    if (redValid)
        color->red = static_cast<unsigned char>(value);

    text = ExtractDelimitedToken(text, token);
    if (!redValid || !ParseByteToken(token, value))
        return 0;

    color->green = static_cast<unsigned char>(value);
    if (!text || !ParseByteToken(text, value))
        return 0;

    color->blue = static_cast<unsigned char>(value);
    return 1;
}

const char* ParseDecimalInteger(const unsigned char* text, int* result)
{
    bool negative = *text == '-';
    if (*text == '-' || *text == '+')
        ++text;
    if (*text < '0' || *text > '9')
        return g_invalidIntegerError;

    unsigned int value = 0;
    while (*text >= '0' && *text <= '9')
    {
        value = value * 10u + *text - '0';
        ++text;
    }
    if (*text != '\0')
        return g_invalidIntegerError;

    if (negative)
        value = 0u - value;
    *result = static_cast<int>(value);
    return nullptr;
}

void TrimWhitespace(char* text)
{
    int first = 0;
    while (IsTrimmedCharacter(text[first]))
    {
        ++first;
    }

    int last = static_cast<int>(strlen(text)) - 1;
    while (IsTrimmedCharacter(text[last]))
    {
        --last;
    }

    const unsigned int count = last - first + 1;
    memmove(text, text + first, count);
    text[count] = '\0';
}
