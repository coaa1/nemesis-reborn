#include "game/ScriptMap.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "editor/MapEditorGame.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AdventureArea.h"
#include "game/AdventureGame.h"
#include "game/Exploration.h"
#include "game/GlobalAI.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptGaika.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptWaits.h"
#include "game/SimulationCommand.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/EntityShrinker.h"
#include "world/ExplorationMap.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/Pathfinder.h"
#include "world/RandomMapGenerator.h"
#include "world/SmartPathfinderBuilder.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainEditing.h"
#include "world/TerrainPassability.h"
#include "world/TerrainRenderer.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum
{
    PlayerCount = 16,
    LoadStreamMode = 1,
    kTerrainCellCenterOffset = 32,
    kTerrainCellCoordinateShift = 6,
    kTerrainCellsPerWordShift = 2,
    kTerrainCellWithinWordMask = 3,
    kTerrainCellBits = 8,
    kWaterTerrain = 13
};

const int kScriptPlayerCount = 16;
const unsigned int kScriptPointType = 6;
const unsigned char kRandomTerrainSignature[] = "void, str filename";

unsigned int GetScriptPlayerExplorationMask(int playerId)
{
    if (playerId == 0)
        return g_game->firstScriptPlayerExplorationMask;
    return g_game->players[playerId - 1].explorationMask;
}

enum
{
    ScriptStringValueType = 11,
    SpatialCellSize = 256,
    SpatialGridStride = 128,
    UnitObjectFlag = 0x400000,
    SavePollDelay = 500,
    AreaPollDelay = 1000,
    ScriptPlayerCount = 16,
    ExplorationSourceFlagMask = 0xffff,
    GaikaIndexMask = 0xffff,
    PlayerMaskShiftMask = 31,
    PartialRectangleOverlap = 1,
    CompleteRectangleOverlap = 2
};

