#pragma once



unsigned int FormatSharedString(const char* format, ...);
void FormatString(char* destination, const char* format, const unsigned int* arguments);
void AppendUnsignedDecimal(unsigned int value, char** output);
int CopyStringPrefixToSourceAlignment(char** destination, const char** source);
void CopyAlignedString(char** destination, const char* source);
int MatchesWildcard(const char* text, const char* pattern);
unsigned short CalculateStringChecksum(const char* text, unsigned short initialValue);
int StringLength(const char* text);
char* CopyString(char* destination, const char* source);
char* AppendString(char* destination, const char* source);
short CompareStrings(const unsigned char* left, const unsigned char* right);
char* FindStringCharacter(char* text, char character);
char* FindLastStringCharacter(const char* text, char character);
short CompareStringsIgnoreAsciiCase(const unsigned char* left, const unsigned char* right);
short CompareBytesIgnoreCase(const void* left, const void* right, unsigned int count);
int CompareStringPrefixIgnoreCase(const char* left, const char* right, unsigned int count);
char* CopyStringBoundedAndGetEnd(char* destination, const char* source, unsigned int remaining);
int GetWideStringLength(const short* text);
unsigned short* FindWideStringCharacter(unsigned short* text, unsigned short character);

extern unsigned int g_decimalDigitCounts[1000];
extern unsigned int g_packedDecimalStrings[1000];
extern unsigned int g_packedThreeDigitDecimalStrings[1000];
extern char g_hexDigits[16];
extern char g_sharedFormatBuffer[];
extern unsigned int g_decimalChunkScratch;
extern unsigned int g_decimalMiddleChunk;
extern unsigned int g_decimalRemainderScratch;
