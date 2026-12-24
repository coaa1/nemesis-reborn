#include "world/PackedBinaryGrid.h"

#include "base/Memory.h"
#include "base/StandardContainers.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"
#include "world/PackedByteGrid.h"

#include "stl/deque.h"

namespace
{
constexpr unsigned int kGridMagic = 0x47524944;

// 'GRID'
constexpr unsigned int kGridVersion = 1;

constexpr unsigned int kMapUnitsPerCell = 128;
constexpr unsigned int kBitsPerByte = 8;
constexpr unsigned int kBitsPerWord = 32;
constexpr unsigned int kGridStorageAlignment = 32;

struct BinaryGridHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int version;
    unsigned int width;
    unsigned int height;
};

unsigned int GetGridByteCount(unsigned int width, unsigned int height)
{
    return height / kMapUnitsPerCell * width / (kMapUnitsPerCell * kBitsPerByte);
}

unsigned int* AlignGridStorage(void* allocation)
{
    const uintptr_t firstUsableAddress = reinterpret_cast<uintptr_t>(allocation) + kGridStorageAlignment;
    return reinterpret_cast<unsigned int*>(firstUsableAddress & ~(kGridStorageAlignment - 1));
}

void ReadGridHeader(CVXPersistStream* stream, BinaryGridHeader& header)
{
    header = {kGridMagic, 0, 0, 0, 0};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.magic != kGridMagic)
    {
        throw g_invalidGridMagicError;
    }
    if (header.cellSize != kMapUnitsPerCell || header.version != kGridVersion)
    {
        throw g_iniInvalidIntegerError;
    }
}

void WriteGridHeader(CVXPersistStream* stream, unsigned int width, unsigned int height)
{
    // A grid without a height is stored as a square one.
    BinaryGridHeader header = {kGridMagic, kMapUnitsPerCell, kGridVersion, width, height ? height : width};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
}

constexpr unsigned int kPackedCellSize = 128u;
}

void PackedGrid128x1::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (stream->loading)
    {
        BinaryGridHeader header;
        ReadGridHeader(stream, header);

        width = header.width;
        height = header.height;
        wordStride = width / (kMapUnitsPerCell * kBitsPerWord);
        maxCellX = width / kMapUnitsPerCell - 1;
        maxCellY = height / kMapUnitsPerCell - 1;

        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
        allocation = GetMemoryPool()->Allocate(GetGridByteCount(width, height) + kGridStorageAlignment);
        data = AlignGridStorage(allocation);
    }
    else
    {
        WriteGridHeader(stream, width, height);
    }
    stream->SerializeBytes(data, GetGridByteCount(width, height), "griddata");
}

void GridLayout128x1::Initialize(unsigned int width, unsigned int height)
{
    maxCellX = width / kPackedCellSize - 1u;
    wordStride = width / (kPackedCellSize * kBitsPerWord);
    maxCellY = height / kPackedCellSize - 1u;
}

void InitializePackedGridEmptyIteratorAndRegisterCleanup()
{
    constexpr unsigned char kIteratorInitialized = 1;
    if ((g_emptyUintDequeIteratorInitializationFlags & kIteratorInitialized) == 0)
    {
        g_emptyUintDequeIteratorInitializationFlags |= kIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}