void RebuildObjectExploration(World& world, RectangleArea& area, ExplorationSourceVisitor& visitor)
{
    Rect32 scan = area.bounds;
    scan.Intersect(&world.bounds);
    const int firstColumn = scan.left / SpatialCellSize;
    const int columnCount = scan.right / SpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = scan.bottom / SpatialCellSize;
    for (unsigned int row = scan.top / SpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * SpatialCellSize, row * SpatialCellSize,
                          (firstColumn + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialGridStride + firstColumn + column];
            if (cell.objectFlags & visitor.objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialRectangleOverlap || overlap == CompleteRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialRectangleOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & visitor.objectMask) && !visitor.AddObjectExploration(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

CVXArea* FindExplorationArea(const char* name)
{
    CVXGroupQuery* query = nullptr;
    if (g_namedObjectQueryRegistry->ResolveActiveName(&query, stl::string(name)))
        return nullptr;
    ScriptObjectList* objects = query->GetResults();
    stl::deque<unsigned short>::iterator first = objects->objectIds.begin();
    stl::advance(first, 0);
    return static_cast<CVXArea*>(ResolveHandle(*first));
}

enum
{
    SpringSeason = 1,
    AutumnSeason = 2,
    WinterSeason = 3,
    MapChangeYieldDelay = 2500,
    MapPollYieldDelay = 1,
    TerrainCellShift = 4,
    TerrainWordShift = 9,
    TerrainWordBitMask = 31
};

bool IsMapPositionPassable(unsigned int x, unsigned int y)
{
    const Rect32& bounds = g_world->bounds;
    if (static_cast<int>(x) < bounds.left || static_cast<int>(x) > bounds.right ||
        static_cast<int>(y) < bounds.top || static_cast<int>(y) > bounds.bottom)
    {
        return false;
    }

    const SpatialBitGrid& grid = g_world->coverageGrid;
    unsigned int word = grid.words[(y >> TerrainCellShift) * grid.wordsPerRow + (x >> TerrainWordShift)];
    return ((word >> ((x >> TerrainCellShift) & TerrainWordBitMask)) & 1) == 0;
}

Logger* GetMapScriptLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

struct ScriptCleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

// Hands the string to the interpreter, which releases it when nobody pops it.
void PushScriptString(ScriptStack& stack, ScriptString* string)
{
    stack.Push(string);
    const unsigned char* previous = g_scriptVM->lastCleanupRecord;
    ScriptCleanupRecord record;
    record.distanceToPrevious = previous ? static_cast<unsigned short>(stack.top - previous) : 0;
    record.valueType = ScriptStringValueType;
    stack.Push(record);
    g_scriptVM->lastCleanupRecord = stack.top - sizeof(ScriptCleanupRecord);
}

// The library's string + text: the text is measured once, before the result is reserved.
stl::string AppendText(const stl::string& left, const char* right)
{
    const size_t length = strlen(right);
    stl::string result(stl::reserve_capacity, left.size() + length);
    result.append(left);
    result.append(right, right + length);
    return stl::string(result);
}

void RequestAdventureSave(const char* adventureName)
{
    const stl::string path = AppendText(g_currentProfile->directory + kDirectorySlashSuffix, adventureName) + kAdventureFileSuffix;
    strcpy(g_adventureSavePath, path.c_str());
    RequestSaveGame(path);
    *g_scriptYieldDelay = SavePollDelay;
}

static_assert(sizeof(ScriptObjectReference) == 6, "Script object references must remain packed.");

const int TerrainCellSize = 64;
const unsigned int CoverageCellSize = 16;
const unsigned int TerrainScriptUnitObjectFlag = 0x400000;
const int IdleUnitPollInterval = 1000;

CVXUnit* ResolveIdleAreaUnit(unsigned short handle)
{
    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(handle));
    return unit && (unit->dwFlags & TerrainScriptUnitObjectFlag) ? unit : nullptr;
}

enum
{
    TerrainHeightCellSize = 32,
    DecorCellSize = 64,
    PackedCoordinateMask = 0x03ffffff,
    TerrainHeightMask = 0xff,
    DecorValueMask = 0xffff,
    MaximumAmbientLight = 16
};
}

int Script_GetTerrainHeight(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    const Rect32& bounds = g_world->bounds;
    if (position.x < bounds.left)
        position.x = bounds.left;
    if (position.x > bounds.right)
        position.x = bounds.right;
    if (position.y < bounds.top)
        position.y = bounds.top;
    if (position.y > bounds.bottom)
        position.y = bounds.bottom;
    stack.Push(g_world->SampleHeight(&position));
    return 0;
}

int Script_GetVecByDir(ScriptStack& stack)
{
    int distance = stack.Pop<int>();
    Point32 direction = stack.Pop<Point32>();
    unsigned int x = static_cast<unsigned int>(direction.x);
    unsigned int y = static_cast<unsigned int>(direction.y);
    unsigned int squaredLength = x * x + y * y;
    int length = static_cast<int>(IntegerSquareRoot(squaredLength));
    Point32 scaled = {0, 0};
    if (length != 0)
    {
        scaled.x = static_cast<int>(x * static_cast<unsigned int>(distance)) / length;
        scaled.y = static_cast<int>(y * static_cast<unsigned int>(distance)) / length;
    }
    stack.Push(scaled);
    return 0;
}

int Script_GetAngleByDir(ScriptStack& stack)
{
    Point32 direction = stack.Pop<Point32>();
    unsigned int x = static_cast<unsigned int>(direction.x);
    unsigned int y = static_cast<unsigned int>(direction.y);
    double length = sqrt(static_cast<double>(static_cast<int>(x * x + y * y)));
    if (!(length >= kVectorNearZeroTolerance))
    {
        stack.Push<int>(0);
        return 0;
    }
    int absoluteY = direction.y < 0 ? static_cast<int>(0u - y) : direction.y;
    double angle = asin(static_cast<double>(absoluteY) / length);
    if (direction.x >= 0)
    {
        if (direction.y < 0)
            angle = kVectorAngleFullTurnRadians - angle;
    }
    else
    {
        if (direction.y >= 0)
            angle = -angle;
        angle += kVectorAngleHalfTurnRadians;
    }
    stack.Push<int>(static_cast<int>(angle * kVectorAngleDegreesPerRadian));
    return 0;
}

int Script_GetDirByAngle(ScriptStack& stack)
{
    int degrees = stack.Pop<int>();
    double radians = degrees * kDirectionRadiansPerDegree;
    Point32 direction = {
        static_cast<int>(cos(radians) * kPercentageFullScale),
        static_cast<int>(sin(radians) * kPercentageFullScale)
    };
    stack.Push(direction);
    return 0;
}

int Script_MapSize(ScriptStack& stack)
{
    stack.Push(g_world->bounds.right);
    return 0;
}

int Script_OnLeft(ScriptStack& stack)
{
    Point32 second = stack.Pop<Point32>();
    Point32 first = stack.Pop<Point32>();
    unsigned int rightProduct = static_cast<unsigned int>(second.y) * static_cast<unsigned int>(first.x);
    unsigned int leftProduct = static_cast<unsigned int>(first.y) * static_cast<unsigned int>(second.x);
    stack.Push<bool>(static_cast<int>(leftProduct - rightProduct) > 0);
    return 0;
}

int Script_NothingToDo(ScriptStack& stack)
{
    return 0;
}

int Script_IsPointInWater(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    unsigned int x = static_cast<unsigned int>(position.x) + kTerrainCellCenterOffset;
    unsigned int y = static_cast<unsigned int>(position.y) + kTerrainCellCenterOffset;
    const Rect32& bounds = g_world->bounds;
    bool inWater = false;
    if (static_cast<int>(x) >= bounds.left && static_cast<int>(x) <= bounds.right &&
        static_cast<int>(y) >= bounds.top && static_cast<int>(y) <= bounds.bottom)
    {
        const PackedGrid64x8& terrain = g_world->terrainView->terrainGrid;
        unsigned int column = x >> kTerrainCellCoordinateShift;
        unsigned int row = y >> kTerrainCellCoordinateShift;
        unsigned int index = row * terrain.rowStrideWords + (column >> kTerrainCellsPerWordShift);
        unsigned int shift = (column & kTerrainCellWithinWordMask) * kTerrainCellBits;
        inWater = static_cast<unsigned char>(terrain.data[index] >> shift) == kWaterTerrain;
    }
    stack.Push(inWater);
    return 0;
}

int Script_GetMapSize(ScriptStack& stack)
{
    const Rect32& bounds = g_world->bounds;
    // The destination can alias the bounds, so write the width before reading the height.
    stack.Push<int>(bounds.right - bounds.left + 1);
    int width = stack.Pop<int>();
    int height = g_world->bounds.bottom - g_world->bounds.top + 1;
    stack.Push(Point32{width, height});
    return 0;
}

int Script_RandomTerrain2(ScriptStack& stack)
{
    ScriptString* filename = stack.PopString();
    if (GenerateRandomMapFromString(filename->text, &g_world) != 0)
        PrintConsoleFormatted(g_game->console, "Error generating map with settings from '%s'.", filename->text);
    g_mapView->RedrawMap();
    ReleaseScriptString(filename);
    return 0;
}

int RegisterMapScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(&Script_GetMapSize), "GetMapSize", kScriptPointType, 0);
    registry->RegisterFunctionFromSignature(reinterpret_cast<unsigned int>(&Script_RandomTerrain2), "_RandomTerrain2",
        kRandomTerrainSignature);
    return 0;
}

