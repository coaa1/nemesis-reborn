#include "game/RandomMapPopulation.h"

#include "base/Geometry.h"
#include "base/NoiseGenerator.h"
#include "base/Strings.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/Warehouse.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapPlacement.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/SpatialCoverage.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
#pragma intrinsic(sqrt)

#pragma float_control(precise, off)

constexpr unsigned int kSettlementPlacementMask = 0x800000;
constexpr unsigned int kScriptObjectFlag = 0x400000;
constexpr int kTownHallIndependentPopulation = 5;
constexpr int kMinimumVillagePopulation = 10;
constexpr int kPercentScale = 100;
constexpr int kPlayerScoreCount = 8;
constexpr int kUninitializedSearchMargin = -1;
constexpr int kFootprintInitialMinimum = 32000;
constexpr int kFootprintInitialMaximum = -1;
constexpr int kCoverageRestrictedFlightHeight = -15000000;
constexpr unsigned char kWaterTerrain = 13;

constexpr int kPopulationPlayerIndex = 14;
constexpr unsigned int kUnitObjectFlag = 0x400000;
constexpr int kDirectionComponentRange = 31;
constexpr int kDirectionComponentCenter = 15;
}

bool RandomMapUnitCollector::CollectTerrainIncompatibleUnit(CVXUnit* unit)
{
    World* world = g_world;
    unsigned int x = static_cast<unsigned int>(unit->position.x);
    unsigned int y = static_cast<unsigned int>(unit->position.y);
    const SpatialBitGrid& coverage = world->coverageGrid;
    unsigned int coverageWord = coverage.words[(y >> 4) * coverage.wordsPerRow + (x >> 9)];
    if (((coverageWord >> ((x >> 4) & 31)) & 1) &&
        unit->definition->initialFlightHeight == kCoverageRestrictedFlightHeight)
    {
        objects.push_back(unit);
        return true;
    }
    if (unit->definition->usesWaterApproach)
    {
        const PackedGrid64x8& terrain = world->terrainView->terrainGrid;
        unsigned int terrainWord = terrain.data[(y >> 6) * terrain.rowStrideWords + (x >> 8)];
        unsigned char terrainType = static_cast<unsigned char>(terrainWord >> (((x >> 6) & 3) * 8));
        if (terrainType != kWaterTerrain)
            objects.push_back(unit);
    }
    return true;
}

RandomMapUnitCollector::~RandomMapUnitCollector()
{
    for (CVXMapObj* object : objects)
    {
        CVXScriptObj* scriptObject = object && (object->dwFlags & kScriptObjectFlag)
            ? static_cast<CVXScriptObj*>(object) : nullptr;
        scriptObject->Destroy();
    }
}

void __stdcall InitializeIndependentSettlementPopulation(CVXSettlement* settlement)
{
    CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    ScriptClassDefinition* definition = centralBuilding->definition;
    if (definition->IsDerivedFromName("BaseTownhall"))
    {
        settlement->maxPopulation /= 2;
        settlement->population = kTownHallIndependentPopulation;
        static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId))->cur_gold = 0;
        static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId))->cur_food = 0;
        return;
    }
    if (definition->IsDerivedFromName("BaseVillage"))
    {
        int percentage;
        g_gameplayConfiguration->ReadInteger("GamePlay", "IndependentVillagePop", &percentage);
        int scaledPopulation = static_cast<int>(
            static_cast<unsigned int>(settlement->maxPopulation) * static_cast<unsigned int>(percentage));
        settlement->population = stl::max(scaledPopulation / kPercentScale, kMinimumVillagePopulation);
    }
}

void CreateRandomMapObject(RandomMapObjectDefinition* definition, int x, int y, int race)
{
    stl::string className = definition->objectClassName;
    for (const RandomMapRaceClass& raceClass : definition->raceClasses)
    {
        if (raceClass.race == race)
        {
            className = raceClass.className;
        }
    }

    CVXMapObj* object = nullptr;
    if (g_objectClassRegistry->CreateObjectByName(className.c_str(), &object))
    {
        return;
    }

    if (object)
    {
        auto* scriptObject = static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName));
        if (scriptObject)
        {
            scriptObject->SetPlayer(kPopulationPlayerIndex);
        }
    }

    const stl::string objectClassName = object->GetSelectionClass()->className;
    if (objectClassName == "Wolf")
    {
        static_cast<CVXUnit*>(object)->AddExperience(g_wolfSetupArgument, 1);
    }

    Point32 position(x, y);
    object->SetPosition(&position, 0, 0);
    if (!object || !(object->dwFlags & kUnitObjectFlag) || object->position.x < 0)
    {
        return;
    }

    RegisterUnitWithAI(static_cast<CVXUnit*>(object));
    const int directionY = g_game->randomGenerators[0].NextInt(0, kDirectionComponentRange - 1);
    if (g_logRandomValues)
    {
        FormatSharedString("Rnd(%d) = %d\n", kDirectionComponentRange, directionY);
    }

    const int directionX = g_game->randomGenerators[0].NextInt(0, kDirectionComponentRange - 1);
    if (g_logRandomValues)
    {
        FormatSharedString("Rnd(%d) = %d\n", kDirectionComponentRange, directionX);
    }

    object->SetDirection(directionX - kDirectionComponentCenter, directionY - kDirectionComponentCenter);
}

