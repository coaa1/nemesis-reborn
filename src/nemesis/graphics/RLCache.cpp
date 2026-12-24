#include "graphics/RLCache.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/IntrusiveHashTable.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "ui/GameControlLoader.h"

#include "stl/algorithm.h"

namespace
{
enum ResourceCacheFlags
{
    CacheWithoutReferences = 1,
    AcquireSeparatelyWhileReferenced = 8
};

struct ResourceCacheNode
{
    ResourceCacheEntry resource;
    ResourceCacheNode* idleNext;
    ResourceCacheNode* idlePrevious;
    ResourceCacheNode* nameHashNext;
    ResourceCacheNode* valueHashNext;
    unsigned char reservedStorage[4];
};

const unsigned int CachePoolElementsPerBlock = 50;
const unsigned int MinimumCachedResourceSize = 1;
const unsigned int DefaultCacheEntryAllocation = static_cast<unsigned int>(-1);
typedef unsigned int (__cdecl *IndexHashFunction)(const void*, unsigned int);
typedef short (__cdecl *IndexCompareFunction)(const void*, const void*);

enum ResourceProperty
{
    UnitSizeProperty = 1,
    AlternateUnitSizeProperty = 6,
    BitmapStorageSizeProperty = 9,
    FontStorageSizeProperty = 10,
    FixedStorageSizeProperty = 13
};

enum RleFormat
{
    IndexedRleFormat = 1,
    Rgb555RleFormat = 3,
    MaskRleFormat = 7
};

const unsigned int kMappedDataMarker = 0x6d6d6170;
const int kResourceFailureState = 3;
const int kBitmapHeaderSize = 26;
const int kFontHeaderSize = 566;
const int kFixedResourceSize = 65536;
const unsigned short kHalfRgb555Mask = 0x3def;
const unsigned short kHalfRgb565Mask = 0x7bef;
const int kPalettedBlitterIndex = 11;
const int kDirectBlitterIndex = 27;
const int kMaskBlitterIndex = 59;

#pragma pack(push, 1)
struct RleFileHeader
{
    char signature[4];
    unsigned int width;
    unsigned int height;
    short format;
    unsigned int dataSize;
    unsigned int paletteCount;
    int wideOffsets;
    int encodingParameter;
};
#pragma pack(pop)

CRunLengthImage* FailImageLoad(const char** error, const char* message, bool fatal)
{
    if (error)
    {
        *error = message;
    }
    if (fatal)
    {
        g_resourceErrorState = kResourceFailureState;
    }
    return nullptr;
}

const unsigned char* GetRleRow(const CRunLengthImage* image, int row)
{
    unsigned int offset;
    if (image->wideOffsets)
    {
        memcpy(&offset, image->data + row * sizeof(unsigned int), sizeof(offset));
    }
    else
    {
        unsigned short shortOffset;
        memcpy(&shortOffset, image->data + row * sizeof(unsigned short), sizeof(shortOffset));
        offset = shortOffset;
    }
    return image->data + offset;
}

struct RleRun
{
    const unsigned char* input;
    int x;
    unsigned int count;
};

RleRun FindRleRun(const unsigned char* input, int sourceX, int bytesPerPixel)
{
    int x = 0;
    for (;;)
    {
        x += *input++;
        const int distance = sourceX - x;
        const unsigned int count = *input++;
        if (distance <= 0)
        {
            return {input, x, count};
        }
        if (static_cast<int>(count) > distance)
        {
            return {input + distance * bytesPerPixel, sourceX, count - distance};
        }
        x += count;
        input += count * bytesPerPixel;
    }
}

enum : unsigned short
{
    NameInvalidated = 2,
    ReleaseImmediately = 4
};

enum CachedResourceFlags
{
    ResourceNameInvalidated = 2,   // no longer in the name index, so it cannot be found for reuse
    ResourceNotCacheable = 4
};

enum
{
    DefinitionResource = 7,
    FontResource = 13
};

// For these resource types the caller's slot is cleared even while other references remain.
bool ClearsSlotOnEveryRelease(unsigned int resourceType)
{
    switch (resourceType)
    {
    case DefinitionResource:
    case 9:
    case 10:
    case FontResource:
        return true;
    default:
        return false;
    }
}

// Bit of an entry's lock state: the entry has no node in the value index.
const unsigned int kNotInValueIndex = 1;

#pragma pack(push, 1)
struct ReleasedMemoryEntry
{
    unsigned int handle;
    void* cachedData;
    unsigned char references;
    unsigned char reserved;
    int (__cdecl *callback)(int operation, ReleasedMemoryEntry* entry, unsigned int argument);
};
#pragma pack(pop)

enum RunLengthFormat
{
    kBytePixels = 1,
    kWordPixels = 3,
    kMaskPixels = 7
};

const int kRleFormatCount = 8;
const short kRleMaskFormat = 7;
const unsigned int kShortOffsetCapacity = 65536;
const unsigned int kMaximumRunLength = 255;

struct CompactRowOffsetTable
{
    explicit CompactRowOffsetTable(unsigned int byteCount) : bytes(new unsigned char[byteCount])
    {
    }

