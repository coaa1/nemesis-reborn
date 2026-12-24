#pragma once



char* FormatLong(long value, char* buffer);
char* AllocateStringCopy(const char* text);
int CompareSignedByteStrings(const char* left, const char* right);
int CountUtf8Characters(const unsigned char* text);
int EncodeUcs2ToUtf8(unsigned char* destination, unsigned int capacity, const unsigned short* source, int count);
int DecodeUtf8ToUcs2(unsigned short* destination, int capacity, const unsigned char* source, int characterCount);
char* AdvanceUtf8Characters(char* position, int characterOffset);
char* CopyUtf8StringTruncated(char* destination, const char* source, int capacity);
