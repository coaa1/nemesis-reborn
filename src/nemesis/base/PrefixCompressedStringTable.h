#pragma once



#pragma pack(push, 2)
// Packed prefix-compressed string records with payloads, sampled index, and storage locks.
class PrefixCompressedStringTable
{
public:
    PrefixCompressedStringTable(unsigned short payloadSize, unsigned int elementSize, unsigned int dataHandle, unsigned int dataSize, unsigned int entryCount, unsigned int sourceIndexHandle, unsigned int sourceIndexSize, unsigned int indexInterval);
    ~PrefixCompressedStringTable();
    int ReadNameRecord(unsigned int offset, signed char* buffer, unsigned int* nextOffset);
    int GetNextEntryName(const char* currentName, char* output);
    int GetEntryData(const char* name, void* destination);
    int FindFirstWithPrefix(const char* prefix, char* output, int* ordinal);
    int FindRecord(unsigned char* key, int* offset, int prepareForInsertion, unsigned int* indexBlock);
    int RecompressRecordForInsertion(const unsigned char* newRecord, int offset);
    int BuildIndex(unsigned short interval);
    int LoadIndex(unsigned int sourceHandle, unsigned int size);
    int FindIndexBlock(const unsigned char* key, unsigned int* recordOffset, char* text, unsigned int* blockIndex);

    unsigned int dataHandle;
    unsigned int recordCount;
    unsigned int dataCapacity;
    unsigned int dataSize;
    unsigned short recordPayloadSize;
    unsigned char payloadElementSize;
    unsigned int ownsDataHandle;
    unsigned int indexHandle;
    unsigned short indexStride;
    unsigned int indexCount;
    unsigned int indexCapacity;
    unsigned char* lockedData;
    unsigned int lockCount;
};
#pragma pack(pop)

extern signed char g_packNameRecordPrefixLength;
extern char g_packNameRecordText[256];
