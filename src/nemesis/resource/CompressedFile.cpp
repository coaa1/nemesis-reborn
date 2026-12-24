#include "resource/CompressedFile.h"

#include "base/Algorithms.h"
#include "base/AllocationHolder.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "engine/ScriptCompiler.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"

namespace
{
constexpr int kLiteralSymbolCount = 286;
constexpr int kDistanceSymbolCount = 60;
constexpr unsigned int kHashCount = 4096;
constexpr int kMaximumMatchLength = 258;
constexpr int kMatchWindowSize = 32768;
constexpr unsigned short kFirstLengthSymbol = 256;
constexpr unsigned short kEndOfBlockSymbol = 285;
constexpr int kTokenSymbolBits = 9;
constexpr unsigned short kTokenSymbolMask = 511;
constexpr short kBitsPerByte = 8;
constexpr int kMinimumMatchLength = 3;

#pragma pack(push, 1)
struct HuffmanFrequency
{
    unsigned int count;
    unsigned short symbol;
};
#pragma pack(pop)

struct HuffmanEncoderCode
{
    unsigned int bits;
    unsigned char bitCount;
};

struct CompressionAllocation
{
    AllocationHolder holder;
    bool& releaseByMember;

    explicit CompressionAllocation(bool& useMemberRelease)
        : holder{nullptr}, releaseByMember(useMemberRelease)
    {
    }

    ~CompressionAllocation()
    {
        if (releaseByMember)
            holder.Release();
        else
            Free();
    }

    void Allocate(unsigned int size, bool clear)
    {
        holder.allocation = GetMemoryPool()->Allocate(size);
        if (holder.allocation && clear)
            FillMemory(holder.allocation, 0, size);
    }

    void Free()
    {
        if (holder.allocation)
        {
            GetMemoryPool()->Free(holder.allocation);
            holder.allocation = nullptr;
        }
    }
};

unsigned int HashLz77Bytes(const unsigned char* bytes)
{
    unsigned int middle = (bytes[1] & 15) ^ (bytes[1] >> 4);
    unsigned int last = (bytes[2] & 15) ^ (bytes[2] >> 4);
    unsigned int first = (bytes[0] & 15) ^ (bytes[0] >> 4);
    return (((middle << 4) + last) << 4) + first;
}

int CountMatchingBytes(const unsigned char* probe, const unsigned char* candidate,
                              const unsigned char* end)
{
    const unsigned char* scan = probe;
    while (scan < end && *scan == *candidate)
    {
        ++scan;
        ++candidate;
    }
    return static_cast<int>(scan - probe);
}

bool WriteLz77Bits(unsigned char*& output, short& freeBits, int& remaining,
                          unsigned int value, short count)
{
    if (freeBits == 0)
    {
        if (--remaining == 0)
            return false;
        ++output;
        freeBits = kBitsPerByte;
    }
    if (freeBits < count)
    {
        count -= freeBits;
        *output |= static_cast<unsigned char>(value >> (count & 31));
        if (--remaining == 0)
            return false;
        ++output;
        while (count > kBitsPerByte)
        {
            count -= kBitsPerByte;
            *output = static_cast<unsigned char>(value >> (count & 31));
            if (--remaining == 0)
                return false;
            ++output;
        }
        freeBits = kBitsPerByte - count;
        *output = static_cast<unsigned char>(value << (freeBits & 31));
    }
    else
    {
        freeBits -= count;
        *output |= static_cast<unsigned char>(value << (freeBits & 31));
    }
    return true;
}

bool WriteLz77DistanceBits(unsigned char*& output, short& freeBits, int& remaining,
                                  unsigned int value, short count)
{
    unsigned int bytesRemaining = static_cast<unsigned int>(remaining);
    bool written = WriteBitsMsbFirst(&output, &freeBits, &bytesRemaining, value, count) != 0;
    remaining = static_cast<int>(bytesRemaining);
    return written;
}

struct HuffmanMergeCode
{
    unsigned int bits;
    unsigned char bitCount;
    unsigned char reserved;
    short nextSymbolPlusOne;
};

#pragma pack(push, 1)
struct HuffmanWeightedSymbol
{
    unsigned int weight;
    short symbol;
};
#pragma pack(pop)

const unsigned int kShiftCountMask = 31;

short IncrementHuffmanGroupDepth(HuffmanMergeCode* codes, short symbol)
{
    ++codes[symbol].bitCount;
    while (codes[symbol].nextSymbolPlusOne != 0)
    {
        symbol = static_cast<short>(codes[symbol].nextSymbolPlusOne - 1);
        ++codes[symbol].bitCount;
    }
    return symbol;
}

const short kCodeLengthSelectorBits = 2;
const unsigned int kMaximumCodeLengthSelector = (1u << kCodeLengthSelectorBits) - 1;
const unsigned int kShiftMask = 31;
const unsigned int kByteMask = 255;
const unsigned int kDecodeTableSize = 256;
const unsigned int kDecodeChildThreshold = 1000;

union HuffmanDecodeEntry
{
    unsigned int symbol;
    HuffmanDecodeEntry* child;
};

#undef FillMemory

#undef CopyMemory

struct HuffmanDecoderCode
{
    unsigned int bits;
    unsigned char bitLength;
    unsigned char padding[3];
};

union HuffmanLookup
{
    unsigned int symbol;
    HuffmanLookup* child;
};

const unsigned int HuffmanTableSize = 256;
const unsigned int HuffmanChildThreshold = 512;
const unsigned int HuffmanFreeThreshold = 1000;
const short LiteralCodeCount = 286;
const short DistanceCodeCount = 60;
const unsigned int EndOfCompressedData = 285;
const unsigned int ReadAccess = 1;

unsigned int ReadCompressedBits(const unsigned char*& cursor, short& bitsLeft, unsigned short count)
{
    if (!count)
        return 0;
    unsigned int value = (static_cast<unsigned int>(cursor[0]) << 24) |
                         (static_cast<unsigned int>(cursor[1]) << 16) |
                         (static_cast<unsigned int>(cursor[2]) << 8) | cursor[3];
    value = (value << ((8 - bitsLeft) & 31)) >> ((32 - count) & 31);
    cursor += count >> 3;
    bitsLeft = static_cast<short>(bitsLeft - (count & 7));
    if (bitsLeft <= 0)
    {
        ++cursor;
        bitsLeft = static_cast<short>(bitsLeft + 8);
    }
    return value;
}

unsigned int LookupHuffmanSymbol(const unsigned char* cursor, short bitsLeft,
                                       const HuffmanLookup* table)
{
    unsigned int index = static_cast<unsigned char>(
        static_cast<unsigned int>(cursor[0]) << ((8 - bitsLeft) & 31)) |
        (static_cast<unsigned int>(cursor[1]) >> (static_cast<unsigned short>(bitsLeft) & 31));
    while (table[index].symbol >= HuffmanChildThreshold)
    {
        table = table[index].child;
        ++cursor;
        index = static_cast<unsigned char>(
            static_cast<unsigned int>(cursor[0]) << ((8 - bitsLeft) & 31)) |
            (static_cast<unsigned int>(cursor[1]) >> (static_cast<unsigned short>(bitsLeft) & 31));
    }
    return table[index].symbol;
}

const unsigned int compressedHeaderSize = 14;

enum CompressedSeekOrigin
{
    seekFromStart = 0,
    seekFromPosition = 1,
    seekFromEnd = 2
};

constexpr unsigned int initialBlockDataOffset = 18;
constexpr unsigned int noSelectedBlock = ~0u;
constexpr unsigned int offsetCapacityGranularity = 16;
constexpr unsigned int copyRemainingBytes = 0x7fffffffu;
constexpr unsigned int streamCopyBufferSize = 0x8000u;

enum LzisCompressionMode
{
    fastCompression = 1,
    balancedCompression = 2,
    thoroughCompression = 3
};

struct CompressionScratch
{
    void* data;
    explicit CompressionScratch(unsigned int size)
        : data(GetMemoryPool()->Allocate(size))
    {
    }
    ~CompressionScratch()
    {
        if (data)
            GetMemoryPool()->Free(data);
    }
};

enum
{
    LzssByteBits = 8,
    LzssLiteralFlag = 1 << LzssByteBits,
    LzssLiteralBits = LzssByteBits + 1,
    LzssMinimumMatchLength = 2,
    LzssSettingBits = 4,
    LzssSettingMask = (1 << LzssSettingBits) - 1
};

struct LzssTokenWriter
{
    unsigned char* destination;
    int capacity;
    int freeBits;