float CalculatePlayerScoreCoefficientOfVariation(const float* scores)
{
    float sum = kZeroFloat;
    int count = 0;
    for (int player = 0; player < kPlayerScoreCount; ++player)
    {
        if (scores[player] >= kZeroFloat)
        {
            sum += scores[player];
            ++count;
        }
    }
    float sampleCount = static_cast<float>(count);
    float mean = sum / sampleCount;
    float squaredDeviations = kZeroFloat;
    for (int player = 0; player < kPlayerScoreCount; ++player)
    {
        if (scores[player] >= kZeroFloat)
        {
            float deviation = scores[player] - mean;
            squaredDeviations += deviation * deviation;
        }
    }
    return sqrt(squaredDeviations / sampleCount) / mean;
}

void ShipyardRegistrationContext::RegisterShipyardClass(stl::string name, ScriptClassDefinition* shipyardClass)
{
    if (!shipyardClass->IsDerivedFromName("BaseShipyard"))
        return;

    if (name[0] == 'R')
    {
        generator->romanShipyardClasses.push_back(shipyardClass);
        FormatSharedString("Roman shipyard: %s\n", name.c_str());
    }
    else if (name[0] == 'G')
    {
        generator->gaulShipyardClasses.push_back(shipyardClass);
        FormatSharedString("Gaul shipyard: %s\n", name.c_str());
    }
}

void PlaceNearbySettlementTemplates(Rect32* bounds, RandomMapSettlementLibrary* library)
{
    SettlementTemplatePlacementContext context = {kSettlementPlacementMask, library, 0};
    if (g_settlementShipyardSearchMargin == kUninitializedSearchMargin)
    {
        for (unsigned int templateIndex = 0; templateIndex < library->templates.size(); ++templateIndex)
        {
            const RandomMapSettlementTemplate& settlementTemplate = library->templates[templateIndex];
            if (settlementTemplate.objectPlacementCount == 0)
                continue;

            Rect32 combined(kFootprintInitialMinimum, kFootprintInitialMinimum,
                            kFootprintInitialMaximum, kFootprintInitialMaximum);
            for (int index = settlementTemplate.firstObjectPlacement;
                 index < settlementTemplate.firstObjectPlacement + settlementTemplate.objectPlacementCount; ++index)
            {
                const SettlementBuffer& placement = library->objectPlacements[index];
                CVXSCRegistry* registry = g_objectClassRegistry;
                auto entry = registry->classes.find(stl::string(placement.className.c_str()));
                if (entry == registry->classes.end())
                    continue;

                ScriptClassDefinition* definition = entry->second;
                if (!definition || !definition->GetEntityResource() || !definition->IsDerivedFromName("BaseShipyard"))
                    continue;

                Rect32 footprint = definition->GetEntityResource()->imageBounds;
                footprint.left += placement.position.x;
                footprint.top += placement.position.y;
                footprint.right += placement.position.x;
                footprint.bottom += placement.position.y;
                if (footprint.IsEmpty())
                    continue;

                if (combined.IsEmpty())
                {
                    combined = footprint;
                }
                else
                {
                    combined.left = stl::min(combined.left, footprint.left);
                    combined.top = stl::min(combined.top, footprint.top);
                    combined.right = stl::max(combined.right, footprint.right);
                    combined.bottom = stl::max(combined.bottom, footprint.bottom);
                }
            }
            double width = double(combined.right - combined.left + 1);
            double height = double(combined.bottom - combined.top + 1) * kMapBoundsHeightExpansion;
            int extent = static_cast<int>(width > height ? width : height) / 2;
            if (g_settlementShipyardSearchMargin < extent)
                g_settlementShipyardSearchMargin = extent;
        }
    }
    Rect32 expanded(bounds->left - g_settlementShipyardSearchMargin,
                    bounds->top - g_settlementShipyardSearchMargin,
                    bounds->right + g_settlementShipyardSearchMargin,
                    bounds->bottom + g_settlementShipyardSearchMargin);
    {
        RectangleArea query(expanded);
        g_world->PlaceSettlementTemplatesInRegion(&query, &context);
    }
    if (context.placedAny)
        *bounds = expanded;
}
