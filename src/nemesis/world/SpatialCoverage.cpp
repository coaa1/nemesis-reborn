#include "world/SpatialCoverage.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "game/GaikaManager.h"
#include "game/ScriptMap.h"
#include "graphics/RLCache.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/EntityResource.h"
#include "world/MapResourceData.h"
#include "world/PackedByteGrid.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/vector.h"

namespace
{
constexpr unsigned int GridFileMagic = 0x47524944;

// "GRID"
constexpr unsigned int GridFileVersion = 1;

constexpr unsigned int CellSize = 16;
constexpr unsigned int CellShift = 4;
constexpr unsigned int CellsPerByteShift = 7;
constexpr unsigned int WordShift = 9;
constexpr unsigned int StorageAlignment = 32;

struct GridFileHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int version;
    unsigned int width;
    unsigned int height;
};

unsigned int GetStorageBytes(const SpatialBitGrid& grid)
{
    return ((grid.height >> CellShift) * grid.width) >> CellsPerByteShift;
}

constexpr unsigned int kGridMagic = 0x47524944u;
constexpr unsigned int kGridVersion = 1u;
constexpr unsigned int kSpatialGridFileCellSize = 16u;
constexpr unsigned int kBitsPerWord = 32u;
constexpr unsigned int kBitsPerByte = 8u;
constexpr unsigned int kGridStorageAlignment = 32u;

struct BinaryGridHeader
{
    unsigned int magic;
    unsigned int cellSize;
    unsigned int version;
    unsigned int width;
    unsigned int height;
};

unsigned int* AlignGridStorage(void* storage)
{
    // An aligned allocation still reserves the first alignment unit.
    const size_t address = reinterpret_cast<size_t>(storage);
    return reinterpret_cast<unsigned int*>(
        (address + kGridStorageAlignment) & ~(size_t(kGridStorageAlignment) - 1u));
}

const int kSpatialCellSize = 16;
const unsigned int kGridWordBits = 32;
const int kCoverageRadiusInCells = 64;
const unsigned int kTerrainBlockCells = 8;

void WriteSpatialBit(const SpatialBitReference& reference, int value)
{
    const unsigned int shift = reference.bitIndex & (kGridWordBits - 1);
    *reference.word &= ~(1u << shift);
    *reference.word |= static_cast<unsigned int>(value) << shift;
}

constexpr unsigned int SpatialCellShift = 4;
constexpr unsigned int CoverageByteShift = 7;
constexpr unsigned int SpatialCellSize = 16;
constexpr unsigned int WordBitMask = 31;
constexpr unsigned int SpatialWordShift = 9;
constexpr unsigned int EntityCoverageExtent = 2048;
constexpr int CoverageLayerPriority = 1000;
constexpr short SingleByteRunPayload = 1;
constexpr short TwoByteRunPayload = 3;

SpatialBitGrid* CreateEntityCoverageGrid()
{
    GridLayout16x1 layout;
    return new SpatialBitGrid(EntityCoverageExtent, EntityCoverageExtent, layout);
}

SpatialBitReference ReferenceSpatialCell(SpatialBitGrid& grid, unsigned int x, unsigned int y)
{
    SpatialBitReference reference;
    reference.word = &grid.words[(y >> SpatialCellShift) * grid.wordsPerRow + (x >> SpatialWordShift)];
    reference.bitIndex = (x >> SpatialCellShift) & WordBitMask;
    return reference;
}

unsigned char ReadSpatialBit(const SpatialBitReference& reference)
{
    return static_cast<unsigned char>((*reference.word >> (reference.bitIndex & WordBitMask)) & 1u);
}

void AssignSpatialBit(SpatialBitReference& reference, unsigned int value)
{
    const unsigned int shift = reference.bitIndex & WordBitMask;
    *reference.word = (*reference.word & ~(1u << shift)) | (value << shift);
}

