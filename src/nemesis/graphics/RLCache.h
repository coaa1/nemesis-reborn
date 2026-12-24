#pragma once
#include "base/Geometry.h"
#include "base/IntrusiveHashTable.h"
#include "base/IntrusiveList.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"

class CBitmap;
class CDC;
class CFile;
class CObject;
class CPalette;
class CRunLengthImage;
class FSPtrPool;
class IntrusiveHashTable;
class IntrusiveSinglyLinkedList;
class Rect32;
struct ResourceCacheEntry;
struct RlePaletteBlend;
class TaggedPointerPool;

#pragma pack(push, 2)
class CRLCache : public CRL, virtual public CObject
{
public:
    virtual ~CRLCache();
    virtual const char* AcquireResource(unsigned int resourceType, const char* name, void* output, unsigned int size);
    virtual const char* SaveResource(int resourceType, char* name, void* resource, unsigned int context);
    virtual const char* ReleaseResource(unsigned int resourceType, void* resourceSlot);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CRLCache(TaggedPointerPool* provider, unsigned int entryCount, unsigned int cacheLimit, int (__cdecl *describeResource)(int, const CObject*, int*, short*));
    unsigned int TrimCache(unsigned int sizeLimit);

    FSPtrPool entryPool;
    IntrusiveSinglyLinkedList idleEntries;
    IntrusiveHashTable nameIndex;
    IntrusiveHashTable valueIndex;
    unsigned int cachedSize;
    unsigned int cacheSizeLimit;
    int (__cdecl *describeResource)(int, const CObject*, int*, short*);
};

#pragma vtordisp(push, 0)
// Encoded run-length image data, palette, dimensions, and row offset mode.
class CRunLengthImage : virtual public CObject
{
public:
    int IsTransparent(int x, int y);
    CRunLengthImage();
    ~CRunLengthImage();
    void Draw(CDC* destination, int x, int y, int drawWidth, int drawHeight, int sourceX, int sourceY, const unsigned short* colorTable);
    void DrawToBitmap(CBitmap* destination, int x, int y, int drawWidth, int drawHeight, int sourceX, int sourceY, const unsigned short* colorTable);
    void Encode(CBitmap* source, unsigned int transparentColor, const Rect32* rect, int maskOnly);
    void EncodeWithWideOffsets(CBitmap* source, unsigned int transparentColor, const Rect32* rect, int maskOnly);

    unsigned char* data;
    int ownsData;
    int width;
    int height;
    unsigned short bitsPerPixel;
    short format;
    unsigned int dataSize;
    CPalette* palette;
    int encodingParameter;
    int wideOffsets;
};
#pragma vtordisp(pop)

// A cached resource key, diagnostic metadata, name, and acquired value.
struct ResourceCacheEntry
{

    unsigned int resourceType;
    int size;
    unsigned int lockCount;
    char name[256];
    void* value;
};

// A cached resource with its size, flags, reference count, name and value.
struct ResourceCacheRecord
{

    unsigned int resourceType;
    unsigned int size;
    unsigned short flags;
    unsigned short references;
    char name[256];
    void* value;
    ResourceCacheRecord* idleNext;
    ResourceCacheRecord* idlePrevious;
    ResourceCacheRecord* nameHashNext;
    ResourceCacheRecord* valueHashNext;
    unsigned char reserved[4];   // allocated by the original (pool element size 0x124), never read or written
};

// Reference-counted entry of the resource cache, indexed by name and by acquired value.
struct CachedResource
{

    unsigned int resourceType;
    unsigned int size;
    unsigned char flags;
    unsigned short references;
    char name[256];
    void* value;
    CachedResource* idleNext;
    CachedResource* idlePrevious;
    CachedResource* nameHashNext;
    CachedResource* valueHashNext;
    unsigned char reserved[4];   // allocated by the original (pool element size 0x124), never read or written
};
#pragma pack(pop)

void ReportLockedResource(const ResourceCacheEntry* resource);
unsigned int HashResourceNameKey(const ResourceCacheEntry* entry, unsigned int modulus);
short CompareResourceNameKeys(const ResourceCacheEntry* left, const ResourceCacheEntry* right);
unsigned int HashResourceValueKey(const ResourceCacheEntry* entry, unsigned int modulus);
short CompareResourceValueKeys(const ResourceCacheEntry* left, const ResourceCacheEntry* right);
int DescribeFontResourceProperty(int property, const CObject* resource, int* result, short* flag);
CRunLengthImage* LoadRLECache(CFile* stream, const char** error, int copyData, void* (__cdecl *resolve)(unsigned int));
const char* SaveRLECache(CFile* output, CRunLengthImage* image, int writeRaw, int (__cdecl *mapData)(void*, unsigned int));
void InitializeRLEBlitters();
void BlitRLE16ToBitmap16(CRunLengthImage* image, CBitmap* destination, int destinationX, int destinationY, int sourceX, int sourceY, int width, int height, const unsigned short* palette);
void DrawPalettedRleSprite16(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY, int sourceX, int sourceY, int width, int height, const unsigned short* palette);
void DarkenSurfaceThroughRleMask16(CRunLengthImage* mask, CBitmap* surface, int destinationX, int destinationY, int sourceX, int sourceY, int width, int height, const unsigned short* palette);
void BlendRleSpriteRGB555(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY, int sourceX, int sourceY, int width, int height, unsigned char** blendTable);
void BlendPalettedRleSpriteRGB555(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY, int sourceX, int sourceY, int width, int height, const RlePaletteBlend* blend);

extern int g_resourceErrorState;
extern const int kImageVirtualBaseDisplacements[2];
extern const char* g_rlCacheClassName;
