#pragma once

struct IniColor;

#pragma pack(push, 2)
// Blue, green, red and reserved bytes of an INI color.
struct IniColor
{

    unsigned char blue;
    unsigned char green;
    unsigned char red;
    unsigned char reserved;
};
#pragma pack(pop)

int ParseHexUnsigned(char** cursor, unsigned int* value);
int ParseDecimalTextInteger(const unsigned char* text);
void ParseDelimitedToken(char* source, char* destination, char** next);
int ParseUnsignedLong(const char* text, unsigned long* result);
int ParseShort(const char* text, short* result);
int ParseByte(const char* text, unsigned char* result);
int ParseShortPair(const char* text, short* values);
int ParseRgbColor(const char* text, IniColor* color);
const char* ParseDecimalInteger(const char* text, int* result);
void TrimWhitespace(char* text);

extern const char* g_invalidIntegerError;
extern signed char g_hexDigitValues[256];