void SaveAndSetCoveragePair(stl::vector<unsigned char>** history, unsigned int x, unsigned int y,
                                   bool lookupFirst, bool inlineFirstAssignment)
{
    SpatialBitReference first;
    SpatialBitReference* reference;
    if (lookupFirst)
    {
        reference = g_world->coverageGrid.GetBitReference(&first, x, y);
    }
    else
    {
        first = ReferenceSpatialCell(g_world->coverageGrid, x, y);
        reference = &first;
    }
    (*history)->push_back(ReadSpatialBit(*reference));

    const unsigned int nextY = y + SpatialCellSize;
    SpatialBitReference second;
    reference = g_world->coverageGrid.GetBitReference(&second, x, nextY);
    (*history)->push_back(ReadSpatialBit(*reference));

    SpatialBitReference marked;
    reference = g_world->coverageGrid.GetBitReference(&marked, x, y);
    if (inlineFirstAssignment)
    {
        *reference->word &= ~(1u << (reference->bitIndex & WordBitMask));
        *reference->word |= 1u << (reference->bitIndex & WordBitMask);
    }
    else
    {
        reference->Assign(1);
    }

    SpatialBitReference last;
    g_world->coverageGrid.GetBitReference(&last, x, nextY)->Assign(1);
}

struct SpatialLine
{
    unsigned int deltaX;
    unsigned int deltaY;
    unsigned int distanceX;
    unsigned int distanceY;
    bool xMajor;
    bool positiveX;
    bool positiveY;

    SpatialLine(int startX, int startY, int endX, int endY)
        : deltaX(static_cast<unsigned int>(endX) - static_cast<unsigned int>(startX)),
          deltaY(static_cast<unsigned int>(endY) - static_cast<unsigned int>(startY)),
          distanceX(static_cast<int>(deltaX) < 0 ? 0u - deltaX : deltaX),
          distanceY(static_cast<int>(deltaY) < 0 ? 0u - deltaY : deltaY),
          xMajor(static_cast<int>(distanceX) > static_cast<int>(distanceY)),
          positiveX(static_cast<int>(deltaX) > 0),
          positiveY(static_cast<int>(deltaY) > 0)
    {
    }
};

constexpr int MaskProjectionCellSize = 1 << SpatialCellShift;
constexpr unsigned int SpatialWordBitMask = 31;
constexpr int TerrainProjectionNumerator = 181;
constexpr int TerrainProjectionShift = 8;
constexpr int ProjectedRightInset = 32;
constexpr int ProjectedBottomInset = 287;
constexpr int OccupancyOriginX = 1016;
constexpr int OccupancyOriginY = 1032;

int ProjectTerrainY(int y)
{
    return (y * TerrainProjectionNumerator) >> TerrainProjectionShift;
}

void SetSpatialBit(SpatialBitGrid* grid, int x, int y)
{
    SpatialBitReference reference;
    grid->GetBitReference(&reference, x, y);
    *reference.word |= 1u << (reference.bitIndex & SpatialWordBitMask);
}
}

void SpatialBitGrid::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "VXGrid");
    GridFileHeader header = {GridFileMagic, 0, 0, 0, 0};
    if (!stream->loading)
    {
        header.cellSize = CellSize;
        header.version = GridFileVersion;
        header.width = width;
        header.height = height ? height : width;
        stream->SerializeBytes(&header, sizeof(header), "gridheader");
    }
    else
    {
        stream->SerializeBytes(&header, sizeof(header), "gridheader");
        if (header.magic != GridFileMagic)
        {
            throw g_invalidGridMagicError;
        }
        if (header.cellSize != CellSize || header.version != GridFileVersion)
        {
            throw g_iniInvalidIntegerError;
        }

        width = header.width;
        height = header.height;
        wordsPerRow = width >> WordShift;
        maxCellX = (width >> CellShift) - 1;
        maxCellY = (height >> CellShift) - 1;
        if (allocation)
        {
            GetMemoryPool()->Free(allocation);
            allocation = nullptr;
        }

        allocation = GetMemoryPool()->Allocate(GetStorageBytes(*this) + StorageAlignment);
        const UINT_PTR storage = reinterpret_cast<UINT_PTR>(allocation);
        words = reinterpret_cast<unsigned int*>((storage + StorageAlignment) & ~UINT_PTR(StorageAlignment - 1));
    }
    stream->SerializeBytes(words, GetStorageBytes(*this), "griddata");
}

