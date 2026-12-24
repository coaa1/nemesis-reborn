#include "ui/AmbientSoundController.h"

#include "base/Geometry.h"
#include "base/StandardString.h"
#include "game/Building.h"
#include "game/GameSoundManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "media/DirectMusicPlayer.h"
#include "resource/HandleObject.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/PackedWordGrid.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum EnvironmentType
{
    NoEnvironment = -1,
    ForestEnvironment = 0,
    PlainsEnvironment = 1,
    SeaEnvironment = 2,
    CustomEnvironment = 3
};

const unsigned short InvalidSoundChannel = 0xffff;
const unsigned int AmbientCategory = 2;
const unsigned int EnvironmentalSoundCategory = 8;
const unsigned int AmbientPriority = 700;
const unsigned int EnvironmentalSoundPriority = 800;
const unsigned int FullSoundVolume = 100;
const unsigned int BuildingObjectFlag = 0x800000;
const int DecorEntryCount = 256;
const int SoundChannelCount = 101;
const int SpatialCellSize = 256;
const int SpatialRowCells = 128;
const int TerrainSampleSpacing = 64;
const unsigned char SeaTerrain = 13;
const int ViewportInset = 192;
const int InitialViewportCoordinate = -1024;

bool ContainsForestDecorName(const stl::string& name)
{
    const char* text = name.c_str();
    return strstr(text, "tree") || strstr(text, "Tree") ||
           strstr(text, "bush") || strstr(text, "Bush");
}

const char* SelectAmbientPrefix(int environment, const char* customPrefix)
{
    switch (environment)
    {
    case ForestEnvironment: return "AmbientForest";
    case PlainsEnvironment: return "AmbientPlains";
    case SeaEnvironment: return "AmbientSea";
    case CustomEnvironment: return customPrefix;
    default: return nullptr;
    }
}

const char* SelectEnvironmentalSoundPrefix(int environment, const char* customPrefix)
{
    switch (environment)
    {
    case ForestEnvironment: return "SoundForest";
    case PlainsEnvironment: return "SoundPlains";
    case SeaEnvironment: return "SoundSea";
    case CustomEnvironment: return customPrefix;
    default: return nullptr;
    }
}

int CoordinateDistance(int coordinate, int previousCoordinate)
{
    int distance = static_cast<int>(static_cast<unsigned int>(coordinate) -
                                    static_cast<unsigned int>(previousCoordinate));
    if (distance < 0)
    {
        distance = static_cast<int>(static_cast<unsigned int>(previousCoordinate) -
                                    static_cast<unsigned int>(coordinate));
    }
    return distance;
}

void FindAmbientSources(World& world, RectangleArea& area, AmbientSourceSearch& search)
{
    Rect32 scan;
    area.CopyViewBounds(&scan);
    scan.Intersect(&world.bounds);
    const unsigned int mask = search.objectMask;
    const int firstColumn = scan.left / SpatialCellSize;
    const int lastColumn = scan.right / SpatialCellSize;
    const unsigned int lastRow = scan.bottom / SpatialCellSize;
    const unsigned int firstRow = scan.top / SpatialCellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const int rowY = row * SpatialCellSize;
        Rect32 cellBounds(firstColumn * SpatialCellSize, rowY,
                          (firstColumn + 1) * SpatialCellSize, rowY + SpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialRowCells + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == 1 || overlap == 2)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == 1 && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & mask) && !search.VisitObject(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}
}

void BuildForestDecorFlags()
{
    for (int entry = 0; entry < DecorEntryCount; ++entry)
    {
        g_forestDecorFlags[entry] = ContainsForestDecorName(g_decorNames[entry]) ||
                                    ContainsForestDecorName(g_decorGroups[entry]) ||
                                    ContainsForestDecorName(g_decorSubgroups[entry]);
    }
}

AmbientSoundController::AmbientSoundController()
{
    soundSuffix = new char[1];
    soundSuffix[0] = '\0';
    secondaryEnvironmentType = NoEnvironment;
    primaryEnvironmentType = NoEnvironment;
    classificationPending = 1;
    viewportInitialized = 0;
    customSoundPrefix = nullptr;
    customAmbientPrefix = nullptr;
    enabled = 0;
    environmentalSoundChannelIndex = InvalidSoundChannel;
    ambientChannelIndex = InvalidSoundChannel;
    for (int index = 0; index < SoundChannelCount; ++index)
    {
        DirectMusicPlayer* channel = g_soundManager->channels[index];
        if (!channel)
            continue;
        if (channel->channelId == AmbientCategory)
            ambientChannelIndex = static_cast<unsigned short>(index);
        else if (channel->channelId == EnvironmentalSoundCategory)
            environmentalSoundChannelIndex = static_cast<unsigned short>(index);
    }
}

