#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/DestinationLock.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/MapObject.h"
#include "world/UnitPathDestination.h"

class CVXDestLock;
class CVXFormObj;
class CVXMapObj;
class CVXPath;
class CVXPersistStream;
class CVXPersistent;
class CVXSPath;
class CVXScriptObj;
class CVXUnit;
struct IntPair;
class PathGateEntry;
class Point32;
class Rect32;

#pragma pack(push, 2)
class CVXPath : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXPath()
    {
    }
    virtual int GetNextStep(Point32* position, unsigned int* duration) = 0;
    virtual void AdvanceStep() = 0;
    virtual Point32* GetPosition(Point32* result) = 0;
    virtual int GetRemainingLength() = 0;
    virtual void Cancel() = 0;
    virtual unsigned int GetStepLength() = 0;
    virtual unsigned int IsSuccessful() = 0;
    virtual int IsDestinationFound() = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void AdvanceStepCallback(int unusedArgument);
    CVXPath() : CVXPersistent()
    {
    }
};

class CVXPathCoop : public CVXPath, virtual public CObject
{
public:
    virtual ~CVXPathCoop();
    virtual void Persist(CVXPersistStream* stream);
    virtual int GetNextStep(Point32* position, unsigned int* duration);
    virtual void AdvanceStep();
    virtual Point32* GetPosition(Point32* result);
    virtual int GetRemainingLength();
    virtual void Cancel();
    virtual unsigned int GetStepLength();
    virtual unsigned int IsSuccessful();
    virtual int IsDestinationFound();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPathCoop(CVXPath* source, CVXUnit* unit) : CVXPath(), path(source), owner(unit), retrytime(0)
    {
    }
    CVXPathCoop() : CVXPath()
    {
    }

    CVXPath* path;
    CVXUnit* owner;
    int retrytime;
};

class CVXPathRetry : public CVXPath, virtual public CObject
{
public:
    virtual ~CVXPathRetry();
    virtual void Persist(CVXPersistStream* stream);
    virtual int GetNextStep(Point32* position, unsigned int* duration);
    virtual void AdvanceStep();
    virtual Point32* GetPosition(Point32* result);
    virtual int GetRemainingLength();
    virtual void Cancel();
    virtual unsigned int GetStepLength();
    virtual unsigned int IsSuccessful();
    virtual int IsDestinationFound();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPathRetry(CVXUnit* owner);
    int UpdatePathToPoint(int force, int destX, int destY, int range, int minRange, CVXFormObj* formation, int enable);
    int UpdatePathToObject(int force, CVXScriptObj* target, int range, int minRange, CVXFormObj* formation, int enable);
    void ResetPath(CVXFormObj* formation);
    void SetPath(CVXPath* path);
    unsigned int FindPath(int destinationX, int destinationY, int maximumRange, int minimumRange, int startX, int startY, int primaryClearance, int secondaryClearance, CVXUnit* unit, CVXPath** path, stl::vector<PathGateEntry>* intersections);
    Point32 GetDestinationPosition();
    int RecastPathfind(int startX, int startY);
    int HasTargetMovedAwayFromPath();
    int HasReachedDestination();
    int GetGateTraversalFlags(int gateIndex);
    int GetNextSampledStep(Point32* position, unsigned int* stepDuration);
    CVXMapObj* GetClearanceCheckObject();
    int GetMoverRadius();
    Point32* GetMoverPosition(Point32* result);
    void ResetPath(unsigned int option)
    {
        ResetPath(reinterpret_cast<CVXFormObj*>(option));
    }
    CVXPathRetry() : CVXPath()
    {
    }
    Point32* GetDestinationPosition(Point32* output)
    {
        *output = GetDestinationPosition();
        return output;
    }

    CVXPath* path;
    CVXFormObj* formationOwner;
    int destinationXOrMaximumRange;
    int destinationYOrMinimumRange;
    int destinationRangeOrTarget;
    int minrange;
    unsigned int pathfindingFlags;
    CVXDestLock* destinationLock;
    unsigned int destinationMode;
    stl::vector<PathGateEntry> pathIntersections;
    CVXUnit* unit;
};

class CVXSPath : public CVXPath, virtual public CObject
{
public:
    virtual ~CVXSPath() {}
    virtual void Persist(CVXPersistStream* stream);
    virtual int GetNextStep(Point32* position, unsigned int* duration);
    virtual void AdvanceStep();
    virtual Point32* GetPosition(Point32* result);
    virtual int GetRemainingLength();
    virtual void Cancel();
    virtual unsigned int GetStepLength();
    virtual unsigned int IsSuccessful();
    virtual int IsDestinationFound();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void RecalculateLength();
    CVXSPath() : CVXPath(), stepsize(0), segment(0), steps(0), stepsdone(0), currentPosition{-999999, -999999} {}
    explicit CVXSPath(int forLoading) : CVXPath()
    {
    }
    explicit CVXSPath(unsigned int stepSize) : CVXPath(), stepsize(stepSize), segment(0), steps(0), stepsdone(0), currentPosition{-999999, -999999}
    {
    }

    int stepsize;
    int segment;
    int steps;
    int stepsdone;
    int steplen;
    Point32 currentPosition;
    stl::vector<Point32> points;
    int pathleft;
    unsigned int destinationState;
};
#pragma pack(pop)

void* CreatePathRetry();
void* CreatePathCoop();
void* CreateSPath();
void PersistPointVector(CVXPersistStream* stream, stl::vector<IntPair>* points, const char* name, const char* context);
bool FindPathIntersectionDistance(CVXSPath* path, int x1, int y1, int x2, int y2, unsigned int* distance);
bool PathIntersectsRectangleBoundary(void* path, const Rect32* rectangle);
void __stdcall CollectPathIntersections(CVXPath* path, stl::vector<PathGateEntry>* intersections);

extern const char* g_pathClassName;
extern const char* const kCooperativePathClassName;
extern const char* const kRetryPathClassName;
extern const char* g_cvxsPathClassName;
extern unsigned int g_pathfindingRequestCount;
