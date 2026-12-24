#include "world/RandomMapSettlementLibrary.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/DecorationTool.h"
#include "engine/ScriptRegistry.h"
#include "game/Building.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/XmlParser.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/EntityResource.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/TerrainEditing.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum
{
    SettlementMaskStride = 512,
    SettlementMaskByteCount = SettlementMaskStride * SettlementMaskStride,
    FeatherSolidInset = 4,
    FeatherMiddleInset = 2
};

enum DiamondBandMask
{
    DiamondSolid = 0xff,
    DiamondInnerBand = 0xc0,
    DiamondMiddleBand = 0x80,
    DiamondOuterBand = 0x40
};

const unsigned int kUnspecifiedSettlementValue = ~0u;

void AssignXmlString(stl::string& destination, const stl::string& text)
{
    destination.assign(text.data(), strlen(text.data()));
}

template<class Integer>
static void AssignXmlInteger(Integer& destination, const stl::string& text)
{
    destination = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

bool HasName(const XmlElement& element, const char* name)
{
    return stricmp(element.name, name) == 0;
}

bool IsAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return stricmp(element.attributes[index].name, name) == 0;
}

enum SettlementDecorationField
{
    DecorationOffsetX,
    DecorationOffsetY,
    DecorationPackedValue
};

const unsigned int SettlementXmlBufferCapacity = 2048;
const unsigned int SettlementGridCellSize = 64;
const unsigned int DecorationValueMask = 0xffff;
const int InitialSettlementBound = 32000;
const int ReadFileFlags = 1;

bool IsInSettlementNeighborhood(
    const RandomMapSettlementTemplate& settlement, int x, int y, int neighborhood)
{
    const int halfWidth = settlement.width / 2;
    const int halfHeight = settlement.height / 2;
    return x >= settlement.sourceX - neighborhood - halfWidth &&
        x <= settlement.sourceX + neighborhood + halfWidth &&
        y >= settlement.sourceY - neighborhood - halfHeight &&
        y <= settlement.sourceY + neighborhood + halfHeight;
}

template<class Grid>
static void LoadSettlementGrid(Grid& grid, const char* filename)
{
    const char* error;
    CFile* stream = g_openFile(filename, ReadFileFlags, &error);
    if (error)
    {
        delete stream;
        return;
    }

    FileHandle file(stream);
    grid.Load(file.stream);
}

unsigned int ReadSettlementDecoration(const PackedGrid64x16& grid, unsigned int x, unsigned int y)
{
    const unsigned int column = x / SettlementGridCellSize;
    const unsigned int row = y / SettlementGridCellSize;
    const unsigned int packed = grid.cells[column / 2 + grid.rowStride * row];
    return (packed >> ((column % 2) * 16)) & DecorationValueMask;
}

const int kPlayerCount = 16;
const int kMaximumSettlementDimension = 16383;
const int kTemplateAlignment = 128;
const int kHeightCellSize = 32;
const int kTerrainCellSize = 64;
const int kDefaultPlacementRadius = 30;
const int kPlacementMargin = 200;
const int kMaskSideLength = 512;
const int kMaskOrigin = 255;
const int kMaskCellPadding = 8;
const unsigned int kBuildingFlag = 0x800000;
const unsigned int kDefaultSettlementValue = ~0u;
const unsigned int kEmptyTerrain = 15;
const unsigned int kByteMask = 255;
const unsigned int kDecorMask = 65535;

ScriptClassDefinition* FindPlacementClass(const char* className)
{
    const auto found = g_objectClassRegistry->classes.find(stl::string(className));
    return found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
}

int PlacementRadius(const ScriptClassDefinition& definition)
{
    return definition.formationRadius < 1 ? kDefaultPlacementRadius : definition.formationRadius;
}

bool ValidateObjectPlacement(int& x, int& y, int offsetX, int offsetY, const char* className)
{
    ScriptClassDefinition* definition = FindPlacementClass(className);
    if (!definition)
    {
        return false;
    }

    int objectX = x + offsetX;
    const int objectY = y + offsetY;
    const int diameter = PlacementRadius(*definition) * 2;
    Rect32 bounds(0, 0, diameter, diameter);
    bounds.Offset(objectX - diameter / 2, objectY - diameter / 2);
    if (bounds.left < 0)
    {
        x -= bounds.left;
        objectX -= bounds.left;
        bounds.Offset(objectX - (bounds.left + bounds.right) / 2,
                      objectY - (bounds.top + bounds.bottom) / 2);
    }
    if (bounds.top < 0)
    {
        const int adjustedY = objectY - bounds.top;
        y -= bounds.top;
        bounds.Offset(objectX - (bounds.left + bounds.right) / 2,
                      adjustedY - (bounds.top + bounds.bottom) / 2);
    }

    const int worldWidth = g_world->bounds.right - g_world->bounds.left;
    const int worldHeight = g_world->bounds.bottom - g_world->bounds.top;
    if (worldWidth + 1 <= bounds.right)
    {
        x += worldWidth - bounds.right;
    }
    if (worldHeight + 1 <= bounds.bottom)
    {
        y += worldHeight - bounds.bottom;
    }
    return bounds.left >= g_world->bounds.left && bounds.right <= g_world->bounds.right &&
           bounds.top >= g_world->bounds.top && bounds.bottom <= g_world->bounds.bottom;
}

unsigned int ReadTerrainCell(const PackedGrid64x8& grid, unsigned int x, unsigned int y)
{
    const unsigned int wordIndex = (y / kTerrainCellSize) * grid.rowStrideWords + x / 256;
    const unsigned int shift = ((x / kTerrainCellSize) % 4) * 8;
    return (grid.data[wordIndex] >> shift) & kByteMask;
}

