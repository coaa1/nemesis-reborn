#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "graphics/Palette.h"

struct BitmapDrawTarget;
class CBitmap;
class CDC;
class CFile;
class CPalette;
class Point16;
class Point32;
class Rect16;
class Rect32;
class SharedBitmap;

#pragma pack(push, 2)
class CBitmap : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CBitmap()
    {
        delete palette;
        if (pixelsHandle)
        {
            FreeMemoryHandle(pixelsHandle);
            pixelsHandle = 0;
        }
    }
    virtual const char* Create(short bitmapWidth, short bitmapHeight, short format, CPalette* ownedPalette, int orientation, unsigned int extraBytes);
    virtual int SetOrientation(short direction);
    virtual const char* ConvertRGB555ToRGB565();
    virtual void* GetPixelAddress(short x, short y);
    CBitmap();
    CBitmap(const CBitmap& source);
    unsigned int GetPixel(int x, int y);
    void SetPixel(int x, int y, unsigned int color);
    Rect16* GetBounds(Rect16* bounds);
    void Destructor()
    {
        CBitmap::~CBitmap();
    }
    void Destroy()
    {
        CBitmap::~CBitmap();
    }

    unsigned int pixelsHandle;
    short width;
    short height;
    short bitsPerPixel;
    short pitch;
    unsigned int pixelBytes;
    unsigned short pixelFormat;
    CPalette* palette;
};

// Cached bitmap pointer and reference count, retained until unused-cache purging.
class SharedBitmap
{
public:
    void ForwardDrawToTarget(CDC* target, unsigned int destinationX, unsigned int destinationY, unsigned int copyWidth, unsigned int copyHeight, unsigned int sourceX, unsigned int sourceY, unsigned int options, unsigned int transparentColor);
    CBitmap* GetBitmap();
    Rect32* GetBounds(Rect32* output);
    void AddReference();
    SharedBitmap(CBitmap* bitmap) : bitmap(bitmap), referenceCount(1)
    {
    }

    CBitmap* bitmap;
    unsigned int referenceCount;
};

// A drawing context and its bitmap used to shade polygon spans.
struct BitmapDrawTarget
{

    CDC* context;
    CBitmap* bitmap;
};
#pragma pack(pop)

CBitmap* LoadBitmapFromStream(CFile* stream, const char** errorOut, int headerOnly);
const char* SaveBitmapToStream(CFile* file, CBitmap* bitmap, int mode);
CBitmap* LoadBitmapFromFile(const char* filename, const char** errorOut, int headerOnly);
const char* SaveBitmapToFile(const char* filename, CBitmap* bitmap, int mode);
void BuildDitherMatrix8x8(signed char* buffer, short amplitude);
const char* ConvertBgr24ToRgb555Dithered(const void* source, unsigned short* destination, short sourcePitch, short destinationPitch, int width, int height, unsigned int transparentColor, const signed char* dither, int firstConversionOption, int secondConversionOption);
void DownsampleImage2x(CBitmap* source, CBitmap* destination);
const char* DecodeRle32(void* destination, unsigned int byteCount, CFile* stream);
CBitmap* LoadTgaFromStream(CFile* stream, const char** errorOut);
CBitmap* LoadTgaFromFile(const char* filename, const char** errorOut);
void AccumulateRgb555Column(float* red, float* green, float* blue, const unsigned short* pixels, short pitchBytes, float start, float end);
void ResampleRgb555Bitmap(CBitmap* destination, Point16 first, Point16 last, CBitmap* source, const Rect16* sourceRect, const Rect16* clip);
void EnumerateBitmapTileGrid(int* columnCount, int* rowCount, unsigned short* rowIds, const char* directory, const char* prefix);
void FindCommonImageFilenamePrefix(const char* directory, char* prefix);
CBitmap* LoadTiledBitmap(int* columns, int* rows, const char* directory, char* prefix);
void Move16BitSurfaceRectangle(CBitmap* surface, int sourceX, int sourceY, int destinationX, int destinationY, unsigned int width, unsigned int rows);
const char* ConvertBitmapToRgb555(CBitmap* source, CBitmap** destination, int useDithering);
CBitmap* LoadRgb555Bitmap(const char* filename, const char** error);
int ApplyColorMask24(CBitmap* destination, CBitmap* mask, unsigned int replacementColor, unsigned int alternateColor);
int ReplaceColorsExcept24(CBitmap* bitmap, unsigned int replacementColor, unsigned int preservedColor);
void DarkenRectangle(CDC* drawingObject, Point16 topLeft, Point16 bottomRight);
unsigned int CalculateBitmapAverageColor(CBitmap* bitmap);
void InitializeSharedBitmapFilenameTree();
void DestroySharedBitmapFilenameTreeOnce();
void InitializeSharedBitmapReverseTree();
void DestroySharedBitmapReverseTreeOnce();
SharedBitmap* AcquireSharedBitmap(const char* filename, const char** error);
void ReleaseSharedBitmap(SharedBitmap* bitmap);
void PurgeUnusedSharedBitmaps();
void DarkenClippedPolygon(const stl::vector<Point32>* polygon, const Rect32* clip, BitmapDrawTarget* target);

extern const float kResampleFractionEpsilon;
extern const float kResampleFullCoverageThreshold;
extern const float kResampleCoordinateBias;
extern const char* const kMissingBitmapStreamError;
extern const char* g_errorInvalidBitmapSignature;
extern const char* g_bitmapClassName;
extern const char* g_errorUnsupportedBitmapFormat;
extern const char* const kBitmapPixelAllocationFailureError;
extern unsigned int g_sharedBitmapPurgeThreshold;
extern unsigned char g_ditherClampLow[256];
extern unsigned char g_ditherClampIdentity[256];
extern unsigned char g_ditherClampHigh[256];
extern unsigned char* g_ditherClampTable;
extern stl::map<SharedBitmap*, stl::map<stl::string, SharedBitmap*>::iterator> g_sharedBitmapCacheNodes;
extern unsigned int g_sharedBitmapReverseTreeCount;
extern unsigned char g_sharedBitmapReverseTreeConstructorTag;
extern unsigned char g_sharedBitmapReverseTreeDestructionFlags;
extern unsigned char g_sharedBitmapFilenameTreeDestructionFlags;
extern stl::map<stl::string, SharedBitmap*> g_sharedBitmapsByFilename;
extern unsigned int g_sharedBitmapFilenameTreeCount;
extern unsigned char g_sharedBitmapFilenameTreeConstructorTag;
extern unsigned int g_sharedBitmapUnusedReleaseCount;
