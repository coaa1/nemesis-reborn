#include "world/PackedWordGrid.h"

#include "base/Memory.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/GridStorage.h"
#include "world/PackedByteGrid.h"

namespace
{
constexpr unsigned int kGridMagic = 0x47524944u;
constexpr unsigned int kCellBits = 16;
constexpr unsigned int kCellBitsShift = 4;
constexpr unsigned int kBitsPerByteShift = 3;
constexpr unsigned int kGridAlignment = 32;
constexpr unsigned int kGrid4CoordinateShift = 2;
constexpr unsigned int kGrid64CoordinateShift = 6;
constexpr unsigned int kGrid1024CoordinateShift = 10;

struct PackedWordGridHeader
{
    unsigned int magic;
    unsigned int cellSpacing;
    unsigned int cellBits;
    unsigned int width;
    unsigned int height;
};

void SetPackedGridBounds(unsigned int width, unsigned int height, unsigned int coordinateShift,
                                unsigned int& rowStride, unsigned int& maxCellX, unsigned int& maxCellY)
{
    rowStride = width >> (coordinateShift + 1);
    maxCellX = (width >> coordinateShift) - 1u;
    maxCellY = (height >> coordinateShift) - 1u;
}

unsigned int SavedGridHeight(unsigned int width, unsigned int height)
{
    return height ? height : width;
}

unsigned int GridStorageByteCount(unsigned int width, unsigned int height, unsigned int coordinateShift)
{
    return (((height << kCellBitsShift) >> coordinateShift) * width) >> (coordinateShift + kBitsPerByteShift);
}

PackedGridCellReference ReferenceAt(unsigned int* words, unsigned int rowStride,
                                           unsigned int coordinateShift, unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y >> coordinateShift) * rowStride + (x >> (coordinateShift + 1));
    return {words + wordIndex, ((x >> coordinateShift) & 1u) * kCellBits};
}

template<class Cell>
static Cell* AlignedGridStorage(void* allocation)
{
    const unsigned int alignedAddress =
        (reinterpret_cast<unsigned int>(allocation) + kGridAlignment) & ~(kGridAlignment - 1u);
    return reinterpret_cast<Cell*>(alignedAddress);
}

const unsigned int kGridBitsPerCell = 16;
const unsigned int kGridCellShift = 10;
const unsigned int kGridCellExtent = 1 << kGridCellShift;
const unsigned int kGridDataAlignment = 32;

struct LargeCellPackedGridHeader
{
    unsigned int magic;
    unsigned int cellExtent;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

unsigned int GetGridByteCount(unsigned int width, unsigned int height)
{
    return (((height * kGridBitsPerCell) >> kGridCellShift) * width) >> (kGridCellShift + 3);
}

unsigned short* AlignGridWords(void* allocation)
{
    const unsigned int address = reinterpret_cast<unsigned int>(allocation);
    return reinterpret_cast<unsigned short*>((address + kGridDataAlignment) & ~(kGridDataAlignment - 1));
}

void SaveGrid(CVXPersistStream* stream, const PackedGrid1024x16& grid)
{
    LargeCellPackedGridHeader header = { kGridMagic, kGridCellExtent, kGridBitsPerCell, grid.width, grid.height };
    if (!header.height)
    {
        header.height = header.width;
    }
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    stream->SerializeBytes(grid.data, GetGridByteCount(grid.width, grid.height), "griddata");
}

LargeCellPackedGridHeader LoadGridHeader(CVXPersistStream* stream)
{
    LargeCellPackedGridHeader header = { kGridMagic };
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.magic != kGridMagic)
    {
        throw g_invalidGridMagicError;
    }
    if (header.cellExtent != kGridCellExtent || header.bitsPerCell != kGridBitsPerCell)
    {
        throw g_iniInvalidIntegerError;
    }
    return header;
}