    bool Write(unsigned int token, int tokenBits)
    {
        if (freeBits == 0)
        {
            if (--capacity == 0)
                return false;
            ++destination;
            freeBits = LzssByteBits;
        }

        if (freeBits >= tokenBits)
        {
            freeBits -= tokenBits;
            *destination |= static_cast<unsigned char>(token << freeBits);
            return true;
        }

        tokenBits -= freeBits;
        *destination |= static_cast<unsigned char>(token >> tokenBits);
        if (--capacity == 0)
            return false;
        ++destination;

        while (tokenBits > LzssByteBits)
        {
            tokenBits -= LzssByteBits;
            *destination = static_cast<unsigned char>(token >> tokenBits);
            if (--capacity == 0)
                return false;
            ++destination;
        }

        freeBits = LzssByteBits - tokenBits;
        *destination = static_cast<unsigned char>(token << freeBits);
        return true;
    }
};

void ReplaceLzssChild(LzssMatchNode* parent, LzssMatchNode* node, LzssMatchNode* replacement)
{
    if (!parent)
    {
        g_lzssMatchTreeRoot = replacement;
        return;
    }

    if (parent->left == node)
        parent->left = replacement;
    if (parent->right == node)
        parent->right = replacement;
}

void RemoveLzssMatchNode(LzssMatchNode* node)
{
    LzssMatchNode* parent = node->treeState;
    if (!parent && node != g_lzssMatchTreeRoot)
        return;

    if (node->left && node->right)
    {
        LzssMatchNode* replacement = node->left;
        if (replacement->right)
        {
            do
            {
                replacement = replacement->right;
            }
            while (replacement->right);
            replacement->treeState->right = replacement->left;
        }
        else
        {
            replacement->treeState->left = replacement->left;
        }

        if (replacement->left)
            replacement->left->treeState = replacement->treeState;
        replacement->left = node->left;
        replacement->right = node->right;
        replacement->treeState = node->treeState;
        ReplaceLzssChild(replacement->treeState, node, replacement);
        if (node->left)
            node->left->treeState = replacement;
        if (node->right)
            node->right->treeState = replacement;
        return;
    }

    LzssMatchNode* replacement = nullptr;
    if (node->left)
    {
        replacement = node->left;
        replacement->treeState = parent;
    }
    if (node->right)
    {
        replacement = node->right;
        replacement->treeState = parent;
    }
    ReplaceLzssChild(parent, node, replacement);
}

enum
{
    BitsPerByte = 8,
    BitsPerWord = 32,
    BitWidthNibbleShift = 4,
    BitWidthNibbleMask = 15,
    MinimumOffsetBits = 10,
    MaximumOffsetBits = 12,
    MinimumLengthBits = 1,
    MaximumLengthBits = 5,
    LiteralTokenBits = 9,
    MinimumMatchLength = 2
};

unsigned int ReadLzssWord(const unsigned char* input)
{
    return (static_cast<unsigned int>(input[0]) << 24)
         | (static_cast<unsigned int>(input[1]) << 16)
         | (static_cast<unsigned int>(input[2]) << 8)
         | static_cast<unsigned int>(input[3]);
}
}