int Script_ExploreCircle(ScriptStack& stack)
{
    int radius = stack.Pop<int>();
    Point32 center = stack.Pop<Point32>();
    int playerId = stack.Pop<int>();
    if (playerId >= 0 && playerId < kScriptPlayerCount)
    {
        unsigned int mask = GetScriptPlayerExplorationMask(playerId);
        g_world->explorationMap->ExploreCircle(center.x, center.y, radius, mask);
    }
    return 0;
}

int Script_ExploreArea(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    const int playerId = stack.Pop<int>();
    CVXArea* area = FindExplorationArea(name->text);
    if (!area)
    {
        ReportScriptError("Could not find area named '%s' in function 'ExploreArea'. Check the spelling.", name->text);
    }
    else if (playerId >= 0 && playerId < ScriptPlayerCount)
    {
        const unsigned int playerMask = playerId == 0 ? g_game->firstScriptPlayerExplorationMask
                                                     : g_game->players[playerId - 1].explorationMask;
        Rect32 boundsStorage;
        Point32 centerStorage;
        Point32 positionStorage;
        const Rect32* bounds = area->GetBounds(&boundsStorage);
        const Point32* center = area->GetCenter(&centerStorage);
        const int radius = static_cast<int>(static_cast<unsigned int>(bounds->bottom) -
                                            static_cast<unsigned int>(center->y));
        const Point32* position = area->GetCenter(&positionStorage);
        g_world->explorationMap->ExploreCircle(position->x, position->y, radius, playerMask);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_GetMapRect(ScriptStack& stack)
{
    stack.Push(g_world->bounds);
    return 0;
}

int Script_MapName(ScriptStack& stack, ...)
{
    PushScriptString(stack, CreateScriptString(g_game->mapName.c_str()));
    return 0;
}

int Script_ChangeMap(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool execute = arguments.Pop<bool>();
    ScriptString* entry = arguments.PopString();
    ScriptString* map = arguments.PopString();

    if (execute)
    {
        if (!g_game->savedGameActionsEnabled)
        {
            ReportScriptError("ChangeMap: Maps can be changed only in adventure mode");
        }
        else
        {
            CVXGameAdv* adventure = g_game
                ? static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName)) : 0;
            stl::string path;
            for (const auto& mapEntry : g_game->mapNames)
            {
                if (mapEntry.second == stl::string(map->text))
                {
                    path = mapEntry.first;
                    adventure->StoreTransferTextAndRequestMap(&path, stl::string(entry->text));
                    *g_scriptYieldDelay = MapChangeYieldDelay;
                    return 1;
                }
            }

            ReportScriptError("ChangeMap: No map is named %s", map->text);
            if (GetMapScriptLogger()->reportInvalidThread)
            {
                LogFormatted(GetMapScriptLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(
                    GetMapScriptLogger(), "\nMap %s not found, dumping all maps:\n", map->text);
            }

            for (const auto& mapEntry : g_game->mapNames)
            {
                if (GetMapScriptLogger()->reportInvalidThread)
                {
                    LogFormatted(GetMapScriptLogger(), "\r\n ");
                    LogFormattedWithContinuationPrefix(
                        GetMapScriptLogger(), "\t%s->%s\n", mapEntry.first.c_str(), mapEntry.second.c_str());
                }
            }
        }
    }

    ReleaseScriptString(entry);
    ReleaseScriptString(map);
    stack = arguments;
    return 0;
}

int Script_IsPassable(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    stack.Push(IsMapPositionPassable(static_cast<unsigned int>(position.x), static_cast<unsigned int>(position.y)));
    return 0;
}

int Script_IsPassable3x3(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    for (int dy = -1; dy <= 1; ++dy)
    {
        unsigned int y = static_cast<unsigned int>(position.y) + dy;
        unsigned int x = static_cast<unsigned int>(position.x) - 1;
        for (int dx = -1; dx <= 1; ++dx, ++x)
        {
            if (!IsMapPositionPassable(x, y))
            {
                stack.Push(false);
                return 0;
            }
        }
    }
    stack.Push(true);
    return 0;
}

int Script_SetNextSeason(ScriptStack& stack)
{
    ScriptString* season = stack.PopString();
    if (_stricmp(season->text, "winter") == 0)
    {
        g_game->SetNextSeason(WinterSeason);
    }
    else if (_stricmp(season->text, "autumn") == 0)
    {
        g_game->SetNextSeason(AutumnSeason);
    }
    else if (_stricmp(season->text, "spring") == 0)
    {
        g_game->SetNextSeason(SpringSeason);
    }
    ReleaseScriptString(season);
    return 0;
}

int Script_SaveAdventure(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    const bool save = arguments.Pop<unsigned char>() != 0;
    ScriptString* name = arguments.PopString();
    if (!g_game->savedGameActionsEnabled)
    {
        ReportScriptError("SaveAdventure called in a non-adventure game!");
        ReleaseScriptString(name);
        stack = arguments;
        return 0;
    }
    if (save)
    {
        RequestAdventureSave(name->text);
        return 1;
    }
    if (g_saveGameRequested)
    {
        // The script calls again until the save is finished, so its arguments stay on the stack.
        *g_scriptYieldDelay = SavePollDelay;
        return 1;
    }
    ReleaseScriptString(name);
    stack = arguments;
    return 0;
}

int Script_WaitForMapChange(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    bool initialize = arguments.Pop<bool>();
    int* savedMap = arguments.PopStorage<int>();
    if (!g_game->savedGameActionsEnabled)
    {
        ReportScriptError("WaitForMapChange called in a non-adventure game!");
        stack = arguments;
        return 0;
    }

    CVXGameAdv* adventure = g_game
        ? static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName)) : 0;
    if (adventure)
    {
        if (initialize)
        {
            *savedMap = adventure->mapChangeMarker;
        }
        if (*savedMap == adventure->mapChangeMarker)
        {
            *g_scriptYieldDelay = MapPollYieldDelay;
            return 1;
        }
    }
    stack = arguments;
    return 0;
}

