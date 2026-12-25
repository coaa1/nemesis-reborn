#pragma once
#include "graphics/Palette.h"

class CPalette;

#pragma pack(push, 2)
// Dispatch entries for pixel rectangle copying and format conversion.
struct PixelBlitTable
{

    void* fromNoFormat[8];
    void* indexed8ToNoFormat;
    int (*indexed8ToIndexed8)(const unsigned char*, unsigned char*, short, short, unsigned short, unsigned short, int, const unsigned char*, CPalette*, CPalette*);
    void* indexed8ToUnsupported16;
    const char* (*indexed8To16Packed)(const unsigned char*, unsigned char*, short, short, unsigned short, short, int, const unsigned char*, CPalette*);
    int (*indexed8ToBgr24)(const unsigned char*, unsigned char*, short, short, unsigned short, unsigned short, int, const unsigned char*, CPalette*);
    int (*indexed8ToXrgb32)(const unsigned char*, unsigned int*, short, short, short, short, int, const unsigned char*, CPalette*);
    const char* (*indexed8To16)(const unsigned char*, unsigned short*, short, short, unsigned short, unsigned short, int, const unsigned char*, CPalette*);
    void* indexed8ToRgb444;
    void* fromUnsupported16[8];
    void* rgb555ToNoFormat;
    const char* (*rgb555ToIndexed8)(const unsigned short*, unsigned char*, short, short, unsigned short, unsigned short, unsigned int, unsigned int, unsigned int, CPalette*);
    void* rgb555ToUnsupported16;
    int (*rgb555ToRgb555)(const unsigned short*, unsigned short*, short, short, unsigned short, unsigned short, unsigned int);
    int (*rgb555ToBgr24)(const unsigned short*, unsigned char*, short, short, unsigned short, unsigned short, int);
    int (*rgb555To32)(const unsigned short*, unsigned int*, short, short, short, unsigned short, unsigned int);
    int (*rgb555ToRgb565)(const unsigned short*, unsigned short*, short, short, short, short, int);
    void* rgb555ToRgb444;
    void* bgr24ToNoFormat;
    const char* (*bgr24ToIndexed8)(const unsigned char*, unsigned char*, short, short, unsigned short, unsigned short, unsigned int, unsigned int, unsigned int, CPalette*);
    void* bgr24ToUnsupported16;
    int (*bgr24ToRgb555)(const unsigned char*, unsigned short*, short, short, unsigned short, unsigned short, unsigned int);
    int (*bgr24ToBgr24)(const unsigned char*, unsigned char*, short, short, unsigned short, unsigned short, unsigned int);
    int (*bgr24To32)(const unsigned char*, unsigned char*, short, short, short, short, int);
    int (*bgr24ToRgb565)(const unsigned char*, unsigned short*, short, short, unsigned short, unsigned short, unsigned int);
    int (*bgr24ToRgb444)(const unsigned char*, unsigned short*, short, short, unsigned short, unsigned short, unsigned int);
    void* xrgb32ToNoFormat;
    void* xrgb32ToIndexed8;
    void* xrgb32ToUnsupported16;
    void* xrgb32ToRgb555;
    void* xrgb32ToBgr24;
    int (*copy32)(const unsigned int*, unsigned int*, short, short, short, short, unsigned int);
    void* xrgb32ToRgb565;
    int (*pack32To16)(const unsigned char*, unsigned short*, short, short, short, short, int);
    void* rgb565ToNoFormat;
    void* rgb565ToIndexed8;
    void* rgb565ToUnsupported16;
    int (*rgb565ToRgb555)(const unsigned short*, unsigned short*, short, short, short, short, int);
    void* rgb565ToBgr24;
    void* rgb565To32;
    int (*rgb565ToRgb565)(const unsigned short*, unsigned short*, short, short, unsigned short, unsigned short, unsigned int);
    void* rgb565ToRgb444;
    void* fromRgb444[8];
};
#pragma pack(pop)

int BlitIndexed8(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, int transparentColor, const unsigned char* translation, CPalette* sourcePalette, CPalette* destinationPalette);
int Blit16(const unsigned short* source, unsigned short* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey);
int BlitRgb555ToRgb565(const unsigned short* source, unsigned short* destination, short sourcePitch, short destinationPitch, short width, short height, int transparentColor);
int BlitRgb565ToRgb555(const unsigned short* source, unsigned short* destination, short sourcePitch, short destinationPitch, short width, short height, int transparentColor);
int BlitRgb555ToBgr24(const unsigned short* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, int colorKey);
int BlitBgr24(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey);
const char* BlitIndexed8To16Packed(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, short height, int transparentIndex, const unsigned char* remap, CPalette* palette);
const char* BlitIndexed8To16(const unsigned char* source, unsigned short* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, int transparentIndex, const unsigned char* remap, CPalette* palette);
int BlitIndexed8ToBgr24(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, int transparentIndex, const unsigned char* remap, CPalette* palette);
int BlitBgr24ToRgb555(const unsigned char* source, unsigned short* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey);
int BlitBgr24ToRgb565(const unsigned char* source, unsigned short* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int transparentColor);
int BlitBgr24ToRgb444(const unsigned char* source, unsigned short* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey);
const char* BlitBgr24ToIndexed8(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int colorKey, unsigned int unused1, unsigned int unused2, CPalette* palette);
const char* Blit16ToIndexed8(const unsigned short* source, unsigned char* destination, short sourcePitch, short destinationPitch, unsigned short width, unsigned short height, unsigned int transparentColor, unsigned int unused1, unsigned int unused2, CPalette* palette);
int BlitIndexed8ToXrgb32(const unsigned char* source, unsigned int* destination, short sourcePitch, short destinationPitch, short width, short height, int transparentIndex, const unsigned char* remap, CPalette* paletteInfo);
int Blit16To32(const unsigned short* source, unsigned int* destination, short sourcePitch, short destinationPitch, short width, unsigned short height, unsigned int colorKey);
int Blit24To32(const unsigned char* source, unsigned char* destination, short sourcePitch, short destinationPitch, short width, short height, int colorKey);
int Blit32To32(const unsigned int* source, unsigned int* destination, short sourcePitch, short destinationPitch, short width, short height, unsigned int colorKey);
int Blit32To16(const unsigned char* source, unsigned short* destination, short sourcePitch, short destinationPitch, short width, short height, int colorKey);
void InitializePixelBlitTable(void* storage);

extern unsigned short g_remappedPalette16[256];
extern unsigned short g_remappedPalette16Packed[256];
extern unsigned int g_remappedPalette32[256];
extern unsigned int g_remappedPalette24[256];