const char* CompressLz77Huffman(const unsigned char* input, unsigned int inputSize,
                               unsigned char* destination, unsigned int* destinationSize,
                               unsigned char hashDepth, unsigned char searchLimit, unsigned char lazyLimit)
{
    if (inputSize == 0)
    {
        *destinationSize = 0;
        return nullptr;
    }
    if (hashDepth < 1 || hashDepth > 8 || !input || !destination || searchLimit < lazyLimit)
        return g_invalidCompressionArgumentError;
    if (*destinationSize <= 5)
        return g_pathTooLongError;

    bool releaseByMember = false;
    CompressionAllocation literalFrequencies(releaseByMember);
    CompressionAllocation distanceFrequencies(releaseByMember);
    CompressionAllocation hashSlots(releaseByMember);
    CompressionAllocation hashHeads(releaseByMember);
    CompressionAllocation tokens(releaseByMember);
    CompressionAllocation literalCodes(releaseByMember);
    CompressionAllocation distanceCodes(releaseByMember);

    literalFrequencies.Allocate(kLiteralSymbolCount * sizeof(HuffmanFrequency), true);
    distanceFrequencies.Allocate(kDistanceSymbolCount * sizeof(HuffmanFrequency), true);
    unsigned int slotsPerHash = 1u << hashDepth;
    hashSlots.Allocate(slotsPerHash * kHashCount * sizeof(const unsigned char*), true);
    hashHeads.Allocate(kHashCount, true);
    tokens.Allocate((inputSize * 2 + 1) * sizeof(unsigned short), false);
    if (!literalFrequencies.holder.allocation || !distanceFrequencies.holder.allocation ||
        !hashSlots.holder.allocation || !hashHeads.holder.allocation || !tokens.holder.allocation)
        return g_errorOutOfMemory;

    auto* literals = static_cast<HuffmanFrequency*>(literalFrequencies.holder.allocation);
    auto* distances = static_cast<HuffmanFrequency*>(distanceFrequencies.holder.allocation);
    for (int symbol = 0; symbol < kLiteralSymbolCount; ++symbol)
        literals[symbol].symbol = static_cast<unsigned short>(symbol);
    for (int symbol = 0; symbol < kDistanceSymbolCount; ++symbol)
        distances[symbol].symbol = static_cast<unsigned short>(symbol);

    auto* tokenEnd = static_cast<unsigned short*>(tokens.holder.allocation);
    FillMemory(destination, 0, *destinationSize);
    unsigned char* output = destination;
    int remaining = *destinationSize;
    short freeBits = kBitsPerByte;
    unsigned int slotMask = slotsPerHash - 1;
    const unsigned char* inputEnd = input + inputSize;
    const unsigned char* position = input;
    auto* slots = static_cast<const unsigned char**>(hashSlots.holder.allocation);
    auto* heads = static_cast<unsigned char*>(hashHeads.holder.allocation);
    while (position < inputEnd)
    {
        int phase = 0;
        bool skipLiteral = false;
        const unsigned char* probe = position;
        const unsigned char* bestMatch = nullptr;
        const unsigned char* originalMatch = nullptr;
        int originalLength = 0;
        int lazyRequired = 0;
        int matchLength;
        for (;;)
        {
            unsigned int hash = HashLz77Bytes(probe);
            unsigned int head = heads[hash];
            const unsigned char** bucket = slots + (hash << hashDepth);
            const unsigned char* matchEnd = probe + kMaximumMatchLength;
            if (matchEnd >= inputEnd)
                matchEnd = inputEnd;
            matchLength = 0;
            bestMatch = nullptr;
            unsigned int slot = (head - 1) & slotMask;
            const unsigned char* candidate = bucket[slot];
            if (candidate && probe - candidate <= kMatchWindowSize)
            {
                int length = CountMatchingBytes(probe, candidate, matchEnd);
                if (length > 0)
                {
                    bestMatch = candidate;
                    matchLength = length;
                }
                if (slot != head)
                {
                    for (;;)
                    {
                        slot = (slot - 1) & slotMask;
                        candidate = bucket[slot];
                        if (!candidate || probe - candidate > kMatchWindowSize)
                            break;
                        length = CountMatchingBytes(probe, candidate, matchEnd);
                        if (length > matchLength)
                        {
                            bestMatch = candidate;
                            matchLength = length;
                        }
                        if (matchLength >= searchLimit || slot == head)
                            break;
                    }
                }
            }
            if (phase == 0)
            {
                if (matchLength < kMinimumMatchLength || matchLength > lazyLimit)
                    break;
                originalLength = matchLength;
                originalMatch = bestMatch;
                probe = position + matchLength;
                phase = 1;
            }
            else if (phase == 1)
            {
                lazyRequired = stl::max(originalLength + 1, originalLength + matchLength - 2);
                phase = 2;
                probe = position + 1;
            }
            else
            {
                if (matchLength >= lazyRequired)
                    skipLiteral = true;
                else
                {
                    bestMatch = originalMatch;
                    matchLength = originalLength;
                }
                break;
            }
        }
        const unsigned char* consumedEnd;
        if (matchLength < kMinimumMatchLength)
        {
            unsigned short literal = *position;
            *tokenEnd++ = literal;
            ++literals[literal].count;
            consumedEnd = position + 1;
        }
        else
        {
            consumedEnd = position + matchLength + skipLiteral;
            if (skipLiteral)
            {
                unsigned short literal = *position;
                *tokenEnd++ = literal;
                ++literals[literal].count;
            }
            int lengthIndex = 0;
            while (kMatchLengthBases[lengthIndex] <= matchLength)
                ++lengthIndex;
            --lengthIndex;
            unsigned short symbol = static_cast<unsigned short>(lengthIndex + kFirstLengthSymbol);
            ++literals[symbol].count;
            unsigned short extra = static_cast<unsigned short>(matchLength - kMatchLengthBases[lengthIndex]);
            *tokenEnd++ = static_cast<unsigned short>(symbol | (extra << kTokenSymbolBits));
            int distance = static_cast<int>(position + skipLiteral - bestMatch);
            int distanceIndex = 0;
            while (g_lz77DistancePairBases[distanceIndex] <= distance)
                ++distanceIndex;
            --distanceIndex;
            int distanceBase = g_lz77DistancePairBases[distanceIndex];
            unsigned short distanceSymbol =
                static_cast<unsigned short>((distance - distanceBase) % 2 + distanceIndex * 2);
            *tokenEnd++ = distanceSymbol;
            ++distances[distanceSymbol].count;
            *tokenEnd++ = static_cast<unsigned short>((distance - distanceBase) >> 1);
        }
        do
        {
            unsigned int hash = HashLz77Bytes(position);
            slots[(hash << hashDepth) + heads[hash]] = position;
            heads[hash] = static_cast<unsigned char>((heads[hash] + 1) & slotMask);
            ++position;
        } while (position != consumedEnd);
    }
    *tokenEnd++ = kEndOfBlockSymbol;
    ++literals[kEndOfBlockSymbol].count;
    hashSlots.Free();
    hashHeads.Free();

    literalCodes.Allocate(kLiteralSymbolCount * sizeof(HuffmanEncoderCode), false);
    if (!literalCodes.holder.allocation)
        return g_errorOutOfMemory;
    distanceCodes.Allocate(kDistanceSymbolCount * sizeof(HuffmanEncoderCode), false);
    if (!distanceCodes.holder.allocation)
        return g_errorOutOfMemory;
    auto* literalTable = static_cast<HuffmanEncoderCode*>(literalCodes.holder.allocation);
    auto* distanceTable = static_cast<HuffmanEncoderCode*>(distanceCodes.holder.allocation);
    BuildHuffmanCodeLengths(literalTable, literals, kLiteralSymbolCount);
    BuildCanonicalHuffmanCodes(literalTable, kLiteralSymbolCount);
    literalFrequencies.Free();
    BuildHuffmanCodeLengths(distanceTable, distances, kDistanceSymbolCount);
    BuildCanonicalHuffmanCodes(distanceTable, kDistanceSymbolCount);
    distanceFrequencies.Free();

    if (WriteHuffmanCodeLengths(&output, &freeBits, &remaining, literalTable, kLiteralSymbolCount))
        return g_pathTooLongError;
    if (WriteHuffmanCodeLengths(&output, &freeBits, &remaining, distanceTable, kDistanceSymbolCount))
        return g_pathTooLongError;

    auto* token = static_cast<unsigned short*>(tokens.holder.allocation);
    while (token < tokenEnd)
    {
        unsigned short packed = *token++;
        unsigned short symbol = packed & kTokenSymbolMask;
        int lengthExtra = static_cast<short>(packed) >> kTokenSymbolBits;
        if (!WriteLz77Bits(output, freeBits, remaining, literalTable[symbol].bits, literalTable[symbol].bitCount))
            return g_pathTooLongError;

        if (symbol >= kFirstLengthSymbol && symbol != kEndOfBlockSymbol)
        {
            int distanceSymbol = static_cast<short>(*token++);
            int distanceExtra = static_cast<short>(*token++);
            short extraBits = static_cast<short>(g_lz77LengthExtraBits[symbol]);
            if (!WriteLz77Bits(output, freeBits, remaining, static_cast<unsigned int>(lengthExtra), extraBits))
                return g_pathTooLongError;
            if (!WriteLz77DistanceBits(output, freeBits, remaining, distanceTable[distanceSymbol].bits,
                                        distanceTable[distanceSymbol].bitCount))
            {
                releaseByMember = true;
                return g_pathTooLongError;
            }
            int count = stl::max(g_lz77DistancePairBitCounts[static_cast<unsigned int>(distanceSymbol) >> 1] - 1, 0);
            if (!WriteLz77DistanceBits(output, freeBits, remaining,
                                        static_cast<unsigned int>(distanceExtra), static_cast<short>(count)))
            {
                releaseByMember = true;
                return g_pathTooLongError;
            }
        }
    }
    *destinationSize = static_cast<unsigned int>(output - destination) + (freeBits != kBitsPerByte);
    releaseByMember = true;
    return nullptr;
}

int WriteBitsMsbFirst(unsigned char** cursor, short* freeBits, unsigned int* bytesRemaining,
                      unsigned int value, short bitCount)
{
    if (*freeBits == 0)
    {
        if (--*bytesRemaining == 0)
            return 0;
        ++*cursor;
        *freeBits = kBitsPerByte;
    }

    if (*freeBits >= bitCount)
    {
        *freeBits = static_cast<short>(*freeBits - bitCount);
        **cursor |= static_cast<unsigned char>(value << (static_cast<unsigned int>(*freeBits) & kShiftCountMask));
        return 1;
    }

    bitCount = static_cast<short>(bitCount - *freeBits);
    **cursor |= static_cast<unsigned char>(value >> (static_cast<unsigned int>(bitCount) & kShiftCountMask));
    if (--*bytesRemaining == 0)
        return 0;
    ++*cursor;

    while (bitCount > kBitsPerByte)
    {
        bitCount = static_cast<short>(bitCount - kBitsPerByte);
        **cursor = static_cast<unsigned char>(value >> (static_cast<unsigned int>(bitCount) & kShiftCountMask));
        if (--*bytesRemaining == 0)
            return 0;
        ++*cursor;
    }

    *freeBits = static_cast<short>(kBitsPerByte - bitCount);
    **cursor = static_cast<unsigned char>(value << (static_cast<unsigned int>(*freeBits) & kShiftCountMask));
    return 1;
}

int CompareHuffmanFrequenciesDescending(const void* left, const void* right)
{
    return 0u - CompareUnsignedIntegers(left, right);
}