int Script_RecreateExploration(ScriptStack& stack)
{
    if (!g_world)
        return 0;

    delete g_world->explorationMap;
    g_world->explorationMap = nullptr;
    g_world->explorationMap = new ExplorationMap(g_world->bounds.right - g_world->bounds.left + 1);
    g_world->explorationMap->InitializeThreads();

    ExplorationSourceVisitor visitor;
    visitor.objectMask = g_game->currentPlayer->visibilityMask & ExplorationSourceFlagMask;
    const int playerIndex = static_cast<int>(stl::distance(g_game->players, g_game->currentPlayer));
    visitor.playerMask = 1u << (playerIndex & PlayerMaskShiftMask);
    {
        RectangleArea area(g_world->bounds);
        RebuildObjectExploration(*g_world, area, visitor);
    }
    g_zoomMap->RefreshMapIcons();
    g_zoomMap->Invalidate();
    return 0;
}

int Script_point_GetGAIKA(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    const unsigned int region = g_globalAI ? CVXGlobalAI::GetGaikaAtPosition(point.x, point.y) : 0;
    stack.Push<unsigned int>(region & GaikaIndexMask);
    return 0;
}

int Script_point_ClampToMap(ScriptStack& stack)
{
    Point32 point = stack.Pop<Point32>();
    if (g_world)
    {
        const int maxX = static_cast<int>(static_cast<unsigned int>(g_world->bounds.right) - 1);
        const int maxY = static_cast<int>(static_cast<unsigned int>(g_world->bounds.bottom) - 1);
        if (point.x < 0)
            point.x = 0;
        else if (point.x > maxX)
            point.x = maxX;
        if (point.y < 0)
            point.y = 0;
        else if (point.y > maxY)
            point.y = maxY;
    }
    stack.Push(point);
    return 0;
}

