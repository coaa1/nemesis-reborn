#include "resource/Persistent.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/PackedByteGrid.h"

namespace
{
constexpr unsigned int kGridMagic = 0x47524944;
constexpr unsigned int kGridBlockSize = 32;
constexpr unsigned int kGridBitsPerCell = 4;
constexpr unsigned int kGridStrideDivisor = 256;
constexpr UINT_PTR kGridDataAlignment = 32;

struct GridSerializationHeader
{
    unsigned int magic;
    unsigned int blockSize;
    unsigned int bitsPerCell;
    unsigned int width;
    unsigned int height;
};

unsigned int GridDataSize(unsigned int width, unsigned int height)
{
    return ((height * kGridBitsPerCell / kGridBlockSize) * width) / kGridStrideDivisor;
}
}

const char* CVXPersistent::GetClassName()
{
    return g_classNameCVXPersistent;
}

void* CVXPersistent::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistent)
    {
        return this;
    }

    return CObject::CastTo(className);
}

CVXPersistent& CVXPersistent::operator=(const CVXPersistent&)
{
    return *this;
}

// Compiler gap: not proven equal to the original (different: 149 of 150 trials agree. First difference: return value: original 0x14, rebuilt 0x1000e000). The game runs the original machine code for this function.
void ExplorationMaskGrid::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    const bool loading = stream->loading != 0;
    GridSerializationHeader header = {kGridMagic, 0, 0, 0, 0};

    if (!loading)
    {
        header.blockSize = kGridBlockSize;
        header.bitsPerCell = kGridBitsPerCell;
        header.width = width;
        header.height = height ? height : width;
    }

    stream->SerializeBytes(&header, sizeof(header), "gridheader");

    if (loading)
    {
        if (header.magic != kGridMagic)
        {
            throw g_invalidGridMagicError;
        }
        if (header.blockSize != kGridBlockSize || header.bitsPerCell != kGridBitsPerCell)
        {
            throw g_iniInvalidIntegerError;
        }

        width = header.width;
        height = header.height;
        rowStrideWords = width / kGridStrideDivisor;
        maxCellX = width / kGridBlockSize - 1;
        maxCellY = height / kGridBlockSize - 1;

        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }
    }

    const unsigned int dataSize = GridDataSize(width, height);
    if (loading)
    {
        allocation = GetMemoryPool()->Allocate(dataSize + kGridDataAlignment);
        data = reinterpret_cast<void*>(
            (reinterpret_cast<UINT_PTR>(allocation) + kGridDataAlignment) & ~(kGridDataAlignment - 1));
    }

    stream->SerializeBytes(data, dataSize, "griddata");
}