    ~CompactRowOffsetTable()
    {
        delete[] bytes;
    }

    unsigned char* bytes;
};

bool IsTransparentPixel(const unsigned char* pixel, short bitsPerPixel, unsigned int color)
{
    switch (bitsPerPixel)
    {
    case 8:
        return *pixel == static_cast<unsigned char>(color);
    case 16:
        return *reinterpret_cast<const unsigned short*>(pixel) == static_cast<unsigned short>(color);
    case 24:
        return *pixel == static_cast<unsigned char>(color) &&
            *reinterpret_cast<const unsigned short*>(pixel + 1) == static_cast<unsigned short>(color >> 8);
    case 32:
        return *reinterpret_cast<const unsigned int*>(pixel) == color;
    default:
        return false;
    }
}

constexpr unsigned int ColorComponentBits = 5;
constexpr unsigned int ColorComponentMask = (1u << ColorComponentBits) - 1;
constexpr unsigned int GreenComponentMask = ColorComponentMask << ColorComponentBits;

unsigned int ReadRleOffset(const unsigned char*& offsets, bool wide)
{
    if (wide)
    {
        unsigned int offset;
        memcpy(&offset, offsets, sizeof(offset));
        offsets += sizeof(unsigned int);
        return offset;
    }
    unsigned short offset;
    memcpy(&offset, offsets, sizeof(offset));
    offsets += sizeof(unsigned short);
    return offset;
}

unsigned int FindFirstRleRun(const unsigned char*& source, int& x, int sourceX, unsigned int bytesPerPixel)
{
    for (;;)
    {
        x += *source++;
        if (x >= sourceX)
        {
            return *source++;
        }
        unsigned int runLength = *source;
        int end = x + runLength;
        if (end > sourceX)
        {
            source += 1 + (sourceX - x) * bytesPerPixel;
            runLength = end - sourceX;
            x = sourceX;
            return runLength;
        }
        x = end;
        source += 1 + runLength * bytesPerPixel;
    }
}

unsigned short ReadRlePixel(const unsigned char*& source)
{
    unsigned short color;
    memcpy(&color, source, sizeof(color));
    source += sizeof(color);
    return color;
}

unsigned short BlendRgb555(unsigned int color, unsigned int oldColor, const unsigned char* table)
{
    unsigned int red = table[((color >> ColorComponentBits) & GreenComponentMask)
        + ((oldColor >> (2 * ColorComponentBits)) & ColorComponentMask)];
    unsigned int green = table[(color & GreenComponentMask)
        + ((oldColor >> ColorComponentBits) & ColorComponentMask)];
    unsigned int blue = table[((color & ColorComponentMask) << ColorComponentBits)
        + (oldColor & ColorComponentMask)];
    return static_cast<unsigned short>((((red << ColorComponentBits) | green) << ColorComponentBits) | blue);
}
}

const char* CRLCache::GetClassName()
{
    return g_rlCacheClassName;
}

void* CRLCache::CastTo(const char* className)
{
    if (className == g_rlCacheClassName)
        return this;
    return CRL::CastTo(className);
}

CRLCache::CRLCache(TaggedPointerPool* provider, unsigned int entryCount, unsigned int cacheLimit,
    int (__cdecl *describe)(int, const CObject*, int*, short*))
    : CObject(),
      CRL(provider),
      entryPool(),
      idleEntries(nullptr, reinterpret_cast<unsigned char*>(offsetof(ResourceCacheNode, idleNext)),
          reinterpret_cast<unsigned char*>(offsetof(ResourceCacheNode, idlePrevious))),
      nameIndex(entryCount, reinterpret_cast<IndexHashFunction>(HashResourceNameKey), reinterpret_cast<IndexCompareFunction>(CompareResourceNameKeys), nullptr,
          offsetof(ResourceCacheNode, nameHashNext), 0),
      valueIndex(entryCount, reinterpret_cast<IndexHashFunction>(HashResourceValueKey), reinterpret_cast<IndexCompareFunction>(CompareResourceValueKeys), nullptr,
          offsetof(ResourceCacheNode, valueHashNext), 0)
{
    entryPool.SetBlockGeometry(sizeof(ResourceCacheNode), CachePoolElementsPerBlock);
    cacheSizeLimit = cacheLimit;
    cachedSize = 0;
    describeResource = describe;
}

void ReportLockedResource(const ResourceCacheEntry* resource)
{
    FormatSharedString("Locked resource (0x%08lx, %d bytes): %s\n",
                       resource->resourceType, resource->size, resource->name);
}

