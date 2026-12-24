#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXFlyingUnit;
class CVXMapObj;
class CVXPersistStream;
class CVXUnit;
class Circle;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXFlyingUnit : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXFlyingUnit();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXFlyingUnit(ScriptClassDefinition* source);
    int GetZ();
    void UpdateFlightLayerOffsets();
    void UpdateFlightThread(ThreadRecord* thread);
    CVXFlyingUnit() : CVXUnit() {}
    explicit CVXFlyingUnit(unsigned int forLoading) : CVXUnit(forLoading)
    {
    }

    int z;
    int animationTargetZ;
    unsigned int targetZFromTerrain;
};

// Spatial search context containing object mask, source, selected object, and circle.
class NearbyBirdSearch
{
public:
    bool SelectMatchingBird(CVXMapObj* candidate);

    unsigned int objectMask;
    CVXMapObj* source;
    CVXMapObj* selected;
    Circle searchArea;
};
#pragma pack(pop)

void* CreateCVXFlyingUnit();
int ScoreFlyingDestination(CVXFlyingUnit* flying, int dx, int dy);
int IsValidLandingPoint(CVXUnit* unit, unsigned int x, unsigned int y);

extern const char* g_cvxFlyingUnitClassName;