void BuildHuffmanCodeLengths(void* codeStorage, void* frequencyStorage, short count)
{
    HuffmanMergeCode* codes = static_cast<HuffmanMergeCode*>(codeStorage);
    HuffmanWeightedSymbol* frequencies = static_cast<HuffmanWeightedSymbol*>(frequencyStorage);
    FillMemory(codes, 0, count * sizeof(HuffmanMergeCode));
    QuickSort(frequencies, sizeof(HuffmanWeightedSymbol), count, CompareHuffmanFrequenciesDescending);
    if (frequencies[0].weight == 0)
        return;

    int last = count - 1;
    while (frequencies[last].weight == 0)
        --last;

    if (last == 0)
    {
        last = 1;
        ++frequencies[1].weight;
    }

    do
    {
        frequencies[last - 1].weight += frequencies[last].weight;
        const short groupTail = IncrementHuffmanGroupDepth(codes, frequencies[last - 1].symbol);
        codes[groupTail].nextSymbolPlusOne = static_cast<short>(frequencies[last].symbol + 1);
        IncrementHuffmanGroupDepth(codes, frequencies[last].symbol);

        --last;
        const HuffmanWeightedSymbol merged = frequencies[last];
        for (int position = last; position >= 1; --position)
        {
            if (merged.weight <= frequencies[position - 1].weight)
                break;
            frequencies[position] = frequencies[position - 1];
            frequencies[position - 1] = merged;
        }
    } while (last != 0);
}

const char* BuildCanonicalHuffmanCodes(void* codeStorage, short count)
{
    HuffmanMergeCode* entries = static_cast<HuffmanMergeCode*>(codeStorage);
    unsigned char maximumLength = 0;
    for (int index = 0; index < count; ++index)
        maximumLength = stl::max(maximumLength, entries[index].bitCount);

    unsigned int nextCode = 0;
    for (unsigned char length = 1; length <= maximumLength; ++length)
    {
        nextCode <<= 1;
        for (int index = 0; index < count; ++index)
        {
            if (entries[index].bitCount == length)
                entries[index].bits = nextCode++;
        }
    }

    return ((nextCode - 1) & nextCode) != 0 ? g_iniInvalidIntegerError : nullptr;
}

const char* WriteHuffmanCodeLengths(unsigned char** cursor, short* bitsLeft, int* bytesLeft,
                                   const void* storage, short count)
{
    const auto* entries = static_cast<const HuffmanCode*>(storage);
    unsigned char maximumLength = 0;
    for (int index = 0; index < count; ++index)
    {
        maximumLength = stl::max(maximumLength, entries[index].bitCount);
    }

    unsigned char selector = 0;
    while (selector < kMaximumCodeLengthSelector &&
           maximumLength >= (1u << (selector + kCodeLengthSelectorBits)))
    {
        ++selector;
    }

    if (*bitsLeft == 0)
    {
        if (--*bytesLeft == 0)
            return g_pathTooLongError;
        ++*cursor;
        *bitsLeft = kBitsPerByte;
    }

    if (*bitsLeft >= kCodeLengthSelectorBits)
    {
        *bitsLeft = static_cast<short>(*bitsLeft - kCodeLengthSelectorBits);
        **cursor |= static_cast<unsigned char>(selector << (*bitsLeft & kShiftMask));
    }
    else
    {
        short pending = static_cast<short>(kCodeLengthSelectorBits - static_cast<unsigned short>(*bitsLeft));
        **cursor |= static_cast<unsigned char>(selector >> (pending & kShiftMask));
        if (--*bytesLeft == 0)
            return g_pathTooLongError;
        ++*cursor;

        while (pending > kBitsPerByte)
        {
            pending = static_cast<short>(pending - kBitsPerByte);
            **cursor = static_cast<unsigned char>(selector >> (pending & kShiftMask));
            if (--*bytesLeft == 0)
                return g_pathTooLongError;
            ++*cursor;
        }

        *bitsLeft = static_cast<short>(kBitsPerByte - pending);
        **cursor = static_cast<unsigned char>(selector << (*bitsLeft & kShiftMask));
    }

    for (int index = 0; index < count; ++index)
    {
        if (!WriteBitsMsbFirst(cursor, bitsLeft, reinterpret_cast<unsigned int*>(bytesLeft),
                               entries[index].bitCount,
                               static_cast<short>(selector + kCodeLengthSelectorBits)))
            return g_pathTooLongError;
    }
    return nullptr;
}

const char* DecompressLz77Huffman(const unsigned char* input, unsigned int inputSize,
                                unsigned char* output, int* outputSize)
{
    if (!inputSize)
    {
        *outputSize = 0;
        return nullptr;
    }
    if (!input || !output)
        return g_invalidCompressionArgumentError;
    if (inputSize < 6)
        return g_iniInvalidIntegerError;

    const unsigned char* cursor = input;
    const unsigned char* inputEnd = input + inputSize;
    short bitsLeft = 8;
    unsigned char* write = output;
    unsigned char* outputEnd = output + *outputSize;
    AllocationHolder literalAllocation = {GetMemoryPool()->Allocate(sizeof(HuffmanDecoderCode) * LiteralCodeCount)};
    if (!literalAllocation.allocation)
        return g_errorOutOfMemory;
    AllocationHolder distanceAllocation = {GetMemoryPool()->Allocate(sizeof(HuffmanDecoderCode) * DistanceCodeCount)};
    HuffmanDecoderCode* literalCodes = static_cast<HuffmanDecoderCode*>(literalAllocation.allocation);
    HuffmanDecoderCode* distanceCodes = static_cast<HuffmanDecoderCode*>(distanceAllocation.allocation);
    const char* error = g_errorOutOfMemory;
    if (distanceCodes)
    {
        unsigned short width = static_cast<unsigned char>(ReadCompressedBits(cursor, bitsLeft, 2)) + 2;
        for (int symbol = 0; symbol < LiteralCodeCount; ++symbol)
            literalCodes[symbol].bitLength =
                static_cast<unsigned char>(ReadCompressedBits(cursor, bitsLeft, width));
        width = static_cast<unsigned char>(ReadCompressedBits(cursor, bitsLeft, 2)) + 2;
        for (int symbol = 0; symbol < DistanceCodeCount; ++symbol)
            distanceCodes[symbol].bitLength =
                static_cast<unsigned char>(ReadCompressedBits(cursor, bitsLeft, width));
        if (!BuildCanonicalHuffmanCodes(literalCodes, LiteralCodeCount) &&
            !BuildCanonicalHuffmanCodes(distanceCodes, DistanceCodeCount))
        {
            void* literalTable = nullptr;
            void* distanceTable = nullptr;
            if (!BuildHuffmanDecodeTable(&literalTable, literalCodes, LiteralCodeCount) &&
                !BuildHuffmanDecodeTable(&distanceTable, distanceCodes, DistanceCodeCount))
            {
                unsigned int symbol = LookupHuffmanSymbol(cursor, bitsLeft, static_cast<const HuffmanLookup*>(literalTable));
                AdvanceBitReader(&cursor, &bitsLeft, literalCodes[symbol].bitLength);
                for (;;)
                {
                    if (cursor >= inputEnd)
                    {
                        error = g_iniInvalidIntegerError;
                        break;
                    }
                    if (symbol < HuffmanTableSize)
                    {
                        if (write >= outputEnd)
                        {
                            error = g_pathTooLongError;
                            break;
                        }
                        *write++ = static_cast<unsigned char>(symbol);
                    }
                    else
                    {
                        unsigned int length = g_lz77LengthBases[symbol] +
                            ReadCompressedBits(cursor, bitsLeft,
                                static_cast<unsigned short>(g_lz77LengthExtraBits[symbol]));
                        unsigned int distanceSymbol =
                            LookupHuffmanSymbol(cursor, bitsLeft, static_cast<const HuffmanLookup*>(distanceTable));
                        AdvanceBitReader(&cursor, &bitsLeft, distanceCodes[distanceSymbol].bitLength);
                        int extraBitCount = g_lz77DistancePairBitCounts[distanceSymbol >> 1] - 1;
                        unsigned int extra = ReadCompressedBits(cursor, bitsLeft,
                            static_cast<unsigned short>(extraBitCount < 0 ? 0 : extraBitCount));
                        int distance = static_cast<int>(
                            static_cast<unsigned int>(g_lz77DistancePairBases[distanceSymbol >> 1]) +
                            (distanceSymbol & 1) + extra * 2);
                        unsigned char* next = write + length;
                        if (next > outputEnd)
                        {
                            error = g_pathTooLongError;
                            break;
                        }
                        if (distance < 4)
                        {
                            const unsigned char* source = write - distance;
                            const unsigned char* sourceEnd = source + length;
                            while (source < sourceEnd)
                                *write++ = *source++;
                        }
                        else
                        {
                            CopyMemory(write, write - distance, length);
                            write = next;
                        }
                    }
                    symbol = DecodeHuffmanSymbol(&cursor, &bitsLeft, literalTable, literalCodes);
                    if (symbol == EndOfCompressedData)
                    {
                        *outputSize = static_cast<int>(write - output);
                        bool invalidEnd = cursor + 1 != inputEnd && (cursor != inputEnd || bitsLeft != 8);
                        if (invalidEnd)
                            error = g_iniInvalidIntegerError;
                        FreeHuffmanDecodeTable(distanceTable);
                        FreeHuffmanDecodeTable(literalTable);
                        if (invalidEnd)
                        {
                            if (distanceAllocation.allocation)
                            {
                                GetMemoryPool()->Free(distanceAllocation.allocation);
                                distanceAllocation.allocation = nullptr;
                            }
                            literalAllocation.Release();
                            return error;
                        }
                        distanceAllocation.Release();
                        literalAllocation.Release();
                        return nullptr;
                    }
                }
            }
            FreeHuffmanDecodeTable(distanceTable);
            FreeHuffmanDecodeTable(literalTable);
        }
        else
            error = g_iniInvalidIntegerError;
        if (distanceAllocation.allocation)
        {
            GetMemoryPool()->Free(distanceAllocation.allocation);
            distanceAllocation.allocation = nullptr;
        }
    }
    if (literalAllocation.allocation)
        GetMemoryPool()->Free(literalAllocation.allocation);
    return error;
}