const char* SpatialBitGrid::Load(CFile* stream)
{
    BinaryGridHeader header = {kGridMagic, 0, 0, 0, 0};
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }
    if (header.magic != kGridMagic)
    {
        return g_invalidGridMagicError;
    }
    if (header.cellSize != kSpatialGridFileCellSize || header.version != kGridVersion)
    {
        return g_iniInvalidIntegerError;
    }

    width = header.width;
    height = header.height;
    wordsPerRow = width / (kSpatialGridFileCellSize * kBitsPerWord);
    maxCellX = width / kSpatialGridFileCellSize - 1u;
    maxCellY = height / kSpatialGridFileCellSize - 1u;

    if (allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }

    const unsigned int dataSize = ((height / kSpatialGridFileCellSize) * width) / (kSpatialGridFileCellSize * kBitsPerByte);
    allocation = GetMemoryPool()->Allocate(dataSize + kGridStorageAlignment);
    words = AlignGridStorage(allocation);
    error = stream->Read(words, dataSize, nullptr);
    if (error && allocation)
    {
        GetMemoryPool()->Free(allocation);
        allocation = nullptr;
    }
    return error;
}

SpatialBitReference* SpatialBitGrid::GetBitReference(SpatialBitReference* reference, unsigned int x, unsigned int y)
{
    reference->word = &words[(y >> 4) * wordsPerRow + (x >> 9)];
    reference->bitIndex = (x >> 4) & (kGridWordBits - 1);
    return reference;
}

void SpatialBitGrid::RebuildEntityCoverage()
{
    FillMemory(words, 0, ((height >> SpatialCellShift) * width) >> CoverageByteShift);
    MapView* view = g_mapView;
    for (unsigned int bucketIndex = 0; bucketIndex < view->zBinCount; ++bucketIndex)
    {
        for (VisibleSortNode* node = view->zBinLists[bucketIndex]->head; node; node = node->next)
        {
            if (!node->layerIndex)
            {
                continue;
            }

            CVXVisible* object = node->owner;
            CObject* objectBase = object;
            if (!objectBase)
            {
                continue;
            }

            CVXVisibleEntity* entity =
                static_cast<CVXVisibleEntity*>(objectBase->CastTo(g_cvxVisibleEntityClassName));
            if (!entity || !entity->resource)
            {
                continue;
            }

            if (!entity->resource->coverageMaskInitialized)
            {
                CObject* entityBase = static_cast<CVXVisible*>(entity);
                if (entityBase)
                {
                    CVXVisibleObj* visibleObject =
                        static_cast<CVXVisibleObj*>(entityBase->CastTo(g_cvxVisibleObjClassName));
                    if (visibleObject && visibleObject->owner->definition->coverageMaskDisabled)
                    {
                        entity->resource->coverageMaskInitialized = 1;
                        continue;
                    }
                }
                BuildEntityCoverageMask(entity->resource);
            }

            EntityResource* resource = entity->resource;
            if (resource->coverageMask)
            {
                MergeEntityCoverage(resource, object->x, object->y);
            }
        }
    }
}

void RasterizeRleImageCoverage(CRunLengthImage* image, SpatialBitGrid* map, int x, int y)
{
    const unsigned int originX = static_cast<unsigned int>(x) + (map->width >> 1);
    const unsigned int originY = static_cast<unsigned int>(y) + (map->height >> 1);
    unsigned int payloadBytes;
    for (int row = 0; row < static_cast<int>(image->height); ++row)
    {
        const unsigned int offset = image->wideOffsets
            ? reinterpret_cast<const unsigned int*>(image->data)[row]
            : reinterpret_cast<const unsigned short*>(image->data)[row];
        const unsigned char* run = image->data + offset;
        unsigned int column = *run++;
        while (static_cast<int>(column) < static_cast<int>(image->width))
        {
            const unsigned int length = *run++;
            if (length != 0)
            {
                const unsigned int tileRow = (static_cast<unsigned int>(row) + originY) >> SpatialCellShift;
                unsigned int position = column + originX;
                const unsigned int cellCount = (length + SpatialCellSize - 1) >> SpatialCellShift;
                for (unsigned int cell = 0; cell < cellCount; ++cell)
                {
                    unsigned int& word = map->words[(position >> SpatialWordShift) + map->wordsPerRow * tileRow];
                    word |= 1u << ((position >> SpatialCellShift) & WordBitMask);
                    position += SpatialCellSize;
                }
            }
            column += length;
            if (image->format == SingleByteRunPayload)
            {
                payloadBytes = length;
            }
            else if (image->format == TwoByteRunPayload)
            {
                payloadBytes = length * 2;
            }
            run += payloadBytes;
            column += *run++;
        }
    }
}

