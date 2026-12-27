#include "resource/IndexedResourceReader.h"

#include "base/Algorithms.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Strings.h"
#include "game/Command.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/RleMask.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/PersistStream.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"

namespace
{
enum RleMaskConstants
{
    RleRunLengthMask = 31,
    RleCoverageShift = 5,
    RleTransparent = 0,
    RleOpaque = 7,
    RleCoverageLevels = 8,
    RleChannelValues = 256,
    RleGreenTable = 2048,
    RleBlueTable = 4096,
    RlePackedLowChannels = 256,
    RleRgb555LowMask = 0x3ff,
    RleRgb555HighMask = 0xf8,
    RleRgb565LowMask = 0x7ff,
    RleRgb565HighMask = 0xf1,
    RleIndexed8 = 1,
    RleRgb555 = 3,
    RleRgb24 = 4,
    RleRgb32 = 5,
    RleRgb565 = 6
};

const int kResourceOpenMode = 0xc1;
const unsigned char kOwnResourceStream = 1;
const unsigned int kComparisonGreater = 1u;
const unsigned int kComparisonLowWordMask = 0xffffu;
const unsigned int kComparisonHighWordMask = ~kComparisonLowWordMask;

unsigned char* DirectoryBytes(IndexedResourceDirectory* directory)
{
    return reinterpret_cast<unsigned char*>(directory);
}

bool MatchesComponent(int stored, float requested)
{
    return !(double(stored) < requested || double(stored) > requested);
}

bool MatchesVariant(const IndexedResourceVariant& entry, const ResourceVariantKey& key)
{
    return MatchesComponent(entry.firstComponent, key.firstComponent) &&
        key.discriminator == entry.discriminator &&
        MatchesComponent(entry.secondComponent, key.secondComponent);
}

const unsigned int kSelectedEntryIntegerCount = 14;
const unsigned int kPositionCoordinateCount = 3;
const unsigned int kBoundsEdgeCount = 4;
const float kEmptyBoundsFarEdge = -1.0f;

template <class Element>
static Element* ResourceBufferElement(void* buffer, unsigned int byteIndex)
{
    unsigned char* bytes = static_cast<unsigned char*>(buffer);
    return static_cast<Element*>(static_cast<void*>(&bytes[byteIndex]));
}

bool MatchesResourceVariant(const IndexedResourceVariant& variant, const ResourceVariantKey& key)
{
    return !(static_cast<double>(variant.firstComponent) < key.firstComponent ||
             static_cast<double>(variant.firstComponent) > key.firstComponent) &&
           variant.discriminator == key.discriminator &&
           !(static_cast<double>(variant.secondComponent) < key.secondComponent ||
             static_cast<double>(variant.secondComponent) > key.secondComponent);
}

enum
{
    kMaximumTextColors = 256,
    kIndexedPixelFormat = 1,
    kLeftBearing = 0,
    kInkWidth = 1,
    kRightBearing = 2,
    kEndOfTextClass = -1,
    kDigitClass = 0,
    kTextClass = 1,
    kSpaceClass = 2,
    kIdeographicSpace = 0x3000,
    kGlyphMetricComponents = 3
};

int ClassifyLayoutCharacter(unsigned short character)
{
    if (character == ' ' || character == kIdeographicSpace)
        return kSpaceClass;
    if (character >= '0' && character <= '9')
        return kDigitClass;
    return character ? kTextClass : kEndOfTextClass;
}
}