void AdvanceBitReader(const unsigned char** cursor, short* bitsLeft, unsigned short bitCount)
{
    *cursor += static_cast<short>(bitCount) >> 3;
    *bitsLeft = static_cast<short>(*bitsLeft - (bitCount & 7));
    if (*bitsLeft < 0)
    {
        ++*cursor;
        *bitsLeft = static_cast<short>(*bitsLeft + 8);
    }
}

unsigned int DecodeHuffmanSymbol(const unsigned char** cursor, short* bitsLeft,
                                 const void* lookupTable, const void* codeEntries)
{
    const HuffmanLookup* table = static_cast<const HuffmanLookup*>(lookupTable);
    const HuffmanDecoderCode* symbols = static_cast<const HuffmanDecoderCode*>(codeEntries);
    unsigned int symbol = LookupHuffmanSymbol(*cursor, *bitsLeft, table);
    unsigned int bitLength = symbols[symbol].bitLength;
    *cursor += bitLength >> 3;
    *bitsLeft = static_cast<short>(*bitsLeft - (bitLength & 7));
    if (*bitsLeft < 0)
    {
        ++*cursor;
        *bitsLeft = static_cast<short>(*bitsLeft + 8);
    }
    return symbol;
}

const char* BuildHuffmanDecodeTable(void** output, const void* storage, short count)
{
    const auto* codes = static_cast<const HuffmanCode*>(storage);
    auto* root = static_cast<HuffmanDecodeEntry*>(
        GetMemoryPool()->Allocate(kDecodeTableSize * sizeof(HuffmanDecodeEntry)));
    *output = root;
    if (!root)
        return g_errorOutOfMemory;

    FillMemory(root, 0, kDecodeTableSize * sizeof(HuffmanDecodeEntry));
    for (int symbol = 0; symbol < count; ++symbol)
    {
        unsigned char remaining = codes[symbol].bitCount;
        if (!remaining)
            continue;

        HuffmanDecodeEntry* table = root;
        const unsigned int bits = codes[symbol].bits;
        while (remaining > kBitsPerByte)
        {
            remaining = static_cast<unsigned char>(remaining - kBitsPerByte);
            const unsigned int index = (bits >> (remaining & kShiftMask)) & kByteMask;
            HuffmanDecodeEntry* child = table[index].child;
            if (!child)
            {
                child = static_cast<HuffmanDecodeEntry*>(
                    GetMemoryPool()->Allocate(kDecodeTableSize * sizeof(HuffmanDecodeEntry)));
                if (!child)
                {
                    for (unsigned int entry = 0; entry < kDecodeTableSize; ++entry)
                    {
                        if (root[entry].symbol > kDecodeChildThreshold)
                            FreeHuffmanDecodeTable(root[entry].child);
                    }
                    GetMemoryPool()->Free(root);
                    return g_errorOutOfMemory;
                }
                FillMemory(child, 0, kDecodeTableSize * sizeof(HuffmanDecodeEntry));
                table[index].child = child;
            }
            table = child;
        }

        const unsigned int start = (bits & ~(~0u << remaining)) << (kBitsPerByte - remaining);
        const unsigned int end = start + (1u << (kBitsPerByte - remaining));
        if (static_cast<int>(start) < static_cast<int>(end))
        {
            for (unsigned int entry = start; entry < end; ++entry)
            {
                table[entry].symbol = symbol;
            }
        }
    }
    return nullptr;
}

void FreeHuffmanDecodeTable(void* lookupTable)
{
    HuffmanLookup* table = static_cast<HuffmanLookup*>(lookupTable);
    for (unsigned int index = 0; index < HuffmanTableSize; ++index)
    {
        if (table[index].symbol > HuffmanFreeThreshold)
            FreeHuffmanDecodeTable(table[index].child);
    }
    if (table)
        GetMemoryPool()->Free(table);
}

const char* CCompressedFile::GetClassName()
{
    return g_compressedFileClassName;
}

void* CCompressedFile::CastTo(const char* className)
{
    if (className == g_compressedFileClassName)
        return this;
    return CFile::CastTo(className);
}

CCompressedFile::CCompressedFile(const unsigned int* format, CFile* stream, unsigned int ownership,
    unsigned int bufferNumerator, unsigned int bufferDenominator, unsigned int extraBufferSize)
    : CFile(stream, ownership), formatDescriptor(format)
{
    ready = 0;
    ownedObject = stream;
    stream->Seek(0, seekFromStart);
    if (ownedObject->ReadAt(&signature, 0, compressedHeaderSize, nullptr))
        return;
    if (signature != reinterpret_cast<void*>(*formatDescriptor))
        return;

    metadataDirty = 0;
    blockOffsets = nullptr;
    blockOffsetCapacity = 0;
    blockCount = 0;
    bufferSize = bufferNumerator * blockSize / bufferDenominator + extraBufferSize;
    buffer = static_cast<unsigned char*>(GetMemoryPool()->Allocate(bufferSize));
    if (!buffer)
        return;

    currentBlockIndex = noSelectedBlock;
    blockBufferDirty = 0;
    position = 0;
    unsigned int requiredCount = uncompressedSize ? (uncompressedSize - 1) / blockSize + 1 : 1;
    if (CCompressedFile::EnsureBlockCount(requiredCount) || !blockOffsets)
        return;
    if (ownedObject->ReadAt(blockOffsets, compressedHeaderSize, blockCount * sizeof(unsigned int), nullptr))
        return;
    blockOffsets[blockCount] = ownedObject->GetSize();
    ready = 1;
}

