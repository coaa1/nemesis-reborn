#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/PlayerState.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/SpacedPointList.h"

class CHandleObject;
class CVXBuilding;
class CVXFireSmokePoint;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class CVXUnit;
class CommandDefinition;
class PlayerState;
class Point32;
class ScriptClassDefinition;
class SpacedPointList;

#pragma pack(push, 2)
class CVXBuilding : public CVXScriptObj, virtual public CObject
{
public:
    virtual ~CVXBuilding();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void UpdateVisibleObject();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual bool IsVisibleTo(PlayerState* viewer);
    virtual void SetUserName(stl::string userName);
    virtual stl::string GetDisplayName();
    virtual int TryPayItemCost(void* item);
    virtual void RefundItemCost(void* item);
    virtual void SetPlayer(int playerIndex);
    virtual void OnAttacked(CHandleObject* attacker);
    virtual int ApplyDamage(int amount);
    virtual void OnDeath();
    virtual int CanExecuteCommand(int command);
    virtual void* ResolveContainingObject();
    virtual void InitializeAccessPoints();
    virtual void UpdateDamageState();
    virtual void OnBroken();
    virtual void RefreshAppearance();
    virtual void SetSettlementLinkedState(unsigned short unitId);
    virtual void DieIfSettlementLinkedStateIsZero(unsigned short unitId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXBuilding(ScriptClassDefinition* definition);
    void RestoreDefaultHealth(void* context);
    Point32* GetSpawnPoint(Point32* result, int selectWater, unsigned int x, unsigned int y);
    Point32* GetApproachPoint(Point32* result, int selectWater, unsigned int x, unsigned int y);
    void SetFireSmokeAtPoint(int x, int y, int value);
    int Repair(int amount);
    void RegisterWithSettlement(unsigned int settlementIndex);
    CVXBuilding() : CVXScriptObj(true), settlementId(0xffff), landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0), uiTarget(0xffff)
    {
    }
    explicit CVXBuilding(bool forLoading) : CVXScriptObj(0u), settlementId(0xffff), landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0), uiTarget(0xffff)
    {
    }
    explicit CVXBuilding(int forLoading) : CVXScriptObj(true), settlementId(0xffff), username(7, '\0'), landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0), uiTarget(0xffff)
    {
        username.clear();
    }
    CVXBuilding(unsigned short forLoading) : CVXScriptObj(true), settlementId(0xffff), username(0, '\0'), landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0), uiTarget(0xffff)
    {
    }
    CVXBuilding(long forLoading) : CVXScriptObj(true), settlementId(0xffff), username(""), landSpawnPoints(0), waterSpawnPoints(0), landApproachPoints(0), waterApproachPoints(0), uiTarget(0xffff)
    {
        const unsigned int initialUserNameCapacity = 7;
        username.reserve(initialUserNameCapacity);
    }
    explicit CVXBuilding(unsigned int definition) : CVXBuilding(reinterpret_cast<ScriptClassDefinition*>(definition))
    {
    }

    unsigned short settlementId;
    stl::vector<CVXFireSmokePoint*> relatedObjectIds;
    stl::string username;
    SpacedPointList landSpawnPoints;
    SpacedPointList waterSpawnPoints;
    SpacedPointList landApproachPoints;
    SpacedPointList waterApproachPoints;
    int accessPointsInitialized;
    unsigned int damageState;
    unsigned short landSourceRegion;
    unsigned short waterSourceRegion;
    int damageTaken;
    unsigned short uiTarget;
    int gt_lastfired;
    int buildingState;
};

// Target search masks, selector, selected unit, score, and preference state.
struct BuildingTargetSelection
{

    unsigned int objectMask;
    unsigned int playerMask;
    CVXUnit* selector;
    CVXUnit* selectedTarget;
    int selectedScore;
    int selectedPreferred;
};
#pragma pack(pop)

void* CreateBuildingWithReservedNameBuffer();
void __fastcall ReleaseVectorStorageAndRestoreBaseDispatch(void* object);
void FindAdjacentTerrainPoint(SpacedPointList* destination, SpacedPointList* sources, int selectWater);
void LoadBuildingDamageConfiguration();
void DistributeBuildingFireSmoke(CVXBuilding* building, int amount);
int BuildingSupportsResearch(const CVXBuilding* building, const CommandDefinition* research);

extern const Point32 kAdjacentTerrainOffsets[8];
extern const int kAdjacentTerrainOffsetsYOrigin[16];
extern const double kBuildingRadialSampleAngleStep;
extern int g_buildingStateThresholds[3];
extern int g_buildingStateMiddleThreshold;
extern int g_buildingStateUpperThreshold;
extern int g_buildingStateHysteresis;
extern int g_bestTargetBuildingTriggerPercent;
extern const char kFakeTowerClassName[10];
extern ScriptClassDefinition* g_fakeTowerType;
