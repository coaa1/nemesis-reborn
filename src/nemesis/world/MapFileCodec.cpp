#include "world/MapFileCodec.h"

#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "game/Building.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedNibbleGrid.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum
{
    kOpenGridForRead = 1,
    kOpenGridForWrite = 14,
    kGridMagic = 0x47524944,
    kCoarseCellSpacing = 64,
    kCoverageCellSpacing = 16,
    kGridAlignment = 32,
    kXmlBufferCapacity = 0x10000,
    kFourBitCellMask = 15,
    kWordBitOffsetMask = 31
};

GridHeader MakeExportHeader(unsigned int spacing, unsigned int bits, unsigned int width, unsigned int height)
{
    GridHeader header;
    header.signature = kGridMagic;
    header.firstInitializationValue = spacing;
    header.secondInitializationValue = bits;
    header.fallbackInitializationValue = width;
    header.finalInitializationValue = height ? height : width;
    return header;
}

const char* LoadFourBitTerrain(PackedGrid64x4& grid, CFile* stream)
{
    GridHeader header(0, 0, 0, 0);
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
        return error;
    CVXBasicGame::IgnoreOptionalNotification();
    if (header.signature != kGridMagic)
        return g_invalidGridMagicError;
    if (header.firstInitializationValue != kCoarseCellSpacing || header.secondInitializationValue != 4)
        return g_iniInvalidIntegerError;
    grid.height = header.finalInitializationValue;
    grid.width = header.fallbackInitializationValue;
    GridLayout64x4 layout(grid.width, grid.height);
    grid.rowStrideWords = layout.wordStride;
    grid.maxColumn = layout.maxCellX;
    grid.maxRow = layout.maxCellY;
    if (grid.allocation)
    {
        GetMemoryPool()->Free(grid.allocation);
        grid.allocation = nullptr;
    }
    const unsigned int bytes = (((grid.height * 4u) >> 6) * grid.width) >> 9;
    grid.allocation = GetMemoryPool()->Allocate(bytes + kGridAlignment);
    grid.data = reinterpret_cast<unsigned int*>(
        (reinterpret_cast<unsigned int>(grid.allocation) + kGridAlignment) & ~(kGridAlignment - 1));
    error = stream->Read(grid.data, bytes, nullptr);
    if (error && grid.allocation)
    {
        GetMemoryPool()->Free(grid.allocation);
        grid.allocation = nullptr;
    }
    return error;
}

const char* LoadEightBitTerrain(PackedGrid64x8& grid, CFile* stream)
{
    GridHeader header(0, 0, 0, 0);
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
        return error;
    CVXBasicGame::IgnoreOptionalNotification();
    if (header.signature != kGridMagic)
        return g_invalidGridMagicError;
    if (header.firstInitializationValue != kCoarseCellSpacing || header.secondInitializationValue != 8)
        return g_iniInvalidIntegerError;
    grid.height = header.finalInitializationValue;
    grid.width = header.fallbackInitializationValue;
    GridLayout64x8 layout;
    layout.SetDimensions(grid.width, grid.height);
    grid.rowStrideWords = layout.rowStrideWords;
    grid.maxColumn = layout.maxColumn;
    grid.maxRow = layout.maxRow;
    if (grid.allocation)
    {
        GetMemoryPool()->Free(grid.allocation);
        grid.allocation = nullptr;
    }
    const unsigned int bytes = (((grid.height * 8u) >> 6) * grid.width) >> 9;
    grid.allocation = GetMemoryPool()->Allocate(bytes + kGridAlignment);
    grid.data = reinterpret_cast<unsigned int*>(
        (reinterpret_cast<unsigned int>(grid.allocation) + kGridAlignment) & ~(kGridAlignment - 1));
    error = stream->Read(grid.data, bytes, nullptr);
    if (error && grid.allocation)
    {
        GetMemoryPool()->Free(grid.allocation);
        grid.allocation = nullptr;
    }
    return error;
}

enum
{
    MapGridReadMode = 1,
    MapGridWriteMode = 14
};

const unsigned int kBuildingObjectFlag = 1u << 23;
const int kUnassignedSettlement = -1;
const unsigned int kXmlBufferSize = 65536;

int WriteMapXmlChunk(CFile* output, const void* data, unsigned int size)
{
    return reinterpret_cast<int>(output->Write(data, size, nullptr));
}

void FormatMapXmlAttribute(char* buffer, const char* name, const char* value)
{
    sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(value).c_str());
}

enum
{
    kMapObjectsOutputFileMode = 14,
    kUnitObjectFlag = 0x400000,
    kTemplateObjectFlag = 0x8000000,
    kGeneralGroupType = 1
};