void WriteTerrainCell(PackedGrid64x8& grid, unsigned int x, unsigned int y, unsigned int value)
{
    const unsigned int wordIndex = (y / kTerrainCellSize) * grid.rowStrideWords + x / 256;
    const unsigned int shift = ((x / kTerrainCellSize) % 4) * 8;
    unsigned int& word = grid.data[wordIndex];
    word = (word & ~(kByteMask << shift)) | (value << shift);
}

void WriteDecorCell(PackedGrid64x16& grid, unsigned int x, unsigned int y, unsigned int value)
{
    const unsigned int wordIndex = (y / kTerrainCellSize) * grid.rowStride + x / 128;
    const unsigned int shift = ((x / kTerrainCellSize) % 2) * 16;
    unsigned int& word = grid.cells[wordIndex];
    word = (word & ~(kDecorMask << shift)) | (value << shift);
}

void CopySettlementTerrain(const RandomMapSettlementTemplate& layout, const PackedGrid64x8& source,
                           const Rect32& objectBounds, int x, int y, bool replaceEmptyTerrain)
{
    for (int targetY = stl::max(0, objectBounds.top - kPlacementMargin);
         targetY < stl::min(objectBounds.bottom + kPlacementMargin,
                           g_world->bounds.bottom - g_world->bounds.top + 1);
         targetY += kTerrainCellSize)
    {
        const int sourceY = layout.sourceY - y + targetY;
        for (int targetX = stl::max(0, objectBounds.left - kPlacementMargin);
             targetX < stl::min(objectBounds.right + kPlacementMargin,
                               g_world->bounds.right - g_world->bounds.left + 1);
             targetX += kTerrainCellSize)
        {
            const int sourceX = layout.sourceX - x + targetX;
            const bool outside = sourceX < 0 || sourceX > static_cast<int>(source.width) ||
                                 sourceY < 0 || sourceY > static_cast<int>(source.height);
            if (outside)
            {
                if (replaceEmptyTerrain)
                {
                    WriteTerrainCell(g_world->terrainView->terrainGrid, targetX, targetY, kEmptyTerrain);
                }
                continue;
            }

            const unsigned int terrain = ReadTerrainCell(source, sourceX, sourceY);
            if (replaceEmptyTerrain || terrain != kEmptyTerrain)
            {
                WriteTerrainCell(g_world->terrainView->terrainGrid, targetX, targetY, terrain);
            }
        }
    }
}

CVXScriptObj* AsPlacementScriptObject(CVXMapObj* object)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo("CVXScriptObj")) : nullptr;
}

void PlaceAdditionalSettlementObjects(const RandomMapSettlementTemplate& layout, int x, int y, int player,
                                      const char* lastPrimaryClass)
{
    for (const auto& placement : layout.objectPlacements)
    {
        const Point32 position(x + placement.offsetX, y + placement.offsetY);
        ScriptClassDefinition* definition = FindPlacementClass(placement.objectClassName.c_str());
        if (!definition)
        {
            continue;
        }

        const int radius = PlacementRadius(*definition);
        const Rect32 bounds(position.x - radius, position.y - radius,
                            position.x + radius, position.y + radius);
        if (bounds.left < g_world->bounds.left || bounds.right > g_world->bounds.right ||
            bounds.top < g_world->bounds.top || bounds.bottom > g_world->bounds.bottom)
        {
            continue;
        }

        CVXMapObj* object;
        g_objectClassRegistry->CreateObjectByName(placement.objectClassName.c_str(), &object);
        CVXScriptObj* scriptObject = AsPlacementScriptObject(object);
        if (object)
        {
            EntityResource* resource = object->GetSelectionClass()->GetEntityResource();
            if (resource)
            {
                if (scriptObject)
                {
                    scriptObject->SetPlayer(player - 1);
                }
                Point32 objectPosition = position;
                object->SetPosition(&objectPosition, 1, 1);
                continue;
            }
            delete object;
        }
        FormatSharedString(kObjectCreationFailureFormat, lastPrimaryClass);
    }
}

void PlaceSettlementDecor(const RandomMapSettlementTemplate& layout, int x, int y)
{
    for (const auto& placement : layout.auxiliaryRecords)
    {
        const unsigned int decorValue = placement.values[2];
        const unsigned int objectX = placement.values[0] + x;
        const unsigned int objectY = placement.values[1] + y;
        MapResourceData* resource = g_decorEntityResourceIds[decorValue & kByteMask];
        if (!resource)
        {
            continue;
        }

        const Rect32& bounds = resource->graphicBounds;
        if (static_cast<int>(objectX + bounds.left) < g_world->bounds.left ||
            static_cast<int>(objectX + bounds.right) > g_world->bounds.right ||
            static_cast<int>(objectY + bounds.top) < g_world->bounds.top ||
            static_cast<int>(objectY + bounds.bottom) > g_world->bounds.bottom)
        {
            continue;
        }
        WriteDecorCell(g_world->decorGrid, objectX, objectY, decorValue);
    }
}

