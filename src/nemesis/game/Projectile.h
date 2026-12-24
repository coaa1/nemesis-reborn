#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class Point32;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXArrowShot : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXArrowShot();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual int CanSelect(int playerId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXArrowShot(ScriptClassDefinition* objectDefinition, CVXMapObj* archer, CVXMapObj* target, int srcX, int srcY, int destX, int destY);
    void UpdateTargetHeightOffsets();
    void UpdateFlightVisibility(void* context);
    void UpdateFogVisibility(void* context);
    CVXArrowShot() : CVXMapObj(0u), targethandle(-1), archerhandle(-1) {}

    unsigned short targethandle;
    unsigned short archerhandle;
    int damage;
    Point32 launchPosition;
    int destx;
    int desty;
    unsigned int train;
    unsigned int draw_it;
    int player;
    int targetz;
};

class CVXCatapultShot : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXCatapultShot();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual void SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible);
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual int CanSelect(int playerId);
    virtual void AdvanceFlight(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCatapultShot(int startX, int startY, int heightOffset, int targetX, int targetY, ScriptClassDefinition* shotDefinition);
    void Explode();
    CVXCatapultShot() : CVXMapObj(0u), Shadow(0xffffu)
    {
    }

    float trajectoryQuadraticCoefficient;
    float launchSlope;
    float launchHeight;
    float flightDistance;
    float traveledDistance;
    Point32 launchPosition;
    Point32 destination;
    unsigned char FireSteps;
    unsigned short Shadow;
    ScriptClassDefinition* projectileDefinition;
};

// Spatial visitor containing object mask, effect type, and damage center.
class RadialDamageVisitor
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    void* effectType;
    int centerX;
    int centerY;
};
#pragma pack(pop)

void* CreateCVXArrowShot();
void* CreateCatapultShot();
void ApplyRadialDamage(void* effectType, int x, int y);

extern const float kProgressIncrementAndPanelPadding;
extern const char* g_catapultShotClassName;
extern const char kLetterDToken[2];
extern const char kLetterBFieldTag[2];