Logger* GetMapImportLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum
{
    kUnsetValue = -1,
    kNamedGroupType = 1,
    kRegisterWithAIFlag = 0x400000
};

void LogMapError(const char* message)
{
    if (!GetMapImportLogger()->reportInvalidThread)
    {
        return;
    }
    LogFormatted(GetMapImportLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetMapImportLogger(), message);
}

int ToInteger(const stl::string& text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

// Walks the attributes of an element. An attribute is taken only if it has the expected name, so one pass over
// the expected names handles any run of attributes written in the usual order.
class XmlAttributeCursor
{
public:
    explicit XmlAttributeCursor(const XmlElement& element) : element(element), position(0), tookAny(false)
    {
    }

    bool AtEnd() const
    {
        return position >= element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[position].name, name) != 0)
        {
            return false;
        }
        ++position;
        tookAny = true;
        return true;
    }

    const char* TakenValue() const
    {
        return element.attributes[position - 1].value;
    }

    // Ends a pass: an attribute with none of the expected names is stepped over.
    void FinishPass()
    {
        if (!tookAny)
        {
            ++position;
        }
        tookAny = false;
    }

private:
    const XmlElement& element;
    unsigned int position;
    bool tookAny;
};

const unsigned int MapObjectXmlBufferCapacity = 0x10000;
}

const char* MapFileCodec::ExportCoarseTerrainGrid(const char* filename)
{
    const char* error = filename;
    CFile* stream = g_openFile(filename, kOpenGridForWrite, &error);
    if (!error)
    {
        PackedGrid64x8& grid = map->terrainView->terrainGrid;
        GridHeader header = MakeExportHeader(kCoarseCellSpacing, 8, grid.width, grid.height);
        error = stream->Write(&header, sizeof(header), nullptr);
        if (!error)
        {
            const unsigned int bytes = (((grid.height << 3) >> 6) * grid.width) >> 9;
            error = stream->Write(grid.data, bytes, nullptr);
        }
    }
    delete stream;
    return error;
}

const char* MapFileCodec::ExportTerrainCoverageGrid(const char* filename)
{
    const char* error = filename;
    CFile* stream = g_openFile(filename, kOpenGridForWrite, &error);
    if (!error)
    {
        SpatialBitGrid& grid = map->coverageGrid;
        GridHeader header = MakeExportHeader(kCoverageCellSpacing, 1, grid.width, grid.height);
        error = stream->Write(&header, sizeof(header), nullptr);
        if (!error)
        {
            const unsigned int bytes = ((grid.height >> 4) * grid.width) >> 7;
            error = stream->Write(grid.words, bytes, nullptr);
        }
    }
    delete stream;
    return error;
}

const char* MapFileCodec::LoadPassabilityGrid(const char* filename)
{
    const char* error = filename;
    CFile* stream = g_openFile(filename, kOpenGridForRead, &error);
    if (!error)
        error = map->coverageGrid.Load(stream);
    delete stream;
    return error;
}