void LoadGrid(CVXPersistStream* stream, PackedGrid1024x16& grid)
{
    const LargeCellPackedGridHeader header = LoadGridHeader(stream);
    grid.width = header.width;
    grid.height = header.height;
    grid.layout.rowStrideWords = header.width / (2 * kGridCellExtent);
    grid.layout.maxCellX = header.width / kGridCellExtent - 1;
    grid.layout.maxCellY = header.height / kGridCellExtent - 1;

    if (grid.allocation)
    {
        GetMemoryPool()->Free(grid.allocation);
        grid.allocation = nullptr;
    }

    const unsigned int byteCount = GetGridByteCount(grid.width, grid.height);
    grid.allocation = GetMemoryPool()->Allocate(byteCount + kGridDataAlignment);
    grid.data = AlignGridWords(grid.allocation);
    stream->SerializeBytes(grid.data, byteCount, "griddata");
}

// 'GRID'
const unsigned int kGridCellBits = 16;

struct PackedGridHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int cellBits;
    unsigned int width;
    unsigned int height;
};

// The cell size is a power of two: 1 << cellShift map units.
unsigned int GetGridByteCount(unsigned int width, unsigned int height, unsigned int cellShift)
{
    return (((height * kGridCellBits) >> cellShift) * width) >> (cellShift + 3);
}

void SaveGridHeader(CVXPersistStream* stream, unsigned int width, unsigned int height, unsigned int cellShift)
{
    PackedGridHeader header = { kGridMagic, 1u << cellShift, kGridCellBits, width, height };
    if (header.height == 0)
        header.height = header.width;
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
}

PackedGridHeader LoadGridHeader(CVXPersistStream* stream, unsigned int cellShift)
{
    PackedGridHeader header = { kGridMagic, 0, 0, 0, 0 };
    stream->SerializeBytes(&header, sizeof(header), "gridheader");
    if (header.magic != kGridMagic)
        throw g_invalidGridMagicError;
    if (header.cellSize != 1u << cellShift || header.cellBits != kGridCellBits)
        throw g_iniInvalidIntegerError;
    return header;
}

void FreeGridAllocation(void*& allocation)
{
    if (!allocation)
        return;
    GetMemoryPool()->Free(allocation);
    allocation = nullptr;
}

void* AlignGridData(void* allocation)
{
    const unsigned int address = reinterpret_cast<unsigned int>(allocation);
    return reinterpret_cast<void*>((address + kGridDataAlignment) & ~(kGridDataAlignment - 1));
}
}

PackedGrid1024x16::~PackedGrid1024x16()
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
}

// Compiler gap: not proven equal to the original (different: 223 of 269 trials agree. First difference: return value: original 0x79cc40, rebuilt 0x10000700). The game runs the original machine code for this function.
void PackedGrid1024x16::Persist(CVXPersistStream* stream)
{
    XmlTagScope gridTag(stream, "VXGrid");
    if (stream->loading)
    {
        LoadGrid(stream, *this);
    }
    else
    {
        SaveGrid(stream, *this);
    }
}

void GridLayout1024x16::SetQuantizedBounds(unsigned int width, unsigned int height)
{
    SetPackedGridBounds(width, height, kGrid1024CoordinateShift, rowStrideWords, maxCellX, maxCellY);
}

PackedGrid4x16::~PackedGrid4x16()
{
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
}

PackedGridCellReference PackedGrid4x16::GetCellReference(unsigned int x, unsigned int y)
{
    return ReferenceAt(data, rowWordStride, kGrid4CoordinateShift, x, y);
}