CRLCache::~CRLCache()
{
    TrimCache(0);
    valueIndex.VisitEntries(reinterpret_cast<void (__cdecl *)(unsigned int, unsigned int)>(ReportLockedResource), 0);
    FormatSharedString("RLCache ");
}

const char* CRLCache::AcquireResource(unsigned int resourceType, const char* name, void* output, unsigned int size)
{
    ResourceCacheRecord key;
    strcpy(key.name, name);
    key.resourceType = resourceType;
    ResourceCacheRecord* entry = static_cast<ResourceCacheRecord*>(nameIndex.Find(&key, nullptr));
    CObject** resource = static_cast<CObject**>(output);
    if (entry)
    {
        if ((entry->flags & AcquireSeparatelyWhileReferenced) && entry->references)
            return resourceProvider->AcquireResource(resourceType, name, output, size);
        if (!(entry->flags & CacheWithoutReferences) && !entry->references)
        {
            idleEntries.Remove(entry);
            cachedSize -= entry->size;
        }
        *resource = static_cast<CObject*>(entry->value);
        ++entry->references;
        return nullptr;
    }

    const char* error = resourceProvider->AcquireResource(resourceType, name, output, size);
    if (error)
        return error;

    short flags;
    int resourceSize = static_cast<int>(size);
    if (!describeResource(resourceType, *resource, &resourceSize, &flags))
        return nullptr;
    size = static_cast<unsigned int>(resourceSize);

    entry = static_cast<ResourceCacheRecord*>(entryPool.Allocate(DefaultCacheEntryAllocation));
    entry->resourceType = resourceType;
    entry->flags = flags;
    entry->size = size ? size : MinimumCachedResourceSize;
    strcpy(entry->name, name);
    entry->value = *resource;
    if (entry->flags & CacheWithoutReferences)
    {
        entry->references = 0;
        idleEntries.InsertAfter(reinterpret_cast<unsigned int>(entry), idleEntries.tailOffset);
        TrimCache(cacheSizeLimit - size);
    }
    else
    {
        entry->references = 1;
    }
    nameIndex.Insert(entry);
    if (entry->references)
        valueIndex.Insert(entry);
    return nullptr;
}

const char* CRLCache::SaveResource(int resourceType, char* name,
    void* requestResource, unsigned int context)
{
    ResourceCacheRecord key;
    strcpy(key.name, name);
    key.resourceType = resourceType;
    ResourceCacheRecord* entry = static_cast<ResourceCacheRecord*>(nameIndex.Find(&key, nullptr));
    if (entry && entry->references == 0)
    {
        resourceProvider->ReleaseResource(entry->resourceType, &entry->value);
        nameIndex.Remove(entry);
        if (!(entry->flags & CacheWithoutReferences))
            valueIndex.Remove(entry);
        idleEntries.Remove(entry);
        resourceProvider->ReleaseResource(entry->resourceType, &entry->value);
        entryPool.Free(entry);
    }
    else if (entry)
    {
        entry->flags |= NameInvalidated;
        nameIndex.Remove(entry);
    }
    return resourceProvider->SaveResource(resourceType, name, requestResource, context);
}

const char* CRLCache::ReleaseResource(unsigned int resourceType, void* resourceSlot)
{
    void** slot = static_cast<void**>(resourceSlot);
    CachedResource key;
    key.resourceType = resourceType;
    key.value = *slot;

    CachedResource* entry = static_cast<CachedResource*>(valueIndex.Find(&key, nullptr));
    if (!entry)
        return resourceProvider->ReleaseResource(resourceType, slot);

    --entry->references;
    if (entry->references == 0)
    {
        const bool nameIndexed = !(entry->flags & ResourceNameInvalidated);
        if (entry->size >= cacheSizeLimit || (entry->flags & ResourceNotCacheable))
        {
            if (nameIndexed)
                nameIndex.Remove(entry);
            valueIndex.Remove(entry);
            entryPool.Free(entry);
            return resourceProvider->ReleaseResource(resourceType, slot);
        }

        TrimCache(cacheSizeLimit - entry->size);
        if (nameIndexed)
            idleEntries.InsertAfter(reinterpret_cast<unsigned int>(entry), idleEntries.tailOffset);
        cachedSize += entry->size;
        *slot = nullptr;
    }

    if (ClearsSlotOnEveryRelease(resourceType))
        *slot = nullptr;
    return nullptr;
}

unsigned int CRLCache::TrimCache(unsigned int sizeLimit)
{
    while (cachedSize > sizeLimit)
    {
        // The idle list links entries by address, so its head offset is the entry itself.
        ResourceCacheEntry* entry = reinterpret_cast<ResourceCacheEntry*>(idleEntries.headOffset);
        if (!entry)
            break;

        cachedSize -= entry->size;
        nameIndex.Remove(entry);
        if (!(entry->lockCount & kNotInValueIndex))
            valueIndex.Remove(entry);

        idleEntries.Remove(entry);
        resourceProvider->ReleaseResource(entry->resourceType, &entry->value);
        entryPool.Free(entry);
    }
    return 0;
}