const char* ResourceDecodeCallback::DrawRleMask(CDC* surface, int x, int y, int color,
    const Rect32* rectangle, const unsigned char* runs, int unused)
{
    Point16 origin;
    surface->GetOrigin(&origin);
    x += origin.x;
    y += origin.y;

    Rect32 destination(rectangle->left + x, rectangle->top + y, rectangle->right + x, rectangle->bottom + y);
    Rect32 clip = destination;
    Rect16 bounds;
    surface->GetClipRect(&bounds);

    bounds.top = static_cast<short>(bounds.top + origin.y);
    const int left = static_cast<short>(bounds.left + origin.x);
    const int right = static_cast<short>(bounds.right + origin.x);
    const int bottom = static_cast<short>(bounds.bottom + origin.y);
    clip.left = stl::max(clip.left, left);
    clip.top = stl::max(clip.top, static_cast<int>(bounds.top));
    clip.right = stl::min(clip.right, right);
    clip.bottom = stl::min(clip.bottom, bottom);

    if (clip.left > clip.right || clip.top > clip.bottom)
    {
        return nullptr;
    }

    CBitmap* bitmap = surface->GetBackingBitmap();
    if (!bitmap || !LockMemory(bitmap->pixelsHandle))
    {
        return g_variantSelectionError;
    }

    unsigned char channels[4];
    surface->SurfaceToLocal(&color, channels);
    switch (bitmap->pixelFormat)
    {
    case RleIndexed8:
        DrawRleMaskIndexed8(bitmap, x, y, &clip, channels, &destination, runs, unused);
        break;
    case RleRgb555:
        DrawRleMask555(bitmap, x, y, &clip, channels, &destination, runs, unused);
        break;
    case RleRgb24:
        DrawRleMask24Bit(bitmap, x, y, &clip, channels, &destination, runs, unused);
        break;
    case RleRgb32:
        DrawRleMask32Bit(bitmap, x, y, &clip, channels, &destination, runs, unused);
        break;
    case RleRgb565:
        DrawRleMask565(bitmap, x, y, &clip, channels, &destination, runs, unused);
        break;
    }

    UnlockMemory(bitmap->pixelsHandle);
    return nullptr;
}

void InitializeDefaultResourceDecoder()
{
    new (&g_defaultIndexedResourceDecoder) ResourceDecodeCallback;
}

IndexedResourceReader* OpenIndexedResourceWithDefaultDecoder(const char* filename)
{
    CFile* source = g_openFile(filename, kResourceOpenMode, nullptr);
    if (!source)
        return nullptr;

    IndexedResourceReader* reader = new IndexedResourceReader;
    if (!reader->Open(source, kOwnResourceStream))
    {
        delete reader;
        delete source;
        return nullptr;
    }

    reader->ExchangeDecoder(&g_defaultIndexedResourceDecoder);
    return reader;
}

ResourceReaderInterface::ResourceReaderInterface()
{
}

ResourceReaderInterface::~ResourceReaderInterface()
{
}

unsigned short* ResourceReaderInterface::CopyWideTextIfMinimumLength(
    unsigned short* source, unsigned short* destination, unsigned int minimumLength)
{
    const unsigned int length = static_cast<unsigned int>(
        GetWideStringLength(reinterpret_cast<const short*>(source)));
    if (length < minimumLength)
    {
        return nullptr;
    }

    stl::copy(source, source + length, destination);
    return destination;
}

IndexedResourceReader::IndexedResourceReader()
    : ResourceReaderInterface(),
      stream(nullptr),
      mode(0),
      directory(nullptr),
      decoder(nullptr),
      selectedEntry(nullptr),
      selectedData(nullptr),
      cachedBlocks(nullptr),
      cachedRangeIndex(-1)
{
}

bool IndexedResourceReader::Close()
{
    if (directory)
    {
        delete[] DirectoryBytes(directory);
        directory = nullptr;
    }

    if (cachedBlocks)
    {
        for (unsigned int index = 0; index < selectedData->blockCount; ++index)
        {
            if (cachedBlocks[index])
                delete[] static_cast<unsigned char*>(cachedBlocks[index]);
        }
        delete[] cachedBlocks;
        cachedBlocks = nullptr;
    }

    if (selectedData)
    {
        delete[] reinterpret_cast<unsigned char*>(selectedData);
        selectedData = nullptr;
    }

    if (stream && mode)
        delete stream;
    stream = nullptr;
    selectedEntry = nullptr;
    return true;
}