int Script_WaitUnitsInArea(ScriptStack& stack)
{
    const ScriptStack suspendedStack = stack;
    stack.Pop<unsigned char>();
    int* remaining = stack.PopStorage<int>();
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query || !name)
    {
        ReportScriptError(!query ? "WaitUnitsInArea called for invalid query" :
                                  "WaitUnitsInArea called with invalid ot empty area name");
        ReleaseScriptString(name);
        if (query)
            query->Release();
        stack.Push<unsigned char>(1);
        return 0;
    }

    CVXArea* area = GetAreaByName(stl::string(name->text));
    bool wait = false;
    if (area)
    {
        ScriptObjectList* units = query->GetResults();
        wait = units->objectIds.empty();
        for (unsigned short handle : units->objectIds)
        {
            CVXMapObj* unit = static_cast<CVXMapObj*>(ResolveHandle(handle));
            if (unit && (unit->dwFlags & UnitObjectFlag) &&
                !static_cast<CVXAdvArea*>(area)->ContainsObject(unit, 0, nullptr))
            {
                wait = true;
                break;
            }
        }
    }
    if (wait)
    {
        int delay = *remaining;
        if (delay < 0)
        {
            delay = AreaPollDelay;
        }
        else
        {
            if (delay > AreaPollDelay)
                delay = AreaPollDelay;
            *remaining -= delay;
            if (*remaining < 0)
            {
                delay += *remaining;
                *remaining = 0;
            }
            if (delay <= 0)
            {
                ReleaseScriptString(name);
                query->Release();
                stack.Push<unsigned char>(0);
                return 0;
            }
        }
        *g_scriptYieldDelay = delay;
        stack = suspendedStack;
        return 1;
    }
    ReleaseScriptString(name);
    query->Release();
    stack.Push<unsigned char>(1);
    return 0;
}

