#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/RLCache.h"

class CBitmap;
class CBitmapImage;
class CDC;
class CImage;
class CObject;
class CPalette;
class CRunLengthImage;
class CVXImage;
class FileReadCursor;
class MappedFileAccessor;
class Rect32;
struct RleEffectBlitterTable;
struct RleImageCell;
struct RlePaletteBlend;

#pragma pack(push, 2)
class CVXImage : public CImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXImage();
    virtual unsigned short GetWidth();
    virtual unsigned short GetRows();
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format) = 0;
    virtual Rect32* GetBounds(Rect32* bounds) = 0;
    virtual Rect32* GetFrameBounds(Rect32* bounds) = 0;
    virtual void DrawToBitmapWithOptions(void* target, int x, int y, void* options) = 0;
    virtual void DrawWithOptions(void* target, int x, int y, void* options) = 0;
    virtual const char* SaveToStream(void* stream, int option) = 0;
    virtual const char* LoadFromStream(void* stream, int option) = 0;
    virtual void Clone(CVXImage** result) = 0;
    virtual CVXImage* CopyTo(CObject* destination) = 0;
    virtual unsigned int IsPixelTransparent(unsigned int x, unsigned int y);
    CVXImage() : CImage(), imageKind(1)
    {
    }

    int imageKind;
};

class CVXBmpImage : public CVXImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXBmpImage();
    virtual const char* SetOffset(int x, int y);
    virtual int GetOffsetX();
    virtual int GetOffsetY();
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual int GetCellWidth();
    virtual int GetCellHeight();
    virtual const char* SetProperty(unsigned int property, unsigned int value);
    virtual int GetProperty(int property);
    virtual int HasTransparency();
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format);
    virtual Rect32* GetBounds(Rect32* bounds);
    virtual Rect32* GetFrameBounds(Rect32* bounds);
    virtual void DrawToBitmapWithOptions(void* target, int x, int y, void* options);
    virtual void DrawWithOptions(void* target, int x, int y, void* options);
    virtual const char* SaveToStream(void* stream, int option);
    virtual const char* LoadFromStream(void* stream, int option);
    virtual unsigned int IsPixelTransparent(unsigned int x, unsigned int y);
    CVXBmpImage() : CVXImage(), bitmapImage()
    {
    }
    void Clone(CVXImage** result) override
    {
    }
    CVXImage* CopyTo(CObject* destination) override
    {
        return nullptr;
    }

    CBitmapImage bitmapImage;
};

// An encoded image cell and its inclusive bounds.
struct RleImageCell
{

    CRunLengthImage* image;
    Rect32 bounds;
};

class CVXRLEImage : public CVXImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXRLEImage();
    virtual const char* SetOffset(int x, int y);
    virtual const char* SetOffsetX(unsigned int x);
    virtual const char* SetOffsetY(unsigned int y);
    virtual int GetOffsetX();
    virtual int GetOffsetY();
    virtual int GetCellWidth();
    virtual int GetCellHeight();
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format);
    virtual Rect32* GetBounds(Rect32* bounds);
    virtual Rect32* GetFrameBounds(Rect32* bounds);
    virtual void DrawToBitmapWithOptions(void* target, int x, int y, void* options);
    virtual void DrawWithOptions(void* target, int x, int y, void* options);
    virtual const char* SaveToStream(void* stream, int option);
    virtual const char* LoadFromStream(void* stream, int option);
    virtual void Clone(CVXImage** result);
    virtual CVXImage* CopyTo(CObject* destination);
    virtual unsigned int IsPixelTransparent(unsigned int x, unsigned int y);
    const char* LoadColorVariantFiles(const char* filename, int columns, int rows);
    const char* EncodeColorVariantBitmapCells(CBitmap* first, CBitmap* second, CBitmap* third, int columns, int rows);
    const char* QuantizeAndEncodeBitmapCells(CBitmap* source, int columns, int rows);
    const char* LoadAndEncodeBitmapCells(const char* filename, int columns, int rows);
    void DrawFrameWithOptions(CDC* target, int x, int y, int frameIndex, const unsigned short* colorTable, const unsigned char* blendTable);
    void DrawFrameToBitmapWithOptions(CBitmap* target, int x, int y, int frameIndex, const unsigned short* colorTable, const unsigned char* blendTable);
    void GetCurrentFrame(CRunLengthImage** frame, Rect32* bounds);
    int EncodeBitmapCells(CBitmap* bitmap, int columns, int rows);
    CVXRLEImage() : CVXImage(), transparentColor(nullptr), ownsBitmap(0), column(0), row(0), columnCount(0), palette(nullptr)
    {
    }
    int GetCurrentFrameIndex() const
    {
        return row * column + ownsBitmap;
    }
    const RleImageCell& GetCell(int frameIndex) const
    {
        return transparentColor[frameIndex];
    }

    RleImageCell* transparentColor;
    int ownsBitmap;
    int column;
    int row;
    int columnCount;
    Rect32 bounds;
    CPalette* palette;
};