CCompressedFile::CCompressedFile(unsigned int* format, CFile* stream, unsigned int blockSize,
    unsigned int unused, unsigned char formatFlag, unsigned int ownership, unsigned int bufferNumerator,
    unsigned int bufferDenominator, unsigned int extraBufferSize)
    : CFile(stream, ownership), formatDescriptor(format)
{
    ready = 0;
    ownedObject = stream;
    stream->Seek(0, seekFromStart);
    ownedObject->TruncateAtPosition();
    signature = reinterpret_cast<void*>(*formatDescriptor);
    this->blockSize = blockSize;
    compressionSettings = formatFlag;
    uncompressedSize = 0;
    metadataDirty = 1;
    bufferSize = blockSize * bufferNumerator / bufferDenominator + extraBufferSize;
    buffer = static_cast<unsigned char*>(GetMemoryPool()->Allocate(bufferSize));
    if (!buffer)
        return;

    currentBlockIndex = noSelectedBlock;
    blockBufferDirty = 0;
    blockOffsets = nullptr;
    position = 0;
    blockCount = 0;
    blockOffsetCapacity = 0;
    if (!CCompressedFile::EnsureBlockCount(1))
        ready = 1;
}

const char* CCompressedFile::Flush()
{
    const char* error = SelectBlock(currentBlockIndex, 0);
    if (error)
        return error;
    if (!metadataDirty)
        return nullptr;

    unsigned int tableEnd = blockCount * sizeof(unsigned int) + compressedHeaderSize;
    if (tableEnd != blockOffsets[0])
    {
        ownedObject->CopyRange(tableEnd, blockOffsets[0], copyRemainingBytes, streamCopyBufferSize, nullptr);
        unsigned int displacement = tableEnd - blockOffsets[0];
        for (unsigned int index = 0; index <= blockCount; ++index)
            blockOffsets[index] += displacement;
        ownedObject->Seek(blockOffsets[blockCount], seekFromStart);
        ownedObject->TruncateAtPosition();
    }
    ownedObject->WriteAt(&signature, 0, compressedHeaderSize, nullptr);
    ownedObject->WriteAt(blockOffsets, compressedHeaderSize, blockCount * sizeof(unsigned int), nullptr);
    metadataDirty = 0;
    return nullptr;
}

const char* CCompressedFile::Read(void* destination, unsigned int count, unsigned int* bytesRead)
{
    if (position > uncompressedSize)
    {
        if (bytesRead)
            *bytesRead = 0;
        return g_errorReadPastEnd;
    }
    if (position + count > uncompressedSize)
    {
        if (!bytesRead)
            return g_errorReadPastEnd;
        count = uncompressedSize - position;
    }
    if (bytesRead)
        *bytesRead = 0;
    unsigned int blockIndex = position / blockSize;
    unsigned int blockOffset = position % blockSize;
    unsigned char* output = static_cast<unsigned char*>(destination);
    while (count)
    {
        if (blockIndex != currentBlockIndex)
        {
            const char* error = SelectBlock(blockIndex, 1);
            if (error)
                return error;
        }
        unsigned int chunkSize = stl::min(count, blockSize - blockOffset);
        memcpy(output, buffer + blockOffset, chunkSize);
        count -= chunkSize;
        if (bytesRead)
            *bytesRead += chunkSize;
        position += chunkSize;
        output += chunkSize;
        blockOffset = 0;
        ++blockIndex;
    }
    return nullptr;
}

const char* CCompressedFile::Write(const void* source, unsigned int count, unsigned int* bytesWritten)
{
    if (bytesWritten)
        *bytesWritten = 0;
    const char* error = nullptr;
    unsigned int endPosition = position + count;
    if (endPosition > uncompressedSize)
    {
        error = SetSize(endPosition);
        if (error)
            return error;
    }
    unsigned int blockIndex = position / blockSize;
    unsigned int blockOffset = position % blockSize;
    const unsigned char* input = static_cast<const unsigned char*>(source);
    while (count)
    {
        if (blockIndex != currentBlockIndex)
        {
            bool preserveBlock = blockOffset != 0 || count < blockSize;
            error = SelectBlock(blockIndex, preserveBlock);
            if (error)
                return error;
        }
        unsigned int chunkSize = stl::min(count, blockSize - blockOffset);
        memcpy(buffer + blockOffset, input, chunkSize);
        count -= chunkSize;
        if (bytesWritten)
            *bytesWritten += chunkSize;
        input += chunkSize;
        ++blockIndex;
        position += chunkSize;
        blockOffset = 0;
        blockBufferDirty = 1;
    }
    return error;
}

const char* CCompressedFile::Seek(int offset, unsigned long origin)
{
    switch (static_cast<short>(origin))
    {
    case SEEK_SET: position = offset > 0 ? offset : 0; break;
    case SEEK_CUR: position += offset; break;
    case SEEK_END: position = uncompressedSize + offset; break;
    }
    return nullptr;
}

unsigned int CCompressedFile::GetPosition()
{
    return position;
}

const char* CCompressedFile::TruncateAtPosition()
{
    return SetSize(position);
}

const char* CCompressedFile::EnsureBlockCount(unsigned int requestedCount)
{
    if (requestedCount == blockCount)
        return nullptr;

    unsigned int newCapacity = (requestedCount / offsetCapacityGranularity + 1) * offsetCapacityGranularity;
    if (newCapacity != blockOffsetCapacity)
    {
        CPtrPool* pool = GetMemoryPool();
        blockOffsets = static_cast<unsigned int*>(blockOffsets
            ? pool->Reallocate(blockOffsets, newCapacity * sizeof(unsigned int))
            : pool->Allocate(newCapacity * sizeof(unsigned int)));
        if (!blockOffsets)
            return g_errorOutOfMemory;
        blockOffsetCapacity = newCapacity;
    }
    if (!blockCount)
        blockOffsets[0] = initialBlockDataOffset;
    for (; blockCount < requestedCount; ++blockCount)
        blockOffsets[blockCount + 1] = blockOffsets[blockCount];
    return nullptr;
}

const char* CCompressedFile::SetSize(unsigned int newSize)
{
    if (uncompressedSize == newSize)
        return nullptr;
    bool growing = uncompressedSize < newSize;
    unsigned int requiredBlocks = newSize ? (newSize - 1) / blockSize + 1 : 1;
    unsigned int selectedBlock = (growing ? blockCount : requiredBlocks) - 1;
    if (selectedBlock != currentBlockIndex)
    {
        const char* error = SelectBlock(selectedBlock, 1);
        if (error)
            return error;
    }
    const char* error = EnsureBlockCount(requiredBlocks);
    if (error)
        return error;
    blockBufferDirty = 1;
    uncompressedSize = newSize;
    metadataDirty = 1;
    if (!growing)
    {
        if (blockCount <= currentBlockIndex)
            blockBufferDirty = 0;
        if (!ownedObject->Seek(blockOffsets[blockCount], seekFromStart))
            ownedObject->TruncateAtPosition();
    }
    return nullptr;
}

