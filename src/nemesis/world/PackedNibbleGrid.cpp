#include "world/PackedNibbleGrid.h"

#include "base/Memory.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/GridStorage.h"
#include "world/PackedByteGrid.h"

namespace
{
const unsigned int kGridMagic = 0x47524944;
const unsigned int kGridVersion = 0x100;
const unsigned int kBitsPerCell = 2;
const unsigned int kGridAlignment = 32;
const unsigned int kCellCoordinateShift = 8;
const unsigned int kRowStrideShift = 12;
const unsigned int kStorageByteShift = 11;

struct PackedGridHeader
{
    unsigned int magic;
    unsigned int version;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

unsigned int GridStorageBytes(unsigned int width, unsigned int height)
{
    return (((height << 1) >> kCellCoordinateShift) * width) >> kStorageByteShift;
}

unsigned int* AlignGridStorage(void* allocation)
{
    const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
    return reinterpret_cast<unsigned int*>((storage + kGridAlignment) & ~UINT_PTR(kGridAlignment - 1));
}

const unsigned int kCellsPerWord = 16;
const unsigned int kWorldUnitsPerFogCell = 256;
constexpr unsigned int kStorageAlignment = 32;
constexpr unsigned int kFourBitsPerCell = 4;
constexpr unsigned int kCell32Shift = 5;
constexpr unsigned int kCell64Shift = 6;
constexpr unsigned int kCellsPerWordMask = 7;
constexpr unsigned int kFourBitsPerCellShift = 2;
constexpr unsigned int kWord32CoordinateShift = kCell32Shift + 3;
constexpr unsigned int kWord64CoordinateShift = kCell64Shift + 3;

unsigned int GridStorageByteCount(unsigned int width, unsigned int height,
    unsigned int bitsPerCellShift, unsigned int cellSizeShift)
{
    constexpr unsigned int bitsPerByteShift = 3;
    return (((height << bitsPerCellShift) >> cellSizeShift) * width) >> (cellSizeShift + bitsPerByteShift);
}

constexpr unsigned int kFourBitCellSize = 64;
constexpr unsigned int kFourBitCellSizeShift = 6;
constexpr unsigned int kFourBitWordSpanShift = 9;
constexpr unsigned int kFourBitByteSpanShift = 9;

struct PackedGridPersistHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

[[noreturn]] void ThrowGridError(const char* message)
{
    throw message;
}

constexpr unsigned int kFineCellSize = 64;
constexpr unsigned int kFineBitsPerCell = 4;
constexpr unsigned int kFineBitsPerCellShift = 2;
constexpr unsigned int kFineCellShift = 6;
constexpr unsigned int kFineRowStrideShift = 9;

struct PackedGridFileHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

unsigned int FineGridByteCount(unsigned int width, unsigned int height)
{
    return (((height << kFineBitsPerCellShift) >> kFineCellShift) * width) >> kFineRowStrideShift;
}

void ReleaseGridStorage(void*& allocation)
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
}

void AllocateGridStorage(void*& allocation, unsigned int*& data, unsigned int byteCount)
{
    allocation = GetMemoryPool()->Allocate(byteCount + kGridAlignment);
    const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
    data = reinterpret_cast<unsigned int*>((storage + kGridAlignment) & ~UINT_PTR(kGridAlignment - 1));
}
}

// Compiler gap: not proven equal to the original (different: 141 of 142 trials agree. First difference: return value: original 0x5, rebuilt 0x16). The game runs the original machine code for this function.
void PackedGrid32x4::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    unsigned int byteCount;
    if (!stream->loading)
    {
        PackedGridHeader header = {kGridMagic, kGridVersion, kBitsPerCell, width, height ? height : width};
        stream->SerializeBytes(&header, sizeof(header), "gridheader");
        byteCount = GridStorageBytes(width, height);
    }
    else
    {
        PackedGridHeader header = {kGridMagic, 0, 0, 0, 0};
        stream->SerializeBytes(&header, sizeof(header), "gridheader");
        if (header.magic != kGridMagic)
        {
            throw g_invalidGridMagicError;
        }
        if (header.version != kGridVersion || header.bitsPerCell != kBitsPerCell)
        {
            throw g_iniInvalidIntegerError;
        }

        width = header.width;
        height = header.height;
        rowStrideWords = width >> kRowStrideShift;
        maxCellX = (width >> kCellCoordinateShift) - 1;
        maxCellY = (height >> kCellCoordinateShift) - 1;
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }

        byteCount = GridStorageBytes(width, height);
        allocation = GetMemoryPool()->Allocate(byteCount + kGridAlignment);
        data = AlignGridStorage(allocation);
    }
    stream->SerializeBytes(data, byteCount, "griddata");
}