unsigned int HashResourceNameKey(const ResourceCacheEntry* entry, unsigned int modulus)
{
    return (HashFoldedCharacterSum(entry->name, modulus) + entry->resourceType) % modulus;
}

short CompareResourceNameKeys(const ResourceCacheEntry* left, const ResourceCacheEntry* right)
{
    if (left->resourceType < right->resourceType)
    {
        return -1;
    }
    if (left->resourceType > right->resourceType)
    {
        return 1;
    }
    return CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(left->name),
                                         reinterpret_cast<const unsigned char*>(right->name));
}

unsigned int HashResourceValueKey(const ResourceCacheEntry* entry, unsigned int modulus)
{
    return (entry->resourceType + reinterpret_cast<unsigned int>(entry->value)) % modulus;
}

short CompareResourceValueKeys(const ResourceCacheEntry* left, const ResourceCacheEntry* right)
{
    if (left->resourceType < right->resourceType)
    {
        return -1;
    }
    if (left->resourceType > right->resourceType)
    {
        return 1;
    }
    if (left->value < right->value)
    {
        return -1;
    }
    return left->value > right->value;
}

int DescribeFontResourceProperty(int property, const CObject* resource, int* result, short* flag)
{
    switch (property)
    {
    case UnitSizeProperty:
    case AlternateUnitSizeProperty:
        *result = 1;
        *flag = 1;
        return 1;
    case BitmapStorageSizeProperty:
        if (resource)
        {
            *result = static_cast<int>(static_cast<const CBitmap*>(resource)->pixelBytes + kBitmapHeaderSize);
        }
        *flag = 0;
        return 1;
    case FontStorageSizeProperty:
        if (resource)
        {
            const CFont* font = static_cast<const CFont*>(resource);
            unsigned int size = static_cast<int>(font->glyphCount);
            size *= static_cast<int>(static_cast<short>(font->glyphWidth));
            size *= static_cast<int>(static_cast<short>(font->height));
            *result = static_cast<int>(size + kFontHeaderSize);
        }
        *flag = 0;
        return 1;
    case FixedStorageSizeProperty:
        *result = kFixedResourceSize;
        *flag = 0;
        return 1;
    default:
        return 0;
    }
}

int CRunLengthImage::IsTransparent(int x, int y)
{
    if (x < 0 || x >= width || y < 0 || y >= height)
    {
        return 1;
    }

    const unsigned int rowOffset = wideOffsets
        ? reinterpret_cast<const unsigned int*>(data)[y]
        : reinterpret_cast<const unsigned short*>(data)[y];
    const unsigned char* run = data + rowOffset;
    unsigned int position = 0;
    while (static_cast<int>(position) < width)
    {
        position += *run++;
        if (static_cast<int>(position) >= x)
        {
            return 1;
        }

        const unsigned int length = *run;
        position += length;
        switch (format)
        {
        case kBytePixels:
            run += length + 1;
            break;
        case kWordPixels:
            run += length * 2 + 1;
            break;
        case kMaskPixels:
            ++run;
            break;
        }

        if (static_cast<int>(position) >= x)
        {
            break;
        }
    }
    return 0;
}

CRunLengthImage* LoadRLECache(CFile* stream, const char** error, int copyData,
                            void* (__cdecl *resolve)(unsigned int))
{
    if (!stream)
    {
        return FailImageLoad(error, g_invalidCompressionArgumentError, true);
    }

    RleFileHeader header;
    const char* status = stream->Read(&header, sizeof(header), nullptr);
    if (status)
    {
        return FailImageLoad(error, status, true);
    }
    if (memcmp(header.signature, "RLE2", sizeof(header.signature)) != 0)
    {
        return FailImageLoad(error, g_iniInvalidIntegerError, true);
    }

    CRunLengthImage* image = new CRunLengthImage;
    image->width = header.width;
    image->height = header.height;
    image->format = header.format;
    image->dataSize = header.dataSize;
    image->encodingParameter = header.encodingParameter;
    image->wideOffsets = header.wideOffsets;
    switch (image->format)
    {
    case IndexedRleFormat:
        image->bitsPerPixel = 8;
        break;
    case Rgb555RleFormat:
        image->bitsPerPixel = 16;
        break;
    case MaskRleFormat:
        image->bitsPerPixel = 1;
        break;
    }

    if (header.paletteCount)
    {
        image->palette = new CPalette;
        image->palette->Resize(header.paletteCount);
        void* colors = LockMemory(image->palette->colorsHandle);
        status = stream->Read(colors, header.paletteCount * sizeof(unsigned int), nullptr);
        UnlockMemory(image->palette->colorsHandle);
        if (status)
        {
            if (error)
            {
                *error = status;
            }
            delete image;
            g_resourceErrorState = kResourceFailureState;
            return nullptr;
        }
    }

    if (copyData)
    {
        image->data = static_cast<unsigned char*>(GetMemoryPool()->Allocate(image->dataSize));
        image->ownsData = 1;
        status = stream->Read(image->data, image->dataSize, nullptr);
        if (!status)
        {
            return image;
        }
        if (error)
        {
            *error = status;
        }
        delete image;
        g_resourceErrorState = kResourceFailureState;
        return nullptr;
    }

    if (!resolve)
    {
        if (error)
        {
            *error = g_rleMappingError;
        }
        delete image;
        return nullptr;
    }
    unsigned int token;
    status = stream->Read(&token, sizeof(token), nullptr);
    if (status || token != kMappedDataMarker)
    {
        if (error)
        {
            *error = status;
        }
        delete image;
        return nullptr;
    }
    status = stream->Read(&token, sizeof(token), nullptr);
    if (status)
    {
        if (error)
        {
            *error = status;
        }
        delete image;
        return nullptr;
    }
    unsigned char* data = static_cast<unsigned char*>(resolve(token));
    if (!data)
    {
        if (error)
        {
            *error = g_rleMappingError;
        }
        delete image;
        return nullptr;
    }
    image->data = data;
    image->ownsData = 0;
    return image;
}