const char* CCompressedFile::SelectBlock(unsigned int blockIndex, int loadBlock)
{
    if (currentBlockIndex != noSelectedBlock && blockBufferDirty)
    {
        unsigned int storedSize = bufferSize;
        unsigned int unpackedSize = currentBlockIndex == blockCount - 1
            ? uncompressedSize - blockSize * currentBlockIndex : blockSize;
        const char* error;
        {
            CompressionScratch scratch(bufferSize);
            if (!scratch.data)
                return g_errorOutOfMemory;
            error = CompressBlock(buffer, unpackedSize, scratch.data, &storedSize);
            void* writeBuffer = scratch.data;
            if (storedSize >= unpackedSize)
            {
                writeBuffer = buffer;
                storedSize = unpackedSize;
            }
            unsigned int newEnd = blockOffsets[currentBlockIndex] + storedSize;
            if (!error)
            {
                unsigned int oldEnd = blockOffsets[currentBlockIndex + 1];
                if (newEnd != oldEnd)
                {
                    error = ownedObject->CopyRange(newEnd, oldEnd, copyRemainingBytes,
                        streamCopyBufferSize, nullptr);
                    if (!error)
                    {
                        unsigned int displacement = newEnd - blockOffsets[currentBlockIndex + 1];
                        for (unsigned int index = currentBlockIndex + 1; index <= blockCount; ++index)
                            blockOffsets[index] += displacement;
                        metadataDirty = 1;
                        if (static_cast<int>(displacement) < 0)
                        {
                            error = ownedObject->Seek(blockOffsets[blockCount], seekFromStart);
                            if (!error)
                                error = ownedObject->TruncateAtPosition();
                        }
                    }
                }
                if (!error)
                    error = ownedObject->WriteAt(writeBuffer, blockOffsets[currentBlockIndex], storedSize, nullptr);
            }
        }
        if (error)
            return error;
        blockBufferDirty = 0;
    }

    if (loadBlock)
    {
        unsigned int blockPosition = blockOffsets[blockIndex];
        unsigned int storedSize = blockOffsets[blockIndex + 1] - blockPosition;
        unsigned int unpackedSize = blockIndex == blockCount - 1
            ? uncompressedSize - blockSize * blockIndex : blockSize;
        if (storedSize < unpackedSize)
        {
            unsigned char* compressedData = buffer + bufferSize - storedSize;
            if (storedSize)
            {
                const char* error = ownedObject->ReadAt(compressedData, blockPosition, storedSize, nullptr);
                if (error)
                    return error;
            }
            unsigned int decodedSize = blockSize;
            const char* error = DecompressBlock(compressedData, storedSize, buffer, &decodedSize);
            if (error)
                return error;
            if (decodedSize < blockSize)
                stl::fill(buffer + decodedSize, buffer + blockSize, static_cast<unsigned char>(0));
        }
        else
        {
            if (storedSize > blockSize)
                return g_iniInvalidIntegerError;
            if (unpackedSize)
            {
                const char* error = ownedObject->ReadAt(buffer, blockPosition, unpackedSize, nullptr);
                if (error)
                    return error;
            }
        }
    }
    currentBlockIndex = blockIndex;
    return nullptr;
}

CFile* OpenFileWithCompressionDetection(const char* name, int flags, const char** errorOutput)
{
    CFile* source = g_originalOpenFile(name, flags, errorOutput);
    union
    {
        const char** errorOutput;
        unsigned int signature;
    } header = {errorOutput};
    if (!source)
        return nullptr;
    if ((flags & ReadAccess) && source->GetSize() >= sizeof(unsigned int) &&
        !source->ReadAt(&header.signature, 0, sizeof(unsigned int), nullptr))
    {
        if (header.signature == g_lzssSignature)
            return new CLzssFile(source);
        if (header.signature == g_lzisSignature)
            return new CLzisFile(source);
    }
    source->Seek(0, FILE_BEGIN);
    return source;
}

int InstallCompressedFileOpenHook()
{
    g_originalOpenFile = g_openFile;
    g_openFile = OpenFileWithCompressionDetection;
    return 0;
}

int RestoreFileOpenHook()
{
    g_openFile = g_originalOpenFile;
    return 0;
}

const char* CLzssFile::GetClassName()
{
    return g_lzssFileClassName;
}

void* CLzssFile::CastTo(const char* className)
{
    if (className == g_lzssFileClassName || className == g_compressedFileClassName)
        return this;
    return CFile::CastTo(className);
}

const char* CLzssFile::CompressBlock(void* source, unsigned int sourceSize,
    void* destination, unsigned int* destinationSize)
{
    return CompressLzss(static_cast<const unsigned char*>(source), static_cast<int>(sourceSize),
        static_cast<unsigned char*>(destination), reinterpret_cast<int*>(destinationSize),
        compressionSettings, nullptr);
}

const char* CLzssFile::DecompressBlock(void* source, unsigned int sourceSize,
    void* destination, unsigned int* destinationSize)
{
    return DecompressLzss(static_cast<const unsigned char*>(source), static_cast<int>(sourceSize),
        static_cast<unsigned char*>(destination), reinterpret_cast<int*>(destinationSize), compressionSettings);
}

const char* CLzisFile::GetClassName()
{
    return g_lzisFileClassName;
}

void* CLzisFile::CastTo(const char* className)
{
    if (className == g_lzisFileClassName || className == g_compressedFileClassName)
        return this;
    return CFile::CastTo(className);
}

CLzisFile::CLzisFile(CFile* stream, unsigned int bufferSize, unsigned int blockSize,
    unsigned int mode, unsigned int ownsStream)
    : CCompressedFile(&g_lzisSignature, stream, bufferSize, blockSize, static_cast<unsigned char>(mode),
        ownsStream, 4, 3, 218)
{
}

const char* CLzisFile::CompressBlock(void* source, unsigned int sourceSize,
    void* destination, unsigned int* destinationSize)
{
    const unsigned char* input = static_cast<const unsigned char*>(source);
    unsigned char* output = static_cast<unsigned char*>(destination);
    switch (compressionSettings)
    {
    case fastCompression:
        return CompressLz77Huffman(input, sourceSize, output, destinationSize, 1, 0, 0);
    case balancedCompression:
        return CompressLz77Huffman(input, sourceSize, output, destinationSize, 5, 50, 4);
    case thoroughCompression:
        return CompressLz77Huffman(input, sourceSize, output, destinationSize, 8, 255, 255);
    default:
        return g_invalidCompressionArgumentError;
    }
}

const char* CLzisFile::DecompressBlock(void* source, unsigned int sourceSize,
    void* destination, unsigned int* destinationSize)
{
    return DecompressLz77Huffman(static_cast<const unsigned char*>(source), sourceSize,
        static_cast<unsigned char*>(destination), reinterpret_cast<int*>(destinationSize));
}

void SearchLzssMatchTree(const unsigned char* text, LzssMatchNode** resultNode,
                         int* insertionSide, int maximumLength)
{
    LzssMatchNode* node = g_lzssMatchTreeRoot;
    g_lzssPredecessorText = nullptr;
    g_lzssSuccessorText = nullptr;
    g_lzssPredecessorMatchLength = 0;
    g_lzssSuccessorMatchLength = 0;
    for (;;)
    {
        const unsigned char* nodeText = node->text;
        int matched = 0;
        if (text[0] == nodeText[0])
        {
            do
            {
                ++matched;
                if (matched >= maximumLength)
                {
                    g_lzssSuccessorText = nodeText;
                    *resultNode = node;
                    g_lzssSuccessorMatchLength = matched;
                    return;
                }
            } while (text[matched] == nodeText[matched]);
        }
        if (text[matched] < nodeText[matched])
        {
            g_lzssSuccessorText = nodeText;
            g_lzssSuccessorMatchLength = matched;
            if (!node->left)
            {
                *insertionSide = 0;
                *resultNode = node;
                return;
            }
            node = node->left;
        }
        else
        {
            g_lzssPredecessorText = nodeText;
            g_lzssPredecessorMatchLength = matched;
            if (!node->right)
            {
                *insertionSide = 1;
                *resultNode = node;
                return;
            }
            node = node->right;
        }
    }
}

