#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class CVXShip;
class CVXUnit;
class Point32;
class ScriptObjectList;
struct ThreadRecord;
struct TransportSearchState;

#pragma pack(push, 2)
// Two unsigned values copied together while searching for transport ships.
struct TransportSearchState
{

    unsigned int firstValue;
    unsigned int secondValue;
};

class CVXShip : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXShip();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void UpdateVisibleObject();
    virtual void ClearCommands(bool includeCurrent);
    virtual int CanExecuteCommand(int command);
    virtual void* ResolveContainingObject();
    virtual void ProcessAttack();
    virtual void OnAttack();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXShip(void* context);
    CVXMapObj* CopyShipState(CVXMapObj** target);
    void QueueUnitForBoarding(CVXUnit* unit);
    void CancelUnitBoarding(CVXUnit* unit);
    void CancelBoarding();
    int BoardUnit(CVXUnit* unit);
    void PrepareAiTransport(const char* signal, unsigned int firstSearchValue, unsigned int secondSearchValue);
    stl::string* GetAiTransportSignal();
    TransportSearchState GetTransportSearchPosition();
    bool RefreshCachedAttackMetric();
    void ProcessRepairThread(ThreadRecord* thread);
    CVXShip() : CVXUnit(), holderId(0xffff), unitstoboard(), aiTransport() {}

    unsigned int bBuildAnimation;
    unsigned int bFixVariation;
    int lFixVariation;
    unsigned int bShieldUnitCancel;
    unsigned short holderId;
    ScriptObjectList unitstoboard;
    stl::string aiTransport;
    TransportSearchState transportSearchPosition;
    int BuildFrame;
    int attacksPerCycle;
    unsigned int attackCycleStart;
    int attackCycleIndex;
};
#pragma pack(pop)

void* CreateShip();
void CollectShipUnboardingPositions(int centerX, int centerY, stl::vector<Point32>* output);
Point32 TakeRandomPoint(stl::vector<Point32>* points);
void UnboardAllShipUnits(CVXShip* ship);

extern unsigned int g_shipRepairInterval;
extern unsigned int g_shipEmptyAttackTime;
extern unsigned int g_shipFullAttackTime;
extern const char kBoardUnitCommandName[10];