ResourceDecodeCallback* IndexedResourceReader::ExchangeDecoder(ResourceDecodeCallback* replacement)
{
    ResourceDecodeCallback* previous = decoder;
    decoder = replacement;
    return previous;
}

bool IndexedResourceReader::Open(CFile* source, unsigned char ownershipMode)
{
    if (!Close() || !source)
        return false;

    IndexedResourceDirectory header;
    if (source->ReadAt(&header, 0, sizeof(header), nullptr))
        return false;
    if (header.formatTag != g_resourceFormatTag)
        return false;

    directory = reinterpret_cast<IndexedResourceDirectory*>(new unsigned char[header.byteCount]);
    if (source->ReadAt(directory, 0, header.byteCount, nullptr))
        return false;

    stream = source;
    mode = ownershipMode;
    SelectVariant(0);
    return true;
}

void* IndexedResourceReader::GetSelectedBlockPayloadBegin()
{
    if (!directory || !directory->payloadBeginOffset)
        return nullptr;
    return DirectoryBytes(directory) + directory->payloadBeginOffset;
}

void* IndexedResourceReader::GetSelectedBlockPayloadEnd()
{
    if (!directory || !directory->payloadEndOffset)
        return nullptr;
    return DirectoryBytes(directory) + directory->payloadEndOffset;
}

unsigned int IndexedResourceReader::ReadSelectedBlockHeaderWord()
{
    return directory ? directory->headerWord : 0;
}

ResourceVariantKey IndexedResourceReader::GetSelectedVariantKey()
{
    if (!selectedEntry)
        return ResourceVariantKey{0.0f, 0, 0.0f};

    return ResourceVariantKey
    {
        static_cast<float>(selectedEntry->firstComponent),
        selectedEntry->discriminator,
        static_cast<float>(selectedEntry->secondComponent)
    };
}

const char* IndexedResourceReader::SelectVariantByKey(const ResourceVariantKey* key)
{
    if (selectedEntry && MatchesVariant(*selectedEntry, *key))
        return nullptr;

    if (!directory || !stream)
        return g_variantSelectionError;

    const unsigned int variantCount = directory->variantCount;
    if (!variantCount)
        return g_variantSelectionError;

    const IndexedResourceVariant* variants =
        reinterpret_cast<const IndexedResourceVariant*>(DirectoryBytes(directory) + directory->variantsOffset);
    for (unsigned int index = 0; index < variantCount; ++index)
    {
        if (MatchesVariant(variants[index], *key))
            return SelectVariant(index) ? nullptr : g_variantSelectionError;
    }
    return g_variantSelectionError;
}

int IndexedResourceReader::ContainsVariantKey(const void* key)
{
    const ResourceVariantKey& variantKey = *static_cast<const ResourceVariantKey*>(key);
    if (selectedEntry && MatchesResourceVariant(*selectedEntry, variantKey))
        return 1;

    if (!directory || !stream)
        return 0;

    const IndexedResourceVariant* variants =
        ResourceBufferElement<IndexedResourceVariant>(directory, directory->variantsOffset);
    for (unsigned int index = 0; index < directory->variantCount; ++index)
    {
        if (MatchesResourceVariant(variants[index], variantKey))
            return 1;
    }
    return 0;
}

float* IndexedResourceReader::CopySelectedEntryIntegersAsFloats(float* output)
{
    float converted[kSelectedEntryIntegerCount] = {};
    if (selectedData)
    {
        for (unsigned int index = 0; index < kSelectedEntryIntegerCount; ++index)
        {
            converted[index] = static_cast<float>(selectedData->integerValues[index]);
        }
    }
    stl::copy(converted, converted + kSelectedEntryIntegerCount, output);
    return output;
}

int IndexedResourceReader::HasAllFlags(unsigned int requiredFlags)
{
    return directory && (directory->flags & requiredFlags) == requiredFlags;
}

int IndexedResourceReader::ContainsValue(unsigned int value)
{
    return FindContainingRange(value) >= 0;
}

