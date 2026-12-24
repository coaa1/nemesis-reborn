#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/TextImage.h"
#include "resource/File.h"
#include "resource/IndexedResourceReader.h"

struct BitmapFontDescription;
class CBitmap;
class CFile;
class CMemoryDC;
struct FontTextStyle;
class IndexedResourceReader;
struct ListFontMetrics;
class Point16;
class Rect16;

unsigned int MeasureTextWidth(void* fontObject, const char* textBytes, int length);
void DrawText(int targetHandle, void* fontObject, int x, int y, const char* textBytes, int length, int flags);

#pragma pack(push, 2)
// Serialized metrics and glyph table for a bitmap font.
struct BitmapFontDescription
{

    char serializedName[32];
    unsigned short height;
    unsigned short glyphWidth;
    unsigned char glyphSizeExtension[4];
    unsigned short lineSpacing;
    unsigned char lineSpacingExtension[4];
    unsigned short characterOverlap;
    short glyphCount;
    unsigned char characterWidths[256];
    unsigned char glyphTablePrefix[4];
    unsigned char bitmapGlyphTable[252];
};

// A text style carrying an eight-bit drawing color.
struct FontTextStyle
{

    unsigned char reserved;   // never read or written by the font drawing code
    unsigned char color;
};

class CFont : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CFont();
    virtual int Initialize(CBitmap* replacement, const BitmapFontDescription* description);
    virtual const char* Load(CFile* stream);
    virtual int Save(CFile* stream);
    virtual int MeasureTextWidth(const unsigned char* text, int length);
    virtual unsigned int GetListMetrics(unsigned int character);
    virtual unsigned short GetHeight();
    virtual int CountCharactersThatFit(short availableWidth, const char* text, int length);
    virtual void DrawText(CMemoryDC* target, int x, int y, const unsigned char* text, int count, const FontTextStyle* style);
    virtual void DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* color, unsigned int drawParameter);
    virtual void DrawColoredText(CMemoryDC* renderer, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* colors, unsigned int colorCount);
    CFont()
    {
    }
    // List controls keep their resource font behind a CFont pointer.
    ListFontMetrics* GetListMetrics(ListFontMetrics* metrics)
    {
        IndexedResourceReader* resourceFont = reinterpret_cast<IndexedResourceReader*>(this);
        return reinterpret_cast<ListFontMetrics*>(resourceFont->CopySelectedEntryIntegersAsFloats(&metrics->height));
    }

    char serializedName[32];
    unsigned short height;
    unsigned short glyphWidth;
    unsigned char glyphSizeExtension[4];
    unsigned short lineSpacing;
    unsigned char lineSpacingExtension[4];
    unsigned short characterOverlap;
    short glyphCount;
    unsigned char characterWidths[256];
    unsigned char glyphTablePrefix[4];
};

class CBMPFont : public CFont
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CBMPFont();
    virtual int Initialize(CBitmap* replacement, const BitmapFontDescription* description);
    virtual const char* Load(CFile* stream);
    virtual int Save(CFile* stream);
    virtual void DrawText(CMemoryDC* target, int x, int y, const unsigned char* text, int count, const FontTextStyle* style);
    virtual void DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* color, unsigned int drawParameter);
    virtual void DrawColoredText(CMemoryDC* renderer, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* colors, unsigned int colorCount);
    CBMPFont();

    unsigned char bitmapGlyphTable[252];
    CBitmap* bitmap;
    unsigned int transparentColor;
};

class CSFont : public CFont
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CSFont();
    virtual const char* Load(CFile* stream);
    virtual int Save(CFile* stream);
    virtual void DrawText(CMemoryDC* target, int x, int y, const unsigned char* text, int count, const FontTextStyle* style);
    virtual void DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* color, unsigned int drawParameter);
    virtual void DrawColoredText(CMemoryDC* renderer, unsigned int x, unsigned int y, const unsigned char* text, int length, const unsigned int* colors, unsigned int colorCount);
    virtual int SetFontData(unsigned char* replacement, const BitmapFontDescription* description);
    CSFont();
    unsigned int DrawGlyph(const unsigned char* source, unsigned char* destination, short x, unsigned int y, short width, int height, short pitch, short pixelFormat, const Rect16* clip);

    unsigned char bitmapGlyphTable[252];
    unsigned char* glyphData;
    short glyphOffsets[256];
    unsigned int glyphDataSize;
    unsigned int textColor;
};
#pragma pack(pop)

void DrawAndMeasureWideText(Point16 topLeft, Point16 bottomRight, Point16* extent, void* fontObject, const unsigned short* text, int length, void* surfaceObject, int foreground, int background, bool centered, bool rightAligned, bool splitNewlines, bool wrapWords);
int DrawAndMeasureDualFontWideText(Point16 origin, Point16 limit, Point16* extent, void* fontObject, void* alternateFontObject, signed char toggleCharacter, const unsigned short* text, int length, void* surfaceObject, int foreground, int background, char centered, char rightAligned, int unused, char wrapWords);

extern const char g_sFontFileSignature[4];
extern const unsigned char kFontSignatureTerminatorByte;
extern const char* g_fontClassName;
extern const char* g_bmpFontClassName;
extern const char* g_csFontClassName;