AmbientSoundController::~AmbientSoundController()
{
    delete[] soundSuffix;
    if (!enabled)
        return;

    const unsigned short ambientChannel = ambientChannelIndex;
    enabled = 0;
    if (ambientChannel != InvalidSoundChannel)
        g_soundManager->StopChannel(ambientChannel);
    const unsigned short environmentalChannel = environmentalSoundChannelIndex;
    if (environmentalChannel != InvalidSoundChannel)
        g_soundManager->StopChannel(environmentalChannel);
}

void AmbientSoundController::SetSoundSuffix(const char* suffix)
{
    delete[] soundSuffix;
    soundSuffix = new char[strlen(suffix) + 1];
    memcpy(soundSuffix, suffix, strlen(suffix) + 1);
}

void AmbientSoundController::ClassifyViewport()
{
    if (!classificationPending)
        return;
    MapView* view = g_mapView;
    if (!view || static_cast<unsigned int>(view->viewport.right) -
                 static_cast<unsigned int>(view->viewport.left) + 1 == 0)
        return;

    Rect32 region;
    view->UnprojectTerrainBounds(&region, view->viewport.left, view->viewport.top,
                                view->viewport.right, view->viewport.bottom);
    World* world = g_world;
    region.left += ViewportInset;
    region.top += ViewportInset;
    region.right -= ViewportInset;
    region.bottom -= ViewportInset;
    region.left = stl::max(region.left, world->bounds.left);
    region.top = stl::max(region.top, world->bounds.top);
    region.right = stl::min(region.right, world->bounds.right);
    region.bottom = stl::min(region.bottom, world->bounds.bottom);

    const unsigned int playerIndex = g_game->currentPlayer->playerIndex;
    int forestSamples = 0;
    int seaSamples = 0;
    int unexploredSamples = 0;
    for (int y = region.top; y < region.bottom; y += TerrainSampleSpacing)
    {
        for (int x = region.left; x < region.right; x += TerrainSampleSpacing)
        {
            Point32 point(x, y);
            const bool explored = world->explorationMap->IsPointExplored(&point, playerIndex);
            world = g_world;
            if (!explored)
            {
                ++unexploredSamples;
                continue;
            }

            const unsigned int row = static_cast<unsigned int>(y) >> 6;
            const unsigned int column = static_cast<unsigned int>(x);
            const PackedGrid64x8& terrain = world->terrainView->terrainGrid;
            const unsigned int terrainWord = terrain.data[terrain.rowStrideWords * row + (column >> 8)];
            seaSamples += static_cast<unsigned char>(terrainWord >> (((column >> 6) & 3) * 8)) == SeaTerrain;
            const PackedGrid64x16& decor = world->decorGrid;
            const unsigned int decorWord = decor.cells[decor.rowStride * row + (column >> 7)];
            forestSamples += g_forestDecorFlags[(decorWord >> (((column >> 6) & 1) * 16)) & 255];
        }
    }

    const int sampleCount = ((region.bottom - region.top + 1) / TerrainSampleSpacing) *
                            ((region.right - region.left + 1) / TerrainSampleSpacing);
    AmbientSourceSearch search;
    search.objectMask = ~0u;
    search.closestDefinition = nullptr;
    search.closestDistanceSquared = -1;
    search.center = Point32((region.right + region.left) / 2, (region.bottom + region.top) / 2);
    {
        RectangleArea area(region);
        FindAmbientSources(*world, area, search);
    }

    if (search.closestDefinition)
    {
        secondaryEnvironmentType = CustomEnvironment;
        primaryEnvironmentType = CustomEnvironment;
        customAmbientPrefix = search.closestDefinition->ambientPrefix.c_str();
        customSoundPrefix = search.closestDefinition->environmentalSoundPrefix.c_str();
    }
    else if (unexploredSamples > sampleCount * 3 / 4)
    {
        secondaryEnvironmentType = NoEnvironment;
        primaryEnvironmentType = NoEnvironment;
    }
    else if (seaSamples > 30)
    {
        secondaryEnvironmentType = SeaEnvironment;
        primaryEnvironmentType = SeaEnvironment;
    }
    else if (forestSamples > 9)
    {
        secondaryEnvironmentType = ForestEnvironment;
        primaryEnvironmentType = ForestEnvironment;
    }
    else if (seaSamples > 15)
    {
        if (seaSamples > forestSamples)
        {
            primaryEnvironmentType = SeaEnvironment;
            secondaryEnvironmentType = forestSamples <= 4 ? PlainsEnvironment : ForestEnvironment;
        }
        else
        {
            primaryEnvironmentType = ForestEnvironment;
            secondaryEnvironmentType = SeaEnvironment;
        }
    }
    else
    {
        secondaryEnvironmentType = PlainsEnvironment;
        classificationPending = 0;
        primaryEnvironmentType = forestSamples <= 4 ? PlainsEnvironment : ForestEnvironment;
        return;
    }
    classificationPending = 0;
}