const char* SaveRLECache(CFile* output, CRunLengthImage* image, int writeRaw,
                         int (__cdecl *mapData)(void*, unsigned int))
{
    RleFileHeader header;
    memcpy(header.signature, "RLE2", sizeof(header.signature));
    header.width = image->width;
    header.height = image->height;
    header.format = image->format;
    header.dataSize = image->dataSize;
    header.encodingParameter = image->encodingParameter;
    header.paletteCount = image->palette ? image->palette->colorCount : 0;
    header.wideOffsets = image->wideOffsets;
    output->Write(&header, sizeof(header), nullptr);

    if (header.paletteCount)
    {
        void* colors = LockMemory(image->palette->colorsHandle);
        if (!colors)
        {
            return g_errorHandleLockFailed;
        }
        const char* error = output->Write(colors, image->palette->colorCount * sizeof(unsigned int), nullptr);
        UnlockMemory(image->palette->colorsHandle);
        if (error)
        {
            return error;
        }
    }
    if (!image->data)
    {
        return g_errorHandleLockFailed;
    }
    if (writeRaw)
    {
        return output->Write(image->data, image->dataSize, nullptr);
    }
    if (!mapData)
    {
        return g_rleMappingError;
    }
    unsigned int marker = kMappedDataMarker;
    if (output->Write(&marker, sizeof(marker), nullptr))
    {
        return g_rleMappingError;
    }
    int token = mapData(image->data, image->dataSize);
    if (token == -1)
    {
        return g_rleMappingError;
    }
    return output->Write(&token, sizeof(token), nullptr);
}

CRunLengthImage::CRunLengthImage()
    : data(nullptr), ownsData(0), width(0), height(0), bitsPerPixel(0), format(0), dataSize(0),
      palette(nullptr), encodingParameter(-1), wideOffsets(1)
{
}

CRunLengthImage::~CRunLengthImage()
{
    if (data && ownsData)
    {
        GetMemoryPool()->Free(data);
    }
    delete palette;
}

void CRunLengthImage::Draw(CDC* destination, int x, int y, int drawWidth, int drawHeight,
    int sourceX, int sourceY, const unsigned short* colorTable)
{
    CBitmap* bitmap = destination->GetBackingBitmap();
    if (!bitmap)
    {
        return;
    }

    Rect16 clip;
    Point16 origin;
    destination->GetClipRect(&clip);
    destination->GetOrigin(&origin);
    clip.left = static_cast<short>(clip.left + origin.x);
    clip.top = static_cast<short>(clip.top + origin.y);
    clip.right = static_cast<short>(clip.right + origin.x);
    clip.bottom = static_cast<short>(clip.bottom + origin.y);

    if (sourceX < 0)
    {
        drawWidth += sourceX;
        x -= sourceX;
        sourceX = 0;
    }
    if (drawWidth + sourceX > width)
    {
        drawWidth = width - sourceX;
    }
    x += origin.x;
    if (x < clip.left)
    {
        drawWidth += x - clip.left;
        sourceX += clip.left - x;
        x = clip.left;
    }
    if (x + drawWidth - 1 > clip.right)
    {
        drawWidth = clip.right - x + 1;
    }
    if (drawWidth <= 0)
    {
        return;
    }

    if (sourceY < 0)
    {
        drawHeight += sourceY;
        y -= sourceY;
        sourceY = 0;
    }
    if (drawHeight + sourceY > height)
    {
        drawHeight = height - sourceY;
    }
    y += origin.y;
    if (y < clip.top)
    {
        drawHeight += y - clip.top;
        sourceY += clip.top - y;
        y = clip.top;
    }
    if (y + drawHeight - 1 > clip.bottom)
    {
        drawHeight = clip.bottom - y + 1;
    }
    if (drawHeight <= 0 || !g_activeRleBlitters)
    {
        return;
    }

    const int blitterIndex = static_cast<short>(bitmap->pixelFormat) + format * kRleFormatCount;
    g_activeRleBlitters[blitterIndex](this, bitmap, x, y, sourceX, sourceY, drawWidth, drawHeight, colorTable);
}

