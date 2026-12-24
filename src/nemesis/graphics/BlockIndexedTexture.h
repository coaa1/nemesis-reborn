#pragma once

class BlockIndexedTexture;

#pragma pack(push, 2)
// Four-pixel dictionary texture with byte or word indices and row layout.
class BlockIndexedTexture
{
public:
    void ReleaseBuffers();
    unsigned char* GetBlockIndexAddress(unsigned int x, int y);
    ~BlockIndexedTexture() { ReleaseBuffers(); }

    void* blockIndices;
    unsigned short* blockDictionary;
    int indexFormat;
    unsigned int dictionaryEntryCount;
    unsigned int pixelWidth;
    unsigned int pixelHeight;
    unsigned int indexRowStride;
    unsigned int rowCount;
};
#pragma pack(pop)

unsigned int CalculateBlockIndexedTextureAverageColor(BlockIndexedTexture* texture);
