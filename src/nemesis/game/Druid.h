#pragma once
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptClass.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/World.h"

class CHandleObject;
class CVXDruid;
class CVXMapObj;
class CVXPersistStream;
class CVXTownHall;
class CVXUnit;
struct ObjectPlayerQueryMasks;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXDruid : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXDruid();
    virtual void Persist(CVXPersistStream* stream);
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void OnAttacked(CHandleObject* attacker);
    virtual int CanExecuteCommand(int command);
    virtual unsigned short* GetSacrificeHandle(unsigned short* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXDruid() : CVXUnit(), sacrifice_handle(0xffff), stonehengeId(0xffff), jupiterAngerTargetId(0xffff) {}
    CVXDruid(unsigned int context) : CVXUnit(reinterpret_cast<void*>(context)), sacrifice_handle(0xffff), stonehengeId(0xffff), jupiterAngerTargetId(0xffff) {}
    CVXDruid(ScriptClassDefinition* context) : CVXUnit(context), sacrifice_handle(0xffff), stonehengeId(0xffff), jupiterAngerTargetId(0xffff) {}

    unsigned short sacrifice_handle;
    unsigned short stonehengeId;
    unsigned short jupiterAngerTargetId;
};

// Spatial curse-target selection context containing filters, source, best target, and score.
class CurseTargetSelection
{
public:
    bool ConsiderTarget(CVXUnit* candidate);

    ObjectPlayerQueryMasks masks;
    CVXUnit* source;
    CVXUnit* bestTarget;
    int bestScore;
};

// Spatial enumeration context filtering mage candidates and collecting unit identifiers.
class FinalSacrificeCollector
{
public:
    bool CollectUnit(CVXMapObj* candidate);

    unsigned int objectMask;
    ScriptClassDefinition* mageClass;
    CVXTownHall* building;
    ScriptObjectList* collectedUnits;
};

// Spatial healing query context retaining druid, selected target, score, and heal amount.
class HealTargetSelection
{
public:
    int ConsiderTarget(CVXUnit* candidate);

    ObjectPlayerQueryMasks masks;
    CVXDruid* druid;
    CVXUnit* selectedTarget;
    unsigned int bestScore;
    int healAmount;
};

// Player mask, mage class descriptor, and accumulated matching-object count.
class MageCountVisitor
{
public:
    unsigned char Visit(CVXMapObj* object);

    unsigned int playerMask;
    ScriptClassDefinition* mageClass;
    int count;
};
#pragma pack(pop)

void* CreateDruid();
void CollectHeldFinalSacrificeTargets(void* context);
int ScoreDruidUnitCandidate(CVXMapObj* object, CVXMapObj* unused, unsigned int context);
unsigned short* FindDruidUnit2HTL(unsigned short* result, int mode, CVXDruid* druid, unsigned int range);
int FilterUnitBelowILevel(CVXMapObj* object, CVXMapObj* unused, unsigned int context);
unsigned short* FindDruidUnitBelowILevel(unsigned short* result, int limit, CVXDruid* druid, unsigned int range);

extern const char g_mageBaseClassName[9];
extern const char g_mageBaseClassName[9];
extern const char* g_cvxDruidClassName;
extern unsigned short* g_holderIdsFinishCurrent;
