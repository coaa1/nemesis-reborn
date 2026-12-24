#include "base/IntrusiveHashTable.h"

#include "base/Memory.h"
#include "game/NamedQuery.h"
#include "resource/HPFileSystem.h"

namespace
{
// Nodes are opaque to the table: their chain link and their key sit at offsets given when the table was made.
unsigned int& LinkOf(const IntrusiveHashTable& table, unsigned int node)
{
    return *reinterpret_cast<unsigned int*>(node + table.nextOffset);
}

const void* KeyOf(const IntrusiveHashTable& table, unsigned int node)
{
    return reinterpret_cast<const void*>(node + table.keyOffset);
}

bool Matches(const IntrusiveHashTable& table, const void* key, unsigned int node)
{
    return table.compare(key, KeyOf(table, node)) == 0;
}
}

unsigned int HashStringByCharacterSum(const char* text, unsigned int divisor)
{
    unsigned int sum = 0;
    for (; *text; ++text)
    {
        sum += static_cast<int>(static_cast<signed char>(*text));
    }
    return sum % divisor;
}

unsigned int HashFoldedCharacterSum(const char* text, unsigned int divisor)
{
    unsigned int sum = 0;
    for (; *text; ++text)
    {
        sum += toupper(static_cast<signed char>(*text));
    }
    return sum % divisor;
}

unsigned int HashString(const char* text, unsigned int bucketCount)
{
    unsigned int hash = 0;
    for (; *text; ++text)
    {
        const int character = static_cast<signed char>(*text);
        const unsigned int characterTerm =
            (static_cast<unsigned int>(character) << 1) | static_cast<unsigned int>(character >> 7);
        hash = ((hash << 31) | (hash >> 1)) + hash + characterTerm;
    }
    return hash % bucketCount;
}

unsigned int HashBytes(const unsigned char* data, int length, unsigned int modulus)
{
    unsigned int hash = 0;
    for (int index = 0; index < length; ++index)
    {
        const unsigned int value = data[index];
        hash = ((hash << 31) | (hash >> 1)) + hash + ((value << 1) | (value >> 7));
    }
    return hash % modulus;
}

IntrusiveHashTable::IntrusiveHashTable(
    unsigned int initialBucketCount,
    unsigned int (__cdecl *hashFunction)(const void*, unsigned int),
    short (__cdecl *compareFunction)(const void*, const void*),
    void (__cdecl *removeCallback)(void*, unsigned int),
    unsigned int nodeNextOffset,
    unsigned int nodeKeyOffset)
    : bucketCount(initialBucketCount)
{
    buckets = static_cast<unsigned int*>(GetMemoryPool()->Allocate(bucketCount * sizeof(unsigned int)));
    FillMemory(buckets, 0, bucketCount * sizeof(unsigned int));
    hash = hashFunction;
    compare = compareFunction;
    count = 0;
    operationCount = 0;
    probeCount = 0;
    context = 0;
    keyOffset = nodeKeyOffset;
    onRemove = removeCallback;
    nextOffset = nodeNextOffset;
}

IntrusiveHashTable::~IntrusiveHashTable()
{
    Clear();
    if (buckets)
    {
        GetMemoryPool()->Free(buckets);
        buckets = nullptr;
    }
}

const char* IntrusiveHashTable::Insert(void* node)
{
    if (!buckets || !node)
        return g_variantSelectionError;

    const unsigned int entry = reinterpret_cast<unsigned int>(node);
    const unsigned int bucket = hash(KeyOf(*this, entry), bucketCount);
    ++operationCount;
    LinkOf(*this, entry) = buckets[bucket];
    buckets[bucket] = entry;
    ++count;
    return 0;
}

void* IntrusiveHashTable::Find(const void* key, unsigned int** linkOut)
{
    if (!key || !buckets)
        return 0;

    const unsigned int bucket = hash(key, bucketCount);
    unsigned int* link = &buckets[bucket];
    unsigned int node = *link;
    ++operationCount;
    while (node && !Matches(*this, key, node))
    {
        ++probeCount;
        link = &LinkOf(*this, node);
        node = *link;
    }
    if (linkOut)
        *linkOut = link;
    ++probeCount;
    return reinterpret_cast<void*>(node);
}

