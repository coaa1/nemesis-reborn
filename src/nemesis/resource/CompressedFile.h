#pragma once
#include "resource/File.h"

class CCompressedFile;
class CFile;
struct LzssMatchNode;

extern unsigned int g_lzisSignature;
extern unsigned int g_lzssSignature;

#pragma pack(push, 2)
class CCompressedFile : public CFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CCompressedFile();
    virtual const char* Read(void* destination, unsigned int count, unsigned int* bytesRead);
    virtual const char* Write(const void* source, unsigned int count, unsigned int* bytesWritten);
    virtual const char* Seek(int offset, unsigned long origin);
    virtual unsigned int GetSize();
    virtual unsigned int GetPosition();
    virtual const char* Flush();
    virtual const char* TruncateAtPosition();
    virtual const char* EnsureBlockCount(unsigned int requestedCount);
    virtual const char* SetSize(unsigned int newSize);
    virtual const char* SelectBlock(unsigned int blockIndex, int loadBlock);
    virtual const char* CompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize) = 0;
    virtual const char* DecompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize) = 0;
    CCompressedFile(const unsigned int* format, CFile* stream, unsigned int ownership, unsigned int bufferNumerator, unsigned int bufferDenominator, unsigned int extraBufferSize);
    CCompressedFile(unsigned int* format, CFile* stream, unsigned int blockSize, unsigned int unused, unsigned char formatFlag, unsigned int ownership, unsigned int bufferNumerator, unsigned int bufferDenominator, unsigned int extraBufferSize);

    void* signature;
    unsigned int uncompressedSize;
    unsigned int blockSize;
    unsigned char compressionSettings;
    unsigned int metadataDirty;
    unsigned int* blockOffsets;
    unsigned int blockOffsetCapacity;
    unsigned int blockCount;
    unsigned int currentBlockIndex;
    unsigned int blockBufferDirty;
    unsigned int bufferSize;
    unsigned char* buffer;
    unsigned int position;
    const unsigned int* formatDescriptor;
};

class CLzisFile : public CCompressedFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CLzisFile();
    virtual const char* CompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize);
    virtual const char* DecompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize);
    CLzisFile(CFile* stream, unsigned int bufferSize, unsigned int blockSize, unsigned int mode, unsigned int ownsStream);
    CLzisFile(CFile* stream) : CCompressedFile(&g_lzisSignature, stream, 1, 4, 3, 218) {}
};

class CLzssFile : public CCompressedFile
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CLzssFile();
    virtual const char* CompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize);
    virtual const char* DecompressBlock(void* source, unsigned int sourceSize, void* destination, unsigned int* destinationSize);
    CLzssFile(CFile* stream) : CCompressedFile(&g_lzssSignature, stream, 1, 9, 8, 2) {}
};

// A node in the LZSS lexicographic match tree.
struct LzssMatchNode
{

    LzssMatchNode* treeState;
    LzssMatchNode* left;
    LzssMatchNode* right;
    const unsigned char* text;
};

// A Huffman code and its bit length.
struct HuffmanCode
{

    unsigned int bits;
    unsigned char bitCount;
    short nextSymbolPlusOne;
};
#pragma pack(pop)

const char* CompressLz77Huffman(const unsigned char* input, unsigned int inputSize, unsigned char* destination, unsigned int* destinationSize, unsigned char hashDepth, unsigned char searchLimit, unsigned char lazyLimit);
int WriteBitsMsbFirst(unsigned char** cursor, short* freeBits, unsigned int* bytesRemaining, unsigned int value, short bitCount);
int CompareHuffmanFrequenciesDescending(const void* left, const void* right);
void BuildHuffmanCodeLengths(void* codes, void* frequencies, short count);
const char* BuildCanonicalHuffmanCodes(void* entries, short count);
const char* WriteHuffmanCodeLengths(unsigned char** cursor, short* bitsLeft, int* bytesLeft, const void* entries, short count);
const char* DecompressLz77Huffman(const unsigned char* input, unsigned int inputSize, unsigned char* output, int* outputSize);
void AdvanceBitReader(const unsigned char** cursor, short* bitsLeft, unsigned short bitCount);
unsigned int DecodeHuffmanSymbol(const unsigned char** cursor, short* bitsLeft, const void* table, const void* symbols);
const char* BuildHuffmanDecodeTable(void** output, const void* codes, short count);
void FreeHuffmanDecodeTable(void* table);
CFile* OpenFileWithCompressionDetection(const char* name, int flags, const char** errorOutput);
int InstallCompressedFileOpenHook();
int RestoreFileOpenHook();
void SearchLzssMatchTree(const unsigned char* text, LzssMatchNode** resultNode, int* insertionSide, int maximumLength);
const char* CompressLzss(const unsigned char* source, int sourceSize, unsigned char* destination, int* destinationSize, unsigned int settings, const unsigned char* reference);
const char* DecompressLzss(const unsigned char* source, int sourceSize, unsigned char* destination, int* destinationSize, unsigned char bitLengths);

extern unsigned int g_lz77LengthBases[];
extern unsigned int g_lz77LengthExtraBits[];
extern const int kMatchLengthBases[];
extern int g_lz77DistancePairBases[];
extern int g_lz77DistancePairBitCounts[];
extern const char* g_pathTooLongError;
extern const char* g_errorOutOfMemory;
extern const char* g_compressedFileClassName;
extern const char* g_lzssFileClassName;
extern const char* g_lzisFileClassName;
extern const char* g_lzssBitLengthsError;
extern CFile* (__cdecl*g_originalOpenFile)(const char*, int, const char**);
extern int g_lzssMatchLimit;
extern int g_lzssWindowSize;
extern int g_lzssSuccessorMatchLength;
extern LzssMatchNode* g_lzssMatchTreeRoot;
extern LzssMatchNode* g_lzssCurrentMatchNode;
extern int g_lzssMatchNodeCount;
extern const unsigned char* g_lzssSuccessorText;
extern LzssMatchNode* g_lzssMatchNodes;
extern int g_lzssPredecessorMatchLength;
extern const unsigned char* g_lzssPredecessorText;
