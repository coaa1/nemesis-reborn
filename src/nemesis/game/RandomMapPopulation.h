#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

class CVXMapObj;
class CVXSettlement;
class CVXUnit;
class RandomMapGenerator;
class RandomMapObjectDefinition;
class RandomMapSettlementLibrary;
class Rect32;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Spatial visitor retaining an object mask and queued terrain-incompatible units.
class RandomMapUnitCollector
{
public:
    bool CollectTerrainIncompatibleUnit(CVXUnit* unit);
    ~RandomMapUnitCollector();

    unsigned int objectMask;
    stl::deque<CVXMapObj*> objects;
};

// Callback context referencing the random map generator receiving shipyard classes.
class ShipyardRegistrationContext
{
public:
    void RegisterShipyardClass(stl::string name, ScriptClassDefinition* shipyardClass);

    RandomMapGenerator* generator;
};
#pragma pack(pop)

void __stdcall InitializeIndependentSettlementPopulation(CVXSettlement* settlement);
void CreateRandomMapObject(RandomMapObjectDefinition* definition, int x, int y, int race);
float CalculatePlayerScoreCoefficientOfVariation(const float* scores);
void PlaceNearbySettlementTemplates(Rect32* bounds, RandomMapSettlementLibrary* library);

extern const double kMapBoundsHeightExpansion;
extern int g_settlementShipyardSearchMargin;
extern int g_wolfSetupArgument;