void BuildEntityCoverageMask(EntityResource* resource)
{
    resource->coverageMaskInitialized = 1;
    if (!resource->passFile)
    {
        return;
    }
    int layerIndex = 0;
    for (; layerIndex < resource->layerCount; ++layerIndex)
    {
        if (resource->layers[layerIndex].hitPriority >= CoverageLayerPriority)
        {
            break;
        }
    }
    if (layerIndex == resource->layerCount || resource->layerCount <= 0)
    {
        return;
    }

    resource->coverageMask = CreateEntityCoverageGrid();
    SpatialBitGrid* map = resource->coverageMask;
    FillMemory(map->words, 0, ((map->height >> SpatialCellShift) * map->width) >> 7);
    for (int index = 0; index < resource->layerCount; ++index)
    {
        const EntityLayer& layer = resource->layers[index];
        CVXImage* image = resource->images[layer.imageIndex];
        if (layer.hitPriority < CoverageLayerPriority || !image)
        {
            continue;
        }
        CVXRLEImage* rle = static_cast<CVXRLEImage*>(image->CastTo(g_cvxRleImageClassName));
        if (!rle)
        {
            CVXRemapImage* wrapper = static_cast<CVXRemapImage*>(image->CastTo(g_cvxPingPongImageClassName));
            if (!wrapper)
            {
                wrapper = static_cast<CVXRemapImage*>(image->CastTo(g_cvxRemapImageClassName));
                if (!wrapper)
                {
                    continue;
                }
            }
            if (!wrapper->sourceImage)
            {
                continue;
            }
            rle = static_cast<CVXRLEImage*>(wrapper->sourceImage->CastTo(g_cvxRleImageClassName));
            if (!rle)
            {
                continue;
            }
        }
        CRunLengthImage* frame;
        Rect32 bounds;
        rle->GetCurrentFrame(&frame, &bounds);
        if (frame)
        {
            RasterizeRleImageCoverage(frame, resource->coverageMask,
                                      layer.offsetX + bounds.left, layer.offsetY + bounds.top);
        }
    }
}

void SpatialBitGrid::MergeEntityCoverage(EntityResource* resource, int x, int y)
{
    if (!resource->coverageMask)
        return;

    const int centerX = (x - g_mapView->viewport.left) / static_cast<int>(kSpatialCellSize);
    const int centerY = (y - g_mapView->viewport.top) / static_cast<int>(kSpatialCellSize);
    int startX = centerX - kCoverageRadiusInCells;
    if (startX < 0)
        startX = 0;

    for (int column = startX; ; ++column)
    {
        int endX = static_cast<int>(width) / static_cast<int>(kSpatialCellSize);
        if (endX >= centerX + kCoverageRadiusInCells)
            endX = centerX + kCoverageRadiusInCells;
        if (column >= endX)
            break;

        int startY = centerY - kCoverageRadiusInCells;
        if (startY < 0)
            startY = 0;
        for (int row = startY; ; ++row)
        {
            int endY = static_cast<int>(height) / static_cast<int>(kSpatialCellSize);
            if (endY >= centerY + kCoverageRadiusInCells)
                endY = centerY + kCoverageRadiusInCells;
            if (row >= endY)
                break;

            SpatialBitGrid* mask = resource->coverageMask;
            const unsigned int maskX = column - centerX + kCoverageRadiusInCells;
            const unsigned int maskY = row - centerY + kCoverageRadiusInCells;
            const unsigned int bit =
                (mask->words[maskY * mask->wordsPerRow + (maskX >> 5)] >> (maskX & (kGridWordBits - 1))) & 1u;
            if (bit)
            {
                unsigned int& word = words[row * wordsPerRow + (static_cast<unsigned int>(column) >> 5)];
                const unsigned int shift = static_cast<unsigned int>(column) & (kGridWordBits - 1);
                word = (word & ~(1u << shift)) | (bit << shift);
            }
        }
    }
}