void CRunLengthImage::DrawToBitmap(CBitmap* destination, int x, int y, int drawWidth, int drawHeight,
    int sourceX, int sourceY, const unsigned short* colorTable)
{
    if (sourceX < 0)
    {
        drawWidth += sourceX;
        x -= sourceX;
        sourceX = 0;
    }
    if (drawWidth + sourceX > width)
    {
        drawWidth = width - sourceX;
    }
    if (drawWidth <= 0)
    {
        return;
    }

    if (sourceY < 0)
    {
        y -= sourceY;
        drawHeight += sourceY;
        sourceY = 0;
    }
    if (drawHeight + sourceY > height)
    {
        drawHeight = height - sourceY;
    }
    if (drawHeight <= 0 || !g_activeRleBlitters || !destination)
    {
        return;
    }

    const int blitterIndex = static_cast<short>(destination->pixelFormat) + format * kRleFormatCount;
    g_activeRleBlitters[blitterIndex](this, destination, x, y, sourceX, sourceY, drawWidth, drawHeight, colorTable);
}

void CRunLengthImage::Encode(CBitmap* source, unsigned int color, const Rect32* rectangle, int maskOnly)
{
    EncodeWithWideOffsets(source, color, rectangle, maskOnly);
    if (dataSize > kShortOffsetCapacity)
    {
        wideOffsets = 1;
        return;
    }

    const unsigned int* oldOffsets = reinterpret_cast<const unsigned int*>(data);
    wideOffsets = 0;
    const unsigned int shortTableSize = height * sizeof(unsigned short);
    const unsigned int wideTableSize = height * sizeof(unsigned int);
    CompactRowOffsetTable rowOffsets(shortTableSize);
    CPtrPool* pool = GetMemoryPool();
    unsigned char* compactData = static_cast<unsigned char*>(pool->Allocate(dataSize - shortTableSize));
    for (int row = 0; row < height; ++row)
    {
        reinterpret_cast<unsigned short*>(rowOffsets.bytes)[row] = static_cast<unsigned short>(oldOffsets[row] - shortTableSize);
    }

    CopyMemory(compactData, rowOffsets.bytes, shortTableSize);
    CopyMemory(compactData + shortTableSize, data + wideTableSize, dataSize - wideTableSize);
    dataSize -= shortTableSize;
    if (ownsData)
    {
        GetMemoryPool()->Free(data);
    }
    data = compactData;
    ownsData = 1;
}

void CRunLengthImage::EncodeWithWideOffsets(CBitmap* source, unsigned int color,
    const Rect32* rectangle, int maskOnly)
{
    int left = 0;
    int top = 0;
    if (rectangle)
    {
        left = rectangle->left;
        top = rectangle->top;
        width = rectangle->right - left + 1;
        height = rectangle->bottom - top + 1;
    }
    else
    {
        width = source->width;
        height = source->height;
    }

    encodingParameter = color;
    if (maskOnly)
    {
        format = kRleMaskFormat;
        bitsPerPixel = 1;
    }
    else
    {
        bitsPerPixel = source->bitsPerPixel;
        format = source->pixelFormat;
    }

    const int outputPixelBytes = bitsPerPixel >> 3;
    const int sourcePixelBytes = source->bitsPerPixel >> 3;
    const int capacity = ((outputPixelBytes + 2) * width + 5) * height;
    unsigned char* buffer = static_cast<unsigned char*>(GetMemoryPool()->Allocate(capacity));
    data = buffer;
    ownsData = 1;
    unsigned char* output = buffer + height * sizeof(unsigned int);

    LockMemory(source->pixelsHandle);
    unsigned char* row = static_cast<unsigned char*>(source->GetPixelAddress(left, top));
    unsigned int* rowOffsets = reinterpret_cast<unsigned int*>(buffer);
    for (int rowIndex = 0; rowIndex < height; ++rowIndex)
    {
        rowOffsets[rowIndex] = static_cast<unsigned int>(output - buffer);
        const unsigned char* pixel = row;
        int column = 0;
        while (column < width)
        {
            unsigned char* skipCount = output;
            *skipCount = 0;
            while (column < width && *skipCount < kMaximumRunLength &&
                IsTransparentPixel(pixel, source->bitsPerPixel, encodingParameter))
            {
                pixel += sourcePixelBytes;
                ++*skipCount;
                ++column;
            }

            unsigned char* copyCount = output + 1;
            output += 2;
            *copyCount = 0;
            while (column < width && *copyCount < kMaximumRunLength &&
                !IsTransparentPixel(pixel, source->bitsPerPixel, encodingParameter))
            {
                ++*copyCount;
                switch (bitsPerPixel)
                {
                case 8:
                case 16:
                case 24:
                case 32:
                    stl::copy(pixel, pixel + outputPixelBytes, output);
                    break;
                }
                output += outputPixelBytes;
                pixel += sourcePixelBytes;
                ++column;
            }
        }
        row += source->pitch;
    }

    dataSize = static_cast<unsigned int>(output - buffer);
    UnlockMemory(source->pixelsHandle);
    GetMemoryPool()->Reallocate(data, dataSize);
    ownsData = 1;
}

