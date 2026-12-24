#pragma once
#include "base/Geometry.h"
#include "resource/File.h"

class CDC;
class CFile;
class CVXPersistStream;
struct IndexedResourceBlockDescriptor;
struct IndexedResourceDirectory;
class IndexedResourceReader;
struct IndexedResourceRecord;
struct IndexedResourceSelection;
struct IndexedResourceVariant;
struct KerningPairKey;
class Rect32;
class ResourceDecodeCallback;
struct ResourceVariantKey;

#pragma pack(push, 2)
// Two floating point matching components and an exact unsigned discriminator.
struct ResourceVariantKey
{

    float firstComponent;
    unsigned int discriminator;
    float secondComponent;
};

// Provisional polymorphic base initialized and destroyed by IndexedResourceReader.
class ResourceReaderInterface
{
public:
    virtual ~ResourceReaderInterface();
    virtual void* GetSelectedBlockPayloadBegin() = 0;
    virtual void* GetSelectedBlockPayloadEnd() = 0;
    virtual unsigned int ReadSelectedBlockHeaderWord() = 0;
    virtual ResourceVariantKey GetSelectedVariantKey() = 0;
    virtual const char* SelectVariantByKey(const ResourceVariantKey* key) = 0;
    virtual int ContainsVariantKey(const void* key) = 0;
    virtual float* CopySelectedEntryIntegersAsFloats(float* output) = 0;
    virtual int HasAllFlags(unsigned int requiredFlags) = 0;
    virtual int ContainsValue(unsigned int value) = 0;
    virtual float* CopyResolvedRecordPosition(float* output, int recordId) = 0;
    virtual float* CopyResolvedRecordBounds(float* output, int recordId) = 0;
    virtual double GetKerningAdjustment(unsigned int firstCharacter, unsigned int secondCharacter) = 0;
    virtual const char* DrawGlyph(void* renderer, int x, int y, unsigned int glyph, unsigned int color) = 0;
    virtual int ReturnZeroForEightArguments(int unusedFirst, int unusedSecond, int unusedThird, int unusedFourth, int unusedFifth, int unusedSixth, int unusedSeventh, int unusedEighth) = 0;
    virtual int LayoutText(const unsigned short* text, unsigned int length, unsigned short* copy, unsigned int* indices, void* inkPositions, void* advancePositions, int* classes, unsigned int capacity) = 0;
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual unsigned short* CopyWideTextIfMinimumLength(unsigned short* source, unsigned short* destination, unsigned int minimumLength);
    ResourceReaderInterface();
};

// Stream location and value range of one cached resource block.
struct IndexedResourceBlockDescriptor
{

    unsigned int streamOffset;
    unsigned int byteCount;
    unsigned int firstValue;
    unsigned int valueCount;
};

// Packed directory header containing relative payload and variant table locations.
struct IndexedResourceDirectory
{

    unsigned int formatTag;
    unsigned int byteCount;
    unsigned int payloadBeginOffset;
    unsigned int payloadEndOffset;
    unsigned int headerWord;
    unsigned int flags;
    unsigned int variantCount;
    unsigned int variantsOffset;
};

// Selected variant integers and a variable-length directory of resource blocks.
struct IndexedResourceSelection
{

    int integerValues[14];
    unsigned int blockCount;
    IndexedResourceBlockDescriptor blocks[1];
};

// Variant matching components followed by its stored record metadata.
struct IndexedResourceVariant
{

    int firstComponent;
    int secondComponent;
    unsigned int discriminator;
    unsigned int streamOffset;
    unsigned int byteCount;
};

// Shared polymorphic resource decoder containing its callback interface.
class ResourceDecodeCallback
{
public:
    virtual const char* DrawRleMask(CDC* surface, int x, int y, int color, const Rect32* rectangle, const unsigned char* runs, int unused);
    ResourceDecodeCallback()
    {
    }
};

// Packed reader state holding directory, selected entry data, and block cache.
class IndexedResourceReader : public ResourceReaderInterface
{
public:
    virtual ~IndexedResourceReader();
    virtual void* GetSelectedBlockPayloadBegin();
    virtual void* GetSelectedBlockPayloadEnd();
    virtual unsigned int ReadSelectedBlockHeaderWord();
    virtual ResourceVariantKey GetSelectedVariantKey();
    virtual const char* SelectVariantByKey(const ResourceVariantKey* key);
    virtual int ContainsVariantKey(const void* key);
    virtual float* CopySelectedEntryIntegersAsFloats(float* output);
    virtual int HasAllFlags(unsigned int requiredFlags);
    virtual int ContainsValue(unsigned int value);
    virtual float* CopyResolvedRecordPosition(float* output, int recordId);
    virtual float* CopyResolvedRecordBounds(float* output, int recordId);
    virtual double GetKerningAdjustment(unsigned int firstCharacter, unsigned int secondCharacter);
    virtual const char* DrawGlyph(void* renderer, int x, int y, unsigned int glyph, unsigned int color);
    virtual int ReturnZeroForEightArguments(int unusedFirst, int unusedSecond, int unusedThird, int unusedFourth, int unusedFifth, int unusedSixth, int unusedSeventh, int unusedEighth);
    virtual int LayoutText(const unsigned short* text, unsigned int length, unsigned short* copy, unsigned int* indices, void* inkPositions, void* advancePositions, int* classes, unsigned int capacity);
    IndexedResourceReader();
    bool Close();
    ResourceDecodeCallback* ExchangeDecoder(ResourceDecodeCallback* replacement);
    bool Open(CFile* source, unsigned char ownershipMode);
    bool SelectVariant(int index);
    int FindContainingRange(unsigned int value);
    bool LoadBlock(unsigned int index);
    bool ResolveValue(int value, IndexedResourceBlockDescriptor** outEntry, void** outData, int* outOffset);

    CFile* stream;
    unsigned char mode;
    IndexedResourceDirectory* directory;
    ResourceDecodeCallback* decoder;
    IndexedResourceVariant* selectedEntry;
    IndexedResourceSelection* selectedData;
    void** cachedBlocks;
    int cachedRangeIndex;
};

// Two unsigned character identifiers ordered lexicographically.
struct KerningPairKey
{

    unsigned int firstCharacter;
    unsigned int secondCharacter;
};

// Position, bounds and payload location of one decoded resource record.
struct IndexedResourceRecord
{

    int position[3];
    int bounds[4];
    unsigned int payloadOffset;
};

// A character pair and its signed kerning adjustment.
struct IndexedResourceKerningEntry
{

    KerningPairKey key;
    int adjustment;
};

// A decoded resource block: kerning table and payload offsets, then one record per value of the block.
struct IndexedResourceBlock
{

    unsigned int kerningEntriesOffset;
    unsigned int kerningCount;
    unsigned int payloadBeginOffset;
    unsigned int payloadEndOffset;
    IndexedResourceRecord records[1];
};
#pragma pack(pop)

void InitializeDefaultResourceDecoder();
IndexedResourceReader* OpenIndexedResourceWithDefaultDecoder(const char* filename);
int CompareKerningPairKeys(const void* left, const void* right);
void DispatchDwordRecordAfterIdentifierLookup(int* record, CVXPersistStream* archive, const char* tag);
void DispatchWordRecordAfterIdentifierLookup(unsigned short* handle, CVXPersistStream* archive, const char* tag);

extern unsigned int g_resourceFormatTag;
extern ResourceDecodeCallback g_defaultIndexedResourceDecoder;