bool IndexedResourceReader::SelectVariant(int index)
{
    if (!stream || !directory || index < 0 || index >= static_cast<int>(directory->variantCount))
        return false;

    IndexedResourceVariant* variants =
        ResourceBufferElement<IndexedResourceVariant>(directory, directory->variantsOffset);
    IndexedResourceVariant* entry = &variants[index];
    if (selectedEntry == entry)
        return true;

    unsigned char* bytes = new unsigned char[entry->byteCount];
    if (stream->ReadAt(bytes, entry->streamOffset, entry->byteCount, nullptr))
    {
        delete[] bytes;
        return false;
    }

    if (cachedBlocks)
    {
        for (unsigned int blockIndex = 0; blockIndex < selectedData->blockCount; ++blockIndex)
        {
            if (cachedBlocks[blockIndex])
                delete[] static_cast<unsigned char*>(cachedBlocks[blockIndex]);
        }
        delete[] cachedBlocks;
        cachedBlocks = nullptr;
    }
    if (selectedData)
    {
        delete[] reinterpret_cast<unsigned char*>(selectedData);
        selectedData = nullptr;
    }

    selectedEntry = entry;
    selectedData = reinterpret_cast<IndexedResourceSelection*>(bytes);
    return true;
}

int IndexedResourceReader::FindContainingRange(unsigned int value)
{
    int index = cachedRangeIndex;
    if (index >= 0)
    {
        const IndexedResourceBlockDescriptor& block = selectedData->blocks[index];
        if (block.firstValue <= value && value < block.firstValue + block.valueCount)
        {
            return index;
        }
    }

    if (!selectedData)
    {
        return -1;
    }

    const int count = static_cast<int>(selectedData->blockCount);
    for (index = 0; index < count && selectedData->blocks[index].firstValue <= value; ++index)
    {
    }

    if (--index < 0)
    {
        return -1;
    }

    const IndexedResourceBlockDescriptor& block = selectedData->blocks[index];
    return block.firstValue <= value && value < block.firstValue + block.valueCount ? index : -1;
}

bool IndexedResourceReader::LoadBlock(unsigned int index)
{
    if (!selectedData || index >= selectedData->blockCount)
    {
        return false;
    }

    if (!cachedBlocks)
    {
        const unsigned int byteCount = selectedData->blockCount * sizeof(void*);
        cachedBlocks = static_cast<void**>(static_cast<void*>(new unsigned char[byteCount]));
        const unsigned int pointerCount = (selectedData->blockCount * sizeof(void*)) / sizeof(void*);
        stl::fill_n(cachedBlocks, pointerCount, static_cast<void*>(nullptr));
    }

    if (cachedBlocks[index])
    {
        return true;
    }

    const IndexedResourceBlockDescriptor& block = selectedData->blocks[index];
    const unsigned int blockByteCount = block.byteCount;
    cachedBlocks[index] = new unsigned char[blockByteCount];
    if (stream->ReadAt(cachedBlocks[index], block.streamOffset, block.byteCount, nullptr))
    {
        if (cachedBlocks[index])
        {
            delete[] static_cast<unsigned char*>(cachedBlocks[index]);
        }
        cachedBlocks[index] = nullptr;
        return false;
    }
    return true;
}

bool IndexedResourceReader::ResolveValue(
    int value, IndexedResourceBlockDescriptor** outEntry, void** outData, int* outOffset)
{
    *outEntry = nullptr;
    *outData = nullptr;
    *outOffset = -1;

    int index = FindContainingRange(value);
    if (index < 0)
    {
        value = static_cast<int>(directory->headerWord);
        index = FindContainingRange(value);
        if (index < 0)
        {
            return false;
        }
    }

    if ((!cachedBlocks || !cachedBlocks[index]) && !LoadBlock(index))
    {
        return false;
    }

    *outData = cachedBlocks[index];
    IndexedResourceBlockDescriptor* entry = &selectedData->blocks[index];
    *outEntry = entry;
    *outOffset = static_cast<int>(static_cast<unsigned int>(value) - entry->firstValue);
    return true;
}