int Script_WaitIdleUnitsInArea(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    stack.PopStorage<unsigned char>();
    int* remainingTime = stack.PopStorage<int>();
    ScriptString* areaName = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("WaitIdleUnitsInArea called for invalid query");
        ReleaseScriptString(areaName);
        stack.Push<bool>(true);
        return 0;
    }

    const char* areaText = areaName->text;
    CVXAdvArea* area = static_cast<CVXAdvArea*>(
        GetAreaByName(stl::string(areaText, areaText + strlen(areaText))));
    if (area)
    {
        ScriptObjectList* objects = query->GetResults();
        ScriptObjectList* units = area->FilterObjects(objects, 0);
        auto current = units->objectIds.begin();
        for (; current != units->objectIds.end(); ++current)
        {
            CVXUnit* unit = ResolveIdleAreaUnit(*current);
            if (strcmp(unit->method.c_str(), "idle") != 0)
            {
                break;
            }
        }

        if (current != units->objectIds.end() || units->objectIds.size() == 0)
        {
            int delay = IdleUnitPollInterval;
            if (*remainingTime >= 0)
            {
                delay = stl::min(*remainingTime, IdleUnitPollInterval);
                *remainingTime -= delay;
                if (*remainingTime < 0)
                {
                    delay += *remainingTime;
                    *remainingTime = 0;
                }
                if (delay <= 0)
                {
                    ReleaseScriptString(areaName);
                    query->Release();
                    stack.Push<bool>(false);
                    return 0;
                }
            }

            *g_scriptYieldDelay = delay;
            stack = suspendedStack;
            return 1;
        }
    }

    ReleaseScriptString(areaName);
    query->Release();
    stack.Push<bool>(true);
    return 0;
}

int Script_ShrinkEntities(ScriptStack& stack)
{
    ShrinkEntities();
    return 0;
}

int Script_BuildSPF(ScriptStack& stack)
{
    BeginSmartPathfinderBuild();
    return 0;
}

int Script_BuildRLEMMap(ScriptStack& stack)
{
    BuildRLEMemoryMap();
    return 0;
}

int Script_ConvTerrains(ScriptStack& stack)
{
    static const unsigned int terrainConversion[16] =
    {
        0, 1, 2, 3, 4, 4, 6, 7, 8, 5, 10, 11, 12, 13, 14, 15
    };
    unsigned int worldY = 0;
    for (int row = 0; row < (g_world->bounds.bottom - g_world->bounds.top + 1) / TerrainCellSize;
         ++row, worldY += TerrainCellSize)
    {
        unsigned int worldX = 0;
        for (int column = 0;
             column < (g_world->bounds.right - g_world->bounds.left + 1) / TerrainCellSize;
             ++column, worldX += TerrainCellSize)
        {
            PackedGrid64x8& grid = g_world->terrainView->terrainGrid;
            unsigned int& word = grid.data[grid.rowStrideWords * (worldY >> 6) + (worldX >> 8)];
            unsigned int shift = ((worldX >> 6) & 3) * 8;
            unsigned int terrain = terrainConversion[(word >> shift) & 0xff];
            word = (word & ~(0xffu << shift)) | (terrain << shift);
        }
    }
    return 0;
}

int Script_MakePassable(ScriptStack& stack)
{
    if (g_world->coverageGrid.height - CoverageCellSize <= CoverageCellSize)
    {
        return 0;
    }

    for (unsigned int y = CoverageCellSize; y < g_world->coverageGrid.height - CoverageCellSize;
         y += CoverageCellSize)
    {
        for (unsigned int x = CoverageCellSize; x < g_world->coverageGrid.width - CoverageCellSize;
             x += CoverageCellSize)
        {
            SpatialBitGrid& grid = g_world->coverageGrid;
            unsigned int index = grid.wordsPerRow * (y >> 4) + (x >> 9);
            grid.words[index] &= ~(1u << ((x >> 4) & 31u));
        }
    }
    return 0;
}

int Script_ToggleFog(ScriptStack& stack)
{
    CVXCmdToggleFog* command = new CVXCmdToggleFog;
    command->Submit(g_game->currentPlayer);
    g_game->EnqueueLocalCommand(command);
    return 0;
}

int Script_SetFog(ScriptStack& stack)
{
    unsigned char fog = stack.Pop<unsigned char>();
    CVXCmdSetFog* command = new CVXCmdSetFog;
    command->Submit(g_game->currentPlayer);
    command->fogEnabled = fog;
    g_game->EnqueueLocalCommand(command);
    return 0;
}

