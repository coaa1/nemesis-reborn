#include "world/PackedByteGrid.h"

#include "base/Memory.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/GridStorage.h"

namespace
{
constexpr unsigned int kGridMagic = 0x47524944;

// 'GRID'
constexpr unsigned int kBitsPerCell = 8;

constexpr unsigned int kCellsPerWord = 4;
constexpr unsigned int kBitsPerByte = 8;
constexpr unsigned int kDataAlignment = 32;
constexpr unsigned int kCellSize32 = 32;
constexpr unsigned int kCellSize64 = 64;

struct PackedByteGridHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

unsigned int GetGridByteCount(unsigned int width, unsigned int height, unsigned int cellSize)
{
    const unsigned int bitsPerColumn = height * kBitsPerCell / cellSize;
    return bitsPerColumn * width / (cellSize * kBitsPerByte);
}

unsigned int* AlignGridData(void* allocation)
{
    const unsigned int address = reinterpret_cast<unsigned int>(allocation);
    return reinterpret_cast<unsigned int*>((address + kDataAlignment) & ~(kDataAlignment - 1));
}

void WriteGridHeader(CVXPersistStream* stream, unsigned int width, unsigned int height, unsigned int cellSize)
{
    PackedByteGridHeader header = {kGridMagic, cellSize, kBitsPerCell, width, height ? height : width};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
}

PackedByteGridHeader ReadGridHeader(CVXPersistStream* stream, unsigned int expectedCellSize)
{
    PackedByteGridHeader header = {kGridMagic, 0, 0, 0, 0};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.magic != kGridMagic)
    {
        throw g_invalidGridMagicError;
    }
    if (header.cellSize != expectedCellSize || header.bitsPerCell != kBitsPerCell)
    {
        throw g_iniInvalidIntegerError;
    }
    return header;
}

const unsigned int kGridBitsPerCell = 8;
const unsigned int kGridStorageAlignment = 32;
const unsigned int kGrid32CellShift = 5;
const unsigned int kGrid64CellShift = 6;
const unsigned int kBitsPerByteShift = 3;
const unsigned int kCellsPerWordShift = 2;
const unsigned int kCellsPerWordMask = (1u << kCellsPerWordShift) - 1;

unsigned int GridDataSize(unsigned int width, unsigned int height, unsigned int cellShift)
{
    return (((height << kBitsPerByteShift) >> cellShift) * width) >> (cellShift + kBitsPerByteShift);
}

unsigned int* AlignGridStorage(void* allocation)
{
    return reinterpret_cast<unsigned int*>(
        (reinterpret_cast<unsigned int>(allocation) + kGridStorageAlignment) & ~(kGridStorageAlignment - 1));
}
}

void PackedGrid32x8::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (!stream->loading)
    {
        WriteGridHeader(stream, width, height, kCellSize32);
        stream->SerializeBytes(data, GetGridByteCount(width, height, kCellSize32), "griddata");
        return;
    }

    const PackedByteGridHeader header = ReadGridHeader(stream, kCellSize32);
    width = header.width;
    height = header.height;
    rowStrideWords = width / (kCellSize32 * kCellsPerWord);
    maxColumn = width / kCellSize32 - 1;
    maxRow = height / kCellSize32 - 1;

    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    const unsigned int byteCount = GetGridByteCount(width, height, kCellSize32);
    allocation = GetMemoryPool()->Allocate(byteCount + kDataAlignment);
    data = AlignGridData(allocation);
    stream->SerializeBytes(data, byteCount, "griddata");
}

PackedGridCellReference PackedGrid64x8::GetCellLocation(unsigned int x, unsigned int y)
{
    const unsigned int wordIndex =
        (y >> kGrid64CellShift) * rowStrideWords + (x >> (kGrid64CellShift + kCellsPerWordShift));
    PackedGridCellReference location;
    location.word = &data[wordIndex];
    location.bitOffset = ((x >> kGrid64CellShift) & kCellsPerWordMask) << kBitsPerByteShift;
    return location;
}

