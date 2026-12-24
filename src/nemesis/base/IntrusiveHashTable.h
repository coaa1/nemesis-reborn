#pragma once



#pragma pack(push, 2)
// Polymorphic bucket-chain table with embedded node links, key offsets, callbacks, and counters.
class IntrusiveHashTable
{
public:
    virtual const char* Insert(void* node);
    virtual void* Find(const void* key, unsigned int** linkOut);
    virtual int FindInBucket(int key, int bucket, int* outLink);
    virtual const char* Extract(const void* key, unsigned int* removed);
    virtual const char* Remove(void* key);
    virtual void RelocateEntries(unsigned int adjustment);
    IntrusiveHashTable(unsigned int bucketCount, unsigned int (__cdecl *hash)(const void*, unsigned int), short (__cdecl *compare)(const void*, const void*), void (__cdecl *onRemove)(void*, unsigned int), unsigned int nextOffset, unsigned int keyOffset);
    ~IntrusiveHashTable();
    void Clear();
    void VisitEntries(void (__cdecl *visitor)(unsigned int, unsigned int), unsigned int context);

    unsigned int* buckets;
    unsigned int bucketCount;
    unsigned int count;
    unsigned int (__cdecl *hash)(const void*, unsigned int);
    short (__cdecl *compare)(const void*, const void*);
    void (__cdecl *onRemove)(void*, unsigned int);
    unsigned int nextOffset;
    unsigned int keyOffset;
    unsigned int operationCount;
    unsigned int probeCount;
    unsigned int context;
};
#pragma pack(pop)

unsigned int HashStringByCharacterSum(const char* text, unsigned int divisor);
unsigned int HashFoldedCharacterSum(const char* text, unsigned int divisor);
unsigned int HashString(const char* text, unsigned int bucketCount);
unsigned int HashBytes(const unsigned char* data, int length, unsigned int modulus);