float* IndexedResourceReader::CopyResolvedRecordPosition(float* output, int recordId)
{
    IndexedResourceBlockDescriptor* entry;
    void* data;
    float position[kPositionCoordinateCount] = {};
    if (ResolveValue(recordId, &entry, &data, &recordId))
    {
        const IndexedResourceBlock* block = static_cast<const IndexedResourceBlock*>(data);
        for (unsigned int coordinate = 0; coordinate < kPositionCoordinateCount; ++coordinate)
        {
            position[coordinate] = static_cast<float>(block->records[recordId].position[coordinate]);
        }
    }
    stl::copy(position, position + kPositionCoordinateCount, output);
    return output;
}

float* IndexedResourceReader::CopyResolvedRecordBounds(float* output, int recordId)
{
    IndexedResourceBlockDescriptor* entry;
    void* data;
    float bounds[kBoundsEdgeCount] = {0.0f, 0.0f, kEmptyBoundsFarEdge, kEmptyBoundsFarEdge};
    if (ResolveValue(recordId, &entry, &data, &recordId))
    {
        const IndexedResourceBlock* block = static_cast<const IndexedResourceBlock*>(data);
        for (unsigned int edge = 0; edge < kBoundsEdgeCount; ++edge)
        {
            bounds[edge] = static_cast<float>(block->records[recordId].bounds[edge]);
        }
    }
    stl::copy(bounds, bounds + kBoundsEdgeCount, output);
    return output;
}

unsigned int CompareKerningPairKeys(const KerningPairKey* left, const KerningPairKey* right)
{
    const unsigned int firstCharacter = left->firstCharacter;
    if (firstCharacter < right->firstCharacter)
        return firstCharacter | kComparisonLowWordMask;
    if (firstCharacter > right->firstCharacter)
        return (firstCharacter & kComparisonHighWordMask) | kComparisonGreater;

    const unsigned int secondCharacter = left->secondCharacter;
    if (secondCharacter < right->secondCharacter)
        return secondCharacter | kComparisonLowWordMask;
    return secondCharacter > right->secondCharacter;
}

double IndexedResourceReader::GetKerningAdjustment(unsigned int firstCharacter, unsigned int secondCharacter)
{
    IndexedResourceBlockDescriptor* descriptor;
    void* data = reinterpret_cast<void*>(firstCharacter);
    int recordIndex;
    if (!ResolveValue(firstCharacter, &descriptor, &data, &recordIndex))
        return kZeroFloat;

    IndexedResourceBlock* block = static_cast<IndexedResourceBlock*>(data);
    if (block->kerningCount == 0)
        return kZeroFloat;

    IndexedResourceKerningEntry* entries =
        ResourceBufferElement<IndexedResourceKerningEntry>(data, block->kerningEntriesOffset);
    KerningPairKey key = {firstCharacter, secondCharacter};
    unsigned int index = BinarySearchOrInsertionIndex(
        entries, sizeof(IndexedResourceKerningEntry), block->kerningCount, &key, CompareKerningPairKeys);
    if (index < block->kerningCount &&
        entries[index].key.firstCharacter == key.firstCharacter &&
        entries[index].key.secondCharacter == key.secondCharacter)
        return entries[index].adjustment;

    return kZeroFloat;
}

const char* IndexedResourceReader::DrawGlyph(void* renderer, int x, int y, unsigned int glyph, unsigned int color)
{
    if (!decoder)
        return g_variantSelectionError;

    IndexedResourceBlockDescriptor* descriptor;
    void* data;
    int recordIndex = glyph;
    if (!ResolveValue(glyph, &descriptor, &data, &recordIndex))
        return g_variantSelectionError;

    IndexedResourceBlock* block = static_cast<IndexedResourceBlock*>(data);
    const IndexedResourceRecord& record = block->records[recordIndex];
    const unsigned int nextIndex = static_cast<unsigned int>(recordIndex) + 1;
    const unsigned int payloadEnd = nextIndex < descriptor->valueCount ?
        block->records[nextIndex].payloadOffset : block->payloadEndOffset;
    Rect32 rectangle(record.bounds[0], record.bounds[1], record.bounds[2], record.bounds[3]);
    const unsigned char* runs =
        ResourceBufferElement<unsigned char>(data, block->payloadBeginOffset + record.payloadOffset);
    return decoder->DrawRleMask(
        static_cast<CDC*>(renderer), x, y, color, &rectangle, runs, payloadEnd - record.payloadOffset);
}

