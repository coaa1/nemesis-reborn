#pragma once
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/FormationLibrary.h"
#include "game/Hero.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/MapObject.h"
#include "world/Path.h"

class CHandleObject;
class CVXFormObj;
class CVXHero;
class CVXMapObj;
class CVXPathRetry;
class CVXPersistStream;
class CVXScriptObj;
class CVXUnit;
class FormationDefinition;
class FormationEntry;
class FormationLibrary;
class Point32;
class Rect32;
class ScriptClassDefinition;
struct UnitFormationMovement;

#pragma pack(push, 2)
// Formation placement record containing type, owner, coordinates, and two unidentified integers.
class FormationEntry
{
public:
    FormationEntry();
    CVXUnit* GetAssignedUnit() const
    {
        return static_cast<CVXUnit*>(static_cast<void*>(unitType));
    }

    ScriptClassDefinition* unitType;
    CVXFormObj* formation;
    int x;
    int y;
    int worldX;
    int worldY;
};

class CVXFormObj : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXFormObj();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void RebuildLayout();
    CVXFormObj(CVXHero* hero, const char* formationName, unsigned int shapeDistance, unsigned int shapeChaos);
    Point32* ComputeAverageUnitPosition(Point32* result);
    Point32* GetCenterPosition(Point32* result);
    int GetRadius();
    void SetShapeClass(const char* name);
    void ExtractUnits(stl::vector<CVXUnit*>* output, stl::list<FormationEntry*>* slots);
    void PlaceSample(Point32 position, Point32 direction);
    int CreateNextSample();
    void RecalcMinSpeed();
    void UpdateMinSpeed(int forceUpdate);
    void CollectUnits(stl::vector<CVXUnit*>* output, unsigned int mode);
    void UpdateReassign();
    void AddUnit(CVXUnit* unit);
    void RemoveUnit(CVXUnit* unit);
    void AllUnitsRunScript(const char* script);
    int ChangeDest(int x, int y, int range, int minRange, int option);
    int ChangeDestToObject(CVXMapObj* target, int range, int minRange, int option);
    void UpdateMove();
    void InitializeUnitSlotAssignments(stl::vector<CVXUnit*>* units, stl::list<FormationEntry*>* slots);
    int HasNoUnresolvedRetry();
    Point32 GetDestinationPosition();
    void UpdateSampleCompletionTime(int unusedFirst, int unusedSecond, int unusedThird);
    CVXFormObj() : blocking_gate(0xffff)
    {
    }
    Point32* GetDestinationPosition(Point32* output)
    {
        *output = GetDestinationPosition();
        return output;
    }

    CVXHero* owner;
    stl::list<FormationEntry*> unitEntries;
    FormationDefinition* formationDefinition;
    unsigned int reassignPending;
    unsigned int rebuildPending;
    unsigned int units_alive;
    unsigned int units_died;
    unsigned int shape_dist;
    unsigned int shape_chaos;
    int formationRadius;
    Point32 sampleDirection;
    Point32 samplePosition;
    unsigned int sampleCount;
    unsigned int sample_start_time;
    int sampleTime;
    int speedNumerator;
    int speedDenominator;
    CVXUnit* minSpeed;
    CVXUnit* fastestUnit;
    stl::vector<CVXUnit*> pendingUnits;
    CVXPathRetry* path;
    int pathActive;
    unsigned int should_lock;
    unsigned short blocking_gate;
};

// Formation member reference with owning formation and original/sample coordinate pairs.
struct FormationUnitRecord
{

    CVXUnit* unit;
    CVXFormObj* formation;
    Point32 originalPosition;
    Point32 samplePosition;
};

// Temporary formation collision resolver with bounded distance grid and source unit.
class TVXFormUnitCollisionSystem
{
public:
    void ComputeDistances();
    int FindBestLockInRect(int originX, int originY, int unused3, int unused4, int left, int top, int right, int bottom, Point32* result);
    void FindNearestLock(int desiredX, int desiredY, int fallbackX, int fallbackY, Point32* output);
    void ResolveSlotCollisions(stl::list<FormationEntry*>* slots);
    TVXFormUnitCollisionSystem* ResolveCollisions(int x, int y, int radius, stl::list<FormationEntry*>* slots);

    int* distances;
    Rect32 bounds;
    int stride;
    Point32 centerCell;
    int radiusCells;
    CVXUnit* unit;
};

// Formation movement state with a path reset option and holder exit position.
struct UnitFormationMovement
{
    UnitFormationMovement() : unit(nullptr), pathResetOption(nullptr), localX(-1), localY(-1), exitPosition{-1, -1} {}

    CVXUnit* unit;
    CVXFormObj* pathResetOption;
    int localX;
    int localY;
    Point32 exitPosition;
};
#pragma pack(pop)

void* CreateCVXFormObj();
void DistributeFormationEntries(stl::list<FormationEntry*>* destinationGroups, stl::list<FormationEntry*>* remaining, FormationDefinition* rules);
void ArrangeFormationGroups(stl::list<FormationEntry*>* groups, FormationDefinition* settings, int margin, int spacing, int jitter);
void FlattenFormationGroups(stl::list<FormationEntry*>* destinationGroups, stl::map<int, stl::list<FormationEntry*>*>* groupedEntryTrees);
void PlaceFormationEntry(const stl::list<FormationEntry*>::iterator& position, int centerX, int centerY, int jitter);
void ArrangeFormationPerimeters(stl::list<FormationEntry*>* entries, int* halfWidth, int* halfHeight, bool preferHorizontal, int margin, int spacing, int jitter);
void ArrangeFormationRows(stl::list<FormationEntry*>* entries, int columnIncrement, int rowIncrement, int minimumHalfWidth, int baseDepth, int* halfWidth, int* depth, int spacing, int jitter, FormationDefinition* settings);
void ArrangeFormationFlank(stl::list<FormationEntry*>* entries, int horizontalPosition, int depth, int spacing, int jitter, int reversed, FormationDefinition* settings);
void InitializeFormationList();
void DestroyFormationList();
unsigned int BoundSampleAmountByScaledRatios(int amount, unsigned int limit, int secondDivisor, int secondFactor, int firstDivisor, int firstFactor);
void TransformFormationSlots(stl::list<FormationEntry*>* slots, int originX, int originY, int directionX, int directionY);
Rect32* ComputeCollidedRect(int x, int y, int radius, int width, int height, Rect32* bounds);
void CollectBlockingGates(int x, int y, CVXScriptObj* reference, stl::deque<CHandleObject*>* output);
void AssignUnitsToNearestFormationSlots(stl::vector<CVXUnit*>* units, int originX, int originY, stl::list<UnitFormationMovement*>* availableSlots, int offsetX, int offsetY);
void AssignUnitsToFormationSlotsByClass(stl::vector<CVXUnit*>* units, int originX, int originY, stl::list<FormationEntry*>* slots, int offsetX, int offsetY);
void PersistFormations(CVXPersistStream* archive);

extern const char* g_cvxFormObjClassName;
extern int g_formationMaxDistanceSquared;
extern unsigned char g_formationListDestructionFlags;
extern stl::list<CVXFormObj*> g_formationList;
extern FormationLibrary* g_formationLibrary;