unsigned char AmbientSourceSearch::VisitObject(CVXMapObj* object)
{
    if (!(object->dwFlags & BuildingObjectFlag))
        return 1;
    if (!object->IsVisibleTo(g_game->currentPlayer))
        return 1;

    ScriptClassDefinition* definition = object->definition;
    if (definition->ambientPrefix.c_str()[0] == '*')
    {
        CVXBuilding* building = static_cast<CVXBuilding*>(object);
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
        if (!settlement)
            return 1;
        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        definition = centralBuilding->definition;
        if (definition->ambientPrefix.c_str()[0] == '*')
            return 1;
    }

    if (definition)
    {
        const unsigned int distanceX = static_cast<unsigned int>(object->position.x) -
                                       static_cast<unsigned int>(center.x);
        const unsigned int distanceY = static_cast<unsigned int>(object->position.y) -
                                       static_cast<unsigned int>(center.y);
        const int distanceSquared = static_cast<int>(distanceX * distanceX + distanceY * distanceY);
        if (closestDistanceSquared == -1 || distanceSquared < closestDistanceSquared)
        {
            closestDistanceSquared = distanceSquared;
            closestDefinition = definition;
        }
    }
    return 1;
}

void AmbientSoundController::UpdateViewport(int x, int y)
{
    classificationPending = 1;
    if ((!enabled || viewportInitialized) &&
        CoordinateDistance(x, viewportX) <= 0 && CoordinateDistance(y, viewportY) <= 0)
        return;

    viewportX = x;
    const int previousPrimary = primaryEnvironmentType;
    const int previousSecondary = secondaryEnvironmentType;
    viewportInitialized = 1;
    const char* previousCustomAmbient = customAmbientPrefix;
    viewportY = y;
    ClassifyViewport();

    if ((previousPrimary != primaryEnvironmentType ||
         (primaryEnvironmentType == CustomEnvironment && customAmbientPrefix != previousCustomAmbient)) && enabled)
    {
        ClassifyViewport();
        if (primaryEnvironmentType == NoEnvironment)
        {
            const unsigned short channel = ambientChannelIndex;
            if (channel != InvalidSoundChannel)
                g_soundManager->StopChannel(channel);
        }
        else
        {
            char name[512];
            sprintf(name, "%s%s", SelectAmbientPrefix(primaryEnvironmentType, customAmbientPrefix), soundSuffix);
            g_soundManager->PlaySound(name, AmbientPriority, AmbientCategory, -1, -1, 0, FullSoundVolume);
        }
    }

    if (previousSecondary != secondaryEnvironmentType ||
        (primaryEnvironmentType == CustomEnvironment && customAmbientPrefix != previousCustomAmbient))
        PlayEnvironmentalSound();
}

void AmbientSoundController::PlayAmbient()
{
    if (!enabled)
        return;
    ClassifyViewport();
    if (primaryEnvironmentType == NoEnvironment)
    {
        const unsigned short channel = ambientChannelIndex;
        if (channel != InvalidSoundChannel)
            g_soundManager->StopChannel(channel);
        return;
    }

    char name[512];
    sprintf(name, "%s%s", SelectAmbientPrefix(primaryEnvironmentType, customAmbientPrefix), soundSuffix);
    g_soundManager->PlaySound(name, AmbientPriority, AmbientCategory, -1, -1, 0, FullSoundVolume);
}

void AmbientSoundController::PlayEnvironmentalSound()
{
    if (!enabled)
        return;
    ClassifyViewport();
    if (secondaryEnvironmentType == NoEnvironment)
    {
        const unsigned short channel = environmentalSoundChannelIndex;
        if (channel != InvalidSoundChannel)
            g_soundManager->StopChannel(channel);
        return;
    }

    const int environment = g_game->randomGenerators[1].NextInt(0, 100) < 50
                          ? primaryEnvironmentType : secondaryEnvironmentType;
    char name[512];
    sprintf(name, "%s%s", SelectEnvironmentalSoundPrefix(environment, customSoundPrefix), soundSuffix);
    g_soundManager->PlaySound(name, EnvironmentalSoundPriority, EnvironmentalSoundCategory, -1, -1, 0, FullSoundVolume);
}

void AmbientSoundController::InitializeViewportOnce()
{
    if (enabled)
        return;
    viewportX = InitialViewportCoordinate;
    enabled = 1;
    viewportY = InitialViewportCoordinate;
    secondaryEnvironmentType = NoEnvironment;
    primaryEnvironmentType = NoEnvironment;
    customSoundPrefix = nullptr;
    customAmbientPrefix = nullptr;
    const int x = g_mapView->viewport.left;
    const int y = g_mapView->viewport.top;
    UpdateViewport(x, y);
}
