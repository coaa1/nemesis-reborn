#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/World.h"

class CVXBuilding;
class CVXCatapult;
class CVXMapObj;
class CVXPersistStream;
struct ObjectPlayerQueryMasks;
class Point32;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXCatapult : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXCatapult();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual void OnAnimationFinished();
    virtual void PlayAnimationSound();
    virtual void UpdateVisibleObject();
    virtual void Destroy();
    virtual int ApplyDamage(int amount);
    virtual void OnDeath();
    virtual int IsDead();
    virtual int CanExecuteCommand(int command);
    virtual void DieIfSettlementLinkedStateIsZero(unsigned short unitId);
    virtual void CreateTowers(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCatapult(ScriptClassDefinition* definition);
    bool HasFoodSearchDelayElapsed();
    void UpdateRotation();
    void FireProjectile();
    CVXCatapult() : CVXBuilding(false), currentTargetId(0xffff)
    {
    }

    unsigned int built;
    int buildAnimationFrame;
    int Attack;
    int attackTargetY;
    Point32 rotationTarget;
    unsigned int RotateFirstRun;
    unsigned int AttackFirstRun;
    unsigned short currentTargetId;
    unsigned int HasTowers;
    int auxiliaryState;
};

// Spatial threat-selection context holding catapult, reference position, and nearest threat distance.
class CatapultEscapeSearch
{
public:
    bool ConsiderThreat(CVXMapObj* candidate);

    unsigned int objectMask;
    CVXCatapult* catapult;
    Point32 referencePosition;
    CVXMapObj* closestThreat;
    int closestDistanceSquared;
};

// Spatial target-selection context holding filters, catapult, preferred target, and fallback.
class CatapultTargetSearch
{
public:
    bool ConsiderTarget(CVXMapObj* candidate);

    ObjectPlayerQueryMasks objectMask;
    CVXCatapult* catapult;
    CVXMapObj* bestTarget;
    CVXMapObj* fallbackTarget;
};
#pragma pack(pop)

void* CreateCatapult();
ScriptClassDefinition* FindCatapultTypeDefinition(int type);
CVXCatapult* PlaceCatapult(unsigned int x, unsigned int y, unsigned int playerIndex, ScriptClassDefinition* definition);
void GenerateRandomEscapeDirection(Point32* direction);

extern int g_catapultBaseFireRate;
extern int g_catapultAddFireRate;
extern const char* g_catapultTypeNames[4];
