#include "graphics/BlockIndexedTexture.h"

#include "stl/algorithm.h"

namespace
{
constexpr int ByteBlockIndices = 0;
constexpr int WordBlockIndices = 1;
constexpr unsigned int PixelsPerDictionaryEntry = 4;

enum
{
    byteIndexFormat = 0,
    wordIndexFormat = 1,
    pixelsPerBlock = 4,
    redChannelShift = 10,
    greenChannelShift = 5,
    colorChannelMask = 31
};

struct BlockOccurrenceCounts
{
    explicit BlockOccurrenceCounts(unsigned int entryCount)
    {
        // Preserve the unsigned byte-size calculation used for this buffer.
        const unsigned int byteCount = entryCount * sizeof(unsigned int);
        values = new unsigned int[byteCount / sizeof(unsigned int)];
        stl::fill_n(values, entryCount, 0u);
    }

    ~BlockOccurrenceCounts()
    {
        delete[] values;
    }

    unsigned int* values;

private:
    BlockOccurrenceCounts(const BlockOccurrenceCounts&);
    BlockOccurrenceCounts& operator=(const BlockOccurrenceCounts&);
};
}

__declspec(noinline) void BlockIndexedTexture::ReleaseBuffers()
{
    delete[] static_cast<unsigned char*>(blockIndices);
    delete[] blockDictionary;
}

unsigned char* BlockIndexedTexture::GetBlockIndexAddress(unsigned int x, int y)
{
    const unsigned int index = indexRowStride * static_cast<unsigned int>(y) + x / PixelsPerDictionaryEntry;
    if (indexFormat == ByteBlockIndices)
    {
        return static_cast<unsigned char*>(blockIndices) + index;
    }
    if (indexFormat == WordBlockIndices)
    {
        return static_cast<unsigned char*>(blockIndices) + index * sizeof(unsigned short);
    }
    return nullptr;
}

unsigned int CalculateBlockIndexedTextureAverageColor(BlockIndexedTexture* texture)
{
    unsigned int red = 0;
    unsigned int green = 0;
    unsigned int blue = 0;
    unsigned int weight = 0;

    {
        BlockOccurrenceCounts occurrenceCounts(texture->dictionaryEntryCount);
        const unsigned int indexCount = texture->indexRowStride * texture->rowCount;

        if (texture->indexFormat == byteIndexFormat)
        {
            const unsigned char* indices = static_cast<const unsigned char*>(texture->blockIndices);
            for (unsigned int index = 0; index < indexCount; ++index)
            {
                ++occurrenceCounts.values[indices[index]];
            }
        }
        else if (texture->indexFormat == wordIndexFormat)
        {
            const unsigned short* indices = static_cast<const unsigned short*>(texture->blockIndices);
            for (unsigned int index = 0; index < indexCount; ++index)
            {
                ++occurrenceCounts.values[indices[index]];
            }
        }

        for (unsigned int entry = 0; entry < texture->dictionaryEntryCount; ++entry)
        {
            unsigned int blockRed = 0;
            unsigned int blockGreen = 0;
            unsigned int blockBlue = 0;

            for (unsigned int pixel = 0; pixel < pixelsPerBlock; ++pixel)
            {
                const unsigned int color = texture->blockDictionary[entry * pixelsPerBlock + pixel];
                blockRed += (color >> redChannelShift) & colorChannelMask;
                blockGreen += (color >> greenChannelShift) & colorChannelMask;
                blockBlue += color & colorChannelMask;
            }

            const unsigned int count = occurrenceCounts.values[entry];
            red += count * blockRed;
            green += count * blockGreen;
            blue += count * blockBlue;
            weight += count * pixelsPerBlock;
        }
    }

    return (((red / weight) & colorChannelMask) << redChannelShift)
         | (((green / weight) & colorChannelMask) << greenChannelShift)
         | ((blue / weight) & colorChannelMask);
}
