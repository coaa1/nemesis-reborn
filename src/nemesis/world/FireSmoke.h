#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXBuilding;
class CVXFireSmoke;
class CVXFireSmokePoint;
class CVXMapObj;
class CVXPersistStream;
class CVXThreadable;
class Point32;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXFireSmoke : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXFireSmoke();
    virtual void Persist(CVXPersistStream* stream);
    virtual void Initialize();
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXFireSmoke(void* effectDefinition, int x, int y, CVXFireSmokePoint* effectOwner);
    void AdjustAmount(int adjustment);
    CVXFireSmoke() : CVXMapObj(false)
    {
    }

    int amount;
    Point32 visualPoint;
    CVXFireSmokePoint* owner;
    int updates;
};

class CVXFireSmokePoint : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXFireSmokePoint();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXFireSmokePoint(int x, int y, ScriptClassDefinition* fireDefinition, ScriptClassDefinition* smokeDefinition, CVXBuilding* sourceBuilding);
    static void __stdcall UpdateEffectAnimation(CVXFireSmoke* effect);
    void AdjustFireAmount(int adjustment);
    void UpdateFireAndSmoke(ThreadRecord* thread);
    CVXFireSmokePoint() : CVXThreadable()
    {
    }

    CVXBuilding* building;
    Point32 firePoint;
    CVXFireSmoke* fire;
    CVXFireSmoke* smoke;
    ScriptClassDefinition* fireClass;
    ScriptClassDefinition* smokeClass;
};
#pragma pack(pop)

void* CreateFireSmoke();
void* CreateFireSmokePoint();

extern const char* g_cvxFireSmokeClassName;
extern const char* const kFireSmokePointClassName;
extern unsigned int g_fireSmokePointConstructionAccumulator;