void PackedGrid64x8::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (!stream->loading)
    {
        WriteGridHeader(stream, width, height, kCellSize64);
        stream->SerializeBytes(data, GetGridByteCount(width, height, kCellSize64), "griddata");
        return;
    }

    const PackedByteGridHeader header = ReadGridHeader(stream, kCellSize64);
    width = header.width;
    height = header.height;
    rowStrideWords = width / (kCellSize64 * kCellsPerWord);
    maxColumn = width / kCellSize64 - 1;
    maxRow = height / kCellSize64 - 1;

    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    const unsigned int byteCount = GetGridByteCount(width, height, kCellSize64);
    allocation = GetMemoryPool()->Allocate(byteCount + kDataAlignment);
    data = AlignGridData(allocation);
    stream->SerializeBytes(data, byteCount, "griddata");
}

void GridLayout32x8::SetDimensions(unsigned int width, unsigned int height)
{
    maxColumn = (width >> kGrid32CellShift) - 1;
    rowStrideWords = width >> (kGrid32CellShift + kCellsPerWordShift);
    maxRow = (height >> kGrid32CellShift) - 1;
}

void GridLayout64x8::SetDimensions(unsigned int width, unsigned int height)
{
    maxColumn = (width >> kGrid64CellShift) - 1;
    rowStrideWords = width >> (kGrid64CellShift + kCellsPerWordShift);
    maxRow = (height >> kGrid64CellShift) - 1;
}

const char* PackedGrid64x8::Load(CFile* stream)
{
    PackedByteGridHeader header = { kGridMagic, 0, 0, 0, 0 };
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }
    if (header.magic != kGridMagic)
    {
        return g_invalidGridMagicError;
    }
    if (header.cellSize != (1u << kGrid64CellShift) || header.bitsPerCell != kGridBitsPerCell)
    {
        return g_iniInvalidIntegerError;
    }

    width = header.width;
    height = header.height;
    rowStrideWords = width >> (kGrid64CellShift + kCellsPerWordShift);
    maxColumn = (width >> kGrid64CellShift) - 1;
    maxRow = (height >> kGrid64CellShift) - 1;
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }

    const unsigned int byteCount = GridDataSize(width, height, kGrid64CellShift);
    allocation = GetMemoryPool()->Allocate(byteCount + kGridStorageAlignment);
    data = AlignGridStorage(allocation);
    error = stream->Read(data, byteCount, nullptr);
    if (error && allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    return error;
}

const char* PackedGrid32x8::Load(CFile* stream)
{
    PackedByteGridHeader header = { kGridMagic, 0, 0, 0, 0 };
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }
    if (header.magic != kGridMagic)
    {
        return g_invalidGridMagicError;
    }
    if (header.cellSize != (1u << kGrid32CellShift) || header.bitsPerCell != kGridBitsPerCell)
    {
        return g_iniInvalidIntegerError;
    }

    width = header.width;
    height = header.height;
    rowStrideWords = width >> (kGrid32CellShift + kCellsPerWordShift);
    maxColumn = (width >> kGrid32CellShift) - 1;
    maxRow = (height >> kGrid32CellShift) - 1;
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }

    const unsigned int byteCount = GridDataSize(width, height, kGrid32CellShift);
    allocation = GetMemoryPool()->Allocate(byteCount + kGridStorageAlignment);
    data = AlignGridStorage(allocation);
    error = stream->Read(data, byteCount, nullptr);
    if (error && allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    return error;
}

const char* PackedGrid32x8::Save(CFile* stream)
{
    PackedByteGridHeader header = {
        kGridMagic, 1u << kGrid32CellShift, kGridBitsPerCell, width, height ? height : width
    };
    const char* error = stream->Write(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }

    const unsigned int byteCount = GridDataSize(width, height, kGrid32CellShift);
    return stream->Write(data, byteCount, nullptr);
}

const char* PackedGrid64x8::Save(CFile* stream)
{
    PackedByteGridHeader header = {
        kGridMagic, 1u << kGrid64CellShift, kGridBitsPerCell, width, height ? height : width
    };
    const char* error = stream->Write(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }

    const unsigned int byteCount = GridDataSize(width, height, kGrid64CellShift);
    return stream->Write(data, byteCount, nullptr);
}