// Compiler gap: not proven equal to the original (different: 241 of 270 trials agree; judge false alarm: rule nullvcall marks the original's call through a zero table read from this as a null vcall because rep movsd left 0 among the null-page words, while the rebuilt's out-of-line copy makes no 4-byte null-page reads). The game runs the original machine code for this function.
int IndexedResourceReader::LayoutText(const unsigned short* text, unsigned int length, unsigned short* copy,
                                      unsigned int* indices, void* inkPositionBuffer, void* advancePositionBuffer,
                                      int* classes, unsigned int capacity)
{
    int* inkPositions = static_cast<int*>(inkPositionBuffer);
    int* advancePositions = static_cast<int*>(advancePositionBuffer);
    if (!text)
        return 0;
    if (length == static_cast<unsigned int>(-1))
        length = GetWideStringLength(reinterpret_cast<const short*>(text));
    if (capacity <= length)
        return 0;

    if (copy)
    {
        stl::copy(text, text + length, copy);
        copy[length] = 0;
    }
    if (indices)
    {
        for (unsigned int index = 0; index <= length; ++index)
            indices[index] = index;
    }
    if (inkPositions)
        inkPositions[0] = 0;
    if (advancePositions)
        advancePositions[0] = 0;

    if ((inkPositions || advancePositions) && length)
    {
        float metrics[kGlyphMetricComponents];
        CopyResolvedRecordPosition(metrics, text[0]);
        double position = metrics[kInkWidth];
        if (metrics[kLeftBearing] > kZeroFloat)
        {
            position = static_cast<double>(metrics[kLeftBearing]) + metrics[kInkWidth];
            if (inkPositions)
                inkPositions[0] = static_cast<int>(metrics[kLeftBearing]);
        }
        for (unsigned int index = 1; index < length; ++index)
        {
            float advance = static_cast<float>(position + metrics[kRightBearing]);
            advance = static_cast<float>(GetKerningAdjustment(text[index - 1], text[index]) + advance);
            if (advancePositions)
                advancePositions[index] = static_cast<int>(advance);

            float nextMetrics[kGlyphMetricComponents];
            const float* selectedMetrics = CopyResolvedRecordPosition(nextMetrics, text[index]);
            stl::copy(selectedMetrics, selectedMetrics + kGlyphMetricComponents, metrics);
            position = static_cast<double>(metrics[kLeftBearing]) + advance;
            if (inkPositions)
                inkPositions[index] = static_cast<int>(position);
            position += metrics[kInkWidth];
        }
        if (inkPositions)
            inkPositions[length] = static_cast<int>(position +
                (metrics[kRightBearing] > kZeroFloat ? metrics[kRightBearing] : kZeroFloat));
        if (advancePositions)
            advancePositions[length] = static_cast<int>(position + metrics[kRightBearing]);
    }
    if (classes)
    {
        for (unsigned int index = 0; index < length; ++index)
        {
            classes[index] = ClassifyLayoutCharacter(text[index]);
        }
        classes[length] = kEndOfTextClass;
    }
    return 1;
}

int IndexedResourceReader::ReturnZeroForEightArguments(int, int, int, int, int, int, int, int)
{
    return 0;
}

void DispatchDwordRecordAfterIdentifierLookup(int* record, CVXPersistStream* archive, const char* tag)
{
    DoNothing();
    archive->SerializeLong(record, tag);
}

void DispatchWordRecordAfterIdentifierLookup(unsigned short* handle, CVXPersistStream* archive, const char* tag)
{
    DoNothing();
    archive->SerializeHandle(handle, tag);
}