void InitializeRLEBlitters()
{
    for (auto& blitter : g_rleBlitters)
    {
        blitter = nullptr;
    }
    g_rleBlitters[kPalettedBlitterIndex] = DrawPalettedRleSprite16;
    g_rleBlitters[kDirectBlitterIndex] = BlitRLE16ToBitmap16;
    g_rleBlitters[kMaskBlitterIndex] = DarkenSurfaceThroughRleMask16;
    g_activeRleBlitters = g_rleBlitters;
}

void BlitRLE16ToBitmap16(CRunLengthImage* image, CBitmap* destination, int destinationX, int destinationY,
                         int sourceX, int sourceY, int width, int height, const unsigned short* palette)
{
    if (!LockMemory(destination->pixelsHandle))
    {
        return;
    }
    const int pitch = destination->pitch;
    const int right = sourceX + width - 1;
    unsigned char* row = static_cast<unsigned char*>(destination->GetPixelAddress(destinationX, destinationY));
    for (int rowIndex = 0; rowIndex != height; ++rowIndex)
    {
        RleRun run = FindRleRun(GetRleRow(image, sourceY + rowIndex), sourceX, sizeof(unsigned short));
        unsigned char* output = row + (run.x - sourceX) * sizeof(unsigned short);
        row += pitch;
        while (run.x <= right)
        {
            run.x += run.count;
            const int remaining = right + 1 - run.x;
            if (remaining < 0)
            {
                run.count += remaining;
            }
            memcpy(output, run.input, run.count * sizeof(unsigned short));
            output += run.count * sizeof(unsigned short);
            run.input += run.count * sizeof(unsigned short);
            const unsigned int skip = *run.input++;
            run.x += skip;
            output += skip * sizeof(unsigned short);
            run.count = *run.input++;
        }
    }
    UnlockMemory(destination->pixelsHandle);
}

void DrawPalettedRleSprite16(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY,
                             int sourceX, int sourceY, int width, int height, const unsigned short* suppliedPalette)
{
    if (!LockMemory(surface->pixelsHandle))
    {
        return;
    }
    const int pitch = surface->pitch;
    const unsigned short* palette = suppliedPalette;
    if (!palette)
    {
        if (!sprite->palette)
        {
            UnlockMemory(surface->pixelsHandle);
            return;
        }
        const unsigned int handle = surface->pixelFormat == Rgb555RleFormat
            ? sprite->palette->rgb555ColorsHandle : sprite->palette->rgb565ColorsHandle;
        palette = static_cast<const unsigned short*>(LockMemory(handle));
    }
    if (!palette)
    {
        UnlockMemory(surface->pixelsHandle);
        return;
    }

    const int right = sourceX + width - 1;
    unsigned char* row = static_cast<unsigned char*>(surface->GetPixelAddress(destinationX, destinationY));
    for (int rowIndex = 0; rowIndex != height; ++rowIndex)
    {
        RleRun run = FindRleRun(GetRleRow(sprite, sourceY + rowIndex), sourceX, 1);
        unsigned short* output = reinterpret_cast<unsigned short*>(row) + run.x - sourceX;
        row += pitch;
        while (run.x <= right)
        {
            run.x += run.count;
            const int remaining = right + 1 - run.x;
            if (remaining < 0)
            {
                run.count += remaining;
            }
            for (unsigned int pixel = 0; pixel != run.count; ++pixel)
            {
                *output++ = palette[*run.input++];
            }
            const unsigned int skip = *run.input++;
            run.x += skip;
            output += skip;
            run.count = *run.input++;
        }
    }
    if (!suppliedPalette)
    {
        UnlockMemory(surface->pixelFormat == Rgb555RleFormat
            ? sprite->palette->rgb555ColorsHandle : sprite->palette->rgb565ColorsHandle);
    }
    UnlockMemory(surface->pixelsHandle);
}

