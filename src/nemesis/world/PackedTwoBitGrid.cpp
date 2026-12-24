#include "world/PackedTwoBitGrid.h"

#include "base/Memory.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/PackedByteGrid.h"

namespace
{
const unsigned int kGridSignature = 0x47524944;
const unsigned int kBitsPerCell = 2;
const unsigned int kBitsPerByte = 8;
const unsigned int kCellsPerWord = 16;
const unsigned int kUnitCellSpacing = 1;
const unsigned int kCoarseCellSpacing = 128;
const unsigned int kGridStorageAlignment = 32;

struct PackedGridHeader
{
    unsigned int signature;
    unsigned int cellSpacing;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

void InitializePackedGridLayout(unsigned int& wordStride, unsigned int& maxCellX,
    unsigned int& maxCellY, unsigned int width, unsigned int height, unsigned int cellSpacing)
{
    maxCellX = width / cellSpacing - 1u;
    wordStride = width / (cellSpacing * kCellsPerWord);
    maxCellY = height / cellSpacing - 1u;
}

unsigned int UnitGridByteCount(unsigned int width, unsigned int height)
{
    return height * width * kBitsPerCell / kBitsPerByte;
}

unsigned int CoarseGridByteCount(unsigned int width, unsigned int height)
{
    return height * kBitsPerCell / kCoarseCellSpacing * width / (kCoarseCellSpacing * kBitsPerByte);
}

unsigned int* AlignGridStorage(void* allocation)
{
    const unsigned int address = reinterpret_cast<unsigned int>(allocation);
    return reinterpret_cast<unsigned int*>((address + kGridStorageAlignment) & ~(kGridStorageAlignment - 1));
}

void WriteGrid(CVXPersistStream* stream, unsigned int cellSpacing, unsigned int width, unsigned int height,
    unsigned int* data, unsigned int byteCount)
{
    PackedGridHeader header = {kGridSignature, cellSpacing, kBitsPerCell, width, height ? height : width};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    stream->SerializeBytes(data, byteCount, "griddata");
}

PackedGridHeader ReadGridHeader(CVXPersistStream* stream, unsigned int expectedCellSpacing)
{
    PackedGridHeader header = {kGridSignature, 0, 0, 0, 0};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.signature != kGridSignature)
    {
        throw g_invalidGridMagicError;
    }
    if (header.cellSpacing != expectedCellSpacing || header.bitsPerCell != kBitsPerCell)
    {
        throw g_iniInvalidIntegerError;
    }
    return header;
}

void ReadGridCells(CVXPersistStream* stream, void*& allocation, unsigned int*& data, unsigned int byteCount)
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    allocation = GetMemoryPool()->Allocate(byteCount + kGridStorageAlignment);
    data = AlignGridStorage(allocation);
    stream->SerializeBytes(data, byteCount, "griddata");
}
}

PackedGrid1x2::~PackedGrid1x2()
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
}

void PackedGrid1x2::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (!stream->loading)
    {
        WriteGrid(stream, kUnitCellSpacing, width, height, data, UnitGridByteCount(width, height));
        return;
    }

    const PackedGridHeader header = ReadGridHeader(stream, kUnitCellSpacing);
    width = header.width;
    height = header.height;
    rowWordStride = width / kCellsPerWord;
    maxCellX = width - 1;
    maxCellY = height - 1;
    ReadGridCells(stream, allocation, data, UnitGridByteCount(width, height));
}

void GridLayout1x2::InitializeDimensions(unsigned int width, unsigned int height)
{
    InitializePackedGridLayout(wordStride, maxCellX, maxCellY, width, height, kUnitCellSpacing);
}

void PackedGrid128x2::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (!stream->loading)
    {
        WriteGrid(stream, kCoarseCellSpacing, width, height, data, CoarseGridByteCount(width, height));
        return;
    }

    const PackedGridHeader header = ReadGridHeader(stream, kCoarseCellSpacing);
    width = header.width;
    height = header.height;
    layout.wordStride = width / (kCoarseCellSpacing * kCellsPerWord);
    layout.maxCellX = width / kCoarseCellSpacing - 1;
    layout.maxCellY = height / kCoarseCellSpacing - 1;
    ReadGridCells(stream, allocation, data, CoarseGridByteCount(width, height));
}

void GridLayout128x2::Initialize(unsigned int width, unsigned int height)
{
    InitializePackedGridLayout(wordStride, maxCellX, maxCellY, width, height, kCoarseCellSpacing);
}