const char* CompressLzss(const unsigned char* source, int sourceSize, unsigned char* destination,
                         int* destinationSize, unsigned int settings, const unsigned char* reference)
{
    LzssTokenWriter writer = {destination, *destinationSize, LzssByteBits};
    const unsigned char* sourceEnd = source + sourceSize;
    const unsigned int distanceBits = (settings >> LzssSettingBits) & LzssSettingMask;
    const unsigned int lengthBits = settings & LzssSettingMask;
    g_lzssWindowSize = 1 << distanceBits;
    g_lzssMatchNodeCount = g_lzssWindowSize - 1;
    g_lzssMatchNodes = static_cast<LzssMatchNode*>(
        GetMemoryPool()->Allocate(g_lzssMatchNodeCount * sizeof(LzssMatchNode)));
    g_lzssCurrentMatchNode = g_lzssMatchNodes;
    g_lzssMatchTreeRoot = g_lzssMatchNodes;
    FillMemory(g_lzssMatchNodes, 0, g_lzssMatchNodeCount * sizeof(LzssMatchNode));
    FillMemory(destination, 0, *destinationSize);

    const unsigned int firstLiteral = *source + LzssLiteralFlag;
    const int maximumLength = (1 << lengthBits) + 1;
    if (!writer.Write(firstLiteral, LzssLiteralBits))
    {
        GetMemoryPool()->Free(g_lzssMatchNodes);
        return g_pathTooLongError;
    }

    g_lzssMatchNodes->text = source;
    ++source;
    if (reference)
        ++reference;

    LzssMatchNode* matchNode;
    int insertionSide;
    int remaining = static_cast<int>(sourceEnd - source);
    g_lzssMatchLimit = remaining;

    while (remaining > 0)
    {
        if (remaining > maximumLength)
            g_lzssMatchLimit = maximumLength;
        SearchLzssMatchTree(source, &matchNode, &insertionSide, g_lzssMatchLimit);

        int matchLength;
        const unsigned char* matchText;
        if (g_lzssSuccessorMatchLength > g_lzssPredecessorMatchLength)
        {
            matchLength = g_lzssSuccessorMatchLength;
            matchText = g_lzssSuccessorText;
        }
        else
        {
            matchLength = g_lzssPredecessorMatchLength;
            matchText = g_lzssPredecessorText;
        }

        bool useReference = false;
        if (reference)
        {
            int referenceLength = 0;
            if (*source == *reference)
            {
                while (referenceLength < g_lzssMatchLimit)
                {
                    ++referenceLength;
                    if (source[referenceLength] != reference[referenceLength])
                        break;
                }
            }
            if (referenceLength > matchLength)
            {
                useReference = true;
                matchLength = referenceLength;
            }
        }

        unsigned int token;
        int tokenBits;
        int consume;
        if (matchLength < LzssMinimumMatchLength)
        {
            token = *source + LzssLiteralFlag;
            tokenBits = LzssLiteralBits;
            consume = 1;
        }
        else
        {
            unsigned int distanceCode = 0;
            if (!useReference)
                distanceCode = g_lzssWindowSize - static_cast<unsigned int>(source - matchText);
            tokenBits = lengthBits + distanceBits + 1;
            token = (distanceCode << lengthBits) + matchLength - LzssMinimumMatchLength;
            consume = matchLength;
        }

        if (!writer.Write(token, tokenBits))
        {
            GetMemoryPool()->Free(g_lzssMatchNodes);
            return g_pathTooLongError;
        }

        int bytesLeft = remaining;
        int insertionLength = consume;
        for (;;)
        {
            int nextNodeIndex = static_cast<int>(g_lzssCurrentMatchNode - g_lzssMatchNodes) + 1;
            if (nextNodeIndex >= g_lzssMatchNodeCount)
                nextNodeIndex = 0;
            g_lzssCurrentMatchNode = &g_lzssMatchNodes[nextNodeIndex];
            LzssMatchNode* node = g_lzssCurrentMatchNode;
            if (node == matchNode)
            {
                node->text = source;
            }
            else
            {
                RemoveLzssMatchNode(node);
                node->text = source;
                if (insertionLength < g_lzssMatchLimit)
                {
                    LzssMatchNode* child = insertionSide ? matchNode->right : matchNode->left;
                    if (child)
                    {
                        LzssMatchNode* savedRoot = g_lzssMatchTreeRoot;
                        g_lzssMatchTreeRoot = child;
                        SearchLzssMatchTree(source, &matchNode, &insertionSide, g_lzssMatchLimit);
                        g_lzssMatchTreeRoot = savedRoot;
                    }

                    node->treeState = matchNode;
                    node->right = nullptr;
                    node->left = nullptr;
                    if (insertionSide)
                        matchNode->right = node;
                    else
                        matchNode->left = node;
                }
                else
                {
                    node->treeState = matchNode->treeState;
                    node->left = matchNode->left;
                    node->right = matchNode->right;
                    if (node->left)
                        node->left->treeState = node;
                    if (node->right)
                        node->right->treeState = node;
                    ReplaceLzssChild(node->treeState, matchNode, node);
                    matchNode->treeState = nullptr;
                }
            }
            ++source;
            --bytesLeft;
            if (reference)
                ++reference;
            if (--consume == 0)
                break;

            SearchLzssMatchTree(source, &matchNode, &insertionSide, g_lzssMatchLimit);
            insertionLength = g_lzssSuccessorMatchLength;
            g_lzssMatchLimit = bytesLeft;
            if (bytesLeft > maximumLength)
                g_lzssMatchLimit = maximumLength;
        }

        remaining = static_cast<int>(sourceEnd - source);
        g_lzssMatchLimit = remaining;
    }

    *destinationSize += 1 - writer.capacity;
    GetMemoryPool()->Free(g_lzssMatchNodes);
    return nullptr;
}

const char* DecompressLzss(const unsigned char* source, int sourceSize, unsigned char* destination,
                          int* destinationSize, unsigned char bitLengths)
{
    if (sourceSize == 0)
    {
        *destinationSize = 0;
        return nullptr;
    }

    const int offsetBits = bitLengths >> BitWidthNibbleShift;
    const int lengthBits = bitLengths & BitWidthNibbleMask;
    if (offsetBits < MinimumOffsetBits || offsetBits > MaximumOffsetBits
        || lengthBits < MinimumLengthBits || lengthBits > MaximumLengthBits)
    {
        return g_lzssBitLengthsError;
    }

    const unsigned int lengthMask = (1u << lengthBits) - 1;
    const int windowSize = 1 << offsetBits;
    int inputPosition = 0;
    int bitOffset = 0;
    unsigned char* output = destination;

    do
    {
        unsigned int word = ReadLzssWord(source + inputPosition) << bitOffset;
        const bool literal = (word >> (BitsPerWord - 1)) != 0;
        word <<= 1;

        const int tokenBits = literal ? LiteralTokenBits : 1 + offsetBits + lengthBits;
        const int consumedBits = bitOffset + tokenBits;
        inputPosition += consumedBits / BitsPerByte;
        bitOffset = consumedBits % BitsPerByte;

        if (literal)
        {
            *output++ = static_cast<unsigned char>(word >> (BitsPerWord - BitsPerByte));
            continue;
        }

        const unsigned int offsetCode = word >> (BitsPerWord - offsetBits);
        const unsigned int lengthCode = (word >> (BitsPerWord - offsetBits - lengthBits)) & lengthMask;
        const unsigned int matchLength = lengthCode + MinimumMatchLength;
        if (offsetCode == 0)
        {
            output += matchLength;
            continue;
        }

        const int offset = static_cast<int>(offsetCode) - windowSize;
        for (unsigned int copied = 0; copied < matchLength; ++copied)
        {
            *output = output[offset];
            ++output;
        }
    } while (inputPosition < sourceSize - 1);

    *destinationSize = static_cast<int>(output - destination);
    return nullptr;
}