void DarkenSurfaceThroughRleMask16(CRunLengthImage* mask, CBitmap* surface, int destinationX, int destinationY,
                                  int sourceX, int sourceY, int width, int height, const unsigned short* palette)
{
    if (!LockMemory(surface->pixelsHandle))
    {
        return;
    }
    const int pitch = surface->pitch;
    const unsigned short pixelMask = surface->pixelFormat == Rgb555RleFormat
        ? kHalfRgb555Mask : kHalfRgb565Mask;
    const int right = sourceX + width - 1;
    unsigned char* row = static_cast<unsigned char*>(surface->GetPixelAddress(destinationX, destinationY));
    for (int rowIndex = 0; rowIndex != height; ++rowIndex)
    {
        RleRun run = FindRleRun(GetRleRow(mask, sourceY + rowIndex), sourceX, 0);
        unsigned short* output = reinterpret_cast<unsigned short*>(row) + run.x - sourceX;
        row += pitch;
        while (run.x <= right)
        {
            run.x += run.count;
            const int remaining = right + 1 - run.x;
            if (remaining < 0)
            {
                run.count += remaining;
            }
            for (unsigned int pixel = 0; pixel != run.count; ++pixel)
            {
                *output = (*output >> 1) & pixelMask;
                ++output;
            }
            const unsigned int skip = *run.input++;
            run.x += skip;
            output += skip;
            run.count = *run.input++;
        }
    }
    UnlockMemory(surface->pixelsHandle);
}

void BlendRleSpriteRGB555(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY,
    int sourceX, int sourceY, int width, int height, unsigned char** blendTable)
{
    int pitch = surface->pitch;
    if (!LockMemory(surface->pixelsHandle))
    {
        return;
    }
    int sourceRight = sourceX + width - 1;
    const unsigned char* table = *blendTable;
    const unsigned char* data = sprite->data;
    const int rowOffsetBytes = sprite->wideOffsets ? sizeof(unsigned int) : sizeof(unsigned short);
    const unsigned char* offsets = data + sourceY * rowOffsetBytes;
    unsigned char* destination = static_cast<unsigned char*>(surface->GetPixelAddress(destinationX, destinationY));
    for (int rows = height; rows != 0; --rows)
    {
        const unsigned char* source = data + ReadRleOffset(offsets, sprite->wideOffsets != 0);
        int x = 0;
        unsigned int runLength = FindFirstRleRun(source, x, sourceX, sizeof(unsigned short));
        unsigned short* pixel = reinterpret_cast<unsigned short*>(destination) + (x - sourceX);
        destination += pitch;
        while (x <= sourceRight)
        {
            x += runLength;
            if (x > sourceRight + 1)
            {
                runLength += sourceRight - x + 1;
            }
            for (; runLength != 0; --runLength)
            {
                unsigned int oldColor = *pixel;
                unsigned short color = ReadRlePixel(source);
                *pixel++ = BlendRgb555(color, oldColor, table);
            }
            unsigned int transparentPixels = *source++;
            runLength = *source++;
            x += transparentPixels;
            pixel += transparentPixels;
        }
    }
    UnlockMemory(surface->pixelsHandle);
}

void BlendPalettedRleSpriteRGB555(CRunLengthImage* sprite, CBitmap* surface, int destinationX, int destinationY,
    int sourceX, int sourceY, int width, int height, const RlePaletteBlend* blend)
{
    int pitch = surface->pitch;
    if (!LockMemory(surface->pixelsHandle))
    {
        return;
    }
    const unsigned char* table = blend->table;
    const unsigned short* palette = blend->palette;
    int sourceRight = sourceX + width - 1;
    const unsigned char* data = sprite->data;
    const int rowOffsetBytes = sprite->wideOffsets ? sizeof(unsigned int) : sizeof(unsigned short);
    const unsigned char* offsets = data + sourceY * rowOffsetBytes;
    unsigned char* destination = static_cast<unsigned char*>(surface->GetPixelAddress(destinationX, destinationY));
    for (unsigned int rows = static_cast<unsigned int>(height); rows != 0; --rows)
    {
        const unsigned char* source = data + ReadRleOffset(offsets, sprite->wideOffsets != 0);
        int x = 0;
        unsigned int runLength = FindFirstRleRun(source, x, sourceX, sizeof(unsigned char));
        unsigned short* output = reinterpret_cast<unsigned short*>(destination) + (x - sourceX);
        destination += pitch;
        while (x <= sourceRight)
        {
            x += runLength;
            if (x > sourceRight + 1)
            {
                runLength += sourceRight - x + 1;
            }
            for (; runLength != 0; --runLength)
            {
                unsigned int oldColor = *output;
                unsigned int color = palette[*source++];
                *output++ = BlendRgb555(color, oldColor, table);
            }
            unsigned int transparentPixels = *source++;
            runLength = *source++;
            x += transparentPixels;
            output += transparentPixels;
        }
    }
    UnlockMemory(surface->pixelsHandle);
}