void PackedGrid4x16::Persist(CVXPersistStream* stream)
{
    const unsigned int cellShift = 2;
    XmlTagScope gridTag(stream, "VXGrid");

    if (!stream->loading)
    {
        SaveGridHeader(stream, width, height, cellShift);
        stream->SerializeBytes(data, GetGridByteCount(width, height, cellShift), "griddata");
        return;
    }

    const PackedGridHeader header = LoadGridHeader(stream, cellShift);
    width = header.width;
    height = header.height;
    rowWordStride = width >> (cellShift + 1);
    maxCellX = (width >> cellShift) - 1;
    maxCellY = (height >> cellShift) - 1;

    FreeGridAllocation(allocation);
    const unsigned int byteCount = GetGridByteCount(width, height, cellShift);
    allocation = GetMemoryPool()->Allocate(byteCount + kGridDataAlignment);
    data = static_cast<unsigned int*>(AlignGridData(allocation));
    stream->SerializeBytes(data, byteCount, "griddata");
}

void GridLayout4x16::InitializeDimensions(unsigned int width, unsigned int height)
{
    SetPackedGridBounds(width, height, kGrid4CoordinateShift, rowStrideWords, maxCellX, maxCellY);
}

PackedGridCellReference PackedGrid64x16::GetCellReference(unsigned int x, unsigned int y)
{
    return ReferenceAt(cells, rowStride, kGrid64CoordinateShift, x, y);
}

void PackedGrid64x16::Persist(CVXPersistStream* stream)
{
    const unsigned int cellShift = 6;
    XmlTagScope gridTag(stream, "VXGrid");

    if (!stream->loading)
    {
        SaveGridHeader(stream, width, height, cellShift);
        stream->SerializeBytes(cells, GetGridByteCount(width, height, cellShift), "griddata");
        return;
    }

    const PackedGridHeader header = LoadGridHeader(stream, cellShift);
    width = header.width;
    height = header.height;
    rowStride = width >> (cellShift + 1);
    maxCellX = (width >> cellShift) - 1;
    maxCellY = (height >> cellShift) - 1;

    FreeGridAllocation(allocation);
    const unsigned int byteCount = GetGridByteCount(width, height, cellShift);
    allocation = GetMemoryPool()->Allocate(byteCount + kGridDataAlignment);
    cells = static_cast<unsigned int*>(AlignGridData(allocation));
    stream->SerializeBytes(cells, byteCount, "griddata");
}

const char* PackedGrid64x16::Load(CFile* stream)
{
    PackedWordGridHeader header = {kGridMagic, 0, 0, 0, 0};
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
        return error;
    if (header.magic != kGridMagic)
        return g_invalidGridMagicError;
    if (header.cellSpacing != (1u << kGrid64CoordinateShift) || header.cellBits != kCellBits)
        return g_iniInvalidIntegerError;

    width = header.width;
    height = header.height;
    SetPackedGridBounds(width, height, kGrid64CoordinateShift, rowStride, maxCellX, maxCellY);
    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }

    const unsigned int byteCount = GridStorageByteCount(width, height, kGrid64CoordinateShift);
    allocation = GetMemoryPool()->Allocate(byteCount + kGridAlignment);
    cells = AlignedGridStorage<unsigned int>(allocation);
    error = stream->Read(cells, byteCount, nullptr);
    if (error && allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    return error;
}

GridLayout64x16::GridLayout64x16(unsigned int width, unsigned int height)
    : rowStrideWords(width >> (kGrid64CoordinateShift + 1)),
      lastColumn((width >> kGrid64CoordinateShift) - 1u),
      lastRow((height >> kGrid64CoordinateShift) - 1u)
{
}

PackedGridCellReference PackedGrid1024x16::GetCellReference(unsigned int x, unsigned int y)
{
    return ReferenceAt(reinterpret_cast<unsigned int*>(data), layout.rowStrideWords, kGrid1024CoordinateShift, x, y);
}

const char* PackedGrid64x16::Save(CFile* stream)
{
    PackedWordGridHeader header =
        {kGridMagic, 1u << kGrid64CoordinateShift, kCellBits, width, SavedGridHeight(width, height)};
    const char* error = stream->Write(&header, sizeof(header), nullptr);
    if (error)
        return error;
    const unsigned int byteCount = GridStorageByteCount(width, height, kGrid64CoordinateShift);
    return stream->Write(cells, byteCount, nullptr);
}