FogCellReference PackedGrid32x4::LocateCell(unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y / kWorldUnitsPerFogCell) * rowStrideWords
        + x / (kWorldUnitsPerFogCell * kCellsPerWord);
    const unsigned int shift = (x / kWorldUnitsPerFogCell % kCellsPerWord) * kBitsPerCell;
    return FogCellReference{data + wordIndex, shift};
}

PackedGrid64x4::PackedGrid64x4(unsigned int gridWidth, unsigned int gridHeight)
    : width(gridWidth),
      height(gridHeight ? gridHeight : gridWidth),
      rowStrideWords(gridWidth >> kWord64CoordinateShift),
      maxColumn((gridWidth >> kCell64Shift) - 1),
      maxRow(((gridHeight ? gridHeight : gridWidth) >> kCell64Shift) - 1)
{
    const unsigned int byteCount =
        GridStorageByteCount(width, height, kFourBitsPerCellShift, kCell64Shift) + kStorageAlignment;
    allocation = GetMemoryPool()->Allocate(byteCount);
    data = AlignGridStorage(allocation);
    FillMemory(allocation, 0, byteCount);
}

void PackedGrid64x4::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    if (!stream->loading)
    {
        PackedGridPersistHeader header = {kGridMagic, kFourBitCellSize, kFourBitsPerCell, width, height ? height : width};
        stream->SerializeBytes(&header, sizeof(header), "gridheader");
        const unsigned int byteCount =
            (((height << kFourBitsPerCellShift) >> kFourBitCellSizeShift) * width) >> kFourBitByteSpanShift;
        stream->SerializeBytes(data, byteCount, "griddata");
        return;
    }

    PackedGridPersistHeader header = {kGridMagic, 0, 0, 0, 0};
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.magic != kGridMagic)
    {
        ThrowGridError(g_invalidGridMagicError);
    }
    if (header.cellSize != kFourBitCellSize || header.bitsPerCell != kFourBitsPerCell)
    {
        ThrowGridError(g_iniInvalidIntegerError);
    }

    width = header.width;
    height = header.height;
    rowStrideWords = width >> kFourBitWordSpanShift;
    maxColumn = (width >> kFourBitCellSizeShift) - 1;
    maxRow = (height >> kFourBitCellSizeShift) - 1;
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }

    const unsigned int byteCount =
        (((height << kFourBitsPerCellShift) >> kFourBitCellSizeShift) * width) >> kFourBitByteSpanShift;
    allocation = GetMemoryPool()->Allocate(byteCount + kGridAlignment);
    data = AlignGridStorage(allocation);
    stream->SerializeBytes(data, byteCount, "griddata");
}

const char* PackedGrid64x4::Load(CFile* stream)
{
    PackedGridFileHeader header = {kGridMagic, 0, 0, 0, 0};
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
        return error;
    if (header.magic != kGridMagic)
        return g_invalidGridMagicError;
    if (header.cellSize != kFineCellSize || header.bitsPerCell != kFineBitsPerCell)
        return g_iniInvalidIntegerError;

    width = header.width;
    height = header.height;
    rowStrideWords = header.width >> kFineRowStrideShift;
    maxColumn = (header.width >> kFineCellShift) - 1;
    maxRow = (header.height >> kFineCellShift) - 1;
    ReleaseGridStorage(allocation);
    const unsigned int byteCount = FineGridByteCount(width, height);
    AllocateGridStorage(allocation, data, byteCount);

    error = stream->Read(data, byteCount, nullptr);
    if (error && allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    return error;
}

void PackedGrid32x4::GetCellReference(PackedGridCellReference* result, unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y >> kCell32Shift) * rowStrideWords + (x >> kWord32CoordinateShift);
    result->word = data + wordIndex;
    result->bitOffset = ((x >> kCell32Shift) & kCellsPerWordMask) * kFourBitsPerCell;
}

void GridLayout32x4::Initialize(unsigned int width, unsigned int height)
{
    maxCellX = (width >> kCell32Shift) - 1;
    rowStrideWords = width >> kWord32CoordinateShift;
    maxCellY = (height >> kCell32Shift) - 1;
}

PackedGridCellReference PackedGrid64x4::GetCellReference(unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y >> kCell64Shift) * rowStrideWords + (x >> kWord64CoordinateShift);
    return {data + wordIndex, ((x >> kCell64Shift) & kCellsPerWordMask) * kFourBitsPerCell};
}

const char* PackedGrid64x4::Save(CFile* stream)
{
    PackedGridFileHeader header = {kGridMagic, kFineCellSize, kFineBitsPerCell, width, height};
    if (!header.height && header.width)
        header.height = header.width;

    const char* error = stream->Write(&header, sizeof(header), nullptr);
    if (error)
        return error;
    return stream->Write(data, FineGridByteCount(width, height), nullptr);
}

GridLayout64x4::GridLayout64x4(unsigned int width, unsigned int height)
    : wordStride(width >> kWord64CoordinateShift),
      maxCellX((width >> kCell64Shift) - 1),
      maxCellY((height >> kCell64Shift) - 1)
{
}