void GridLayout16x1::Initialize(unsigned int width, unsigned int height)
{
    maxCellX = (width >> 4) - 1u;
    wordsPerRow = width >> 9;
    maxCellY = (height >> 4) - 1u;
}

void SaveAndSetSpatialBitsAlongLine(int startX, int startY, int endX, int endY, SpatialBitSaveCursor* cursor)
{
    const SpatialLine line(startX, startY, endX, endY);
    if (!line.xMajor && !line.positiveY)
    {
        unsigned int error = line.distanceY - line.distanceX * 2u;
        int x = startX;
        for (int y = startY; y >= endY; y = static_cast<int>(static_cast<unsigned int>(y) - 1u))
        {
            if (!cursor->SaveAndSetCellPair(static_cast<unsigned int>(x), static_cast<unsigned int>(y)))
            {
                return;
            }
            if (static_cast<int>(error) <= 0)
            {
                error += (line.distanceY - line.distanceX) * 2u;
                x = static_cast<int>(static_cast<unsigned int>(x) +
                                    (static_cast<int>(line.deltaX) < 0 ? 0u - 1u : 1u));
            }
            else
            {
                error -= line.distanceX * 2u;
            }
        }
        return;
    }

    if (line.xMajor ? (line.positiveX ? startX > endX : startX < endX) : startY > endY)
    {
        return;
    }
    const unsigned int major = line.xMajor ? line.distanceX : line.distanceY;
    const unsigned int minor = line.xMajor ? line.distanceY : line.distanceX;
    unsigned int error = major - minor * 2u;
    unsigned int x = static_cast<unsigned int>(startX) << SpatialCellShift;
    unsigned int y = static_cast<unsigned int>(startY) << SpatialCellShift;
    const bool lookupFirst = !line.xMajor && static_cast<int>(line.deltaX) >= 0;
    const bool inlineFirstAssignment = line.xMajor &&
        ((line.positiveX && static_cast<int>(line.deltaY) < 0) || (!line.positiveX && !line.positiveY));
    for (unsigned int remaining = major + 1u; remaining != 0; --remaining)
    {
        SaveAndSetCoveragePair(&cursor->history, x, y, lookupFirst, inlineFirstAssignment);
        if (static_cast<int>(error) <= 0)
        {
            if (line.xMajor)
            {
                y += line.positiveY ? SpatialCellSize : 0u - SpatialCellSize;
            }
            else
            {
                x += static_cast<int>(line.deltaX) < 0 ? 0u - SpatialCellSize : SpatialCellSize;
            }
            error += (major - minor) * 2u;
        }
        else
        {
            error -= minor * 2u;
        }
        if (line.xMajor)
        {
            x += line.positiveX ? SpatialCellSize : 0u - SpatialCellSize;
        }
        else
        {
            y += SpatialCellSize;
        }
    }
}

int SpatialBitSaveCursor::SaveAndSetCellPair(unsigned int x, unsigned int y)
{
    const unsigned int shiftedY = y << 4;
    const unsigned int row = shiftedY >> 4;
    const unsigned int column = (x << 4) >> 9;
    const unsigned int bit = x & (kGridWordBits - 1);
    unsigned char value = static_cast<unsigned char>(
        (g_world->coverageGrid.words[g_world->coverageGrid.wordsPerRow * row + column] >> bit) & 1u);
    history->push_back(value);

    const unsigned int nextRow = (shiftedY + kSpatialCellSize) >> 4;
    value = static_cast<unsigned char>(
        (g_world->coverageGrid.words[g_world->coverageGrid.wordsPerRow * nextRow + column] >> bit) & 1u);
    history->push_back(value);

    unsigned int& firstWord = g_world->coverageGrid.words[g_world->coverageGrid.wordsPerRow * row + column];
    const unsigned int mask = 1u << bit;
    firstWord = (firstWord & ~mask) | mask;
    unsigned int& secondWord = g_world->coverageGrid.words[g_world->coverageGrid.wordsPerRow * nextRow + column];
    secondWord = (secondWord & ~mask) | mask;
    return 1;
}