class CVXRemapImage : public CVXImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXRemapImage();
    virtual const char* SetOffset(int x, int y);
    virtual int GetOffsetX();
    virtual int GetOffsetY();
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual int GetCellWidth();
    virtual int GetCellHeight();
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format);
    virtual Rect32* GetBounds(Rect32* bounds);
    virtual Rect32* GetFrameBounds(Rect32* bounds);
    virtual void DrawToBitmapWithOptions(void* target, int x, int y, void* options);
    virtual void DrawWithOptions(void* target, int x, int y, void* options);
    virtual const char* SaveToStream(void* stream, int option);
    virtual const char* LoadFromStream(void* stream, int option);
    virtual void Clone(CVXImage** result);
    virtual CVXImage* CopyTo(CObject* destination);
    virtual unsigned int IsPixelTransparent(unsigned int x, unsigned int y);
    virtual const char* SetSourceImage(CImage* sourceImage);
    virtual int MapColumn(int column);
    virtual int MapRow(int row);
    virtual int GetColumnMappingExtent();
    virtual int GetRowMappingExtent();
    CVXRemapImage() : CVXImage(), offsetX(-1), offsetY(-1), mappingColumns(-1), mappingRows(-1), sourceImage(nullptr)
    {
    }

    int offsetX;
    int offsetY;
    int mappingColumns;
    int mappingRows;
    CVXImage* sourceImage;
};

class CVXPingPongImage : public CVXRemapImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format);
    virtual int MapColumn(int column);
    virtual int MapRow(int row);
    virtual int GetRowMappingExtent();
};

class CVXReverseImage : public CVXRemapImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual const char* LoadFromFile(const char* filename, int columns, int rows, int format);
    virtual int MapColumn(int column);
    virtual int MapRow(int row);
};

// Component blend lookup table and RGB555 source palette.
struct RlePaletteBlend
{

    const unsigned char* table;
    const unsigned short* palette;
};

// The effect blitter table, with separate signatures for the two RGB555 blend entries.
struct RleEffectBlitterTable
{

    void* entriesBeforePalettedBlend[11];
    void (*blendPalettedRgb555)(CRunLengthImage*, CBitmap*, int, int, int, int, int, int, const RlePaletteBlend*);
    void* entriesBetweenBlends[15];
    void (*blendRgb555)(CRunLengthImage*, CBitmap*, int, int, int, int, int, int, unsigned char**);
    void* entriesAfterRgbBlend[36];
};

#pragma pack(push, 1)
// Stateless visitor that adds the RLE images it is shown to the memory map.
struct RleImageConverter
{
    static int __stdcall ConvertImage(const char* filename, int attributes);
};
#pragma pack(pop)
#pragma pack(pop)

bool AreThreeColorsSimilar(const void* first, const void* second, const void* third);
const char* LoadVXImageFromStream(void* stream, CVXImage** output, int option);
const char* LoadRLEImage(const char* filename, CVXImage** output);
const char* LoadImage(const char* filename, int columns, int rows, int format, CVXImage** output);
void InitializeRLEImageSystem();
void ReleaseRLEImageCaches();
int InvokeRleMemoryMapWriter(void* buffer, unsigned int count);
void* InvokeRleMemoryMapReader(unsigned int offset);
int BuildRLEMemoryMap();
const char* ConvertRleImagesInDirectory(const char* directory, unsigned int unused, int recursive, unsigned int allowedAttributes);
const char* __fastcall GetTranslatedStringData(const stl::string& value);

extern const double kPercentageFullScale;
extern const double kPaletteIntensityNormalization;
extern const double kPaletteChannelMaximum;
extern const double kHundredthScale;
extern const char* g_cvxImageClassName;
extern const char* g_cvxBmpImageClassName;
extern const char* g_cvxRemapImageClassName;
extern const char* g_cvxRleImageClassName;
extern const char* g_cvxPingPongImageClassName;
extern const char* g_cvxReverseImageClassName;
extern const char* const kRleFilenameSuffix;
extern const char kMemoryMapFilenameSuffix[5];
extern void (__cdecl *g_rleBlitters[64])(CRunLengthImage*, CBitmap*, int, int, int, int, int, int, const unsigned short*);
extern void (__cdecl **g_activeRleBlitters)(CRunLengthImage*, CBitmap*, int, int, int, int, int, int, const unsigned short*);
extern RleEffectBlitterTable g_effectRleBlitters;
extern unsigned char* g_brighteningTables[];
extern char g_rleAlternateFilename[];
extern unsigned char* g_darkeningTables[];
extern unsigned char* g_blendTables[];
extern MappedFileAccessor* g_rleMemoryMapReader;
extern FileReadCursor* g_rleMemoryMapWriter;
extern char g_rleConversionOutputPath[1024];