int Script_ExploreAll(ScriptStack& stack)
{
    g_world->explorationMap->ExploreAll();
    return 0;
}

int Script_ExportTerrain(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    const char* filename = name->text[0] ? name->text : "exported.map.terrain.grid";
    {
        MapFileCodec exporter(g_world);
        exporter.ExportCoarseTerrainGrid(filename);
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Conv(ScriptStack& stack)
{
    ConversationWindow* conversation = new ConversationWindow(1, 1);
    conversation->InitializeConversation("test");
    return 0;
}

int Script_RemoveDecors(ScriptStack& stack)
{
    PackedGrid64x16& decor = g_world->decorGrid;
    const unsigned int packedSize = ((decor.height & 0x0fffffffu) >> 2) * decor.width;
    FillMemory(decor.cells, 0, packedSize >> 9);
    g_mapView->RedrawMap();
    return 0;
}

int Script_PFPersist(ScriptStack& stack)
{
    if (stack.Pop<unsigned char>() != 0)
    {
        CVXPersistStreamSave stream;
        stream.Open("pfsave.sav");
        g_referencePathfinder->Persist(&stream);
        stream.Close();
    }
    else
    {
        CVXPersistStreamLoad stream;
        stream.Open("pfsave.sav");
        g_referencePathfinder->Persist(&stream);
        stream.Close();
    }
    return 0;
}

int Script_FlatTerrain(ScriptStack& stack)
{
    World* world = g_world;
    for (unsigned int x = 0; static_cast<int>(x) < world->bounds.right; x += TerrainHeightCellSize)
    {
        const unsigned int shift = ((x >> 5) & 3) * 8;
        const unsigned int mask = ~(TerrainHeightMask << shift);
        for (unsigned int y = 0; static_cast<int>(y) < world->bounds.bottom; y += TerrainHeightCellSize)
        {
            PackedGrid32x8& heights = world->terrainView->heightGrid;
            const unsigned int index = (y >> 5) * heights.rowStrideWords + (x >> 7);
            heights.data[index] &= mask;
            world = g_world;
        }
    }
    UpdateTerrainShadingInRect(&world->terrainView->heightGrid, &world->terrainView->lightingGrid,
                              world->bounds.left, world->bounds.top, world->bounds.right, world->bounds.bottom);
    g_mapView->RedrawMap();
    return 0;
}

int Script_RebuildPass(ScriptStack& stack)
{
    const Rect32& bounds = g_world->bounds;
    RebuildTerrainBlockingInRect(bounds.left, bounds.top, bounds.right, bounds.bottom);
    return 0;
}

int Script_InsDecor(ScriptStack& stack)
{
    const unsigned int decor = stack.Pop<unsigned int>();
    const unsigned int y = stack.Pop<unsigned int>();
    const unsigned int x = stack.Pop<unsigned int>();
    PackedGrid64x16& grid = g_world->decorGrid;
    const unsigned int index = (y & PackedCoordinateMask) * grid.rowStride
                             + ((x & PackedCoordinateMask) >> 1);
    const unsigned int shift = (x & 1u) * 16;
    grid.cells[index] = (grid.cells[index] & ~(DecorValueMask << shift)) | (decor << shift);
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    desktop->InvalidateRect(desktop->bounds, desktop, 0);
    return 0;
}

int Script_DelDecor(ScriptStack& stack)
{
    const unsigned int y = stack.Pop<unsigned int>();
    const unsigned int x = stack.Pop<unsigned int>();
    PackedGrid64x16& grid = g_world->decorGrid;
    const unsigned int index = (y & PackedCoordinateMask) * grid.rowStride
                             + ((x & PackedCoordinateMask) >> 1);
    const unsigned int shift = (x & 1u) * 16;
    grid.cells[index] &= ~(DecorValueMask << shift);
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    desktop->InvalidateRect(desktop->bounds, desktop, 0);
    return 0;
}

int Script_PreLit(ScriptStack& stack)
{
    TerrainView* terrain = g_world->terrainView;
    CalculateTerrainPrelighting(&terrain->heightGrid, &terrain->lightingGrid, 0, 0,
                                terrain->heightGrid.width, terrain->heightGrid.height,
                                MaximumAmbientLight, 2.0, 2.0, 3.0);
    PrintConsoleFormatted(g_game->console, "BuildLight()");
    return 0;
}

int Script_DeepWater(ScriptStack& stack)
{
    stack.Pop<int>();
    stack.Pop<int>();
    stack.Pop<int>();
    PrintConsoleFormatted(g_game->console,
                          "BuildDark() cannot be executed - the source has been commented. Ask Mordred!");
    return 0;
}

int Script_RayOfLight(ScriptStack& stack)
{
    const int lightZ = stack.Pop<int>();
    const int lightY = stack.Pop<int>();
    const int lightX = stack.Pop<int>();
    const int minimum = stack.Pop<int>();
    if (minimum > MaximumAmbientLight)
    {
        PrintConsoleFormatted(g_game->console, "Abe ti me buzikash s tezi parametri maj,a?");
        return 0;
    }
    TerrainView* terrain = g_world->terrainView;
    CalculateTerrainDirectionalLighting(terrain, 0, 0, terrain->heightGrid.width, terrain->heightGrid.height,
                                        minimum, lightX, lightY, lightZ);
    PrintConsoleFormatted(g_game->console, "BuildLight() executed!");
    return 0;
}

int Script_ClearDecors(ScriptStack& stack)
{
    World* world = g_world;
    for (unsigned int y = 0; static_cast<int>(y) < world->bounds.bottom; y += DecorCellSize)
    {
        const unsigned int row = y >> 6;
        for (unsigned int x = 0; static_cast<int>(x) < world->bounds.right; x += DecorCellSize)
        {
            PackedGrid64x16& decor = world->decorGrid;
            const unsigned int index = decor.rowStride * row + (x >> 7);
            const unsigned int shift = ((x >> 6) & 1u) * 16;
            decor.cells[index] &= ~(DecorValueMask << shift);
            world = g_world;
        }
    }
    return 0;
}

int Script_chs(ScriptStack& stack)
{
    ScriptString* season = stack.PopString();
    if (g_editorMode != 0)
    {
        CVXBasicGame* editor = g_game
                              ? static_cast<CVXBasicGame*>(g_game->CastTo(g_cvxBasicGameClassName))
                              : nullptr;
        const int terrainId = ParseSeason(season->text);
        if (terrainId != 0)
            editor->ChangeTerrainSet(terrainId);
    }
    ReleaseScriptString(season);
    return 0;
}

int Script_SetNextSeason_2(ScriptStack& stack)
{
    ScriptString* season = stack.PopString();
    const int seasonId = ParseSeason(season->text);
    g_game->SetNextSeason(seasonId);
    ReleaseScriptString(season);
    return 0;
}

int Script_gmp(ScriptStack& stack)
{
    Point16 position;
    g_keyboardInput->ReadCursorAndDispatchWindow(&position);
    const short* bounds = g_mapViewport->bounds;
    if (position.x < bounds[0] || position.x > bounds[2] ||
        position.y < bounds[1] || position.y > bounds[3])
        return 0;

    position.x = static_cast<short>(position.x - bounds[0]);
    position.y = static_cast<short>(position.y - bounds[1]);
    const Point32 projected = g_mapView->ViewToProjectedMapPoint(position.x, position.y);
    Point32 terrain;
    const Point32* terrainPoint = UnprojectTerrainPoint(&terrain, projected.x, projected.y);
    position.x = static_cast<short>(terrainPoint->x);
    position.y = static_cast<short>(terrainPoint->y);
    PrintConsoleFormatted(g_game->console, "%d,%d", static_cast<int>(position.x), static_cast<int>(position.y));
    return 0;
}

int Script_BlurTerrain(ScriptStack& stack)
{
    BlurTerrain(stack.Pop<int>());

    World* world = g_world;
    UpdateTerrainShadingInRect(&world->terrainView->heightGrid, &world->terrainView->lightingGrid,
        world->bounds.left, world->bounds.top, world->bounds.right, world->bounds.bottom);
    g_mapView->RedrawMap();
    return 0;
}

int Script_ShowFlatTerrain(ScriptStack& stack)
{
    ShowFlatTerrain();

    World* world = g_world;
    UpdateTerrainShadingInRect(&world->terrainView->heightGrid, &world->terrainView->lightingGrid,
        world->bounds.left, world->bounds.top, world->bounds.right, world->bounds.bottom);
    g_mapView->RedrawMap();
    return 0;
}
