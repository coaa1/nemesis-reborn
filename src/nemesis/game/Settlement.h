#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/PlayerState.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"
#include "ui/WorldImageControl.h"
#include "world/MapObject.h"

class CVXBuilding;
class CVXImage;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class CVXSettlement;
class CVXThreadable;
class CVXUnit;
class Circle;
class PlayerData;
class PlayerState;
class Point32;
class RandomMapSettlementLibrary;
class ScriptClassDefinition;
class ScriptObjectList;
struct ThreadRecord;
class WorldImageControl;

#pragma pack(push, 2)
class CVXSettlement : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXSettlement();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void InitializeThreads();
    virtual ThreadRecord* ProduceResources(ThreadRecord* thread);
    virtual ThreadRecord* RepairBuildings(ThreadRecord* thread);
    virtual ThreadRecord* GrowPopulation(ThreadRecord* thread);
    virtual ThreadRecord* ReduceExcessPopulation(ThreadRecord* thread);
    virtual void CreateMapIcon(ThreadRecord* thread);
    virtual void AccumulateLoyalty(ThreadRecord* thread);
    virtual ThreadRecord* UpdateLoyalty(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXSettlement(unsigned int unused, int settlementNumber, int playerIndex, unsigned int kind, int maxPopulation, unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood, unsigned int unusedOption, int population, unsigned int currentGold, unsigned int currentFood, const char* iconName);
    CVXSettlement(unsigned int buildingClass, int playerIndex, ScriptClassDefinition* definition, int maxPopulation, int maxGarrisonUnits, int maxGold, int maxFood, unsigned int unusedOption, int population, int currentFood, int currentGold, stl::string iconName);
    void RemoveBuilding(unsigned short buildingId);
    void AddBuilding(unsigned short buildingId);
    CVXBuilding* FindBuildingByClass(const char* className);
    Point32* GetPosition(Point32* output);
    void DamageRandomGarrisonUnit(int damage);
    bool HasLoan();
    void SetPlayer(int playerId);
    int CanBeCapturedBy(CVXUnit* unit);
    void SetLastAttackTime(unsigned int time);
    unsigned int GetBuildingAttackRate();
    unsigned int GetBuildingAttackCooldown();
    void NotifyUnitAdded(unsigned short unitId);
    void NotifyUnitRemoved(unsigned short unitId);
    void CollectObjects(bool includeUnits, bool includeSurroundingObjects, ScriptClassDefinition* filter, ScriptObjectList* output);
    unsigned int GetPlayerId();
    stl::deque<unsigned short>& GetAreaObjectIds()
    {
        return buildings.objectIds;
    }
    __declspec(property(get=GetAreaObjectIds)) stl::deque<unsigned short> areaObjectIds;
    CVXSettlement()
        : CVXThreadable(0), warehouseId(0xffff), unitHolderId(0xffff), centralBuildingId(0xffff)
    {
    }

    int settlementNumber;
    stl::string firstBuildingClass;
    unsigned int canBeCaptured;
    unsigned int canbeattacked;
    int goldProduction;
    int foodProduction;
    int maxPopulation;
    int population;
    int loyaltyTenths;
    int loyalty;
    unsigned short warehouseId;
    unsigned short unitHolderId;
    ScriptObjectList buildings;
    unsigned short centralBuildingId;
    PlayerState* player;
    unsigned int firsttorepair;
    unsigned int lastAttackTime;
    unsigned int lastexited;
    int exitinterval;
    unsigned int lastcapturequery;
    CVXImage* iconImage;
    WorldImageControl* mapIcon;
    stl::string iconname;
    stl::string name;
    unsigned int deletebuildings;
    int loanDebt;
    int populationDied;
};

// Spatial mask, mutable settlement class filters, and collected script object vector.
class MutableSettlementCollector
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    ScriptClassDefinition* strongholdClass;
    ScriptClassDefinition* villageClass;
    stl::vector<CVXScriptObj*> objects;
};

// Spatial mask, mutable settlement class filters, and existence result.
struct MutableSettlementSearchContext
{

    unsigned int objectMask;
    ScriptClassDefinition* strongholdClass;
    ScriptClassDefinition* villageClass;
    bool found;
};

// Spatial defender search holding object mask, player, result flag, and circle.
class SettlementDefenderSearch
{
public:
    int Visit(CVXMapObj* object);

    unsigned int objectMask;
    PlayerState* player;
    int found;
    Circle searchCircle;
};

// Spatial visitor holding object mask, military class filter, and counter pointer.
class SettlementMilitaryCountVisitor
{
public:
    int Visit(CVXMapObj* object);

    unsigned int objectMask;
    ScriptClassDefinition* militaryClass;
    int* count;
};

// Position of a settlement paired with the race that owns it.
struct SettlementRaceOrigin
{

    Point32 position;
    unsigned int race;
};
#pragma pack(pop)

void* CreateSettlement();
void LoadSettlementConfiguration();
CVXBuilding* GetRandomSettlementBuildingWithPointKind(CVXSettlement* settlement, unsigned char pointKind);
void MarkPlayersWithMutableSettlements(PlayerData* players);
void ReplaceMutableSettlement(CVXScriptObj* object, RandomMapSettlementLibrary* library, unsigned int race);
void ReplaceMutableSettlements();
void RefreshSettlementGaikaPlayerVisibility(CVXSettlement* settlement, PlayerState* previousPlayer, PlayerState* newPlayer);
void DumpAISettlement(unsigned int settlementId);
CVXSettlement* FindNearestSupplySettlement(CVXSettlement* settlement);
int GetSettlementMaxAffordCount(CVXSettlement* settlement, int populationCost, int goldCost, int foodCost, int useReserve);
int GetSettlementReservationValue(CVXSettlement* settlement);
CVXSettlement* FindNearestStronghold(int x, int y, int playerIndex, unsigned int playerFilter);
CVXSettlement* FindNearestSettlementByClass(int x, int y, const char* className, int playerIndex, unsigned int playerFilter);
int IsSettlementStronghold(CVXSettlement* settlement);
int IsSettlementVillage(CVXSettlement* settlement);
int IsSettlementOutpost(CVXSettlement* settlement);
int IsSettlementShipyard(CVXSettlement* settlement);

extern char g_settlementOutpostClassName[8];
extern char g_baseTownhallClassName[13];
extern char g_baseVillageClassName[12];
extern int g_excessPopulationReductionPercent;
extern int g_excessPopulationReductionInterval;
extern int g_populationGrowthAmount;
extern int g_populationGrowthInterval;
extern int g_minimumActivePopulation;
extern const char* const kSettlementRuntimeClassName;
extern char g_settlementVillageClassName[8];
extern char g_settlementTownhallClassName[9];
extern char g_mutableVillageClassName[15];
extern char g_mutableStrongholdClassName[18];
extern unsigned int g_settlementRepairInterval;
extern int g_baseFoodProduction;
extern int g_baseGoldProduction;
extern unsigned int g_loyaltyAccumulationInterval;
extern int g_productionTimeForLoan;
extern int g_loyaltyChangeRate;
extern unsigned int g_settlementProductionInterval;
extern int g_loyaltyUpdateInterval;
extern unsigned int g_loyaltyPerMilitaryUnit;
extern int g_garrisonDamagePercent;
extern unsigned int g_settlementBuildingAttackRatePercent;
extern unsigned char g_settlementConfigurationLoaded;
extern ScriptClassDefinition* g_baseTownhallClass;
extern ScriptClassDefinition* g_baseVillageClass;
extern ScriptClassDefinition* g_outpostClass;
extern ScriptClassDefinition* g_baseShipyardClass;