void BlendSettlementHeight(NoiseGenerator& heightMap, const unsigned char* mask, int x, int y,
                           int mapWidth, int mapHeight, float height)
{
    const int originX = x / kHeightCellSize;
    const int originY = y / kHeightCellSize;
    const int firstColumn = stl::max(0, kMaskOrigin - originX);
    const int lastColumn = stl::min(kMaskSideLength, mapWidth / kHeightCellSize - originX + kMaskOrigin);
    const int firstRow = stl::max(0, kMaskOrigin - originY);
    const int lastRow = stl::min(kMaskSideLength, mapHeight / kHeightCellSize - originY + kMaskOrigin);
    for (int row = firstRow; row < lastRow; ++row)
    {
        for (int column = firstColumn; column < lastColumn; ++column)
        {
            const unsigned int weight = mask[row * kMaskSideLength + column];
            if (!weight)
            {
                continue;
            }
            float& sample = heightMap.samples[
                (row + originY - kMaskOrigin) * heightMap.sideLength + column + originX - kMaskOrigin];
            sample = (static_cast<float>(weight) * height +
                      static_cast<float>(kByteMask - weight) * sample) * 0.003921569f;
        }
    }
}

constexpr int FirstPlayer = 1;
constexpr int LastPlayer = 16;
constexpr int MaximumTemplateExtent = 16384;
constexpr int TerrainCellSize = 64;
constexpr int HeightCellSize = 32;
constexpr int HeightRowStride = 1024;
constexpr int ObjectTerrainMargin = 256;
constexpr int TerrainBoundaryMargin = 512;
constexpr int HeightUpdateMargin = 128;
constexpr int ProjectionHeightMargin = 255;
constexpr unsigned int BuildingFlag = 1u << 23;
constexpr unsigned int UnspecifiedResourceAmount = ~0u;
constexpr unsigned char UnspecifiedTerrain = 15;
constexpr unsigned char BoundaryTerrain = 12;
constexpr int HeightValuesIndex = 0;
constexpr int HeightMaskIndex = 1;

unsigned char ReadSettlementTerrain(const PackedGrid64x8& grid, int x, int y)
{
    const unsigned int column = static_cast<unsigned int>(x);
    const unsigned int row = static_cast<unsigned int>(y);
    const unsigned int word = grid.data[(row / TerrainCellSize) * grid.rowStrideWords + column / 256];
    const unsigned int shift = ((column / TerrainCellSize) % 4) * 8;
    return static_cast<unsigned char>(word >> shift);
}

void WriteSettlementTerrain(PackedGrid64x8& grid, int x, int y, unsigned char terrain)
{
    const unsigned int column = static_cast<unsigned int>(x);
    const unsigned int row = static_cast<unsigned int>(y);
    unsigned int& word = grid.data[(row / TerrainCellSize) * grid.rowStrideWords + column / 256];
    const unsigned int shift = ((column / TerrainCellSize) % 4) * 8;
    word = (word & ~(255u << shift)) | (static_cast<unsigned int>(terrain) << shift);
}

void MarkSettlementHeightCells(unsigned char* values, unsigned char* mask, int x, int y)
{
    const Rect32& bounds = g_world->bounds;
    if (y <= bounds.top + HeightCellSize || y >= bounds.bottom - HeightCellSize ||
        x <= bounds.left + HeightCellSize || x >= bounds.right - HeightCellSize)
    {
        return;
    }

    for (int cellX = x / HeightCellSize; cellX < (x + TerrainCellSize) / HeightCellSize; ++cellX)
    {
        for (int cellY = y / HeightCellSize; cellY < (y + TerrainCellSize) / HeightCellSize; ++cellY)
        {
            const unsigned int cell = static_cast<unsigned int>(cellY) * HeightRowStride + cellX;
            mask[cell] = 1;
            values[cell] = 0;
        }
    }
}

void ExpandSettlementRectangle(Rect32& rectangle, int margin)
{
    rectangle.left -= margin;
    rectangle.top -= margin;
    rectangle.right += margin;
    rectangle.bottom += margin;
}

void ClipSettlementRectangle(Rect32& rectangle, const Rect32& bounds)
{
    rectangle.left = stl::max(rectangle.left, bounds.left);
    rectangle.top = stl::max(rectangle.top, bounds.top);
    rectangle.right = stl::min(rectangle.right, bounds.right);
    rectangle.bottom = stl::min(rectangle.bottom, bounds.bottom);
}

int ProjectSettlementCorner(int x, int y)
{
    Point32 position(x, y);
    const unsigned int height = g_world->SampleHeight(&position);
    const int projectedY = static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8;
    return static_cast<int>(static_cast<unsigned int>(projectedY) - height);
}

enum class SettlementRace : unsigned int
{
    Gaul,
    Rome,
    Carthage,
    Iberia
};

enum SettlementDestructionOptions
{
    ReleaseSettlementAllocation = 1
};
}

RandomMapSettlementLibrary::RandomMapSettlementLibrary()
    : placementMask(SettlementMaskByteCount), terrainGrid(), placementGrid()
{
    const GridLayout64x16 layout(0, 0);
    placementGrid.rowStride = layout.rowStrideWords;
    placementGrid.maxCellX = layout.lastColumn;
    placementGrid.maxCellY = layout.lastRow;
    auxiliaryValues[0] = 0;
    auxiliaryValues[1] = 0;
}