const char* MapFileCodec::LoadTerrainGrid(CFile* stream)
{
    PackedGrid64x4 terrain;
    GridLayout64x4 initialLayout(0, 0);
    terrain.rowStrideWords = initialLayout.wordStride;
    terrain.maxColumn = initialLayout.maxCellX;
    terrain.maxRow = initialLayout.maxCellY;
    const char* error = LoadFourBitTerrain(terrain, stream);
    if (error == g_iniInvalidIntegerError)
    {
        stream->Seek(0, FILE_BEGIN);
        return LoadEightBitTerrain(map->terrainView->terrainGrid, stream);
    }
    if (error)
        return error;
    for (unsigned int y = 0; y < terrain.height; y += kCoarseCellSpacing)
    {
        for (unsigned int x = 0; x < terrain.width; x += kCoarseCellSpacing)
        {
            PackedGridCellReference source;
            terrain.GetCellReference(&source, x, y);
            const unsigned int value = (*source.word >> (source.bitOffset & kWordBitOffsetMask)) & kFourBitCellMask;
            PackedGridCellReference destination;
            map->terrainView->terrainGrid.GetCellLocation(&destination, x, y);
            destination.SetByte(value);
        }
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 235 of 237 trials agree. First difference: original makes 10 calls, rebuilt 11; the rebuilt also calls 005502f0). The game runs the original machine code for this function.
const char* MapFileCodec::SaveMapGrids(const char* baseName)
{
    char filename[1000];
    const char* error;

    CopyString(filename, baseName);
    AppendString(filename, ".terrain.grid");
    {
        FileHandle file(g_openFile(filename, MapGridWriteMode, &error));
        if (!error)
            error = map->terrainView->terrainGrid.Save(file.stream);
    }
    if (error)
        return error;

    CopyString(filename, baseName);
    AppendString(filename, ".height.grid");
    {
        FileHandle file(g_openFile(filename, MapGridWriteMode, &error));
        if (!error)
            error = map->terrainView->heightGrid.Save(file.stream);
    }
    if (error)
        return error;

    const char* laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".light.grid");
    {
        FileHandle file(g_openFile(filename, MapGridWriteMode, &laterError));
        if (!laterError)
            laterError = map->terrainView->lightingGrid.Save(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".trans.grid");
    {
        FileHandle file(g_openFile(filename, MapGridWriteMode, &laterError));
        if (!laterError)
            laterError = map->terrainView->auxiliaryGrid.Save(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".decor.grid");
    {
        FileHandle file(g_openFile(filename, MapGridWriteMode, &laterError));
        if (!laterError)
            laterError = map->decorGrid.Save(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".pass.grid");
    return ExportTerrainCoverageGrid(filename);
}

// Compiler gap: not proven equal to the original (different: 255 of 268 trials agree. First difference: original: return ; rebuilt: fault too many calls (after 200 calls)). The game runs the original machine code for this function.
const char* MapFileCodec::LoadMapGrids(const char* baseName)
{
    char filename[1000];
    const char* error;
    CopyString(filename, baseName);
    AppendString(filename, ".light.grid");
    {
        FileHandle file(g_openFile(filename, MapGridReadMode, &error));
        if (!error)
            error = map->terrainView->lightingGrid.Load(file.stream);
    }
    if (error)
    {
        UpdateTerrainShadingInRect(&map->terrainView->heightGrid, &map->terrainView->lightingGrid,
            map->bounds.left, map->bounds.top, map->bounds.right, map->bounds.bottom);
        return error;
    }

    CopyString(filename, baseName);
    AppendString(filename, ".terrain.grid");
    {
        FileHandle file(g_openFile(filename, MapGridReadMode, &error));
        if (!error)
            error = LoadTerrainGrid(file.stream);
    }
    if (error)
        return error;

    const char* laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".height.grid");
    {
        FileHandle file(g_openFile(filename, MapGridReadMode, &laterError));
        if (!laterError)
            laterError = map->terrainView->heightGrid.Load(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".trans.grid");
    {
        FileHandle file(g_openFile(filename, MapGridReadMode, &laterError));
        if (!laterError)
            laterError = map->terrainView->auxiliaryGrid.Load(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".decor.grid");
    {
        FileHandle file(g_openFile(filename, MapGridReadMode, &laterError));
        if (!laterError)
            laterError = map->decorGrid.Load(file.stream);
    }
    if (laterError)
        return laterError;

    CopyString(filename, baseName);
    AppendString(filename, ".pass.grid");
    laterError = LoadPassabilityGrid(filename);
    if (laterError)
        return laterError;
    if (g_mapView)
    {
        RebuildVisibleDecor();
        g_mapView->RedrawMap();
    }
    return nullptr;
}

int MapObjectExportContext::ExportScriptObject(CVXMapObj* object)
{
    if (!object->definition)
    {
        return 1;
    }

    CVXBuilding* building = (object->dwFlags & kBuildingObjectFlag)
        ? static_cast<CVXBuilding*>(object) : nullptr;
    if (settlementId == kUnassignedSettlement)
    {
        if (building)
        {
            return 1;
        }
    }
    else
    {
        if (!building || !ResolveHandle(building->settlementId))
        {
            return 1;
        }
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (settlement->settlementNumber != settlementId)
        {
            return 1;
        }
    }

    {
        CFile* output = stream;
        stl::string tag(g_scriptObjectTag, g_scriptObjectTag + strlen(g_scriptObjectTag));
        char buffer[kXmlBufferSize];
        buffer[0] = '\t';
        int status = WriteMapXmlChunk(output, buffer, 1);
        if (status)
        {
            return status;
        }
        int length = sprintf(buffer, "<%s", g_scriptObjectTag);
        status = WriteMapXmlChunk(output, buffer, length);
        if (status)
        {
            return status;
        }
        sprintf(buffer, "\r\n");
        status = WriteMapXmlChunk(output, buffer, strlen(buffer));
        if (status)
        {
            return status;
        }
        buffer[0] = buffer[1] = '\t';
        status = WriteMapXmlChunk(output, buffer, 2);
        if (status)
        {
            return status;
        }
        sprintf(buffer, "%s", object->definition->className.c_str());
        FormatMapXmlAttribute(buffer, "class", buffer);
        status = WriteMapXmlChunk(output, buffer, strlen(buffer));
        if (status)
        {
            return status;
        }
        sprintf(buffer, "\r\n");
        status = WriteMapXmlChunk(output, buffer, strlen(buffer));
        if (status)
        {
            return status;
        }
        buffer[0] = buffer[1] = '\t';
        status = WriteMapXmlChunk(output, buffer, 2);
        if (status)
        {
            return status;
        }
        sprintf(buffer, "%d", codec->nextObjectNumber);
        FormatMapXmlAttribute(buffer, "num", buffer);
        status = WriteMapXmlChunk(output, buffer, strlen(buffer));
        if (status)
        {
            return status;
        }

        if (object->WriteXmlAttributes(stream))
        {
            return 0;
        }
        length = sprintf(buffer, "/>\r\n", g_scriptObjectTag);
        status = WriteMapXmlChunk(output, buffer, length);
        if (status)
        {
            return status;
        }
    }

    MapFileCodec* numbering = codec;
    unsigned int& objectNumber = numbering->objectNumbers[object];
    objectNumber = numbering->nextObjectNumber;
    ++codec->nextObjectNumber;
    return 1;
}

const char* MapFileCodec::ExportMapObjectsXmlToFile(const char* filename)
{
    const char* error = filename;
    CFile* stream = g_openFile(filename, kMapObjectsOutputFileMode, &error);
    if (!error)
    {
        error = ExportMapObjectsXml(stream);
    }
    delete stream;
    return error;
}

const char* MapFileCodec::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<XmlElement*>(node);
    if (stricmp(element.name, "mapobjects") == 0)
    {
        return nullptr;
    }

    if (stricmp(element.name, "settlement") == 0)
    {
        int id = kUnsetValue;
        int population = kUnsetValue;
        int maxFood = kUnsetValue;
        int maxGold = kUnsetValue;
        int food = kUnsetValue;
        int gold = kUnsetValue;
        int maxPopulation = kUnsetValue;
        unsigned int player = kUnsetValue;
        unsigned int type = 0;
        stl::string icon;
        stl::string name;
        stl::string firstBuildingClass(kEmptyTextLiteral);
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("id"))
                id = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("type"))
                type = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("player"))
                player = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("population"))
                population = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("maxfood"))
                maxFood = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("maxgold"))
                maxGold = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("food"))
                food = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("gold"))
                gold = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("maxpopulation"))
                maxPopulation = ToInteger(UnescapeXmlText(cursor.TakenValue()));
            if (cursor.Take("classoffirstbuilding"))
                firstBuildingClass = UnescapeXmlText(cursor.TakenValue()).c_str();
            if (cursor.Take("icon"))
                icon = UnescapeXmlText(cursor.TakenValue()).c_str();
            if (cursor.Take("name"))
                name = UnescapeXmlText(cursor.TakenValue()).c_str();
        }

        bool defaultClass = firstBuildingClass == kEmptyTextLiteral;
        CVXSCRegistry* registry = g_objectClassRegistry;
        auto found = registry->classes.find(stl::string(firstBuildingClass.c_str()));
        CVXSettlement* settlement = nullptr;
        if (defaultClass)
        {
            if (found != registry->classes.end() && found->second)
            {
                settlement = map->GetOrCreateSettlement(id, player - 1, type, maxPopulation,
                    found->second->settlementMaxGarrisonUnits, maxGold, maxFood, 1, population, food, gold,
                    reinterpret_cast<const char* const*>(&icon));
            }
        }
        else
        {
            ScriptClassDefinition* definition = found != registry->classes.end() ? found->second : nullptr;
            settlement = map->GetOrCreateSettlementFromString(id, player - 1, definition, maxPopulation,
                g_objectClassRegistry->FindClass(GetTranslatedStringData(firstBuildingClass))->settlementMaxGarrisonUnits,
                maxGold, maxFood, 1, population, food, gold, icon);
        }
        if (settlement)
        {
            settlement->name = name;
        }
        return nullptr;
    }

    if (stricmp(element.name, "scriptobj") == 0)
    {
        stl::string className;
        unsigned int number;
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("class"))
                className = UnescapeXmlText(cursor.TakenValue()).c_str();
            if (cursor.Take("num"))
                number = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }

        CVXMapObj* object;
        if (g_objectClassRegistry->CreateObjectByName(className.c_str(), &object))
        {
            LogMapError("Can't create object");
        }
        else
        {
            object->ReadXmlAttributes(node);
            if (CastObject(object, g_buildingClassName) &&
                !ResolveHandle(static_cast<CVXBuilding*>(object)->settlementId))
            {
                // A building of a settlement that does not exist is left out.
                delete object;
            }
            else
            {
                pendingObjects[number] = object;
                if (object && (object->dwFlags & kRegisterWithAIFlag))
                    RegisterUnitWithAI(static_cast<CVXUnit*>(object));
            }
        }
        return nullptr;
    }

    if (stricmp(element.name, "grids") == 0)
    {
        stl::string filename;
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("file"))
                filename = UnescapeXmlText(cursor.TakenValue()).c_str();
        }
        MapFileCodec grids(map);
        grids.LoadMapGrids(filename.c_str());
        return nullptr;
    }

    if (stricmp(element.name, "group") == 0)
    {
        int type = 0;
        stl::string name(kEmptyTextLiteral);
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("name"))
                name = UnescapeXmlText(cursor.TakenValue()).c_str();
            if (cursor.Take("type"))
                type = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }

        if (!name.empty())
        {
            if (type == kNamedGroupType)
            {
                if (g_groupQueryNameRegistry->ResolveActiveName(&currentObjectNumber, stl::string(name.begin(), name.end())))
                {
                    currentObjectNumber = new CVXGroupQuery;
                    currentObjectNumber->Initialize();
                    g_groupQueryNameRegistry->RegisterName(currentObjectNumber, stl::string(name.begin(), name.end()));
                }
            }
            else
            {
                CVXGroupQuery* group;
                if (g_namedObjectQueryRegistry->ResolveActiveName(&group, name))
                {
                    CVXNamedObjQuery* query = new CVXNamedObjQuery;
                    group = query;
                    query->Initialize();
                    g_namedObjectQueryRegistry->RegisterNamedQuery(query, name);
                }
                currentObjectNumber = group;
            }
            currentText = name;
        }
        return nullptr;
    }

    if (stricmp(element.name, "obj") != 0)
    {
        return nullptr;
    }

    unsigned int number;
    for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
    {
        if (cursor.Take("num"))
            number = ToInteger(UnescapeXmlText(cursor.TakenValue()));
    }
    auto found = pendingObjects.find(number);
    CVXMapObj* object = found == pendingObjects.end() ? nullptr : found->second;
    CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(CastObject(object, g_scriptObjClassName));
    if (!currentObjectNumber || !scriptObject)
    {
        return nullptr;
    }

    if (!g_editorMode && CastObject(currentObjectNumber, g_namedObjQueryClassName) &&
        (scriptObject->dwFlags & kTemplateObjectFlag))
    {
        CVXGroupQuery* group;
        if (g_templateNamedObjectQueryRegistry->ResolveActiveName(&group, currentText))
        {
            CVXNamedObjQuery* query = new CVXNamedObjQuery;
            group = query;
            query->Initialize();
            g_templateNamedObjectQueryRegistry->RegisterNamedQuery(query, currentText);
        }
        group->AddObject(scriptObject);
    }
    else
    {
        currentObjectNumber->AddObject(scriptObject);
    }
    return nullptr;
}

