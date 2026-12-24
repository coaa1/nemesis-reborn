#pragma once
#include "base/Object.h"

struct BlendTableCacheEntry;
class CPalette;
struct HsvComponents;

void FindNearestColor(const unsigned int* colors, int count, const unsigned int* target, int* bestIndex, short* bestDistance);

#pragma pack(push, 2)
class CPalette : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CPalette();
    virtual const char* GetColor(unsigned int index, unsigned int* color);
    virtual const char* SetColor(unsigned int index, const unsigned int* color);
    virtual const char* FindNearestColorInRange(const unsigned char* color, unsigned int first, unsigned int last, int* resultIndex, short* bestDistance);
    virtual int FindNearestColor(const unsigned char* color, unsigned int* resultIndex);
    virtual const char* BuildColorIndexLookup();
    virtual const char* BuildColorCandidateBuckets();
    virtual const char* BuildRgb555Colors();
    virtual const char* BuildRgb565Colors();
    CPalette();
    CPalette(const CPalette* source);
    unsigned int Resize(int colorCount);

    unsigned int colorsHandle;
    unsigned int colorCount;
    unsigned int colorIndexLookupHandle;
    unsigned int colorCandidateBucketsHandle;
    unsigned int rgb555ColorsHandle;
    unsigned int rgb565ColorsHandle;
};

// A cached blend table, its RGB key, pixel format and access counter.
struct BlendTableCacheEntry
{

    unsigned int lastAccess;
    unsigned char red;
    unsigned char green;
    unsigned char blue;
    unsigned char colorHighByte;
    unsigned short format;
    void* table;
};

// Packed sixteen-entry color blending table cache with last-result shortcut.
class BlendTableCache
{
public:
    void ReleaseTables();
    void* GetBlendTable(unsigned char* color, int format, CPalette* palette);
    BlendTableCache() : accessCounter(0)
    {
        for (BlendTableCacheEntry& entry : entries)
        {
            entry.lastAccess = 0;
            entry.blue = 0;
            entry.green = 0;
            entry.red = 0;
            entry.format = 0;
            entry.table = nullptr;
        }
    }

    unsigned int accessCounter;
    unsigned int lastColor;
    void* lastTable;
    short lastFormat;
    BlendTableCacheEntry entries[16];
};

// Hue, saturation and value in fixed-point units with 4096 representing one.
struct HsvComponents
{

    unsigned short hue;
    unsigned short saturation;
    unsigned short value;
};
#pragma pack(pop)

void __stdcall BuildIndexedColorBlendTable(unsigned char* destination, const unsigned char* color, CPalette* palette);
void __stdcall BuildColorChannelBlendTables(unsigned char* tables, const unsigned char* color);
void __stdcall Build555ColorBlendTable(unsigned short* table, const unsigned char* color);
void __stdcall Build565ColorBlendTable(unsigned short* table, const unsigned char* color);
void InitializeBlendTableCache();
void DestroyBlendTableCache();
int ConvertBgrToHsv(void* hsv, const void* bgr);
void ConvertHsvToBgr(void* bgr, const void* hsv);
int CollectColorCubeCandidates(unsigned int* output, short red, short green, short blue, const unsigned int* colors, unsigned int count, int* distances);
void BuildPaletteTranslation(unsigned char* translation, CPalette* sourcePalette, CPalette* destinationPalette, int first, int last);
void BuildRgb555SaturationValuePalette(unsigned int color, unsigned short* destination);
unsigned char QuantizeHsvSaturationValue(const HsvComponents* components);

extern const char* const kFontRangeOutOfBoundsError;
extern const char* g_paletteClassName;
extern const char* g_paletteResizeError;
extern const char* g_paletteIndexOutOfRangeError;
