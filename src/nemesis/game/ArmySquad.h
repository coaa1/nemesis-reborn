#pragma once
#include "stl/deque.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/CircleUnionRegion.h"
#include "world/MapObject.h"
#include "world/World.h"

class ArmySquad;
class CVXMapObj;
class CVXPersistStream;
class CVXThreadable;
class CVXUnit;
struct ObjectPlayerQueryMasks;
struct PackedSquadId;
class ScriptObjectList;
struct ThreadRecord;

#pragma pack(push, 2)
class ArmySquad : public CVXThreadable
{
public:
    virtual ~ArmySquad();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void UpdateSight(ThreadRecord* thread);
    virtual void* CastTo(const char* className);
    ArmySquad(const unsigned int& squadId);
    int AddUnit(unsigned int unitId);
    int RemoveUnit(unsigned short unitId);
    CVXUnit* GetLeader();
    unsigned short GetAssignmentType();
    ArmySquad() : CVXThreadable(), id(0), units(), enemies(), sightObjects(0), lastAttackerId(0xffff) {}

    int evaluation;
    unsigned short sourceGaika;
    unsigned short gaikaIn;
    unsigned short destinationGaika;
    short order;
    unsigned short state;
    int stateSetTime;
    unsigned short flags;
    unsigned short id;
    unsigned short referenceUpperBits;
    ScriptObjectList units;
    ScriptObjectList enemies;
    ScriptObjectList sightObjects;
    unsigned int lastFight;
    unsigned short lastAttackerId;
};

// Spatial visitor collecting accepted object identifiers into two mask-selected lists.
class SquadSightCollector
{
public:
    bool CollectObject(CVXMapObj* object);
    SquadSightCollector()
    {
    }
    explicit SquadSightCollector(const ObjectPlayerQueryMasks& queryMasks)
        : masks(queryMasks), matchingObjects(0), otherObjects(0)
    {
    }

    ObjectPlayerQueryMasks masks;
    ScriptObjectList matchingObjects;
    ScriptObjectList otherObjects;
    unsigned int classificationMask;
};
#pragma pack(pop)

void UpdateUnassignedSquadRegionRegistration(unsigned int packedSquadId, unsigned short previousGaika, unsigned short newGaika);
void UpdateSquadRegionRegistrationWithDefaults(unsigned int packedSquadId, unsigned int from, unsigned int to);
void UpdateSquadGaikaAndInitializeRegionWord(unsigned int packedSquadId, unsigned int oldGaika, unsigned int newGaika);
void DumpSquad(PackedSquadId squad);
void RebuildUniqueSquadReferencesFromUnits(ScriptObjectList* units, stl::deque<unsigned int>** squadReferences);
void SetSquadCommand(ArmySquad* squad, unsigned short state, unsigned int setFlags, unsigned int clearFlags, const char* command, unsigned int x, unsigned int y);
const char* GetSquadClassName();
ArmySquad* GetPlayerSquad(int playerIndex, unsigned int squadIndex);
ArmySquad* GetUnitSquad(const CVXUnit* unit);

extern const char kNoSquadStrategyName[7];
extern const char* g_squadClassName;
extern unsigned int g_squadLookInterval;