const char* MapFileCodec::EndTag(unsigned int context, void* element)
{
    XmlElement* tag = static_cast<XmlElement*>(element);
    if (_stricmp(tag->name, "group") == 0)
    {
        currentObjectNumber = nullptr;
    }
    return nullptr;
}

const char* LoadCurrentMap(MapLoadParameters* parameters, int loadObjects, int initialize)
{
    if (g_world)
    {
        g_world->ClearThreads();
        delete g_world;
    }

    g_world = new World(parameters->width, parameters->height);
    if (initialize)
    {
        const char* initializationError = g_world->LoadConversationsAndTransitionMasks();
        if (initializationError)
            return initializationError;
    }

    MapFileCodec codec(g_world);
    codec.LoadMapGrids("CurrentMap/terrain");
    if (loadObjects)
    {
        codec.map->DestroyAllSpatialObjects();
        codec.pendingObjects.clear();

        const char* parseError;
        {
            XmlParseContext parser(&codec, g_memoryPointerPool, 0);
            parseError = static_cast<const char*>(parser.ParseFile("CurrentMap/map.obj.xml", MapObjectXmlBufferCapacity));
            codec.pendingObjects.clear();
        }
        if (parseError)
            return parseError;
    }
    return g_world->LoadSequences();
}

void LoadCurrentMapAfterXmlParse(
    unsigned int xmlSource, MapLoadParameters* parameters, int loadObjects, int initialize)
{
    if (!parameters->ParseXmlFile(xmlSource))
        LoadCurrentMap(parameters, loadObjects, initialize);
}