void SpatialBitReference::Assign(int value)
{
    WriteSpatialBit(*this, value);
}

void WriteSpatialBitsAlongLine(int startX, int startY, int endX, int endY, SpatialBitWriteCursor* reader)
{
    const SpatialLine line(startX, startY, endX, endY);
    if (!line.xMajor && !line.positiveY && static_cast<int>(line.deltaX) >= 0)
    {
        unsigned int error = 0u - (line.deltaY + line.deltaX * 2u);
        int x = startX;
        for (int y = startY; y >= endY; y = static_cast<int>(static_cast<unsigned int>(y) - 1u))
        {
            if (!reader->WriteVerticalBitPair(static_cast<unsigned int>(x), static_cast<unsigned int>(y)))
            {
                break;
            }
            if (static_cast<int>(error) <= 0)
            {
                x = static_cast<int>(static_cast<unsigned int>(x) + 1u);
                error -= (line.deltaX + line.deltaY) * 2u;
            }
            else
            {
                error -= line.deltaX * 2u;
            }
        }
        return;
    }

    if (line.xMajor ? (line.positiveX ? startX > endX : startX < endX)
                    : (line.positiveY ? startY > endY : startY < endY))
    {
        return;
    }
    const unsigned int major = line.xMajor ? line.distanceX : line.distanceY;
    const unsigned int minor = line.xMajor ? line.distanceY : line.distanceX;
    unsigned int error = major - minor * 2u;
    unsigned int x = static_cast<unsigned int>(startX) << SpatialCellShift;
    unsigned int y = static_cast<unsigned int>(startY) << SpatialCellShift;
    for (unsigned int remaining = major + 1u; remaining != 0; --remaining)
    {
        unsigned int index = reader->position++;
        unsigned int value = (*reader->source)[index];
        SpatialBitReference first = ReferenceSpatialCell(g_world->coverageGrid, x, y);
        if (line.xMajor || (line.positiveY && static_cast<int>(line.deltaX) < 0))
        {
            AssignSpatialBit(first, value);
        }
        else
        {
            first.Assign(value);
        }

        index = reader->position++;
        value = (*reader->source)[index];
        SpatialBitReference second;
        if (line.xMajor && line.positiveX)
        {
            second = ReferenceSpatialCell(g_world->coverageGrid, x, y + SpatialCellSize);
            second.Assign(value);
        }
        else
        {
            SpatialBitReference* target = g_world->coverageGrid.GetBitReference(&second, x, y + SpatialCellSize);
            if (line.xMajor && line.positiveY)
            {
                *target->word &= ~(1u << (target->bitIndex & WordBitMask));
                *target->word |= value << (target->bitIndex & WordBitMask);
            }
            else
            {
                target->Assign(value);
            }
        }

        if (static_cast<int>(error) <= 0)
        {
            if (line.xMajor)
            {
                y += line.positiveY ? SpatialCellSize : 0u - SpatialCellSize;
            }
            else
            {
                x += static_cast<int>(line.deltaX) < 0 ? 0u - SpatialCellSize : SpatialCellSize;
            }
            error += (major - minor) * 2u;
        }
        else
        {
            error -= minor * 2u;
        }
        if (line.xMajor)
        {
            x += line.positiveX ? SpatialCellSize : 0u - SpatialCellSize;
        }
        else
        {
            y += line.positiveY ? SpatialCellSize : 0u - SpatialCellSize;
        }
    }
}

int SpatialBitWriteCursor::WriteVerticalBitPair(unsigned int x, unsigned int y)
{
    unsigned int sourcePosition = position++;
    const unsigned int shiftedY = y << 4;
    const unsigned int column = (x << 4) >> 9;
    unsigned int* destination =
        &g_world->coverageGrid.words[(shiftedY >> 4) * g_world->coverageGrid.wordsPerRow + column];
    unsigned int value = (*source)[sourcePosition];
    const unsigned int bit = x & (kGridWordBits - 1);
    *destination = (*destination & ~(1u << bit)) | (value << bit);

    sourcePosition = position++;
    World* world = g_world;
    const unsigned int row = (shiftedY + kSpatialCellSize) >> 4;
    value = (*source)[sourcePosition];
    destination = &world->coverageGrid.words[row * world->coverageGrid.wordsPerRow + column];
    *destination = (*destination & ~(1u << bit)) | (value << bit);
    return 1;
}