const char* RandomMapSettlementLibrary::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    const XmlAttribute* attributes = element.attributes;

    if (HasName(element, "settlement"))
    {
        RandomMapSettlementTemplate settlement;
        settlement.initialPopulation = kUnspecifiedSettlementValue;
        settlement.maxUnits = kUnspecifiedSettlementValue;
        settlement.maxGold = kUnspecifiedSettlementValue;
        settlement.maxFood = kUnspecifiedSettlementValue;
        settlement.initialGold = kUnspecifiedSettlementValue;
        settlement.initialFood = kUnspecifiedSettlementValue;
        settlement.maxPopulation = kUnspecifiedSettlementValue;
        settlement.settlementType = 0;
        settlement.width = 0;
        settlement.height = 0;

        for (unsigned int index = 0; index < element.attributeCount;)
        {
            const unsigned int passStart = index;
            if (IsAttribute(element, index, "name"))
            {
                AssignXmlString(settlement.name, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "type"))
            {
                AssignXmlInteger(settlement.settlementType, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "population"))
            {
                AssignXmlInteger(settlement.initialPopulation, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "maxunits"))
            {
                AssignXmlInteger(settlement.maxUnits, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "maxfood"))
            {
                AssignXmlInteger(settlement.maxFood, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "maxgold"))
            {
                AssignXmlInteger(settlement.maxGold, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "food"))
            {
                AssignXmlInteger(settlement.initialFood, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "gold"))
            {
                AssignXmlInteger(settlement.initialGold, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "maxpopulation"))
            {
                AssignXmlInteger(settlement.maxPopulation, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "icon"))
            {
                AssignXmlString(settlement.iconName, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "classoffirstbuilding"))
            {
                AssignXmlString(settlement.settlementClassName, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (index == passStart)
                ++index;
        }

        settlement.firstObjectPlacement = objectPlacements.size();
        settlement.objectPlacementCount = 0;
        templates.insert(templates.end(), settlement);
        return nullptr;
    }

    if (HasName(element, "scriptobj"))
    {
        SettlementBuffer placement;
        for (unsigned int index = 0; index < element.attributeCount;)
        {
            const unsigned int passStart = index;
            if (IsAttribute(element, index, "class"))
            {
                AssignXmlString(placement.className, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "x"))
            {
                AssignXmlInteger(placement.position.x, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (IsAttribute(element, index, "y"))
            {
                AssignXmlInteger(placement.position.y, UnescapeXmlText(attributes[index].value));
                if (++index >= element.attributeCount)
                    break;
            }
            if (index == passStart)
                ++index;
        }

        const XmlElement& parent = *element.previous;
        if (HasName(parent, "settlement"))
        {
            objectPlacements.push_back(placement);
            ++templates[templates.size() - 1].objectPlacementCount;
        }
        if (HasName(parent, "mapobject"))
        {
            terrainBuffers.push_back(placement);
        }
    }

    return nullptr;
}

const char* RandomMapSettlementLibrary::Load()
{
    CBFHP* pack = new CBFHP(nullptr, 1);
    if (!pack)
        return g_outOfMemoryError;
    const char* error = pack->OpenFile("Packs/RandomMapSettlements.bfhp");
    if (error)
        return error;

    CHPFS* mount = new CHPFS(pack);
    RegisterFileService("RandomMapSettlements/", mount, 0);
    maxSettlementHeight = 0;
    maxSettlementWidth = 0;

    XmlParseContext reader(this, g_memoryPointerPool, 0);
    error = static_cast<const char*>(reader.ParseFile(
        "RandomMapSettlements/Maps/1/map.obj.xml", SettlementXmlBufferCapacity));
    if (error)
    {
        UnregisterFileService("RandomMapSettlements/");
        delete mount;
        return error;
    }

    LoadSettlementGrid(terrainGrid, "RandomMapSettlements/Maps/1/terrain.terrain.grid");
    LoadSettlementGrid(placementGrid, "RandomMapSettlements/Maps/1/terrain.decor.grid");

    for (RandomMapSettlementTemplate& settlement : templates)
    {
        if (settlement.objectPlacementCount == 0)
            continue;

        Rect32 bounds(InitialSettlementBound, InitialSettlementBound, -1, -1);
        for (int objectIndex = settlement.firstObjectPlacement;
             objectIndex < settlement.firstObjectPlacement + settlement.objectPlacementCount;
             ++objectIndex)
        {
            const SettlementBuffer& object = objectPlacements[objectIndex];
            const auto definitionEntry = g_objectClassRegistry->classes.find(stl::string(object.className.c_str()));
            if (definitionEntry == g_objectClassRegistry->classes.end())
                continue;
            ScriptClassDefinition* definition = definitionEntry->second;
            if (!definition || !definition->GetEntityResource())
                continue;

            const EntityResource* resource = definition->GetEntityResource();
            const Rect32 objectBounds(
                resource->imageBounds.left + object.position.x,
                resource->imageBounds.top + object.position.y,
                resource->imageBounds.right + object.position.x,
                resource->imageBounds.bottom + object.position.y);
            if (objectBounds.left > objectBounds.right || objectBounds.top > objectBounds.bottom)
                continue;

            if (bounds.IsEmpty())
            {
                bounds = objectBounds;
            }
            else
            {
                bounds.left = stl::min(bounds.left, objectBounds.left);
                bounds.top = stl::min(bounds.top, objectBounds.top);
                bounds.right = stl::max(bounds.right, objectBounds.right);
                bounds.bottom = stl::max(bounds.bottom, objectBounds.bottom);
            }
        }

        settlement.width = bounds.right - bounds.left + 1;
        maxSettlementWidth = stl::max(maxSettlementWidth, settlement.width);
        settlement.height = bounds.bottom - bounds.top + 1;
        maxSettlementHeight = stl::max(maxSettlementHeight, settlement.height);
        const int centerX = (bounds.left + bounds.right) / 2;
        const int centerY = (bounds.top + bounds.bottom) / 2;
        for (int objectIndex = settlement.firstObjectPlacement;
             objectIndex < settlement.firstObjectPlacement + settlement.objectPlacementCount;
             ++objectIndex)
        {
            SettlementBuffer& object = objectPlacements[objectIndex];
            object.position.x -= centerX;
            object.position.y -= centerY;
        }
        settlement.sourceX = centerX;
        settlement.sourceY = centerY;
    }

    int neighborhood;
    g_gameplayConfiguration->ReadInteger("RandomMap", "SettlementsNeighborhood", &neighborhood);

    for (const SettlementBuffer& object : terrainBuffers)
    {
        for (RandomMapSettlementTemplate& settlement : templates)
        {
            if (!IsInSettlementNeighborhood(settlement, object.position.x, object.position.y, neighborhood))
                continue;

            RandomMapSettlementObjectPlacement neighbor;
            neighbor.objectClassName = object.className;
            neighbor.offsetX = object.position.x - settlement.sourceX;
            neighbor.offsetY = object.position.y - settlement.sourceY;
            settlement.objectPlacements.push_back(neighbor);
        }
    }

    for (unsigned int y = 0; y < placementGrid.height; y += SettlementGridCellSize)
    {
        for (unsigned int x = 0; x < placementGrid.width; x += SettlementGridCellSize)
        {
            const unsigned int value = ReadSettlementDecoration(placementGrid, x, y);
            if (value == 0)
                continue;

            for (RandomMapSettlementTemplate& settlement : templates)
            {
                if (!IsInSettlementNeighborhood(
                    settlement, static_cast<int>(x), static_cast<int>(y), neighborhood))
                    continue;

                SettlementTemplateRecord decoration;
                decoration.values[DecorationPackedValue] = value;
                decoration.values[DecorationOffsetX] = g_decorPositionOffsets[value >> 8].x + x - settlement.sourceX;
                decoration.values[DecorationOffsetY] = g_decorPositionOffsets[value >> 8].y + y - settlement.sourceY;
                settlement.auxiliaryRecords.push_back(decoration);
            }
        }
    }

    UnregisterFileService("RandomMapSettlements/");
    delete mount;
    return nullptr;
}

void ApplyFeatheredDiamondMask(unsigned char* buffer, short centerX, short centerY, short radius)
{
    if (radius < 0)
        return;

    for (int y = 0; y <= radius; ++y)
    {
        const int lowerRow = (centerY + y) * SettlementMaskStride;
        const int upperRow = (centerY - y) * SettlementMaskStride;
        const int horizontalLimit = radius - y;

        for (short x = 0; x <= horizontalLimit; x = static_cast<short>(x + 1))
        {
            const int distance = y + x;
            const unsigned char mask = distance < radius - FeatherSolidInset ? DiamondSolid :
                distance < radius - FeatherMiddleInset ? DiamondInnerBand :
                distance < radius ? DiamondMiddleBand : DiamondOuterBand;

            buffer[upperRow + centerX - x] |= mask;
            buffer[lowerRow + centerX + x] |= mask;
            buffer[upperRow + centerX + x] |= mask;
            buffer[lowerRow + centerX - x] |= mask;
        }
    }
}

const char* RandomMapSettlementLibrary::PlaceSettlementOrObject(
    NoiseGenerator* heightMap, float minimumHeight, unsigned int settlementIndex, int x, int y, int player,
    CVXMapObj** objectOutput, const char* objectClass, int* settlementOutput)
{
    if (player <= 0 || player > kPlayerCount)
    {
        return g_invalidCompressionArgumentError;
    }

    RandomMapSettlementTemplate* layout = nullptr;
    if (static_cast<int>(settlementIndex) >= 0 && settlementIndex < templates.size())
    {
        layout = &templates[settlementIndex];
    }
    if ((layout == nullptr) == (objectClass == nullptr))
    {
        return g_invalidCompressionArgumentError;
    }

    const int mapWidth = g_world->terrainView->heightGrid.width;
    const int mapHeight = g_world->terrainView->heightGrid.height;
    const int newSettlementIndex = static_cast<int>(g_world->settlements.size());
    if (settlementOutput)
    {
        *settlementOutput = 0;
    }

    if (layout)
    {
        if (layout->width > kMaximumSettlementDimension || layout->height > kMaximumSettlementDimension)
        {
            return g_pathTooLongError;
        }

        const int alignedX = layout->sourceX % kTemplateAlignment + (x / kTemplateAlignment) * kTemplateAlignment;
        const int alignedY = layout->sourceY % kTemplateAlignment + (y / kTemplateAlignment) * kTemplateAlignment;
        const int halfWidth = layout->width / 2;
        const int halfHeight = layout->height / 2;
        x = halfWidth + 1;
        if (x <= alignedX)
        {
            x = alignedX;
            if (mapWidth <= halfWidth + 1 + alignedX)
            {
                x = mapWidth - halfWidth - 2;
            }
        }
        y = halfHeight + 1;
        if (y <= alignedY)
        {
            y = alignedY;
            if (mapHeight <= halfHeight + 1 + alignedY)
            {
                y = mapHeight - halfHeight - 2;
            }
        }

        ScriptClassDefinition* definition = FindPlacementClass(layout->settlementClassName.c_str());
        g_world->GetOrCreateSettlementFromString(
            newSettlementIndex, player - 1, definition, layout->maxPopulation,
            kDefaultSettlementValue, kDefaultSettlementValue, kDefaultSettlementValue, kDefaultSettlementValue,
            layout->initialPopulation, layout->initialFood, layout->initialGold, stl::string(""));
        if (settlementOutput)
        {
            *settlementOutput = newSettlementIndex;
        }
    }

    FillMemory(placementMask.data, 0, kMaskSideLength * kMaskSideLength);
    float sampledHeight = 0.0f;
    unsigned int sampleCount = 0;
    const int firstPlacement = layout ? layout->firstObjectPlacement : 0;
    const int lastPlacement = firstPlacement + (layout ? layout->objectPlacementCount : 1);
    Rect32 objectBounds(x, y, x, y);
    for (int index = firstPlacement; index < lastPlacement; ++index)
    {
        int offsetX = 0;
        int offsetY = 0;
        if (layout)
        {
            const SettlementBuffer& placement = objectPlacements[index];
            objectClass = placement.className.c_str();
            offsetX = placement.position.x;
            offsetY = placement.position.y;
        }
        if (!ValidateObjectPlacement(x, y, offsetX, offsetY, objectClass))
        {
            return g_invalidCompressionArgumentError;
        }
    }

    for (int index = firstPlacement; index < lastPlacement; ++index)
    {
        int offsetX = 0;
        int offsetY = 0;
        if (layout)
        {
            const SettlementBuffer& placement = objectPlacements[index];
            objectClass = placement.className.c_str();
            offsetX = placement.position.x;
            offsetY = placement.position.y;
        }

        CVXMapObj* object;
        g_objectClassRegistry->CreateObjectByName(objectClass, &object);
        *objectOutput = object;
        CVXScriptObj* scriptObject = AsPlacementScriptObject(object);
        EntityResource* resource = object ? object->GetSelectionClass()->GetEntityResource() : nullptr;
        if (!object || !resource)
        {
            delete object;
            FormatSharedString(kObjectCreationFailureFormat, objectClass);
            return g_variantSelectionError;
        }

        if (!layout && (object->dwFlags & kBuildingFlag))
        {
            g_world->GetOrCreateSettlementFromString(
                newSettlementIndex, player - 1, object->GetSelectionClass(),
                kDefaultSettlementValue, kDefaultSettlementValue, kDefaultSettlementValue,
                kDefaultSettlementValue, kDefaultSettlementValue, kDefaultSettlementValue,
                kDefaultSettlementValue, kDefaultSettlementValue, stl::string(""));
            if (settlementOutput)
            {
                *settlementOutput = newSettlementIndex;
            }
        }
        if (scriptObject)
        {
            scriptObject->SetPlayer(player - 1);
        }

        Point32 objectPosition(x + offsetX, y + offsetY);
        object->SetPosition(&objectPosition, 1, 1);
        const Rect32& imageBounds = resource->imageBounds;
        const int maskLeft = (offsetX + imageBounds.left) / kHeightCellSize - kMaskCellPadding;
        const int maskTop = (offsetY + imageBounds.top) / kHeightCellSize - kMaskCellPadding;
        const int maskRight = (offsetX + imageBounds.right) / kHeightCellSize + kMaskCellPadding;
        const int maskBottom = (offsetY + imageBounds.bottom) / kHeightCellSize + kMaskCellPadding;
        const int maskRadius = stl::max(maskBottom - maskTop + 1, maskRight - maskLeft + 1) / 2;
        ApplyFeatheredDiamondMask(placementMask.data,
                                 static_cast<short>((maskLeft + maskRight) / 2 + kMaskOrigin),
                                 static_cast<short>((maskBottom + maskTop) / 2 + kMaskOrigin),
                                 static_cast<short>(maskRadius));

        if (heightMap)
        {
            const int column = objectPosition.x / kHeightCellSize;
            const int row = objectPosition.y / kHeightCellSize;
            const int centerRowOffset = heightMap->sideLength * row;
            const int originColumn = x / kHeightCellSize;
            const int originRow = y / kHeightCellSize;
            const int leftColumn = stl::max(0, maskLeft + originColumn);
            const int topRow = stl::max(0, maskTop + originRow);
            const int rightColumn = stl::min(maskRight + originColumn, mapWidth / kHeightCellSize - 1);
            const int bottomRow = stl::min(maskBottom + originRow, mapHeight / kHeightCellSize - 1);
            sampledHeight = sampledHeight +
                            heightMap->samples[centerRowOffset + column] +
                            heightMap->samples[centerRowOffset + leftColumn] +
                            heightMap->samples[heightMap->sideLength * topRow + column] +
                            heightMap->samples[centerRowOffset + rightColumn] +
                            heightMap->samples[heightMap->sideLength * bottomRow + column];
            sampleCount += 5;
        }

        objectBounds.left = stl::min(objectBounds.left, offsetX + imageBounds.left + x);
        objectBounds.right = stl::max(objectBounds.right, offsetX + x + imageBounds.right);
        objectBounds.top = stl::min(objectBounds.top, offsetY + y + imageBounds.top);
        objectBounds.bottom = stl::max(objectBounds.bottom, offsetY + y + imageBounds.bottom);
        if (scriptObject && (scriptObject->dwFlags & kBuildingFlag))
        {
            static_cast<CVXBuilding*>(scriptObject)->RegisterWithSettlement(newSettlementIndex);
        }
    }

    if (layout)
    {
        CopySettlementTerrain(*layout, terrainGrid, objectBounds, x, y, heightMap != nullptr);
        PlaceAdditionalSettlementObjects(*layout, x, y, player, objectClass);
        PlaceSettlementDecor(*layout, x, y);
    }
    if (heightMap)
    {
        if (sampleCount)
        {
            sampledHeight /= static_cast<float>(sampleCount);
        }
        if (sampledHeight < minimumHeight)
        {
            sampledHeight = minimumHeight;
        }
        BlendSettlementHeight(*heightMap, placementMask.data, x, y, mapWidth, mapHeight, sampledHeight);
    }
    return nullptr;
}

__declspec(noinline) void RandomMapSettlementLibrary::BeginTerrainHeightEditWithStoredBounds()
{
    BeginTerrainHeightEdit(&auxiliaryValues[0], &auxiliaryValues[1]);
}

const char* RandomMapSettlementLibrary::PlaceSettlementTemplate(
    int templateIndex, const char* templateName, int x, int y, int player, int createObjects, int refresh)
{
    if (!auxiliaryValues[HeightValuesIndex])
    {
        BeginTerrainHeightEdit(&auxiliaryValues[HeightValuesIndex], &auxiliaryValues[HeightMaskIndex]);
    }

    if (templateIndex == -1)
    {
        auto found = templates.begin();
        for (; found != templates.end(); ++found)
        {
            const unsigned int nameLength = static_cast<unsigned int>(strlen(templateName));
            if (found->name.size() == nameLength &&
                stl::equal(found->name.begin(), found->name.end(), templateName))
            {
                break;
            }
        }
        if (found == templates.end())
        {
            return g_iniKeyNotFoundError;
        }
        templateIndex = static_cast<int>(found - templates.begin());
    }

    if (player < FirstPlayer || player > LastPlayer || templateIndex < 0 ||
        static_cast<unsigned int>(templateIndex) >= templates.size())
    {
        return g_invalidCompressionArgumentError;
    }

    const RandomMapSettlementTemplate& settlementTemplate = templates[templateIndex];
    const int mapWidth = g_world->terrainView->heightGrid.width;
    const int mapHeight = g_world->terrainView->heightGrid.height;
    const int settlementIndex = static_cast<int>(g_world->settlements.size());

    if (settlementTemplate.width >= MaximumTemplateExtent || settlementTemplate.height >= MaximumTemplateExtent)
    {
        return g_pathTooLongError;
    }

    const int halfWidth = settlementTemplate.width / 2;
    if (x < halfWidth + 1)
    {
        x = halfWidth + 1;
    }
    else if (halfWidth + x + 1 >= mapWidth)
    {
        x = mapWidth - halfWidth - 2;
    }

    const int halfHeight = settlementTemplate.height / 2;
    if (y < halfHeight + 1)
    {
        y = halfHeight + 1;
    }
    else if (halfHeight + y + 1 >= mapHeight)
    {
        y = mapHeight - halfHeight - 2;
    }

    ScriptClassDefinition* settlementClass =
        FindPlacementClass(settlementTemplate.settlementClassName.c_str());
    g_world->GetOrCreateSettlementFromString(
        settlementIndex, player - 1, settlementClass, settlementTemplate.maxPopulation,
        UnspecifiedResourceAmount, UnspecifiedResourceAmount, UnspecifiedResourceAmount, UnspecifiedResourceAmount,
        UnspecifiedResourceAmount, UnspecifiedResourceAmount, UnspecifiedResourceAmount, stl::string(""));

    Rect32 region(x, y, x, y);
    const int firstPlacement = settlementTemplate.firstObjectPlacement;
    const int lastPlacement = firstPlacement + settlementTemplate.objectPlacementCount;
    for (int placementIndex = firstPlacement; placementIndex < lastPlacement; ++placementIndex)
    {
        const SettlementBuffer& placement = objectPlacements[placementIndex];
        CVXMapObj* object = nullptr;
        CVXScriptObj* scriptObject = nullptr;
        ScriptClassDefinition* objectClass = FindPlacementClass(placement.className.c_str());
        EntityResource* resource = objectClass->GetEntityResource();

        if (createObjects)
        {
            g_objectClassRegistry->CreateObjectByName(placement.className.c_str(), &object);
            if (object)
            {
                scriptObject = static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName));
            }
            if (!object)
            {
                return g_variantSelectionError;
            }
            if (!resource)
            {
                delete object;
                return g_variantSelectionError;
            }

            if (scriptObject)
            {
                scriptObject->SetPlayer(player - 1);
            }

            Point32 position(placement.position.x + x, placement.position.y + y);
            object->SetPosition(&position, 1, 1);
        }

        if (resource)
        {
            region.left = resource->imageBounds.left + placement.position.x + x;
            region.top = resource->imageBounds.top + placement.position.y + y;
            region.right = resource->imageBounds.right + placement.position.x + x;
            region.bottom = resource->imageBounds.bottom + placement.position.y + y;
        }

        if (scriptObject && (scriptObject->dwFlags & BuildingFlag))
        {
            static_cast<CVXBuilding*>(scriptObject)->RegisterWithSettlement(settlementIndex);
        }
    }

    ExpandSettlementRectangle(region, ObjectTerrainMargin);
    for (int destinationY = region.top; destinationY < region.bottom; destinationY += TerrainCellSize)
    {
        const int sourceY = destinationY - y + settlementTemplate.sourceY;
        for (int destinationX = region.left; destinationX < region.right; destinationX += TerrainCellSize)
        {
            const int sourceX = settlementTemplate.sourceX - x + destinationX;
            if (sourceX < 0 || sourceX > static_cast<int>(terrainGrid.width) ||
                sourceY < 0 || sourceY > static_cast<int>(terrainGrid.height))
            {
                WriteSettlementTerrain(g_world->terrainView->terrainGrid, destinationX, destinationY,
                                       UnspecifiedTerrain);
                continue;
            }

            const unsigned char terrain = ReadSettlementTerrain(terrainGrid, sourceX, sourceY);
            if (terrain != UnspecifiedTerrain)
            {
                WriteSettlementTerrain(g_world->terrainView->terrainGrid, destinationX, destinationY, terrain);
                MarkSettlementHeightCells(auxiliaryValues[HeightValuesIndex], auxiliaryValues[HeightMaskIndex],
                                          destinationX, destinationY);
            }
        }
    }

    ExpandSettlementRectangle(region, TerrainBoundaryMargin);
    ClipSettlementRectangle(region, g_world->bounds);
    for (int destinationY = region.top; destinationY < region.bottom; destinationY += TerrainCellSize)
    {
        const int sourceY = destinationY - y + settlementTemplate.sourceY;
        for (int destinationX = region.left; destinationX < region.right; destinationX += TerrainCellSize)
        {
            const int sourceX = settlementTemplate.sourceX - x + destinationX;
            if (sourceX <= 0 || sourceX > static_cast<int>(terrainGrid.width) ||
                sourceY <= 0 || sourceY > static_cast<int>(terrainGrid.height) ||
                ReadSettlementTerrain(terrainGrid, sourceX, sourceY) == UnspecifiedTerrain)
            {
                if (IsNearTerrainType13Boundary(destinationX, destinationY))
                {
                    WriteSettlementTerrain(g_world->terrainView->terrainGrid, destinationX, destinationY,
                                           BoundaryTerrain);
                    MarkSettlementHeightCells(auxiliaryValues[HeightValuesIndex], auxiliaryValues[HeightMaskIndex],
                                              destinationX, destinationY);
                }
            }
        }
    }

    ExpandSettlementRectangle(region, HeightUpdateMargin);
    PropagateTerrainHeightChangesInRect(&region);
    ApplyTerrainHeightEdits(&region, 0);
    if (!refresh)
    {
        return nullptr;
    }

    RebuildTerrainBlockingInRect(region.left, region.top, region.right, region.bottom);
    UpdateTerrainShadingInRect(&g_world->terrainView->heightGrid, &g_world->terrainView->lightingGrid,
                               region.left, region.top, region.right, region.bottom);

    const int topLeft = ProjectSettlementCorner(region.left, region.top);
    const int topRight = ProjectSettlementCorner(region.right, region.top);
    const int bottomLeft = ProjectSettlementCorner(region.left, region.bottom);
    const int bottomRight = ProjectSettlementCorner(region.right, region.bottom);
    Rect32 projected(region.left, stl::min(topLeft, topRight) - ProjectionHeightMargin,
                     region.right, stl::max(bottomLeft, bottomRight));
    ClipSettlementRectangle(projected, g_mapView->projectedMapBounds);
    RebuildVisibleDecor();
    g_world->terrainView->RedrawArea(projected);
    g_mapView->InvalidateRectangle(&projected);
    return nullptr;
}

int RandomMapSettlementLibrary::SelectRandomTemplateByPrefix(stl::string prefix)
{
    int matches[64];
    unsigned int matchCount = 0;
    int index = 0;
    for (const RandomMapSettlementTemplate& layout : templates)
    {
        if (matchCount == 64)
        {
            break;
        }
        if (strncmp(prefix.c_str(), layout.name.c_str(), prefix.size()) == 0)
        {
            matches[matchCount++] = index;
        }
        ++index;
    }
    if (matchCount == 0)
    {
        return -1;
    }
    return matches[g_game->randomGenerators[0].NextInt(0, matchCount - 1)];
}

int RandomMapSettlementLibrary::SelectRandomTownTemplate(unsigned int race)
{
    switch (race)
    {
    case 0:
        return SelectRandomTemplateByPrefix(stl::string(kGaulTownPrefix));
    case 1:
        return SelectRandomTemplateByPrefix(stl::string(kRomeTownPrefix));
    case 2:
        return SelectRandomTemplateByPrefix(stl::string(kCarthageTownPrefix));
    case 3:
        return SelectRandomTemplateByPrefix(stl::string(kIberiaTownPrefix));
    default:
        return -1;
    }
}

int RandomMapSettlementLibrary::SelectRandomVillageTemplate(unsigned int race)
{
    const char* prefix;
    switch (static_cast<SettlementRace>(race))
    {
    case SettlementRace::Gaul:
        prefix = g_gaulVillagePrefix;
        break;
    case SettlementRace::Rome:
        prefix = g_romeVillagePrefix;
        break;
    case SettlementRace::Carthage:
        prefix = g_carthageVillagePrefix;
        break;
    case SettlementRace::Iberia:
        prefix = g_iberiaVillagePrefix;
        break;
    default:
        return -1;
    }
    return SelectRandomTemplateByPrefix(stl::string(prefix));
}

RandomMapSettlementObjectPlacement::RandomMapSettlementObjectPlacement(
    const RandomMapSettlementObjectPlacement& source)
    : objectClassName(source.objectClassName),
      offsetX(source.offsetX),
      offsetY(source.offsetY)
{
}

RandomMapSettlementTemplate::RandomMapSettlementTemplate(const RandomMapSettlementTemplate& source)
    : name(source.name),
      initialPopulation(source.initialPopulation),
      maxUnits(source.maxUnits),
      maxGold(source.maxGold),
      maxFood(source.maxFood),
      initialGold(source.initialGold),
      initialFood(source.initialFood),
      maxPopulation(source.maxPopulation),
      settlementType(source.settlementType),
      iconName(source.iconName),
      settlementClassName(source.settlementClassName),
      sourceX(source.sourceX),
      sourceY(source.sourceY),
      firstObjectPlacement(source.firstObjectPlacement),
      objectPlacementCount(source.objectPlacementCount),
      width(source.width),
      height(source.height),
      objectPlacements(source.objectPlacements),
      auxiliaryRecords(source.auxiliaryRecords)
{
}

RandomMapSettlementTemplate* RandomMapSettlementTemplate::DestroyStorage(unsigned char destructionOptions)
{
    this->~RandomMapSettlementTemplate();
    if (destructionOptions & ReleaseSettlementAllocation)
    {
        operator delete(this);
    }
    return this;
}