int IntrusiveHashTable::FindInBucket(int key, int bucket, int* outLink)
{
    const void* wanted = reinterpret_cast<const void*>(key);
    if (!wanted || !buckets)
        return 0;

    unsigned int* link = &buckets[bucket];
    unsigned int node = *link;
    while (node && !Matches(*this, wanted, node))
    {
        ++probeCount;
        link = &LinkOf(*this, node);
        node = *link;
    }
    if (outLink)
        *outLink = reinterpret_cast<int>(link);
    ++probeCount;
    return static_cast<int>(node);
}

const char* IntrusiveHashTable::Remove(void* key)
{
    if (!key || !buckets)
        return g_variantSelectionError;

    const unsigned int bucket = hash(key, bucketCount);
    ++operationCount;
    unsigned int node = buckets[bucket];
    if (!node)
        return g_iniKeyNotFoundError;

    ++probeCount;
    if (Matches(*this, key, node))
    {
        buckets[bucket] = LinkOf(*this, node);
        if (onRemove)
            onRemove(reinterpret_cast<void*>(node), context);
        --count;
        return 0;
    }
    for (unsigned int previous = node; LinkOf(*this, previous); previous = LinkOf(*this, previous))
    {
        ++probeCount;
        const unsigned int candidate = LinkOf(*this, previous);
        if (Matches(*this, key, candidate))
        {
            LinkOf(*this, previous) = LinkOf(*this, candidate);
            if (onRemove)
                onRemove(reinterpret_cast<void*>(candidate), context);
            --count;
            return 0;
        }
    }
    return g_iniKeyNotFoundError;
}

const char* IntrusiveHashTable::Extract(const void* key, unsigned int* removed)
{
    if (!key || !buckets)
        return g_variantSelectionError;

    const unsigned int bucket = hash(key, bucketCount);
    ++operationCount;
    unsigned int node = buckets[bucket];
    if (!node)
        return g_iniKeyNotFoundError;

    ++probeCount;
    if (Matches(*this, key, node))
    {
        buckets[bucket] = LinkOf(*this, node);
        *removed = node;
        --count;
        return 0;
    }
    for (unsigned int previous = node; LinkOf(*this, previous); previous = LinkOf(*this, previous))
    {
        ++probeCount;
        const unsigned int candidate = LinkOf(*this, previous);
        if (Matches(*this, key, candidate))
        {
            LinkOf(*this, previous) = LinkOf(*this, candidate);
            *removed = candidate;
            --count;
            return 0;
        }
    }
    return g_iniKeyNotFoundError;
}

void IntrusiveHashTable::Clear()
{
    if (!buckets)
        return;

    if (onRemove)
    {
        for (unsigned int bucket = 0; bucket < bucketCount; ++bucket)
        {
            while (unsigned int node = buckets[bucket])
            {
                buckets[bucket] = LinkOf(*this, node);
                onRemove(reinterpret_cast<void*>(node), context);
            }
        }
    }
    else
    {
        memset(buckets, 0, bucketCount * sizeof(*buckets));
    }
    count = 0;
}

void IntrusiveHashTable::VisitEntries(void (__cdecl *visitor)(unsigned int, unsigned int), unsigned int visitContext)
{
    if (!buckets)
        return;

    for (unsigned int bucket = 0; bucket < bucketCount; ++bucket)
    {
        for (unsigned int node = buckets[bucket]; node; node = LinkOf(*this, node))
            visitor(node, visitContext);
    }
}

void IntrusiveHashTable::RelocateEntries(unsigned int adjustment)
{
    if (!adjustment)
        return;

    for (unsigned int bucket = 0; bucket < bucketCount; ++bucket)
    {
        if (!buckets[bucket])
            continue;

        buckets[bucket] += adjustment;
        // The original moves each link and then overwrites it with the link it points at, rather than stepping along it.
        unsigned int& link = LinkOf(*this, buckets[bucket]);
        while (link)
        {
            link += adjustment;
            link = LinkOf(*this, link);
        }
    }
}