void ProjectOccupiedMaskOntoTerrain(MapResourceData* resource, int x, int y,
    int clipLeft, int clipTop, int clipRight, int clipBottom, SpatialBitGrid* destination)
{
    if (!resource || !resource->occupiedCellMask)
    {
        return;
    }

    if (resource->occupiedBounds.left == 1 && resource->occupiedBounds.top == 1 &&
        resource->occupiedBounds.right == -1 && resource->occupiedBounds.bottom == -1)
    {
        resource->UpdateOccupiedBounds();
    }

    const Rect32 bounds = resource->occupiedBounds;
    World* world = g_world;
    const int minX = world->bounds.left;
    const int minY = ProjectTerrainY(world->bounds.top);
    const int maxX = world->bounds.right - ProjectedRightInset;
    const int maxY = ProjectTerrainY(world->bounds.bottom) - ProjectedBottomInset;
    Point32 origin(x, y);
    const int height = static_cast<int>(world->SampleHeight(&origin));
    const int baseY = ProjectTerrainY(origin.y) - height;

    for (int sourceX = bounds.left; sourceX <= bounds.right; sourceX += MaskProjectionCellSize)
    {
        bool connected = false;
        int previousY;
        const unsigned int wordX = static_cast<unsigned int>(sourceX) >> SpatialWordShift;
        const unsigned int bit = (static_cast<unsigned int>(sourceX) >> SpatialCellShift) & SpatialWordBitMask;
        for (int sourceY = bounds.top; sourceY <= bounds.bottom; sourceY += MaskProjectionCellSize)
        {
            SpatialBitGrid* mask = resource->occupiedCellMask;
            const unsigned int index =
                (static_cast<unsigned int>(sourceY) >> SpatialCellShift) * mask->wordsPerRow + wordX;
            if (((mask->words[index] >> bit) & 1u) == 0)
            {
                connected = false;
                continue;
            }

            int projectedX = origin.x + (sourceX - OccupancyOriginX);
            int projectedY = ProjectTerrainY(OccupancyOriginY - sourceY) + baseY;
            if (projectedX < minX)
            {
                projectedX = minX;
            }
            if (projectedX > maxX)
            {
                projectedX = maxX;
            }
            if (projectedY < minY)
            {
                projectedY = minY;
            }
            if (projectedY > maxY)
            {
                projectedY = maxY;
            }

            Point32 point;
            UnprojectTerrainPoint(&point, projectedX, projectedY);
            if (point.x < clipLeft || point.x > clipRight || point.y < clipTop || point.y > clipBottom)
            {
                continue;
            }

            SetSpatialBit(destination, point.x, point.y);
            int fillY = point.y;
            if (connected)
            {
                for (; fillY <= previousY; fillY += MaskProjectionCellSize)
                {
                    SetSpatialBit(destination, point.x, fillY);
                }
            }
            previousY = fillY;
            connected = true;
        }
    }
}

bool IsTerrainBlockClear(RegionBuildContext* context, int x, int y)
{
    if (x < 0 || y < 0 || x >= static_cast<short>(context->outputLabels.width) || y >= static_cast<short>(context->outputLabels.height))
        return false;

    const unsigned int stride = g_world->coverageGrid.wordsPerRow;
    const unsigned int* bits = g_world->coverageGrid.words;
    unsigned int sampleY = static_cast<unsigned int>(y) << 7;
    for (unsigned int row = 0; row < kTerrainBlockCells; ++row, sampleY += kSpatialCellSize)
    {
        const unsigned int rowOffset = (sampleY >> 4) * stride;
        unsigned int sampleX = static_cast<unsigned int>(x) << 7;
        for (unsigned int column = 0; column < kTerrainBlockCells; ++column, sampleX += kSpatialCellSize)
        {
            if (((bits[rowOffset + (sampleX >> 9)] >> ((sampleX >> 4) & (kGridWordBits - 1))) & 1u) != 0)
                return false;
        }
    }
    return true;
}
